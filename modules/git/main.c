#include "git_native.h"
#include "solar_os_git.h"

#include <stdio.h>
#include <string.h>

solar_os_git_native_t solar_os_git_native;

SOLAR_OS_NATIVE_APP_MANIFEST = {
    .magic = SOLAR_OS_NATIVE_APP_MANIFEST_MAGIC,
    .lifecycle_abi = SOLAR_OS_NATIVE_APP_LIFECYCLE_ABI,
    .struct_size = sizeof(solar_os_native_app_manifest_v2_t),
    .app_class = SOLAR_OS_NATIVE_APP_CLASS_TUI,
    .flags = SOLAR_OS_NATIVE_APP_CONSOLE,
    .worker_stack_bytes = 28672U,
    .worker_priority = 4,
    .minimum_psram_bytes = 1024U * 1024U,
    .tick_interval_ms = 20,
    .id = "git",
    .summary = "Git version control",
};

static void output(void *user, const char *text, size_t size)
{
    (void)user;
    solar_os_git_native.host->write_utf8(text, size);
}

static bool stopped(void *user)
{
    (void)user;
    return solar_os_git_native.foreground->stop_requested();
}

__attribute__((visibility("default"))) int app_main(int argc, char **argv)
{
    const solar_os_native_host_api_v1_t *host = solar_os_native_host_get(
        SOLAR_OS_NATIVE_THROUGH(solar_os_native_host_api_v1_t, get_service));
    if (!host) return 1;
    solar_os_git_native = (solar_os_git_native_t){
        .host = host,
        .foreground = solar_os_native_foreground_get(host->get_service,
            SOLAR_OS_NATIVE_THROUGH(solar_os_native_foreground_api_v1_t, resolve_path)),
        .memory = solar_os_native_memory_get(host->get_service,
            SOLAR_OS_NATIVE_THROUGH(solar_os_native_memory_api_v1_t, realloc_class)),
        .libc = solar_os_native_libc_get(host->get_service, sizeof(solar_os_native_libc_api_v1_t)),
        .fs = solar_os_native_fs_get(host->get_service, sizeof(solar_os_native_fs_api_v1_t)),
        .files = solar_os_native_file_io_get(host->get_service, sizeof(solar_os_native_file_io_api_v1_t)),
        .clock = solar_os_native_clock_get(host->get_service,
            SOLAR_OS_NATIVE_THROUGH(solar_os_native_clock_api_v1_t, system_epoch_ms)),
        .crypto = solar_os_native_crypto_get(host->get_service,
            SOLAR_OS_NATIVE_THROUGH(solar_os_native_crypto_api_v1_t, random)),
        .net = solar_os_native_net_get(host->get_service,
            SOLAR_OS_NATIVE_THROUGH(solar_os_native_net_api_v1_t, tls_connect)),
        .ssh = solar_os_native_ssh_exec_get(host->get_service, sizeof(solar_os_native_ssh_exec_api_v1_t)),
    };
    if (!solar_os_git_native.foreground || !solar_os_git_native.memory || !solar_os_git_native.libc ||
        !solar_os_git_native.fs || !solar_os_git_native.files || !solar_os_git_native.clock || !solar_os_git_native.crypto) {
        static const char message[] = "Git requires a compatible SolarOS firmware.\n";
        output(NULL, message, sizeof(message) - 1);
        return 1;
    }
    if (argc < 2 || !strcmp(argv[1], "help") || !strcmp(argv[1], "--help")) {
        static const char help[] =
            "git init [directory]\n"
            "git clone [-b branch] <ssh-or-https-url> [directory]\n"
            "git config <user.name|user.email> <value>\n"
            "git status | add <path>... | diff [--cached]\n"
            "git commit -m <message> | log [-n count]\n"
            "git branch [name | -d name] | checkout [-b] <branch>\n"
            "git switch [-c] <branch>\n"
            "git remote [-v | add <name> <url> | set-url <name> <url>]\n"
            "git fetch [remote] | pull [remote [branch]] | push [-u] [remote [branch]]\n"
            "Pull is fast-forward only. SSH uses sshkey; HTTPS is anonymous.\n"
            "Ctrl+] cancels. See man git.\n";
        output(NULL, help, sizeof(help) - 1U);
        return 0;
    }
    int status = solar_os_git_native.foreground->resolve_path(".", solar_os_git_native.cwd,
        sizeof(solar_os_git_native.cwd));
    if (status) {
        static const char message[] = "git: cannot resolve working directory\n";
        output(NULL, message, sizeof(message) - 1U);
        return 1;
    }
    char error[256] = {0};
    solar_os_git_options_t options = {
        .output = output, .cancelled = stopped, .error = error, .error_size = sizeof(error),
    };
    int result = solar_os_git_run(solar_os_git_native.cwd, argc - 1, argv + 1, &options);
    solar_os_git_native.fs->notify_changed();
    if (result) {
        static const char prefix[] = "git: ";
        const char *message = error[0] ? error : "operation failed";
        output(NULL, prefix, sizeof(prefix) - 1U);
        output(NULL, message, strlen(message));
        output(NULL, "\n", 1U);
    }
    solar_os_git_native.foreground->set_exit_code(result ? 1 : 0);
    return result ? 1 : 0;
}
