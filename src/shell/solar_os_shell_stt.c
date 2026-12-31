#include "solar_os_config.h"
#if SOLAR_OS_PACKAGE_SERVICE_STT
#include "solar_os_shell_commands.h"
#include "solar_os_shell_common.h"
#include "solar_os_shell_model.h"
#include "solar_os_stt.h"
#include "solar_os_memory.h"
#include <stdlib.h>
#include <string.h>

static void usage(solar_os_shell_io_t *io)
{
    solar_os_shell_io_writeln(io, "stt transcribe <file.wav> [--model HANDLE] [--language LANG]");
    solar_os_shell_io_writeln(io, "stt listen [--duration SEC] [--input STREAM] [--model HANDLE] [--language LANG]");
    solar_os_shell_io_writeln(io, "stt status");
}

static bool positive_integer(const char *text, uint32_t limit, uint32_t *value)
{
    char *end = NULL;
    unsigned long number = strtoul(text, &end, 10);
    if (!text[0] || !end || *end || !number || number > limit) return false;
    *value = number;
    return true;
}

void solar_os_shell_cmd_stt(solar_os_context_t *ctx, int argc, char **argv)
{
    solar_os_shell_io_t *io = solar_os_shell_command_io(ctx);
    if (argc < 2) { usage(io); return; }
    if (!strcmp(argv[1], "status") && argc == 2) {
        uint32_t handles[SOLAR_OS_INFERENCE_MODELS_MAX]; size_t count = 0;
        esp_err_t error = solar_os_inference_list(handles, SOLAR_OS_INFERENCE_MODELS_MAX, &count);
        unsigned available = 0;
        for (size_t i = 0; !error && i < count; ++i) {
            solar_os_model_provider_info_v1_t info;
            error = solar_os_inference_provider_info(handles[i], &info);
            if (!error && (info.capabilities & SOLAR_OS_MODEL_CAP_TRANSCRIPTION)) {
                ++available;
                solar_os_shell_io_printf(io, "%lu %s/%s %lu Hz max %.1f s\n",
                    (unsigned long)handles[i], info.provider, info.family,
                    (unsigned long)info.audio_sample_rate,
                    (double)info.max_audio_samples / info.audio_sample_rate);
            }
        }
        if (error) solar_os_shell_diag_esp(io, "stt", error, NULL, NULL);
        else if (!available) solar_os_shell_io_writeln(io, "No transcription model loaded. Load a model with 'model load'.");
        return;
    }
    bool listening = !strcmp(argv[1], "listen");
    if (!listening && (strcmp(argv[1], "transcribe") || argc < 3)) { usage(io); return; }
    solar_os_shell_model_client_t state = {.ctx = ctx, .io = io};
    solar_os_stt_options_t options = {.cancel = solar_os_shell_model_cancelled, .user = &state};
    uint32_t seconds = 5; const char *stream = NULL;
    for (int i = listening ? 2 : 3; i < argc; i += 2) {
        if (i + 1 >= argc) { usage(io); return; }
        if (!strcmp(argv[i], "--model") && positive_integer(argv[i+1], 0x1fffffffU, &options.model)) continue;
        if (!strcmp(argv[i], "--language")) { options.language = argv[i+1]; continue; }
        if (listening && !strcmp(argv[i], "--input")) { stream = argv[i+1]; continue; }
        if (listening && !strcmp(argv[i], "--duration") && positive_integer(argv[i+1], 3600, &seconds)) continue;
        usage(io); return;
    }
    char path[256]; esp_err_t error = ESP_OK;
    if (!listening) error = solar_os_shell_resolve_path(ctx, argv[2], path, sizeof(path));
    solar_os_model_transcript_v1_t *result = NULL;
    if (!error) {
        result = solar_os_memory_calloc(1, sizeof(*result), SOLAR_OS_MEMORY_EXTERNAL_REQUIRED, "stt.result");
        if (!result) error = ESP_ERR_NO_MEM;
    }
    if (!error) {
        if (listening) solar_os_shell_io_printf(io, "Listening for %lu seconds...\n", (unsigned long)seconds);
        error = listening ? solar_os_stt_listen(stream, seconds * 1000U, &options, result) :
            solar_os_stt_file(path, &options, result);
    }
    if (!error) solar_os_shell_io_writeln(io, result->text);
    else solar_os_shell_diag_esp(io, "stt", error, NULL,
        error == ESP_ERR_NOT_FOUND ? (listening ? "Check the input audio stream and load a transcription model" :
            "Check the input file and load a transcription model") :
        error == ESP_ERR_INVALID_SIZE ? "Audio exceeds the model's supported clip length" : NULL);
    solar_os_memory_free(result);
}
#endif
