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

/* The plumb root lives on the default volume, following the /.shell and
 * /.inbox dot-directory convention (doc/design/plumb.md, Storage layout);
 * "/.plumb" here is the shorthand for `<default-volume>/.plumb`. The
 * device glue resolves it. */
#define SOLAR_OS_PLUMB_ROOT_DEFAULT "/.plumb"
#define SOLAR_OS_PLUMB_ROOT_MAX 160

#define SOLAR_OS_PLUMB_ROUTES_FILE "routes"
#define SOLAR_OS_PLUMB_TARGETS_FILE "targets"
#define SOLAR_OS_PLUMB_VERSION_FILE "version"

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

#define SOLAR_OS_PLUMB_ROUTES_MAX 32
#define SOLAR_OS_PLUMB_TARGETS_MAX 32
#define SOLAR_OS_PLUMB_SCHEME_MAX 32
#define SOLAR_OS_PLUMB_ROUTE_TOKEN_MAX 32
#define SOLAR_OS_PLUMB_OPEN_DIR_MAX 160
/* Shared dispatch scratch: the routing-table text buffer. */
#define SOLAR_OS_PLUMB_TABLE_TEXT_MAX 2048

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

/* Parse an argv position token as encoded by build_argv: "+<N>" is a byte
 * offset (SOLAR_OS_PLUMB_POSITION_OFFSET, *value = offset), "+<L>:<C>" a
 * one-based line and column (SOLAR_OS_PLUMB_POSITION_LINE_COL, *value =
 * line, *column = column). Anything else is NONE. */
typedef enum {
    SOLAR_OS_PLUMB_POSITION_NONE = 0,
    SOLAR_OS_PLUMB_POSITION_OFFSET,
    SOLAR_OS_PLUMB_POSITION_LINE_COL,
} solar_os_plumb_position_kind_t;

solar_os_plumb_position_kind_t solar_os_plumb_parse_position(const char *arg,
    size_t *value, size_t *column);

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
 * is a bounded range (use `name_length`; it is not NUL-terminated) into
 * the message or the table and stays valid while both do. */
bool solar_os_plumb_resolve(const solar_os_plumb_message_t *message,
    const solar_os_plumb_table_t *table, solar_os_plumb_resolve_via_t *via,
    const char **name, size_t *name_length);

/* ------------------------------------------------------------------ */
/* On-demand dispatch                                                  */

/* Native status codes shared by the dispatch surface. */
#define SOLAR_OS_PLUMB_OK 0
#define SOLAR_OS_PLUMB_ERR_NOT_FOUND -1
#define SOLAR_OS_PLUMB_ERR_IO -2
#define SOLAR_OS_PLUMB_ERR_NO_MEMORY -3
#define SOLAR_OS_PLUMB_ERR_REFUSED -4
#define SOLAR_OS_PLUMB_ERR_FAILED -5
#define SOLAR_OS_PLUMB_ERR_MALFORMED -6

/* Filesystem operations the dispatcher needs. Device glue binds these to
 * the fs service; host tests bind an in-memory filesystem. */
typedef struct {
    void *user;
    int (*exists)(void *user, const char *path, bool *exists);
    int (*read)(void *user, const char *path, char *out, size_t capacity,
        size_t *length);
    int (*write)(void *user, const char *path, const char *data,
        size_t length); /* create or truncate */
    int (*rename)(void *user, const char *from, const char *to);
    int (*remove)(void *user, const char *path);
    int (*mkdir)(void *user, const char *path);
    /* Resolve a ROM slug against the install tree
     * (<volume>/sys/app/<slug>/<slug>.rom): fill both buffers and return
     * SOLAR_OS_PLUMB_OK when the slug is installed; the workspace is the
     * ROM's directory, its plumb working root. */
    int (*rom_slug)(void *user, const char *slug, char *rom_path,
        size_t rom_capacity, char *workspace, size_t workspace_capacity);
} solar_os_plumb_io_t;

typedef enum {
    SOLAR_OS_PLUMB_SESSION_NONE = 0,
    SOLAR_OS_PLUMB_SESSION_RUNNING,
    SOLAR_OS_PLUMB_SESSION_SUSPENDED,
} solar_os_plumb_session_state_t;

typedef enum {
    SOLAR_OS_PLUMB_CREATE_OK = 0,
    SOLAR_OS_PLUMB_CREATE_REFUSED, /* refused or unknown: unresolvable */
    SOLAR_OS_PLUMB_CREATE_BUSY,    /* the target app is already owned: busy */
    SOLAR_OS_PLUMB_CREATE_FAILED,  /* failed after acceptance */
} solar_os_plumb_create_result_t;

/* Session operations the handoff needs: query the target's session, wake
 * it, bring it to the foreground, or create one. Device glue binds these
 * to the sessions service; host tests bind a fake. */
typedef struct {
    void *user;
    solar_os_plumb_session_state_t (*state_of)(void *user, const char *target);
    int (*wake)(void *user, const char *target);
    int (*foreground)(void *user, const char *target);
    solar_os_plumb_create_result_t (*create)(void *user, const char *target,
        const char *rom_path, const char *const *argv, size_t argc);
} solar_os_plumb_sessions_t;

/* One handoff request, from a native module or an application. Every
 * field is optional except one of to/url/path. */
typedef struct {
    const char *to;       /* explicit target name */
    const char *url;      /* URL; the scheme selects the target */
    const char *path;     /* content path; the extension selects */
    const char *wdir;     /* working directory for a relative path */
    const char *position; /* "+LINE:COL" or "+CURSOR" */
    const char *body;     /* optional free-form body */
    size_t body_length;
    bool focus;           /* bring the target up now */
} solar_os_plumb_request_v1_t;

typedef struct {
    char target[SOLAR_OS_PLUMB_TARGET_MAX + 1];
    solar_os_plumb_verdict_t verdict;
} solar_os_plumb_result_v1_t;

/* The dispatcher context: io + sessions bindings, the plumb root, and the
 * bounded scratch the dispatch uses. All calls run in the caller's
 * context, so there is no resident service and no idle cost between
 * handoffs. */
typedef struct {
    const solar_os_plumb_io_t *io;
    const solar_os_plumb_sessions_t *sessions;
    char root[SOLAR_OS_PLUMB_ROOT_MAX];
} solar_os_plumb_t;

/* Bind the dispatcher: io and sessions are required; root NULL falls back
 * to the literal root (host tests). Seeds the routing tables and the
 * version marker when missing, never overwriting operator edits. */
void solar_os_plumb_init(solar_os_plumb_t *plumb,
    const solar_os_plumb_io_t *io, const solar_os_plumb_sessions_t *sessions,
    const char *root);

/* Resolve and hand off one request synchronously. Reads the routing
 * tables (seeding them when missing), resolves the destination through
 * `to`, the `url` scheme or the `path` extension, then either stages an
 * open request into the target's data directory and wakes, foregrounds or
 * creates its session, or encodes argv for a session launch. Returns the
 * native status; the verdict and resolved target land in `result`. */
int solar_os_plumb_dispatch(solar_os_plumb_t *plumb,
    const solar_os_plumb_request_v1_t *request,
    solar_os_plumb_result_v1_t *result);

/* Shell command surface: parse `key:value ... [-- body]` argv into a
 * request, dispatch it, print the verdict through `print`. */
typedef void (*solar_os_plumb_yield_fn)(void *user);
typedef void (*solar_os_plumb_print_fn)(void *user, const char *line);
int solar_os_plumb_shell_command(solar_os_plumb_t *plumb, int argc,
    char **argv, const char *cwd, solar_os_plumb_yield_fn yield,
    void *yield_user, solar_os_plumb_print_fn print, void *print_user);

#ifdef __cplusplus
}
#endif
