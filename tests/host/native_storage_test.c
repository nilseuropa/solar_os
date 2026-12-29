#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <strings.h>
#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "solar_os_native_storage.h"
#include "solar_os_disk_image.h"
#include "solar_os_memory.h"

static bool busy_path;
static unsigned cancel_calls, cancel_at, rename_calls, fail_rename;
static bool reenter;
static int reentered;
static solar_os_native_storage_api_v1_t *current;
static char nested_path[SOLAR_OS_STORAGE_PATH_MAX];
static bool cancelled(void *user)
{ assert(user == &cancel_calls); return cancel_at && ++cancel_calls >= cancel_at; }
bool solar_os_disk_image_path_busy(const char *path) { (void)path; return busy_path; }
void solar_os_storage_notify_changed(void) {}
size_t strlcpy(char *out,const char *text,size_t capacity)
{ size_t n=strlen(text);if(capacity)snprintf(out,capacity,"%s",text);return n; }
esp_err_t solar_os_storage_resolve_path_at(const char *cwd, const char *path, char *out, size_t capacity)
{
    if (!cwd) cwd = "/";
    int n = !path ? snprintf(out, capacity, "%s", cwd) : path[0] == '/' ?
        snprintf(out, capacity, "%s", path) : snprintf(out, capacity, "%s/%s", cwd, path);
    return n >= 0 && (size_t)n < capacity ? ESP_OK : ESP_ERR_INVALID_SIZE;
}
esp_err_t solar_os_storage_stat(const char *path, solar_os_storage_metadata_t *metadata)
{
    struct stat info;
    if (stat(path, &info)) return ESP_ERR_NOT_FOUND;
    *metadata = (solar_os_storage_metadata_t){
        .type = S_ISREG(info.st_mode) ? SOLAR_OS_STORAGE_ENTRY_FILE : SOLAR_OS_STORAGE_ENTRY_DIRECTORY,
        .size_bytes = info.st_size,
    };
    return ESP_OK;
}
esp_err_t solar_os_storage_remove(const char *path) { return remove(path) ? ESP_FAIL : ESP_OK; }
esp_err_t solar_os_storage_exists(const char *path,bool *exists)
{ struct stat info;*exists=!stat(path,&info);return *exists || errno==ENOENT?ESP_OK:ESP_FAIL; }
static int checked_rename(const char *from, const char *to)
{
    if (reenter) {
        reenter = false;
        reentered = current->replace_file(current->context, nested_path, "other", 5);
    }
    if (++rename_calls == fail_rename) { errno = EIO; return -1; }
    /* Match FatFs: rename refuses an existing destination. */
    if (access(to, F_OK) == 0) { errno = EEXIST; return -1; }
    return rename(from, to);
}
typedef struct {
    solar_os_storage_entry_t *entries;
    size_t count;
} storage_legacy_scan_t;

uint32_t esp_random(void) { static uint32_t next; return ++next; }
void *solar_os_memory_alloc(size_t bytes, solar_os_memory_class_t kind, const char *tag)
{ (void)kind; (void)tag; return malloc(bytes); }
void solar_os_memory_free(void *ptr) { free(ptr); }
esp_err_t solar_os_storage_check_destination(const char *path) { (void)path; return ESP_OK; }

#define ESP_LOGW(...) ((void)0)
#define rename checked_rename
#include "storage_replace.inc"
#undef rename

static void put(const char *path, const char *text)
{ FILE *f = fopen(path, "wb"); assert(f); assert(fwrite(text, 1, strlen(text), f) == strlen(text)); assert(!fclose(f)); }
static void expect(const char *path, const char *text)
{ char buffer[64] = {0}; FILE *f = fopen(path, "rb"); assert(f); size_t n = fread(buffer, 1, sizeof(buffer), f); assert(!fclose(f)); assert(n == strlen(text) && !memcmp(buffer, text, n)); }
static void batch_replacement(const char *root)
{
    const size_t count = SOLAR_OS_STORAGE_REPLACE_MAX;
    typedef struct { char paths[3][SOLAR_OS_STORAGE_PATH_MAX]; } paths_t;
    paths_t *paths = calloc(count, sizeof(*paths));
    solar_os_storage_replacement_t *items = calloc(count, sizeof(*items));
    assert(paths && items);
    for (size_t i = 0; i < count; ++i) {
        for (unsigned p = 0; p < 3; ++p)
            assert(snprintf(paths[i].paths[p], sizeof(paths[i].paths[p]), "%s/batch-%zu-%u", root, i, p) > 0);
        items[i] = (solar_os_storage_replacement_t){paths[i].paths[0], paths[i].paths[1], paths[i].paths[2]};
        put(items[i].active_path, "original");
        put(items[i].staged_path, "replacement");
    }
    assert(solar_os_storage_replace_files(items, count + 1) == ESP_ERR_INVALID_ARG);
    const char *saved = items[count - 1].backup_path;
    items[count - 1].backup_path = items[0].staged_path;
    assert(solar_os_storage_replace_files(items, count) == ESP_ERR_INVALID_ARG);
    items[count - 1].backup_path = saved;
    /* Exercise every rollback bitmap word, including the final publication. */
    for (unsigned pass = 0; pass < 2; ++pass) {
        rename_calls = 0;
        fail_rename = pass ? count * 2U : count + 1U;
        assert(solar_os_storage_replace_files(items, count) == ESP_FAIL);
        for (size_t i = 0; i < count; ++i) {
            expect(items[i].active_path, "original");
            assert(access(items[i].backup_path, F_OK));
            put(items[i].staged_path, "replacement");
        }
    }
    fail_rename = 0;
    assert(!solar_os_storage_replace_files(items, count));
    for (size_t i = 0; i < count; ++i) {
        expect(items[i].active_path, "replacement");
        assert(access(items[i].backup_path, F_OK) && access(items[i].staged_path, F_OK));
        assert(!remove(items[i].active_path));
    }
    free(items);
    free(paths);
}
int main(int argc, char **argv)
{
    assert(argc == 2);
    batch_replacement(argv[1]);
    solar_os_native_storage_context_t one, two;
    char cwd[] = "/first";
    assert(!solar_os_native_storage_init(&one, cwd, NULL, NULL));
    assert(!solar_os_native_storage_init(&two, "/second", NULL, NULL));
    cwd[1] = 'X';
    const solar_os_native_storage_api_v1_t *a = solar_os_native_storage_get_service("storage", 1, sizeof(*a), &one);
    const solar_os_native_storage_api_v1_t *b = solar_os_native_storage_get_service("storage", 1, sizeof(*b), &two);
    assert(a && b && a != b && a->context != b->context);
    assert(solar_os_native_storage_get_service("storage",1,SOLAR_OS_NATIVE_STORAGE_BASE_SIZE,&one)==a);
    char path[SOLAR_OS_STORAGE_PATH_MAX];
    assert(!a->resolve_path(a->context, "input.c", path, sizeof(path)) && !strcmp(path, "/first/input.c"));
    assert(!b->resolve_path(b->context, "input.c", path, sizeof(path)) && !strcmp(path, "/second/input.c"));
    assert(!solar_os_native_storage_get_service("storage", 2, sizeof(*a), &one));
    assert(!solar_os_native_storage_get_service("storage", 1, sizeof(*a)+1, &one));
    assert(!solar_os_native_storage_init(&one, argv[1], cancelled, &cancel_calls)); current = &one.api;
    assert(!current->resolve_path(current->context, "output.elf", path, sizeof(path)));
    char staged[SOLAR_OS_STORAGE_PATH_MAX], backup[SOLAR_OS_STORAGE_PATH_MAX];
    assert(!solar_os_storage_sibling_path(path, ".native.tmp", staged, sizeof(staged)));
    assert(!solar_os_storage_sibling_path(path, ".native.bak", backup, sizeof(backup)));
    put(path, "original");
    uint32_t bytes = 999; size_t count = 999; char data[16] = {0};
    assert(!current->file_size(current->context, path, &bytes) && bytes == 8);
    assert(!current->read_file(current->context, path, 2, data, 3, &count) && count == 3 && !memcmp(data, "igi", 3));
    assert(current->file_size(current->context, "relative", &bytes) == -2);
    assert(current->read_file(current->context, path, 0, data, 65537, &count) == -2);
    assert(current->replace_file(current->context, path, data, SOLAR_OS_NATIVE_STORAGE_REPLACE_MAX+1) == -2);
    busy_path = true; assert(current->replace_file(current->context, path, "new", 3) == -3); busy_path = false;
    expect(path, "original");
    put(staged, "unowned");
    assert(!current->replace_file(current->context, path, "new", 3));
    expect(path, "new"); expect(staged, "unowned"); assert(!remove(staged));
    put(path, "original");
    rename_calls = 0; fail_rename = 2;
    assert(current->replace_file(current->context, path, "new", 3) == -1);
    expect(path, "original"); assert(access(staged, F_OK) && access(backup, F_OK));
    fail_rename = 0;
    assert(!current->replace_file(current->context, path, "new", 3)); expect(path, "new");
    unsigned char *large = calloc(1, 131072); assert(large);
    cancel_calls = 0; cancel_at = 3;
    assert(current->replace_file(current->context, path, large, 131072) == -7);
    expect(path, "new"); assert(access(staged, F_OK) && access(backup, F_OK));
    assert(current->stop_requested(current->context));
    free(large); cancel_at = 0;
    assert(!solar_os_native_storage_init(&one, argv[1], cancelled, &cancel_calls));
    assert(!current->resolve_path(current->context, "nested.elf", nested_path, sizeof(nested_path)));
    reenter = true;
    assert(!current->replace_file(current->context, path, "final", 5));
    assert(reentered == -3 && access(nested_path, F_OK)); expect(path, "final");
    assert(!current->replace_file(current->context, path, "again", 5)); expect(path, "again");
    one.write_root = one.cwd;
    char outside[SOLAR_OS_STORAGE_PATH_MAX];
    assert(snprintf(outside, sizeof(outside), "%s-other/output.elf", one.cwd) > 0);
    assert(current->replace_file(current->context, outside, "outside", 7) == SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT);
    assert(current->make_directories(current->context, outside, true) == SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT);
    assert(current->remove_path(current->context, outside, false) == SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT);
    assert(!current->replace_file(current->context, path, "in stage", 8)); expect(path, "in stage");
    assert(!remove(path));
    assert(!current->resolve_path(current->context,"headers/nested",path,sizeof(path)));
    assert(!current->make_directories(current->context,path,false));
    assert(current->make_directories(current->context,path,false)==-3);
    assert(!current->make_directories(current->context,path,true));
    solar_os_native_storage_entry_v1_t entry;bool more=true;
    assert(current->directory_entry(current->context,path,0,&entry,&more)==-5 && !more);
    char file[SOLAR_OS_STORAGE_PATH_MAX];assert(snprintf(file,sizeof(file),"%s/api.h",path)<(int)sizeof(file));put(file,"header");
    assert(!current->directory_entry(current->context,path,0,&entry,&more));
    assert(!strcmp(entry.name,"api.h") && entry.bytes==6 && entry.flags==SOLAR_OS_NATIVE_STORAGE_ENTRY_FILE && !more);
    for(size_t i=strlen(entry.name)+1;i<sizeof(entry.name);++i)assert(!entry.name[i]);
    assert(current->directory_entry(current->context,path,1,&entry,&more)==-5);
    assert(!remove(file));
    char long_name[200];
    memset(long_name, 'n', sizeof(long_name) - 1U);
    memcpy(long_name + sizeof(long_name) - sizeof("é"), "é", sizeof("é"));
    char long_path[SOLAR_OS_STORAGE_LONG_PATH_MAX];
    assert(snprintf(long_path, sizeof(long_path), "%s/%s", path, long_name) < (int)sizeof(long_path));
    put(long_path, "long name");
    char listed[sizeof(long_name)];
    size_t required = 0;
    uint32_t name_bytes, flags;
    assert(!current->directory_entry_name(current->context,path,0,NULL,0,&required,&name_bytes,&flags,&more));
    assert(required == sizeof(long_name) && name_bytes == 9 && flags == SOLAR_OS_NATIVE_STORAGE_ENTRY_FILE && !more);
    assert(current->directory_entry_name(current->context,path,0,listed,sizeof(listed)-1,
        &required,&name_bytes,&flags,&more) == SOLAR_OS_NATIVE_ERROR_INVALID_SIZE);
    assert(!current->directory_entry_name(current->context,path,0,listed,sizeof(listed),
        &required,&name_bytes,&flags,&more) && !strcmp(listed,long_name));
    assert(current->directory_entry(current->context,path,0,&entry,&more) == SOLAR_OS_NATIVE_ERROR_INVALID_SIZE);
    assert(!current->remove_path(current->context,long_path,false));
    put(file, "header");
    assert(current->directory_entry(current->context,"relative",0,&entry,&more)==-2);
    assert(current->make_directories(current->context,"relative",false)==-2);
    assert(current->remove_path(current->context,"relative",false)==-2);
    busy_path=true;assert(current->remove_path(current->context,file,false)==-3);busy_path=false;
    cancel_at=1;cancel_calls=0;
    assert(current->directory_entry(current->context,path,0,&entry,&more)==-7);
    assert(current->make_directories(current->context,path,true)==-7);
    assert(!current->remove_path(current->context,file,false));
    assert(current->remove_path(current->context,file,false)==-5);
    assert(!current->remove_path(current->context,path,true));
    char *slash=strrchr(path,'/');assert(slash);*slash=0;
    assert(!current->remove_path(current->context,path,true));
    puts("native storage scope, bounds, rollback, cancellation and writer serialization passed");
    return 0;
}
