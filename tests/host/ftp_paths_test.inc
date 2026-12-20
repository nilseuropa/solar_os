#include <assert.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include "solar_os_ftp.h"
#include "solar_os_sftp.h"

#define FTP_LINE_MAX 512U
/* PARSER */

static const char *names[8];
static bool use_list;
static esp_err_t ftp_list_once(solar_os_ftp_session_t *session, const char *verb,
                               const char *path, ftp_list_parser_t *parser)
{
    (void)session;
    (void)path;
    if (use_list && strcmp(verb, "MLSD") == 0) return ESP_FAIL;
    assert(parser->mlsd != use_list);
    if (parser->mlsd) {
        const char metadata[] = "type=cdir; /current\r\nType=PDir; parent\r\n";
        assert(ftp_list_feed(parser, (const uint8_t *)metadata, sizeof(metadata) - 1));
    }
    const char *prefix = use_list ? "-rw-r--r-- 1 user group 19 Jan 01 00:00 " :
                                    "type=file;size=19; ";
    for (size_t i = 0; names[i]; ++i) {
        char line[FTP_LINE_MAX];
        int n = snprintf(line, sizeof(line), "%s%s\r\n", prefix, names[i]);
        assert(n > 0 && n < (int)sizeof(line));
        for (int j = 0; j < n; ++j) {
            assert(ftp_list_feed(parser, (const uint8_t *)&line[j], 1));
        }
    }
    return ESP_OK;
}

/* Mock directory reads and record any attempt to remove an upload staging file. */
typedef int LIBSSH2_SFTP_HANDLE;
typedef struct { unsigned flags, permissions, filesize; } LIBSSH2_SFTP_ATTRIBUTES;
static int handle, reads, unlinks;
#define LIBSSH2_ERROR_EAGAIN (-37)
#define LIBSSH2_SFTP_ATTR_SIZE 1
#define LIBSSH2_SFTP_ATTR_PERMISSIONS 2
#define LIBSSH2_SFTP_S_ISDIR(p) ((p) != 0)
#define SFTP_IO_CHUNK 64
#define sftp_open(...) (reads = 0, &handle)
#define sftp_failed(...) ESP_FAIL
#define sftp_wait(...) 0
#define sftp_cancelled(...) false
#define sftp_close_handle(s, h) ((h) ? ESP_OK : ESP_FAIL)
#define sftp_rename_internal(...) ESP_OK
#define sftp_unlink_internal(...) (++unlinks)
#define sftp_set_error(...) ((void)0)
#define libssh2_sftp_write(h, buf, len) ((ssize_t)(len))
#define solar_os_memory_alloc(n, ...) malloc(n)
#define solar_os_memory_free free

static int libssh2_sftp_readdir(int *dir, char *out, size_t cap, LIBSSH2_SFTP_ATTRIBUTES *attrs)
{
    assert(dir == &handle);
    if (!names[reads]) return 0;
    const char *name = names[reads++];
    assert(strlen(name) < cap);
    memcpy(out, name, strlen(name));
    *attrs = (LIBSSH2_SFTP_ATTRIBUTES){.flags = LIBSSH2_SFTP_ATTR_SIZE, .filesize = 19};
    return (int)strlen(name);
}

/* SERVICES */

esp_err_t solar_os_remote_files_list(solar_os_remote_files_t *session, const char *path,
    solar_os_remote_file_entry_fn callback, void *user, size_t *omitted)
{
    return session->protocol == SOLAR_OS_REMOTE_FILE_FTP ?
        solar_os_ftp_list(session->connection, path, callback, user, omitted) :
        solar_os_sftp_list(session->connection, path, callback, user, omitted);
}

#define ftp_app_realloc realloc
#define strlcpy(out, text, len) snprintf(out, len, "%s", text)
static struct { bool cancel_requested, show_hidden; } ftp_app;

/* Fail after reading one real entry during a refresh. */
static struct dirent *failed_read(DIR *dir)
{
    static int calls;
    if (calls++ == 0) {
        static struct dirent entry = {.d_name = "test.c"};
        assert(dir);
        return &entry;
    }
    errno = EIO;
    return NULL;
}
#define readdir failed_read
#define solar_os_storage_normalize_path(path, out, len) (strlcpy(out, path, len), ESP_OK)
/* TYPES */
/* APP */

int main(void)
{
    char exact[96], longer[97], sibling[97], max_name[256], child[160];
    memset(exact, 'x', 93);
    strcpy(exact + 93, "ó");
    memset(max_name, 'z', sizeof(max_name) - 1);
    max_name[sizeof(max_name) - 1] = '\0';
    snprintf(longer, sizeof(longer), "%sa", exact);
    snprintf(sibling, sizeof(sibling), "%sb", exact);
    assert(strlen(exact) == 95 && strlen(longer) == 96);
    ftp_app_pane_t pane = {0};
    assert(ftp_app_pane_add(&pane, exact, false, false, 1) == ESP_OK);
    assert(ftp_app_pane_add(&pane, longer, false, false, 2) == ESP_OK);
    assert(pane.count == 1 && pane.omitted == 1 && !strcmp(pane.entries[0].name, exact));
    assert(ftp_app_load_local(&pane, ".") == ESP_FAIL);
    assert(pane.count == 1 && pane.omitted == 1 && !strcmp(pane.entries[0].name, exact));
    ftp_app_pane_clear(&pane);
    assert(ftp_app_local_child(child, sizeof(child), "/", exact));
    assert(child[0] == '/' && !strcmp(child + 1, exact));
    assert(ftp_app_join(child, sizeof(child), "/dir/", "a") && !strcmp(child, "/dir/a"));
    assert(!ftp_app_local_child(child, sizeof(child), "/", longer));

    for (int mode = 0; mode < 3; mode++) {
        use_list = mode == 1;
        solar_os_remote_files_t session = {
            .protocol = mode == 2 ? SOLAR_OS_REMOTE_FILE_SFTP : SOLAR_OS_REMOTE_FILE_FTP,
            .connection = &handle,
        };
        names[0] = exact;
        names[1] = longer;
        names[2] = sibling;
        names[3] = " report.txt";
        names[4] = "report.txt";
        names[5] = "..";
        names[6] = max_name;
        assert(ftp_app_list_remote(&session, "/", &pane, true) == ESP_OK);
        assert(pane.count == 3 && pane.omitted == 3);
        pane.listed_count = pane.count;
        ftp_app_filter_hidden(&pane);
        assert(!strcmp(pane.entries[0].name, " report.txt"));
        assert(!strcmp(pane.entries[1].name, "report.txt"));
        assert(!strcmp(pane.entries[2].name, exact) && pane.entries[2].size == 19);
        ftp_app_pane_clear(&pane);
        assert(solar_os_remote_files_list(&session, "/", NULL, NULL, NULL) == ESP_ERR_INVALID_SIZE);
        uint64_t total = 0;
        assert(ftp_app_measure_remote(&session, "/", sizeof(child), true, 0, &total)
               == ESP_ERR_INVALID_SIZE);

        names[1] = NULL;
        char path[65];
        memset(path, 'd', 64);
        path[0] = '/';
        path[64] = '\0';
        assert(ftp_app_list_remote(&session, path, &pane, true) == ESP_OK);
        assert(pane.count == 1 && pane.entries[0].parent && pane.omitted == 1);
        ftp_app_pane_clear(&pane);
        assert(ftp_app_list_remote(&session, path, &pane, false) == ESP_ERR_INVALID_SIZE);
        path[63] = '\0';
        assert(ftp_app_measure_remote(&session, path, sizeof(child), true, 0, &total) == ESP_OK);
        assert(ftp_app_measure_remote(&session, path, sizeof(child) - 1, true, 0, &total)
               == ESP_ERR_INVALID_SIZE);
        names[0] = NULL;
        assert(ftp_app_list_remote(&session, "/empty", &pane, false) == ESP_OK);
        assert(pane.count == 0 && pane.entries == NULL);
    }
    memset(child, 'x', sizeof(child) - 1);
    child[sizeof(child) - 1] = '\0';
    assert(solar_os_sftp_upload((void *)&handle, "/dev/null", child, NULL, NULL)
           == ESP_ERR_INVALID_SIZE);
    assert(unlinks == 0);
}
