#pragma once

#include "solar_os_path_limits.h"

/* Fits a full path and command options. Relative operands can share the cwd. */
#define SOLAR_OS_SHELL_COMMAND_LINE_MAX (SOLAR_OS_STORAGE_LONG_PATH_MAX + 64U)
#define SOLAR_OS_SHELL_COMMAND_ARG_MAX 32

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    SOLAR_OS_SHELL_PARSE_OK = 0,
    SOLAR_OS_SHELL_PARSE_TOO_MANY_ARGUMENTS,
    SOLAR_OS_SHELL_PARSE_UNTERMINATED_SINGLE_QUOTE,
    SOLAR_OS_SHELL_PARSE_UNTERMINATED_DOUBLE_QUOTE,
    SOLAR_OS_SHELL_PARSE_DANGLING_ESCAPE,
    SOLAR_OS_SHELL_PARSE_UNSUPPORTED_OPERATOR,
} solar_os_shell_parse_error_t;

typedef struct {
    int argc;
    solar_os_shell_parse_error_t error;
    size_t column;
    char operator_text[3];
} solar_os_shell_parse_result_t;

solar_os_shell_parse_result_t solar_os_shell_tokenize(char *line,
                                                       char **argv,
                                                       int argv_max);
const char *solar_os_shell_parse_error_text(solar_os_shell_parse_error_t error);
int solar_os_shell_edit_distance(const char *left, const char *right, int limit);
const char *solar_os_shell_suggest(const char *input,
                                   const char * const *candidates,
                                   size_t candidate_count);
bool solar_os_shell_parse_rgb888(const char *text, uint32_t *rgb888);
/* Classify parsed commands so quoting and whitespace cannot put setup secrets
 * into the interactive history file. */
bool solar_os_shell_command_has_secrets(int argc, const char *const *argv);
