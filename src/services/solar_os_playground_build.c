#include "solar_os_playground_build.h"
#include "solar_os_config.h"

#if SOLAR_OS_PACKAGE_SERVICE_NATIVE_MODULES
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "solar_os_components.h"
#include "solar_os_crypto.h"
#include "solar_os_native.h"
#include "solar_os_native_storage.h"

#define LIVESCRIPT_BINARY_SUFFIX ".playground.bin"
#define LIVESCRIPT_STAMP_SUFFIX ".sha256"

typedef struct {
    char path[SOLAR_OS_STORAGE_PATH_MAX];
    int (*builtin)(int, char **);
} playground_compiler_t;

typedef struct {
    uint8_t source[SOLAR_OS_CRYPTO_SHA256_LEN];
    uint8_t compiler[SOLAR_OS_CRYPTO_SHA256_LEN];
    uint8_t binary[SOLAR_OS_CRYPTO_SHA256_LEN];
} livescript_stamp_t;

typedef struct {
    const solar_os_playground_build_options_t *options;
    char line[128];
    size_t length;
} compiler_output_t;

static esp_err_t select_compiler(solar_os_playground_runtime_t runtime,
                                 playground_compiler_t *compiler)
{
    *compiler = (playground_compiler_t){0};
    const char *id = runtime == SOLAR_OS_PLAYGROUND_RUNTIME_C ? "cc" : "livescript";
    if (runtime == SOLAR_OS_PLAYGROUND_RUNTIME_C) {
        const solar_os_component_t *builtin = solar_os_component_find(SOLAR_OS_MODULE_TYPE_APP, id);
        if (builtin && builtin->entry) {
            compiler->builtin = builtin->entry;
            return ESP_OK;
        }
    }
    solar_os_storage_metadata_t metadata;
    const esp_err_t err = solar_os_module_package_path(SOLAR_OS_MODULE_TYPE_APP,
        id, compiler->path, sizeof(compiler->path));
    if (err != ESP_OK) return err;
    return solar_os_storage_stat(compiler->path, &metadata) == ESP_OK &&
        metadata.type == SOLAR_OS_STORAGE_ENTRY_FILE ? ESP_OK : ESP_ERR_NOT_FOUND;
}

bool solar_os_playground_compiler_available(solar_os_playground_runtime_t runtime)
{
    playground_compiler_t compiler;
    return select_compiler(runtime, &compiler) == ESP_OK;
}

static bool cancelled(const solar_os_playground_build_options_t *options)
{
    return options->cancel && options->cancel(options->cancel_user);
}

static void report_build(const solar_os_playground_build_options_t *options,
                         bool known, unsigned percent)
{
    if (!options->progress) return;
    const solar_os_playground_progress_t progress = {
        .stage = SOLAR_OS_PLAYGROUND_PROGRESS_BUILD,
        .bytes_read = percent, .bytes_total = 100U, .total_known = known,
    };
    options->progress(&progress, options->progress_user);
}

static void record_diagnostic(compiler_output_t *output)
{
    const solar_os_playground_build_options_t *options = output->options;
    const char *line = output->line;
    while (*line == ' ') line++;
    if (*line && strncmp(line, "compiling ", 10U) != 0 &&
        strncmp(line, "cc: compiling ", 14U) != 0 &&
        strncmp(line, "cc: compilation failed ", 23U) != 0 && options->detail &&
        options->detail_len && !options->detail[0]) {
        strlcpy(options->detail, line, options->detail_len);
    }
}

static esp_err_t compiler_write(const char *text, size_t length, void *user)
{
    compiler_output_t *output = user;
    for (size_t i = 0; i < length; ++i) {
        const unsigned char ch = text[i];
        if (ch == '\r' || ch == '\n') {
            record_diagnostic(output);
            output->length = 0;
            output->line[0] = '\0';
        } else if (ch >= ' ' && output->length + 1U < sizeof(output->line)) {
            output->line[output->length++] = (char)ch;
            output->line[output->length] = '\0';
            if (ch == '%' && strncmp(output->line, "compiling ", 10U) == 0) {
                const char *number = output->line + output->length - 1U;
                while (number > output->line && number[-1] >= '0' && number[-1] <= '9') number--;
                const unsigned long percent = strtoul(number, NULL, 10);
                if (percent <= 100U) report_build(output->options, true, (unsigned)percent);
            }
        }
    }
    return ESP_OK;
}

static esp_err_t run_compiler(const playground_compiler_t *compiler, const char *root,
                              int argc, char **argv,
                              const solar_os_playground_build_options_t *options)
{
    if (cancelled(options)) return ESP_ERR_TIMEOUT;
    solar_os_native_storage_context_t storage;
    esp_err_t err = solar_os_native_storage_init(&storage, root, options->cancel, options->cancel_user);
    if (err != ESP_OK) return err;
    storage.write_root = storage.cwd;
    compiler_output_t output = {.options = options};
    const solar_os_native_run_options_t run = {
        .write = compiler_write, .write_user = &output,
        .get_service = solar_os_native_storage_get_service, .service_user = &storage,
    };
    report_build(options, false, 0U);
    char loader_detail[128] = {0};
    if (compiler->builtin) {
        int status = 0;
        err = solar_os_native_run_builtin(compiler->builtin, argc, argv, &run, &status);
        if (err == ESP_OK && status != 0) err = ESP_FAIL;
    } else {
        err = solar_os_native_run(compiler->path, argc, argv, &run, NULL,
                                  loader_detail, sizeof(loader_detail));
    }
    record_diagnostic(&output);
    if (err != ESP_OK && options->detail && options->detail_len && !options->detail[0]) {
        strlcpy(options->detail, loader_detail[0] ? loader_detail : esp_err_to_name(err),
                options->detail_len);
    }
    return cancelled(options) ? ESP_ERR_TIMEOUT : err;
}

static esp_err_t hash_file(const char *path, uint8_t digest[SOLAR_OS_CRYPTO_SHA256_LEN],
                           const solar_os_playground_build_options_t *options)
{
    FILE *file = fopen(path, "rb");
    if (!file) return errno == ENOENT ? ESP_ERR_NOT_FOUND : ESP_FAIL;
    solar_os_crypto_sha256_t hash;
    solar_os_crypto_sha256_init(&hash);
    esp_err_t err = solar_os_crypto_sha256_start(&hash);
    uint8_t buffer[1024];
    while (err == ESP_OK) {
        if (cancelled(options)) {
            err = ESP_ERR_TIMEOUT;
            break;
        }
        const size_t count = fread(buffer, 1U, sizeof(buffer), file);
        if (count) err = solar_os_crypto_sha256_update(&hash, buffer, count);
        if (count < sizeof(buffer)) {
            if (ferror(file)) err = ESP_FAIL;
            break;
        }
    }
    if (err == ESP_OK) err = solar_os_crypto_sha256_finish(&hash, digest);
    solar_os_crypto_sha256_free(&hash);
    fclose(file);
    return err;
}

static bool stamp_matches(const char *path, const livescript_stamp_t *expected)
{
    FILE *file = fopen(path, "rb");
    if (!file) return false;
    livescript_stamp_t saved;
    const bool match = fread(&saved, 1U, sizeof(saved), file) == sizeof(saved) &&
        fgetc(file) == EOF && !ferror(file) && memcmp(&saved, expected, sizeof(saved)) == 0;
    fclose(file);
    return match;
}

static bool file_exists(const char *path)
{
    struct stat status;
    return stat(path, &status) == 0 && S_ISREG(status.st_mode) && status.st_size > 0;
}

static esp_err_t compile_livescript(const playground_compiler_t *compiler, const char *source,
                                    const char *binary, const char *stamp, livescript_stamp_t *wanted,
                                    const solar_os_playground_build_options_t *options)
{
    const char *slash = strrchr(source, '/');
    if (!slash || slash == source) return ESP_ERR_INVALID_ARG;
    char root[SOLAR_OS_STORAGE_PATH_MAX], staged[SOLAR_OS_STORAGE_PATH_MAX], backup[SOLAR_OS_STORAGE_PATH_MAX];
    strlcpy(root, source, (size_t)(slash - source) + 1U);
    esp_err_t err = solar_os_storage_sibling_path(binary, ".new", staged, sizeof(staged));
    if (err == ESP_OK) err = solar_os_storage_sibling_path(binary, ".bak", backup, sizeof(backup));
    if (err != ESP_OK) return err;

    /* A compiler error must never make an older binary look current. */
    if (remove(staged) != 0 && errno != ENOENT) return ESP_FAIL;
    char *argv[] = {"livescript", "compile", (char *)source, "-o", staged};
    err = run_compiler(compiler, root, 5, argv, options);
    if (err == ESP_OK && !file_exists(staged)) err = ESP_FAIL;
    if (err == ESP_OK) err = hash_file(staged, wanted->binary, options);
    if (err == ESP_OK) {
        livescript_stamp_t current;
        err = hash_file(source, current.source, options);
        if (err == ESP_OK) err = hash_file(compiler->path, current.compiler, options);
        if (err == ESP_OK && (memcmp(current.source, wanted->source, sizeof(wanted->source)) ||
                              memcmp(current.compiler, wanted->compiler, sizeof(wanted->compiler)))) {
            err = ESP_ERR_INVALID_STATE;
        }
    }
    if (err == ESP_OK && cancelled(options)) err = ESP_ERR_TIMEOUT;
    if (err == ESP_OK) err = solar_os_storage_replace_file(staged, binary, backup);
    if (err == ESP_OK) {
        solar_os_native_storage_context_t storage;
        err = solar_os_native_storage_init(&storage, root, options->cancel, options->cancel_user);
        if (err == ESP_OK && storage.api.replace_file(storage.api.context, stamp, wanted, sizeof(*wanted)) != 0)
            err = ESP_FAIL;
    }
    if (err != ESP_OK) (void)remove(staged);
    return err;
}

static esp_err_t prepare_livescript(const char *source, char *binary, size_t binary_len,
                                    bool installing, const solar_os_playground_build_options_t *options)
{
    playground_compiler_t compiler;
    esp_err_t err = select_compiler(SOLAR_OS_PLAYGROUND_RUNTIME_LIVESCRIPT, &compiler);
    if (err == ESP_OK) err = solar_os_storage_sibling_path(source, LIVESCRIPT_BINARY_SUFFIX, binary, binary_len);
    char stamp[SOLAR_OS_STORAGE_PATH_MAX];
    if (err == ESP_OK) err = solar_os_storage_sibling_path(binary, LIVESCRIPT_STAMP_SUFFIX, stamp, sizeof(stamp));
    if (err != ESP_OK) return err;

    struct stat st;
    if (installing && (stat(binary, &st) == 0 || stat(stamp, &st) == 0))
        return ESP_ERR_INVALID_RESPONSE;
    livescript_stamp_t wanted;
    err = hash_file(source, wanted.source, options);
    if (err == ESP_OK) err = hash_file(compiler.path, wanted.compiler, options);
    if (err != ESP_OK) return err;
    if (!installing && hash_file(binary, wanted.binary, options) == ESP_OK && stamp_matches(stamp, &wanted))
        return ESP_OK;
    return compile_livescript(&compiler, source, binary, stamp, &wanted, options);
}

esp_err_t solar_os_playground_livescript_binary(const char *source, char *binary,
    size_t binary_len, const solar_os_playground_build_options_t *options)
{
    return prepare_livescript(source, binary, binary_len, false, options);
}

esp_err_t solar_os_playground_build_package(const solar_os_playground_app_info_t *app,
    const char *root, const solar_os_playground_build_options_t *options)
{
    if (app->runtime != SOLAR_OS_PLAYGROUND_RUNTIME_LIVESCRIPT &&
        app->runtime != SOLAR_OS_PLAYGROUND_RUNTIME_C) return ESP_OK;
    char entry[SOLAR_OS_STORAGE_PATH_MAX];
    esp_err_t err = solar_os_storage_join_path(root, app->entry, entry, sizeof(entry));
    if (err != ESP_OK) return err;
    if (app->runtime == SOLAR_OS_PLAYGROUND_RUNTIME_LIVESCRIPT) {
        char binary[SOLAR_OS_STORAGE_PATH_MAX];
        return prepare_livescript(entry, binary, sizeof(binary), true, options);
    }

    /* The C entry is the expected output of cc.toml. Require it to be new. */
    struct stat st;
    if (stat(entry, &st) == 0 || errno != ENOENT) return ESP_ERR_INVALID_RESPONSE;
    playground_compiler_t compiler;
    err = select_compiler(app->runtime, &compiler);
    if (err != ESP_OK) return err;
    char *argv[] = {"cc", "build", SOLAR_OS_PLAYGROUND_C_PROJECT};
    err = run_compiler(&compiler, root, 3, argv, options);
    return err == ESP_OK && !file_exists(entry) ? ESP_ERR_INVALID_RESPONSE : err;
}
#endif
