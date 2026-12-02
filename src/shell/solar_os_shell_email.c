#include "solar_os_shell_commands.h"

#include <string.h>

#include "solar_os_email.h"
#include "solar_os_email_app.h"
#include "solar_os_jobs.h"
#include "solar_os_shell.h"
#include "solar_os_shell_common.h"
#include "solar_os_shell_io.h"

static const char * const email_commands[] = {"status", "configure", "sync", "forget"};

static void email_status(solar_os_shell_io_t *io)
{
    solar_os_email_status_t status;
    const esp_err_t err = solar_os_email_get_status(&status);
    if (err != ESP_OK) {
        solar_os_shell_io_printf(io, "email: unavailable: %s\n", solar_os_shell_error_text(err));
        return;
    }
    solar_os_shell_io_printf(io, "Configured: %s\n", status.configured ? "yes" : "no");
    if (status.configured) {
        solar_os_shell_io_printf(io, "Server: %s\n", status.url);
        solar_os_shell_io_printf(io, "User: %s\n", status.user);
        solar_os_shell_io_printf(io, "Mailbox: %s\n", status.mailbox);
    }
    char smtp_url[SOLAR_OS_EMAIL_URL_MAX];
    char from[SOLAR_OS_EMAIL_ADDRESS_MAX + 1U];
    if (solar_os_email_smtp_status(smtp_url, sizeof(smtp_url), from, sizeof(from))) {
        solar_os_shell_io_printf(io, "SMTP: %s\nFrom: %s\n", smtp_url, from);
    } else {
        solar_os_shell_io_writeln(io, "SMTP: not configured");
    }
    solar_os_shell_io_printf(io,
                             "Messages: %u/%u (%u unread)\n",
                             (unsigned)status.count,
                             (unsigned)status.capacity,
                             (unsigned)status.unread);
    solar_os_shell_io_printf(io,
                             "Sync: %s, %lu completed, %lu received\n",
                             status.syncing ? "running" : "idle",
                             (unsigned long)status.sync_count,
                             (unsigned long)status.received_count);
    if (status.last_error != ESP_OK) {
        solar_os_shell_io_printf(io,
                                 "Last error: %s%s%s\n",
                                 solar_os_shell_error_text(status.last_error),
                                 status.last_error_text[0] != '\0' ? ": " : "",
                                 status.last_error_text);
    }
}

static void email_configure(solar_os_shell_io_t *io, int argc, char **argv)
{
    static const char * const protocols[] = {"imap", "smtp"};
    const bool smtp = argc >= 3 && strcmp(argv[2], "smtp") == 0;
    const bool imap = argc >= 3 && strcmp(argv[2], "imap") == 0;
    /* Accept the IMAPS setup syntax used by existing startup scripts. */
    const bool legacy_imap = argc >= 3 && strncmp(argv[2], "imaps://", 8) == 0;
    if (!smtp && !imap && !legacy_imap) {
        solar_os_shell_diag_subcommand(io, "email configure", argc - 1, argv + 1,
            "email configure imap|smtp", protocols, sizeof(protocols) / sizeof(protocols[0]));
        return;
    }

    const char *command = smtp ? "email configure smtp" : "email configure imap";
    const int first = legacy_imap ? 2 : 3;
    if (argc != first + 3 && argc != first + 4) {
        const char *usage = smtp ?
            "email configure smtp <smtps://host[:port]|smtp://host[:port]> <user> <password> [from]" :
            "email configure imap <imaps://host[:port]> <user> <password> [mailbox]";
        solar_os_shell_diag_problem(io, command,
            argc < first + 3 ? "missing account details" : "too many account details", usage, NULL);
        return;
    }

    const char *option = argc == first + 4 ? argv[first + 3] : NULL;
    const esp_err_t error = smtp ?
        solar_os_email_configure_smtp(argv[first], argv[first + 1], argv[first + 2], option) :
        solar_os_email_configure(argv[first], argv[first + 1], argv[first + 2], option);
    if (error == ESP_OK) {
        const char *message = smtp ? "SMTP account saved" :
                              legacy_imap ? "email account saved" : "IMAP account saved";
        solar_os_shell_io_writeln(io, message);
    } else {
        solar_os_shell_io_printf(io, "%s: %s\n", command, solar_os_shell_error_text(error));
    }
}

void solar_os_shell_cmd_email(solar_os_context_t *ctx, int argc, char **argv)
{
    solar_os_shell_io_t *io = solar_os_context_shell_io(ctx);
    if (io == NULL) {
        return;
    }
    if (argc == 1) {
        const esp_err_t err = solar_os_context_request_launch(ctx, &solar_os_email_app, 0, NULL);
        if (err == ESP_OK) {
            solar_os_shell_session_prepare_foreground_launch(ctx, false);
        } else {
            solar_os_shell_io_printf(io, "email: launch failed: %s\n", solar_os_shell_error_text(err));
        }
        return;
    }
    if (argc == 2 && strcmp(argv[1], "status") == 0) {
        email_status(io);
        return;
    }
    if (strcmp(argv[1], "configure") == 0) {
        email_configure(io, argc, argv);
        return;
    }
    if (argc == 2 && strcmp(argv[1], "sync") == 0) {
#if SOLAR_OS_PACKAGE_JOB_EMAIL_SYNC
        char *job_argv[] = {"email-sync", "once"};
        const esp_err_t err = solar_os_jobs_start(ctx, "email-sync", 2, job_argv);
        if (err == ESP_OK) {
            solar_os_shell_io_writeln(io, "email sync started");
        } else {
            solar_os_shell_io_printf(io, "email: sync failed: %s\n", solar_os_shell_error_text(err));
        }
#else
        solar_os_shell_io_writeln(io, "email: sync job is not compiled in");
#endif
        return;
    }
    if (argc == 2 && strcmp(argv[1], "forget") == 0) {
        const esp_err_t err = solar_os_email_forget();
        if (err == ESP_OK) {
            solar_os_shell_io_writeln(io, "email account forgotten");
        } else {
            solar_os_shell_io_printf(io, "email: forget failed: %s\n", solar_os_shell_error_text(err));
        }
        return;
    }
    solar_os_shell_diag_subcommand(io,
                                   "email",
                                   argc,
                                   argv,
                                   "email status|configure|sync|forget",
                                   email_commands,
                                   sizeof(email_commands) / sizeof(email_commands[0]));
}
