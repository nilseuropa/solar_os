/* Plumb: message dispatch for SolarOS.
 *
 * Implements doc/design/plumb.md: a central dispatcher that routes open
 * requests between programs through /.plumb drop slots, a routing table and
 * a target registry. The core in this file is pure C: parsing, validation,
 * resolution and encoding are host-testable and free of platform headers.
 * Delivery and the consumer tick run over injected io/session vtables so the
 * shell/application service can bind them to the real fs and session APIs.
 *
 * Grammar version 1; see the design document for the normative rules. */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SOLAR_OS_PLUMB_VERSION 1

#define SOLAR_OS_PLUMB_ROOT "/.plumb"
#define SOLAR_OS_PLUMB_DROP_DIR "/.plumb/drop"
#define SOLAR_OS_PLUMB_ROUTES_FILE "/.plumb/routes"
#define SOLAR_OS_PLUMB_TARGETS_FILE "/.plumb/targets"
#define SOLAR_OS_PLUMB_LOG_FILE "/.plumb/log"
#define SOLAR_OS_PLUMB_VERSION_FILE "/.plumb/version"

/* Bounds summary from the design document. */
#define SOLAR_OS_PLUMB_MESSAGE_MAX 2048
#define SOLAR_OS_PLUMB_VALUE_MAX 255
#define SOLAR_OS_PLUMB_KEY_MAX 255
#define SOLAR_OS_PLUMB_HEADER_MAX 32
#define SOLAR_OS_PLUMB_ID_MAX 16
#define SOLAR_OS_PLUMB_TARGET_MAX 10
#define SOLAR_OS_PLUMB_SENDER_MAX 24
#define SOLAR_OS_PLUMB_PATH_VALUE_MAX 255
#define SOLAR_OS_PLUMB_OPEN_MAX 2048
#define SOLAR_OS_PLUMB_LOG_MAX 8192

#define SOLAR_OS_PLUMB_ROUTES_MAX 32
#define SOLAR_OS_PLUMB_TARGETS_MAX 32
#define SOLAR_OS_PLUMB_SCHEME_MAX 32
#define SOLAR_OS_PLUMB_ROUTE_TOKEN_MAX 32
#define SOLAR_OS_PLUMB_OPEN_DIR_MAX 160
#define SOLAR_OS_PLUMB_DROP_NAME_MAX 40

/* Verdicts, in log-line order of definition. */
typedef enum {
    SOLAR_OS_PLUMB_DELIVERED = 0,
    SOLAR_OS_PLUMB_SUPERSEDED,
    SOLAR_OS_PLUMB_DROPPED_UNRESOLVABLE,
    SOLAR_OS_PLUMB_DROPPED_MALFORMED,
    SOLAR_OS_PLUMB_DROPPED_BUSY,
    SOLAR_OS_PLUMB_DROPPED_FAILED,
} solar_os_plumb_verdict_t;

const char *solar_os_plumb_verdict_name(solar_os_plumb_verdict_t verdict);

/* ------------------------------------------------------------------ */
/* Message grammar                                                     */

typedef struct {
    const char *key;
    size_t key_len;
    const char *value;
    size_t value_len;
} solar_os_plumb_header_t;

/* A parsed message. All pointers point into `text`; the struct owns the
 * copy. Roughly 3 KiB, so keep it off small stacks. */
typedef struct {
    char text[SOLAR_OS_PLUMB_MESSAGE_MAX + 1];
    size_t length;
    solar_os_plumb_header_t headers[SOLAR_OS_PLUMB_HEADER_MAX];
    size_t header_count;
    const char *body;
    size_t body_len;
} solar_os_plumb_message_t;

typedef enum {
    SOLAR_OS_PLUMB_PARSE_OK = 0,
    SOLAR_OS_PLUMB_PARSE_EMPTY,
    SOLAR_OS_PLUMB_PARSE_UTF8,
    SOLAR_OS_PLUMB_PARSE_TOO_LONG,
    SOLAR_OS_PLUMB_PARSE_TOO_MANY_HEADERS,
    SOLAR_OS_PLUMB_PARSE_KEY_LONG,
    SOLAR_OS_PLUMB_PARSE_VALUE_LONG,
    SOLAR_OS_PLUMB_PARSE_KEY_CHAR,
    SOLAR_OS_PLUMB_PARSE_VALUE_CHAR,
    SOLAR_OS_PLUMB_PARSE_KEY_GRAMMAR,
    SOLAR_OS_PLUMB_PARSE_DUPLICATE,
    SOLAR_OS_PLUMB_PARSE_NO_COLON,
    SOLAR_OS_PLUMB_PARSE_ID,
    SOLAR_OS_PLUMB_PARSE_NUMBER,
    SOLAR_OS_PLUMB_PARSE_FOCUS,
    SOLAR_OS_PLUMB_PARSE_POSITION,
    SOLAR_OS_PLUMB_PARSE_BODY_NUL,
} solar_os_plumb_parse_status_t;

/* Parse and validate a message. Every non-OK status is a dropped-malformed
 * rejection: validation rejects, never sanitizes. Tolerates an optional
 * space or tab after the colon and CRLF line endings; values are trimmed of
 * leading and trailing space or tab. */
solar_os_plumb_parse_status_t solar_os_plumb_parse(const char *data,
    size_t length, solar_os_plumb_message_t *message);

/* Returns the value of the first header with that key, or NULL. */
const char *solar_os_plumb_find(const solar_os_plumb_message_t *message,
    const char *key, size_t *length);

/* Key classes. Transport keys describe the journey and are stripped from
 * open requests and argv; reserved keys have defined meanings. */
bool solar_os_plumb_key_is_transport(const char *key, size_t length);
bool solar_os_plumb_key_is_reserved(const char *key, size_t length);

/* Identifier grammars. */
bool solar_os_plumb_sender_valid(const char *name);
bool solar_os_plumb_target_valid(const char *name, size_t length);
bool solar_os_plumb_nonce_valid(const char *value, size_t length);

/* ------------------------------------------------------------------ */
/* Path resolution                                                     */

typedef enum {
    SOLAR_OS_PLUMB_PATH_OK = 0,
    SOLAR_OS_PLUMB_PATH_ABSENT,   /* no path key in the message */
    SOLAR_OS_PLUMB_PATH_NO_BASE,  /* relative path, no wdir, no fallback */
    SOLAR_OS_PLUMB_PATH_WDIR_REL, /* wdir is not an absolute path */
    SOLAR_OS_PLUMB_PATH_TOO_LONG, /* resolved path exceeds the 255-byte cap */
} solar_os_plumb_path_status_t;

/* Resolve the message's `path` value: a relative path joins against `wdir`
 * when present, else against `fallback_dir` (the target's open directory,
 * NULL for argv-only targets), then normalizes lexically. Never rejects
 * existing-or-not paths; `..` is applied within the join. */
solar_os_plumb_path_status_t solar_os_plumb_resolve_path(
    const solar_os_plumb_message_t *message, const char *fallback_dir,
    char *out, size_t capacity);

/* ------------------------------------------------------------------ */
/* Open request and argv encoding                                      */

typedef enum {
    SOLAR_OS_PLUMB_ENCODE_OK = 0,
    SOLAR_OS_PLUMB_ENCODE_NO_PATH,
    SOLAR_OS_PLUMB_ENCODE_BAD_VALUE, /* whitespace or leading '-' */
    SOLAR_OS_PLUMB_ENCODE_TOO_LONG,
} solar_os_plumb_encode_status_t;

/* Serialize the host-written open request: reserved keys first in the order
 * path, cursor, line, col, page, mode, then other app-facing keys in
 * first-appearance order, a blank line, then the body verbatim. Transport
 * keys never appear. `resolved_path` replaces the path value when
 * non-NULL. */
solar_os_plumb_encode_status_t solar_os_plumb_serialize_open(
    const solar_os_plumb_message_t *message, const char *resolved_path,
    char *out, size_t capacity, size_t *out_length);

/* argv encoding for argv-only targets: argv[0] is the resolved path, then
 * +<N> for cursor, +<L>:<C> for line/col, p<N> for page, then key=value for
 * every remaining app-facing key. Tokens are NUL-separated inside `storage`;
 * argv holds pointers into it plus a trailing NULL. */
#define SOLAR_OS_PLUMB_ARGV_MAX 40
solar_os_plumb_encode_status_t solar_os_plumb_build_argv(
    const solar_os_plumb_message_t *message, const char *resolved_path,
    char *storage, size_t storage_size, const char *argv[],
    size_t argv_capacity, size_t *argc);

/* ------------------------------------------------------------------ */
/* Routes and targets                                                  */

typedef struct {
    char token[SOLAR_OS_PLUMB_ROUTE_TOKEN_MAX]; /* "mailto:" or ".md" */
    char target[SOLAR_OS_PLUMB_TARGET_MAX + 1];
} solar_os_plumb_route_t;

typedef struct {
    char name[SOLAR_OS_PLUMB_TARGET_MAX + 1];
    char open_dir[SOLAR_OS_PLUMB_OPEN_DIR_MAX]; /* empty = argv-only */
} solar_os_plumb_target_t;

typedef struct {
    solar_os_plumb_route_t routes[SOLAR_OS_PLUMB_ROUTES_MAX];
    size_t route_count;
    bool routes_valid;
    solar_os_plumb_target_t targets[SOLAR_OS_PLUMB_TARGETS_MAX];
    size_t target_count;
    bool targets_valid;
} solar_os_plumb_table_t;

/* Parse the routing table / target registry. Whitespace-separated fields,
 * '#' comments, blank lines ignored. A malformed line invalidates the whole
 * table: that lookup fails, never silently misroutes. */
bool solar_os_plumb_parse_routes(const char *text, size_t length,
    solar_os_plumb_table_t *table);
bool solar_os_plumb_parse_targets(const char *text, size_t length,
    solar_os_plumb_table_t *table);

const solar_os_plumb_target_t *solar_os_plumb_find_target(
    const solar_os_plumb_table_t *table, const char *name);
/* Scheme lookup: `scheme` includes the colon, compared case-insensitively.
 * Returns the target name or NULL. */
const char *solar_os_plumb_route_scheme(const solar_os_plumb_table_t *table,
    const char *scheme, size_t length);
/* Extension lookup: last dot of the file name only, case-insensitive.
 * Returns the target name or NULL. */
const char *solar_os_plumb_route_extension(
    const solar_os_plumb_table_t *table, const char *path);

/* ------------------------------------------------------------------ */
/* Resolver                                                            */

typedef enum {
    SOLAR_OS_PLUMB_VIA_DIRECT = 0, /* to: named a target */
    SOLAR_OS_PLUMB_VIA_SCHEME,     /* to: named a routed scheme */
    SOLAR_OS_PLUMB_VIA_URL,        /* url scheme dispatch */
    SOLAR_OS_PLUMB_VIA_EXTENSION,  /* path extension dispatch */
} solar_os_plumb_resolve_via_t;

/* Evaluate the resolver in order: direct target, to: scheme, url scheme,
 * path extension. Returns false when the message is unresolvable. `name`
 * points into the message or the table and stays valid while both do. */
bool solar_os_plumb_resolve(const solar_os_plumb_message_t *message,
    const solar_os_plumb_table_t *table, solar_os_plumb_resolve_via_t *via,
    const char **name);

/* ------------------------------------------------------------------ */
/* Log                                                                 */

/* Append one line "ts verdict sender target detail\n" to the log buffer and
 * trim oldest lines to keep the buffer within SOLAR_OS_PLUMB_LOG_MAX. */
void solar_os_plumb_log_append(char *log, size_t *length,
    const char *timestamp, const char *verdict, const char *sender,
    const char *target, const char *detail);

#ifdef __cplusplus
}
#endif
