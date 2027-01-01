#include "solar_os_shell_parse.h"

#include <ctype.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "solar_os_native_job_abi.h"

bool solar_os_shell_command_has_secrets(int argc, const char *const *argv)
{
    if (argc < 2 || !argv) return false;
    if (argv[0][0] == '/') return !strcasecmp(argv[0], "/sasl") ||
        !strcasecmp(argv[0], "/add") || !strcasecmp(argv[0], "/configure");
    if (argc >= 5 && !strcmp(argv[0], "radio") && !strcmp(argv[1], "antenna") &&
        !strcmp(argv[3], "external")) return true;
    if (!strcmp(argv[0], "email")) return !strcmp(argv[1], "configure") || !strcmp(argv[1], "smtp");
    if (!strcmp(argv[0], "irc")) return !strcmp(argv[1], "sasl") || !strcmp(argv[1], "pass");
    if (!strcmp(argv[0], "messages")) return !strcmp(argv[1], "add") || !strcmp(argv[1], "configure");
    if (!strcmp(argv[0], "gateway")) return !strcmp(argv[1], "configure") || !strcmp(argv[1], "connect");
    if (argc >= 3 && !strcmp(argv[0], "identity") && !strcmp(argv[1], "password"))
        return argc != 3 || strcmp(argv[2], "clear") != 0;
    if (argc >= 3 && !strcmp(argv[0], "job")) return !strcmp(argv[1], "start") && !strcmp(argv[2], "meshcore-ble");
    if (argc >= 3 && !strcmp(argv[0], "meshcore")) return
        (!strcmp(argv[1], "identity") && !strcmp(argv[2], "import")) ||
        (!strcmp(argv[1], "channel") && !strcmp(argv[2], "add"));
    if (argc >= 3 && !strcmp(argv[0], "reticulum")) return
        !strcmp(argv[1], "identity") && !strcmp(argv[2], "import");
    return false;
}

static bool shell_operator_token(const char *value, char operator_text[3])
{
    static const char * const operators[] = {"|", "||", "<", ">", ">>", "&&", ";"};
    for (size_t i = 0; i < sizeof(operators) / sizeof(operators[0]); i++) {
        if (strcmp(value, operators[i]) == 0) {
            operator_text[0] = operators[i][0];
            operator_text[1] = operators[i][1];
            operator_text[2] = '\0';
            return true;
        }
    }
    return false;
}

solar_os_shell_parse_result_t solar_os_shell_tokenize(char *line,
                                                       char **argv,
                                                       int argv_max)
{
    solar_os_shell_parse_result_t result = {0};
    if (line == NULL || argv == NULL || argv_max <= 0) {
        return result;
    }

    char *read = line;
    char *write = line;
    while (*read != '\0') {
        while (isspace((unsigned char)*read)) {
            read++;
        }
        if (*read == '\0') {
            break;
        }
        if (result.argc >= argv_max) {
            result.error = SOLAR_OS_SHELL_PARSE_TOO_MANY_ARGUMENTS;
            result.column = (size_t)(read - line);
            return result;
        }

        const size_t token_column = (size_t)(read - line);
        argv[result.argc++] = write;
        char quote = '\0';
        bool literalized = false;
        while (*read != '\0') {
            const char ch = *read;
            if (quote == '\0' && isspace((unsigned char)ch)) {
                break;
            }
            if ((ch == '"' || ch == '\'') && (quote == '\0' || quote == ch)) {
                literalized = true;
                quote = quote == '\0' ? ch : '\0';
                read++;
                continue;
            }
            if (ch == '\\' && quote != '\'') {
                literalized = true;
                if (read[1] == '\0') {
                    result.error = SOLAR_OS_SHELL_PARSE_DANGLING_ESCAPE;
                    result.column = (size_t)(read - line);
                    return result;
                }
                read++;
                *write++ = *read++;
                continue;
            }
            *write++ = *read++;
        }
        if (quote != '\0') {
            result.error = quote == '\'' ?
                SOLAR_OS_SHELL_PARSE_UNTERMINATED_SINGLE_QUOTE :
                SOLAR_OS_SHELL_PARSE_UNTERMINATED_DOUBLE_QUOTE;
            result.column = (size_t)(read - line);
            return result;
        }
        if (isspace((unsigned char)*read)) {
            read++;
        }
        *write++ = '\0';

        if (!literalized && shell_operator_token(argv[result.argc - 1], result.operator_text)) {
            result.error = SOLAR_OS_SHELL_PARSE_UNSUPPORTED_OPERATOR;
            result.column = token_column;
            return result;
        }
    }
    return result;
}

const char *solar_os_shell_parse_error_text(solar_os_shell_parse_error_t error)
{
    switch (error) {
    case SOLAR_OS_SHELL_PARSE_TOO_MANY_ARGUMENTS:
        return "too many arguments";
    case SOLAR_OS_SHELL_PARSE_UNTERMINATED_SINGLE_QUOTE:
        return "unterminated single quote";
    case SOLAR_OS_SHELL_PARSE_UNTERMINATED_DOUBLE_QUOTE:
        return "unterminated double quote";
    case SOLAR_OS_SHELL_PARSE_DANGLING_ESCAPE:
        return "trailing backslash has nothing to escape";
    case SOLAR_OS_SHELL_PARSE_UNSUPPORTED_OPERATOR:
        return "shell operator is not supported";
    case SOLAR_OS_SHELL_PARSE_OK:
    default:
        return "invalid command line";
    }
}

int solar_os_shell_edit_distance(const char *left, const char *right, int limit)
{
    if (left == NULL || right == NULL || limit < 0) {
        return limit + 1;
    }
    const size_t left_len = strlen(left);
    const size_t right_len = strlen(right);
    if (left_len > 63 || right_len > 63 ||
        (left_len > right_len ? left_len - right_len : right_len - left_len) > (size_t)limit) {
        return limit + 1;
    }

    uint8_t previous[64];
    uint8_t current[64];
    uint8_t before_previous[64];
    for (size_t j = 0; j <= right_len; j++) {
        previous[j] = (uint8_t)j;
        before_previous[j] = (uint8_t)j;
    }

    for (size_t i = 1; i <= left_len; i++) {
        current[0] = (uint8_t)i;
        uint8_t row_min = current[0];
        for (size_t j = 1; j <= right_len; j++) {
            const int left_ch = tolower((unsigned char)left[i - 1]);
            const int right_ch = tolower((unsigned char)right[j - 1]);
            const uint8_t substitution = (uint8_t)(previous[j - 1] + (left_ch == right_ch ? 0 : 1));
            const uint8_t insertion = (uint8_t)(current[j - 1] + 1);
            const uint8_t deletion = (uint8_t)(previous[j] + 1);
            uint8_t value = substitution < insertion ? substitution : insertion;
            if (deletion < value) {
                value = deletion;
            }
            if (i > 1 && j > 1 &&
                tolower((unsigned char)left[i - 1]) == tolower((unsigned char)right[j - 2]) &&
                tolower((unsigned char)left[i - 2]) == tolower((unsigned char)right[j - 1])) {
                const uint8_t transposition = (uint8_t)(before_previous[j - 2] + 1);
                if (transposition < value) {
                    value = transposition;
                }
            }
            current[j] = value;
            if (value < row_min) {
                row_min = value;
            }
        }
        if (row_min > (uint8_t)limit) {
            return limit + 1;
        }
        memcpy(before_previous, previous, right_len + 1);
        memcpy(previous, current, right_len + 1);
    }
    return previous[right_len] <= limit ? previous[right_len] : limit + 1;
}

bool solar_os_shell_append_token(char *line, size_t line_len, const char *token)
{
    const size_t used = strlen(line);
    const size_t token_len = token != NULL ? strlen(token) : 0;
    const size_t space = used > 0 ? 1 : 0;

    if (token == NULL || token[0] == '\0') {
        return false;
    }

    char operator_text[3];
    bool needs_quotes = shell_operator_token(token, operator_text);
    size_t escaped_len = token_len;
    for (const char *p = token; *p != '\0'; p++) {
        if (isspace((unsigned char)*p) || *p == '\'') {
            needs_quotes = true;
        }
        if (*p == '"' || *p == '\\') {
            needs_quotes = true;
            escaped_len++;
        }
    }

    const size_t append_len = needs_quotes ? escaped_len + 2 : token_len;
    if (used + space + append_len + 1 > line_len) {
        return false;
    }

    char *out = &line[used];
    if (space != 0) {
        *out++ = ' ';
    }

    if (!needs_quotes) {
        memcpy(out, token, token_len + 1);
        return true;
    }

    *out++ = '"';
    for (const char *p = token; *p != '\0'; p++) {
        if (*p == '"' || *p == '\\') {
            *out++ = '\\';
        }
        *out++ = *p;
    }
    *out++ = '"';
    *out = '\0';
    return true;
}

/* Match an argument against the declared names. A dashed option also matches
 * when it abbreviates a name or is a likely misspelling, by the same limits as
 * command suggestions: a job that rejects it was still given the secret. */
static bool shell_is_secret_option(const char *argument, const char *options)
{
    char typed[SOLAR_OS_NATIVE_JOB_SECRET_OPTIONS_MAX];
    char declared[SOLAR_OS_NATIVE_JOB_SECRET_OPTIONS_MAX];
    const size_t typed_len = strcspn(argument, "=");
    if (typed_len == 0 || typed_len >= sizeof(typed)) return false;
    memcpy(typed, argument, typed_len);
    typed[typed_len] = '\0';

    while (*(options += strspn(options, " ")) != '\0') {
        const size_t length = strcspn(options, " ");
        if (length < sizeof(declared)) {
            memcpy(declared, options, length);
            declared[length] = '\0';
            if (strcmp(typed, declared) == 0) return true;
            const char *name = declared + strspn(declared, "-");
            const char *typed_name = typed + strspn(typed, "-");
            const size_t name_len = strlen(name);
            if (typed[0] == '-' && declared[0] == '-' && typed_name[0] != '\0') {
                if (strncasecmp(typed_name, name, strlen(typed_name)) == 0) return true;
                /* One or two letters are too few to tell a typo from another option. */
                const int limit = name_len >= 5 ? 2 : 1;
                if (name_len >= 3 && solar_os_shell_edit_distance(typed_name, name, limit) <= limit) return true;
            }
        }
        options += length;
    }
    return false;
}

/* True when the value of argument index was typed wholly inside one pair of
 * quotes, so it ends there. The arguments no longer show this; follow the
 * quoting rules of solar_os_shell_tokenize on the line, which it accepted. */
static bool shell_value_is_quoted(const char *line, int index, bool assignment)
{
    for (;; index--) {
        while (isspace((unsigned char)*line)) line++;
        if (*line == '\0') return false;
        const char *value = line;
        if (index == 0 && assignment) {
            value += strcspn(line, "=");
            if (*value == '=') value++;
        }
        const char *first_close = NULL;
        char quote = '\0';
        for (; *line != '\0' && (quote != '\0' || !isspace((unsigned char)*line)); line++) {
            if (*line == '\\' && quote != '\'' && line[1] != '\0') {
                line++;
            } else if (quote != '\0' && *line == quote) {
                quote = '\0';
                if (first_close == NULL) first_close = line;
            } else if (quote == '\0' && (*line == '"' || *line == '\'')) {
                quote = *line;
            }
        }
        if (index == 0) {
            return (*value == '"' || *value == '\'') && first_close != NULL && first_close + 1 == line;
        }
    }
}

const char *solar_os_shell_masked_secret(int argc, const char *const *argv, const char *options)
{
    for (int i = 0; i < argc; i++) {
        if (!shell_is_secret_option(argv[i], options)) continue;
        const char *equals = strchr(argv[i], '=');
        /* Check the value as an option too: it may be the real one. */
        const char *value = equals != NULL ? equals + 1 : i + 1 < argc ? argv[i + 1] : "";
        if (strcmp(value, SOLAR_OS_SHELL_SECRET_MASK) == 0) return argv[i];
    }
    return NULL;
}

const char *solar_os_shell_history_line(const char *line,
                                        int argc,
                                        const char *const *argv,
                                        solar_os_shell_job_secrets_fn job_secrets,
                                        char *redacted,
                                        size_t redacted_len)
{
    /* Also find a start passed on by another command, such as session send. */
    int job = 0;
    while (job + 2 < argc && (strcmp(argv[job], "job") != 0 || strcmp(argv[job + 1], "start") != 0)) job++;
    const bool starts_job = job + 2 < argc;
    if (solar_os_shell_command_has_secrets(argc, argv) ||
        (starts_job && solar_os_shell_command_has_secrets(argc - job, argv + job))) return NULL;
    if (!starts_job) return line;

    const int first = job + 3;
    char options[SOLAR_OS_NATIVE_JOB_SECRET_OPTIONS_MAX];
    if (!job_secrets(argv[job + 2], options, sizeof(options))) return first < argc ? NULL : line;

    bool masked = false, fits = true;
    redacted[0] = '\0';
    for (int i = 0; i < argc; i++) {
        const char *argument = argv[i];
        const char *equals = NULL;
        bool mask_next = false;
        char assignment[SOLAR_OS_NATIVE_JOB_SECRET_OPTIONS_MAX + sizeof("=" SOLAR_OS_SHELL_SECRET_MASK)];
        if (i >= first && shell_is_secret_option(argument, options)) {
            equals = strchr(argument, '=');
            mask_next = equals == NULL && i + 1 < argc;
            /* In --user --pass --password x the first match is the value of
             * another option, so two in a row do not tell where the secret is. */
            if (mask_next && shell_is_secret_option(argv[i + 1], options)) return NULL;
            masked = masked || equals != NULL || mask_next;
        }
        if (equals != NULL) {
            snprintf(assignment, sizeof(assignment), "%.*s=" SOLAR_OS_SHELL_SECRET_MASK,
                     (int)(equals - argument), argument);
            argument = assignment;
        }
        fits = fits && solar_os_shell_append_token(redacted, redacted_len, argument);
        if (mask_next) {
            fits = fits && solar_os_shell_append_token(redacted, redacted_len, SOLAR_OS_SHELL_SECRET_MASK);
            i++;
        }
        /* A value typed without quotes may have spaces and go on up to the
         * next option. Losing a positional argument here is better than
         * keeping the rest of the secret. */
        if ((equals != NULL || mask_next) && !shell_value_is_quoted(line, i, equals != NULL)) {
            while (i + 1 < argc && argv[i + 1][0] != '-' && !shell_is_secret_option(argv[i + 1], options)) i++;
        }
    }
    if (!masked) return line;
    return fits ? redacted : NULL;
}

const char *solar_os_shell_suggest(const char *input,
                                   const char * const *candidates,
                                   size_t candidate_count)
{
    if (input == NULL || input[0] == '\0' || candidates == NULL) {
        return NULL;
    }
    const int limit = strlen(input) >= 5 ? 2 : 1;
    const char *best = NULL;
    int best_distance = limit + 1;
    bool ambiguous = false;
    for (size_t i = 0; i < candidate_count; i++) {
        if (candidates[i] == NULL || candidates[i][0] == '\0') {
            continue;
        }
        const int distance = solar_os_shell_edit_distance(input, candidates[i], limit);
        if (distance < best_distance) {
            best = candidates[i];
            best_distance = distance;
            ambiguous = false;
        } else if (distance == best_distance && distance <= limit &&
                   best != NULL && strcmp(best, candidates[i]) != 0) {
            ambiguous = true;
        }
    }
    return best_distance <= limit && !ambiguous ? best : NULL;
}

bool solar_os_shell_parse_rgb888(const char *text, uint32_t *rgb888)
{
    if (text == NULL || rgb888 == NULL) {
        return false;
    }

    if (text[0] == '#') {
        text++;
    } else if (text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
        text += 2;
    }
    if (strlen(text) != 6) {
        return false;
    }

    uint32_t value = 0;
    for (size_t i = 0; i < 6; i++) {
        const unsigned char ch = (unsigned char)text[i];
        uint8_t digit = 0;
        if (ch >= '0' && ch <= '9') {
            digit = (uint8_t)(ch - '0');
        } else if (ch >= 'a' && ch <= 'f') {
            digit = (uint8_t)(ch - 'a' + 10);
        } else if (ch >= 'A' && ch <= 'F') {
            digit = (uint8_t)(ch - 'A' + 10);
        } else {
            return false;
        }
        value = (value << 4) | digit;
    }

    *rgb888 = value;
    return true;
}
