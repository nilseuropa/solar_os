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
#include "solar_os_memory.h"
#include "solar_os_native.h"
#include "solar_os_native_storage.h"

#define LIVESCRIPT_BINARY_SUFFIX ".playground.bin"
#define LIVESCRIPT_STAMP_SUFFIX ".sha256"
#define LIVESCRIPT_HASH_BUFFER_SIZE 1024U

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
    playground_compiler_t compiler;
    solar_os_native_storage_context_t storage;
    char stamp[SOLAR_OS_STORAGE_PATH_MAX];
    char root[SOLAR_OS_STORAGE_PATH_MAX];
    char staged[SOLAR_OS_STORAGE_PATH_MAX];
    char backup[SOLAR_OS_STORAGE_PATH_MAX];
    uint8_t hash_buffer[LIVESCRIPT_HASH_BUFFER_SIZE];
} livescript_build_t;

typedef struct {
    const solar_os_playground_build_options_t *options;
    char line[128];
    size_t length;
    const char *last_phase;
    unsigned last_percent;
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
                         const char *phase, bool known, unsigned percent)
{
    const solar_os_playground_progress_t progress = {
        .stage = SOLAR_OS_PLAYGROUND_PROGRESS_BUILD,
        .bytes_read = percent, .bytes_total = 100U, .total_known = known,
    };
    if (options->build_progress) {
        options->build_progress(&progress, phase, options->progress_user);
    } else if (options->progress) {
        options->progress(&progress, options->progress_user);
    }
}

static void report_compiler_line(compiler_output_t *output)
{
    const char *line = output->line;
    if (strncmp(line, "compiling ", 10U) != 0) return;
    const char *percent_mark = strrchr(line, '%');
    if (!percent_mark) return;
    const char *digits = percent_mark;
    while (digits > line && digits[-1] >= '0' && digits[-1] <= '9') digits--;
    if (digits == percent_mark || percent_mark - digits > 3) return;
    const unsigned long percent = strtoul(digits, NULL, 10);
    if (percent > 100U) return;

    static const struct { const char *token; const char *label; } phases[] = {
        {"reading", "Reading source"},
        {"parsing", "Parsing"},
        {"generating", "Generating code"},
        {"optimizing", "Optimizing"},
        {"assembling", "Assembling"},
        {"done", "Finalizing build"},
    };
    const char *token = percent_mark + 1U;
    token += strspn(token, " ");
    const size_t length = strcspn(token, " ");
    const char *phase = NULL;
    for (size_t i = 0; i < sizeof(phases) / sizeof(phases[0]); i++) {
        if (strlen(phases[i].token) == length && strncmp(token, phases[i].token, length) == 0) {
            phase = phases[i].label;
            break;
        }
    }
    /* A write can end after the percentage, before the phase arrives. */
    if (!phase && output->last_phase && percent == output->last_percent) return;
    if (phase != output->last_phase || percent != output->last_percent) {
        output->last_phase = phase;
        output->last_percent = (unsigned)percent;
        report_build(output->options, phase, true, (unsigned)percent);
    }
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
            report_compiler_line(output);
            record_diagnostic(output);
            output->length = 0;
            output->line[0] = '\0';
        } else if (ch >= ' ' && output->length + 1U < sizeof(output->line)) {
            output->line[output->length++] = (char)ch;
            output->line[output->length] = '\0';
        }
    }
    report_compiler_line(output);
    return ESP_OK;
}

static esp_err_t run_compiler(const playground_compiler_t *compiler, const char *root,
                              int argc, char **argv, solar_os_native_storage_context_t *storage,
                              const solar_os_playground_build_options_t *options)
{
    if (cancelled(options)) return ESP_ERR_TIMEOUT;
    esp_err_t err = solar_os_native_storage_init(storage, root, options->cancel, options->cancel_user);
    if (err != ESP_OK) return err;
    storage->write_root = storage->cwd;
    compiler_output_t output = {.options = options, .last_percent = 101U};
    const solar_os_native_run_options_t run = {
        .write = compiler_write, .write_user = &output,
        .get_service = solar_os_native_storage_get_service, .service_user = storage,
    };
    report_build(options, NULL, false, 0U);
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
                           uint8_t *buffer,
                           const solar_os_playground_build_options_t *options)
{
    FILE *file = fopen(path, "rb");
    if (!file) return errno == ENOENT ? ESP_ERR_NOT_FOUND : ESP_FAIL;
    solar_os_crypto_sha256_t hash;
    solar_os_crypto_sha256_init(&hash);
    esp_err_t err = solar_os_crypto_sha256_start(&hash);
    while (err == ESP_OK) {
        if (cancelled(options)) {
            err = ESP_ERR_TIMEOUT;
            break;
        }
        const size_t count = fread(buffer, 1U, LIVESCRIPT_HASH_BUFFER_SIZE, file);
        if (count) err = solar_os_crypto_sha256_update(&hash, buffer, count);
        if (count < LIVESCRIPT_HASH_BUFFER_SIZE) {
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

static esp_err_t compile_livescript(livescript_build_t *build, const char *source,
                                    const char *binary, livescript_stamp_t *wanted,
                                    const solar_os_playground_build_options_t *options)
{
    const char *slash = strrchr(source, '/');
    if (!slash || slash == source) return ESP_ERR_INVALID_ARG;
    strlcpy(build->root, source, (size_t)(slash - source) + 1U);
    esp_err_t err = solar_os_storage_sibling_path(binary, ".new", build->staged, sizeof(build->staged));
    if (err == ESP_OK) err = solar_os_storage_sibling_path(binary, ".bak", build->backup, sizeof(build->backup));
    if (err != ESP_OK) return err;

    /* A compiler error must never make an older binary look current. */
    if (remove(build->staged) != 0 && errno != ENOENT) return ESP_FAIL;
    char *argv[] = {"livescript", "compile", (char *)source, "-o", build->staged};
    err = run_compiler(&build->compiler, build->root, 5, argv, &build->storage, options);
    if (err == ESP_OK && !file_exists(build->staged)) err = ESP_FAIL;
    if (err == ESP_OK) err = hash_file(build->staged, wanted->binary, build->hash_buffer, options);
    if (err == ESP_OK) {
        livescript_stamp_t current;
        err = hash_file(source, current.source, build->hash_buffer, options);
        if (err == ESP_OK) err = hash_file(build->compiler.path, current.compiler, build->hash_buffer, options);
        if (err == ESP_OK && (memcmp(current.source, wanted->source, sizeof(wanted->source)) ||
                              memcmp(current.compiler, wanted->compiler, sizeof(wanted->compiler)))) {
            err = ESP_ERR_INVALID_STATE;
        }
    }
    if (err == ESP_OK && cancelled(options)) err = ESP_ERR_TIMEOUT;
    if (err == ESP_OK) err = solar_os_storage_replace_file(build->staged, binary, build->backup);
    if (err == ESP_OK) {
        err = solar_os_native_storage_init(&build->storage, build->root, options->cancel, options->cancel_user);
        if (err == ESP_OK && build->storage.api.replace_file(build->storage.api.context,
                                                            build->stamp, wanted, sizeof(*wanted)) != 0)
            err = ESP_FAIL;
    }
    if (err != ESP_OK) (void)remove(build->staged);
    return err;
}

static esp_err_t prepare_livescript(const char *source, char *binary, size_t binary_len,
                                    bool installing, const solar_os_playground_build_options_t *options)
{
    /* File I/O already uses much of the display shell's main task stack. */
    livescript_build_t *build = solar_os_memory_alloc(sizeof(*build),
        SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "playground.livescript.build");
    if (build == NULL) return ESP_ERR_NO_MEM;

    esp_err_t err = select_compiler(SOLAR_OS_PLAYGROUND_RUNTIME_LIVESCRIPT, &build->compiler);
    if (err == ESP_OK) err = solar_os_storage_sibling_path(source, LIVESCRIPT_BINARY_SUFFIX, binary, binary_len);
    if (err == ESP_OK) err = solar_os_storage_sibling_path(binary, LIVESCRIPT_STAMP_SUFFIX, build->stamp, sizeof(build->stamp));

    struct stat st;
    if (err == ESP_OK && installing && (stat(binary, &st) == 0 || stat(build->stamp, &st) == 0))
        err = ESP_ERR_INVALID_RESPONSE;

    livescript_stamp_t wanted;
    if (err == ESP_OK) err = hash_file(source, wanted.source, build->hash_buffer, options);
    if (err == ESP_OK) err = hash_file(build->compiler.path, wanted.compiler, build->hash_buffer, options);
    if (err == ESP_OK) {
        const bool cached = !installing &&
            hash_file(binary, wanted.binary, build->hash_buffer, options) == ESP_OK &&
            stamp_matches(build->stamp, &wanted);
        if (!cached) {
            err = compile_livescript(build, source, binary, &wanted, options);
        }
    }
    solar_os_memory_free(build);
    return err;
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
    solar_os_native_storage_context_t storage;
    err = run_compiler(&compiler, root, 3, argv, &storage, options);
    return err == ESP_OK && !file_exists(entry) ? ESP_ERR_INVALID_RESPONSE : err;
}
#endif
