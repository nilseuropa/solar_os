#include "solar_os_config.h"

#if SOLAR_OS_PACKAGE_SERVICE_CAMERA

#include "solar_os_shell_commands.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "solar_os_camera.h"
#include "solar_os_shell.h"
#include "solar_os_shell_common.h"
#include "solar_os_shell_io.h"
#include "solar_os_storage.h"

static const char * const camera_subcommands[] = {"status", "resolutions", "capture", "orientation", "off"};
static const char * const orientation_values[] = {"normal", "mirror", "flip", "180"};
#define CAMERA_SHELL_OWNER "shell:camera"
#define CAMERA_CAPTURE_USAGE "camera capture <path> [<width>x<height>|qvga|vga] [--format jpeg|rgb565]"

static solar_os_shell_io_t *terminal(solar_os_context_t *ctx)
{
    return solar_os_shell_command_io(ctx);
}

static const char *format_name(solar_os_camera_format_t format)
{
    return format == SOLAR_OS_CAMERA_FORMAT_RGB565 ? "rgb565" : "jpeg";
}

static void print_status(solar_os_shell_io_t *io)
{
    solar_os_camera_status_t status;
    solar_os_camera_format_t format;
    esp_err_t error = solar_os_camera_get_status_with_format(&status, &format);
    if (error == ESP_OK && !status.initialized && !status.owner_leased) {
        solar_os_camera_owner_t owner = {0};
        const solar_os_camera_config_t config = solar_os_camera_default_config();
        error = solar_os_camera_acquire(CAMERA_SHELL_OWNER, &owner);
        if (error == ESP_OK) {
            error = solar_os_camera_start(&owner, &config);
        }
        if (owner.generation != 0U) {
            const esp_err_t release_error = solar_os_camera_release_owner(&owner);
            if (error == ESP_OK) {
                error = release_error;
            }
        }
        if (error == ESP_OK) {
            error = solar_os_camera_get_status_with_format(&status, &format);
        }
    }
    if (error != ESP_OK) {
        solar_os_shell_io_printf(io, "camera: probe failed: %s (0x%x)\r\n",
                                 esp_err_to_name(error), (unsigned)error);
        return;
    }
    char quality[12];
    if (format == SOLAR_OS_CAMERA_FORMAT_RGB565) strcpy(quality, "-");
    else if (status.sensor.jpeg_quality_fixed) strcpy(quality, "firmware");
    else snprintf(quality, sizeof(quality), "%u", (unsigned)status.config.jpeg_quality);
    solar_os_shell_io_printf(
        io,
        "driver=%s sensor=%s pid=0x%04x format=%s size=%ux%u "
        "quality=%s orientation=%s buffers=%u storage=psram owner=%s frame=%s captures=%lu "
        "timeout=%ums last=%s\r\n",
        status.driver,
        status.sensor.name,
        (unsigned)status.sensor.product_id,
        format_name(format),
        (unsigned)status.config.width, (unsigned)status.config.height,
        quality,
        solar_os_camera_orientation_name(status.orientation),
        (unsigned)status.sensor.frame_buffer_count,
        status.owner_leased ? status.owner : "-",
        status.frame_leased ? "leased" : "free",
        (unsigned long)status.capture_count,
        (unsigned)SOLAR_OS_CAMERA_CAPTURE_TIMEOUT_MS,
        esp_err_to_name(status.last_error));
}

static void capture(solar_os_context_t *ctx,
                    solar_os_shell_io_t *io,
                    const char *path_argument,
                    const solar_os_camera_config_t *config,
                    solar_os_camera_format_t format)
{
    char path[SOLAR_OS_STORAGE_PATH_MAX];
    if (!solar_os_shell_resolve_path_for_command(
            ctx, io, "camera capture", path_argument, path, sizeof(path))) {
        return;
    }

    solar_os_camera_owner_t owner = {0};
    esp_err_t error = solar_os_camera_acquire(CAMERA_SHELL_OWNER, &owner);
    if (error != ESP_OK) {
        solar_os_camera_status_t status;
        if (error == ESP_ERR_INVALID_STATE &&
            solar_os_camera_get_status(&status) == ESP_OK &&
            status.owner_leased) {
            solar_os_shell_io_printf(io, "camera: busy: owned by %s\r\n",
                                     status.owner);
        } else {
            solar_os_shell_io_printf(io, "camera: acquire failed: %s (0x%x)\r\n",
                                     esp_err_to_name(error), (unsigned)error);
        }
        return;
    }
    error = solar_os_camera_start_format(&owner, config, format);
    if (error != ESP_OK) {
        solar_os_shell_io_printf(io, "camera: cannot start %ux%u %s: %s (0x%x)\r\n",
                                 (unsigned)config->width, (unsigned)config->height,
                                 format_name(format), esp_err_to_name(error), (unsigned)error);
        (void)solar_os_camera_release_owner(&owner);
        return;
    }

    const solar_os_camera_frame_t *frame = NULL;
    error = solar_os_camera_capture_format(&owner, format, &frame);
    if (error != ESP_OK) {
        solar_os_shell_io_printf(io, "camera: capture failed: %s (0x%x)\r\n",
                                 esp_err_to_name(error), (unsigned)error);
        (void)solar_os_camera_release_owner(&owner);
        return;
    }

    FILE *file = fopen(path, "wb");
    if (file == NULL) {
        solar_os_shell_io_printf(io, "camera: cannot open %s: %s\r\n",
                                 path_argument, strerror(errno));
        (void)solar_os_camera_release_frame(&owner, frame);
        (void)solar_os_camera_release_owner(&owner);
        return;
    }
    const size_t written = fwrite(frame->data, 1U, frame->length, file);
    const int close_error = fclose(file);
    if (written != frame->length || close_error != 0) {
        const int write_errno = errno;
        (void)remove(path);
        solar_os_shell_io_printf(io, "camera: write failed for %s: %s\r\n",
                                 path_argument, strerror(write_errno));
        (void)solar_os_camera_release_frame(&owner, frame);
        (void)solar_os_camera_release_owner(&owner);
        return;
    }

    solar_os_shell_io_printf(io,
                             "captured %ux%u %s, %zu bytes -> %s\r\n",
                             (unsigned)frame->width,
                             (unsigned)frame->height,
                             format == SOLAR_OS_CAMERA_FORMAT_RGB565 ? "RGB565" : "JPEG",
                             frame->length,
                             path_argument);
    (void)solar_os_camera_release_frame(&owner, frame);
    (void)solar_os_camera_release_owner(&owner);
}

static void print_resolutions(solar_os_shell_io_t *io)
{
    /* Probe in the same way as status before asking the backend for modes. */
    print_status(io);
    const solar_os_camera_format_t formats[] = {
        SOLAR_OS_CAMERA_FORMAT_JPEG, SOLAR_OS_CAMERA_FORMAT_RGB565,
    };
    for (size_t format = 0; format < sizeof(formats) / sizeof(formats[0]); format++) {
        solar_os_camera_resolution_t modes[32];
        const size_t capacity = sizeof(modes) / sizeof(modes[0]);
        size_t count = 0;
        const esp_err_t error = solar_os_camera_get_format_resolutions(
            formats[format], modes, capacity, &count);
        if (error == ESP_ERR_NOT_SUPPORTED && formats[format] == SOLAR_OS_CAMERA_FORMAT_RGB565) {
            continue;
        }
        if (error != ESP_OK) {
            solar_os_shell_io_printf(io, "camera: %s resolutions failed: %s\r\n",
                                     format_name(formats[format]), esp_err_to_name(error));
            return;
        }
        for (size_t i = 0; i < count && i < capacity; i++) {
            solar_os_shell_io_printf(io, "%ux%u %s\r\n", (unsigned)modes[i].width,
                                     (unsigned)modes[i].height, format_name(formats[format]));
        }
    }
}

static void parse_capture(solar_os_context_t *ctx, solar_os_shell_io_t *io, int argc, char **argv)
{
    if (argc < 3) {
        solar_os_shell_diag_missing(io, "camera capture", "path", CAMERA_CAPTURE_USAGE);
        return;
    }
    solar_os_camera_config_t config = solar_os_camera_default_config();
    solar_os_camera_format_t format = SOLAR_OS_CAMERA_FORMAT_JPEG;
    bool have_size = false;
    bool have_format = false;
    for (int i = 3; i < argc; i++) {
        const char *arg = argv[i];
        const char *value = NULL;
        if (strcmp(arg, "--format") == 0) {
            if (++i == argc) {
                solar_os_shell_diag_missing(io, "camera capture", "format", CAMERA_CAPTURE_USAGE);
                return;
            }
            value = argv[i];
        } else if (strncmp(arg, "--format=", 9) == 0) {
            value = arg + 9;
        }
        if (value != NULL && !have_format) {
            have_format = true;
            if (strcmp(value, "rgb565") == 0) {
                format = SOLAR_OS_CAMERA_FORMAT_RGB565;
            } else if (strcmp(value, "jpeg") != 0) {
                solar_os_shell_diag_invalid(io, "camera capture", "format", value,
                                           "jpeg or rgb565", CAMERA_CAPTURE_USAGE, false);
                return;
            }
        } else if (value == NULL && !have_size) {
            have_size = true;
            if (!solar_os_camera_parse_resolution(arg, &config.width, &config.height)) {
                solar_os_shell_diag_invalid(io, "camera capture", "size", arg,
                    "WIDTHxHEIGHT, qvga, or vga", CAMERA_CAPTURE_USAGE, false);
                return;
            }
        } else {
            solar_os_shell_diag_unexpected(io, "camera capture", arg, CAMERA_CAPTURE_USAGE);
            return;
        }
    }
    capture(ctx, io, argv[2], &config, format);
}

void solar_os_shell_cmd_camera(solar_os_context_t *ctx, int argc, char **argv)
{
    solar_os_shell_io_t *io = terminal(ctx);
    if (argc == 2 && strcmp(argv[1], "resolutions") == 0) {
        print_resolutions(io);
        return;
    }
    if (argc == 1 || (argc == 2 && strcmp(argv[1], "status") == 0)) {
        print_status(io);
        return;
    }
    if (argc >= 2 && strcmp(argv[1], "orientation") == 0) {
        const char *usage = "camera orientation [normal|mirror|flip|180]";
        if (argc > 3) {
            solar_os_shell_diag_unexpected(io, "camera orientation", argv[3], usage);
            return;
        }
        esp_err_t error = ESP_OK;
        if (argc == 3) {
            size_t index = 0U;
            while (index < sizeof(orientation_values) / sizeof(orientation_values[0]) &&
                   strcmp(argv[2], orientation_values[index]) != 0) index++;
            if (index == sizeof(orientation_values) / sizeof(orientation_values[0])) {
                solar_os_shell_diag_invalid(io, "camera orientation", "orientation",
                    argv[2], "normal, mirror, flip, or 180", usage, false);
                return;
            }
            error = solar_os_camera_set_orientation((solar_os_camera_orientation_t)index);
        }
        solar_os_camera_status_t status;
        if (error == ESP_OK) error = solar_os_camera_get_status(&status);
        if (error == ESP_OK && !status.backend_registered) error = ESP_ERR_NOT_SUPPORTED;
        if (error == ESP_OK) {
            solar_os_shell_io_printf(io, "orientation=%s\r\n",
                                     solar_os_camera_orientation_name(status.orientation));
        } else {
            solar_os_shell_io_printf(io, "camera: orientation failed: %s (0x%x)\r\n",
                                     esp_err_to_name(error), (unsigned)error);
        }
        return;
    }
    if (argc == 2 && strcmp(argv[1], "off") == 0) {
        solar_os_camera_owner_t owner = {0};
        esp_err_t error = solar_os_camera_acquire(CAMERA_SHELL_OWNER, &owner);
        if (error == ESP_OK) {
            error = solar_os_camera_stop(&owner);
        }
        if (owner.generation != 0U) {
            const esp_err_t release_error = solar_os_camera_release_owner(&owner);
            if (error == ESP_OK) {
                error = release_error;
            }
        }
        if (error == ESP_OK) {
            solar_os_shell_io_writeln(io, "camera stopped");
        } else if (error == ESP_ERR_INVALID_STATE) {
            solar_os_camera_status_t status;
            if (solar_os_camera_get_status(&status) == ESP_OK &&
                status.owner_leased) {
                solar_os_shell_io_printf(io, "camera: busy: owned by %s\r\n",
                                         status.owner);
            } else {
                solar_os_shell_io_printf(io, "camera: stop failed: %s (0x%x)\r\n",
                                         esp_err_to_name(error), (unsigned)error);
            }
        } else {
            solar_os_shell_io_printf(io, "camera: stop failed: %s (0x%x)\r\n",
                                     esp_err_to_name(error), (unsigned)error);
        }
        return;
    }
    if (argc >= 2 && strcmp(argv[1], "capture") == 0) {
        parse_capture(ctx, io, argc, argv);
        return;
    }
    solar_os_shell_diag_subcommand(
        io, "camera", argc, argv,
        "camera [status] | camera resolutions | " CAMERA_CAPTURE_USAGE " | "
        "camera orientation [normal|mirror|flip|180] | camera off",
        camera_subcommands,
        sizeof(camera_subcommands) / sizeof(camera_subcommands[0]));
}

#endif /* SOLAR_OS_PACKAGE_SERVICE_CAMERA */
