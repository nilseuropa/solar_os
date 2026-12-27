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
/* Append one argument to a command line, quoted so it parses back unchanged. */
bool solar_os_shell_append_token(char *line, size_t line_len, const char *token);

/* Stands in for a secret value in the history. */
#define SOLAR_OS_SHELL_SECRET_MASK "****"
/* Copy a job's space-separated secret options; false if the job is unknown. */
typedef bool (*solar_os_shell_job_secrets_fn)(const char *job, char *options, size_t options_len);
/* Choose what the history keeps for a parsed line: the line itself, a copy in
 * redacted with the job's secret values masked, or NULL to keep nothing. The
 * mask replaces a quoted value, or everything up to the next option.
 * A line with two secret options in a row is ambiguous and is not kept. An
 * unknown job has no declaration, so a start with arguments is not kept. */
const char *solar_os_shell_history_line(const char *line,
                                        int argc,
                                        const char *const *argv,
                                        solar_os_shell_job_secrets_fn job_secrets,
                                        char *redacted,
                                        size_t redacted_len);
/* Return the first secret option whose value is still the history mask. */
const char *solar_os_shell_masked_secret(int argc,
                                         const char *const *argv,
                                         const char *options);
