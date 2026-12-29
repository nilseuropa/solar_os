#include "solar_os_shell_completion.h"
#include "solar_os_native_client_ui_utf8.h"

#include <ctype.h>
#include <string.h>

size_t solar_os_shell_completion_common_prefix(const char *first,
                                               const char *second)
{
    if (first == NULL || second == NULL) {
        return 0U;
    }

    size_t length = 0U;
    while (first[length] != '\0' && first[length] == second[length]) {
        length++;
    }
    /* A byte common to two candidates can be the start of different characters. */
    while (length > 0 && ((unsigned char)first[length] & 0xc0U) == 0x80U) {
        length--;
    }
    return length;
}

bool solar_os_shell_completion_needs_trailing_space(const char *match)
{
    if (match == NULL || match[0] == '\0') {
        return false;
    }
    return match[strlen(match) - 1U] != '=';
}

static bool completion_parse(const char *input,
                                     size_t input_len,
                                     char *tokens,
                                     size_t token_size,
                                     size_t token_capacity,
                                     size_t *starts,
                                     size_t *count,
                                     bool *trailing_space,
                                     char **packed,
                                     size_t packed_capacity)
{
    if (input == NULL || tokens == NULL || token_size == 0U ||
        token_capacity == 0U || starts == NULL || count == NULL ||
        trailing_space == NULL) {
        return false;
    }

    size_t pos = 0U;
    size_t used = 0U;
    *count = 0U;
    *trailing_space = false;

    while (pos < input_len) {
        const size_t separator_start = pos;
        while (pos < input_len && isspace((unsigned char)input[pos])) {
            pos++;
        }
        if (pos >= input_len) {
            *trailing_space = pos > separator_start;
            break;
        }
        if (*count >= token_capacity) {
            return false;
        }

        starts[*count] = pos;
        char *token = tokens + (packed != NULL ? used : *count * token_size);
        const size_t available = packed != NULL ? packed_capacity - used : token_size;
        if (available == 0U) return false;
        size_t token_len = 0U;
        char quote = '\0';
        while (pos < input_len) {
            char ch = input[pos];
            if (quote == '\0' && isspace((unsigned char)ch)) {
                break;
            }
            if ((ch == '"' || ch == '\'') && (quote == '\0' || quote == ch)) {
                quote = quote == '\0' ? ch : '\0';
                pos++;
                continue;
            }
            if (ch == '\\' && quote != '\'') {
                pos++;
                if (pos < input_len) {
                    ch = input[pos++];
                } else {
                    ch = '\\';
                }
            } else {
                pos++;
            }
            if (token_len + 1U >= available) {
                return false;
            }
            token[token_len++] = ch;
        }
        token[token_len] = '\0';
        if (packed != NULL) {
            packed[*count] = token;
            used += token_len + 1U;
        }
        (*count)++;
    }

    return true;
}

bool solar_os_shell_completion_parse(const char *input, size_t input_len, char *tokens,
    size_t token_size, size_t token_capacity, size_t *starts, size_t *count, bool *trailing_space)
{
    return completion_parse(input, input_len, tokens, token_size, token_capacity,
                            starts, count, trailing_space, NULL, 0U);
}

bool solar_os_shell_completion_parse_packed(const char *input, size_t input_len,
    char *storage, size_t storage_size, char **tokens, size_t token_capacity,
    size_t *starts, size_t *count, bool *trailing_space)
{
    if (tokens == NULL) return false;
    return completion_parse(input, input_len, storage, storage_size, token_capacity,
                            starts, count, trailing_space, tokens, storage_size);
}

bool solar_os_shell_completion_encode_token(const char *token,
                                            char *encoded,
                                            size_t encoded_len)
{
    if (token == NULL || encoded == NULL || encoded_len == 0U) {
        return false;
    }

    const size_t token_length = strlen(token);
    for (size_t offset = 0; offset < token_length;) {
        uint32_t codepoint;
        const size_t count = solar_os_ui_utf8_decode_checked(token + offset, token_length - offset, &codepoint);
        if (!count) return false;
        offset += count;
    }

    bool needs_quotes = token[0] == '\0';
    for (const unsigned char *cursor = (const unsigned char *)token;
         *cursor != '\0'; cursor++) {
        if (iscntrl(*cursor)) {
            return false;
        }
        if (isspace(*cursor) || *cursor == '\'' || *cursor == '"' ||
            *cursor == '\\' || *cursor == '|' || *cursor == '<' ||
            *cursor == '>' || *cursor == '&' || *cursor == ';') {
            needs_quotes = true;
        }
    }

    if (!needs_quotes) {
        const size_t length = strlen(token);
        if (length >= encoded_len) {
            return false;
        }
        memcpy(encoded, token, length + 1U);
        return true;
    }

    size_t used = 0U;
    if (used + 1U >= encoded_len) {
        return false;
    }
    encoded[used++] = '"';
    for (const char *cursor = token; *cursor != '\0'; cursor++) {
        if (*cursor == '"' || *cursor == '\\') {
            if (used + 1U >= encoded_len) {
                return false;
            }
            encoded[used++] = '\\';
        }
        if (used + 1U >= encoded_len) {
            return false;
        }
        encoded[used++] = *cursor;
    }
    if (used + 2U > encoded_len) {
        return false;
    }
    encoded[used++] = '"';
    encoded[used] = '\0';
    return true;
}
