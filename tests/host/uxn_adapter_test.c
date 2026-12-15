#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

#define main uxn_entry
#include "../../modules/uxn/main/main.c"
#undef main

const solar_os_native_host_api_v1_t *solar_os_native_host_v1(void)
{
    return NULL;
}

static const char *launch_directory;
static size_t rom_size;
static size_t rom_read_limit;
static int file_open_result;
static unsigned screen_allocations;
static unsigned screen_fail_after;

static void *resize_screen_buffer(void *ptr, size_t size, uint32_t memory_class, const char *tag)
{
    assert(tag && memory_class == SOLAR_OS_MEMORY_EXTERNAL_PREFERRED);
    if (!size) {
        assert(ptr && screen_allocations);
        --screen_allocations;
        free(ptr);
        return NULL;
    }
    assert(!ptr);
    if (screen_fail_after && --screen_fail_after == 0) return NULL;
    ++screen_allocations;
    return malloc(size);
}

static int file_truncate(const char *path, uint64_t size)
{
    assert(!strcmp(path, "/save") && size == 0);
    return file_open_result;
}

static int file_metadata(const char *path, solar_os_native_fs_metadata_v1_t *metadata)
{
    assert(!strcmp(path, "/save"));
    *metadata = (solar_os_native_fs_metadata_v1_t){.bytes = 10, .type = SOLAR_OS_NATIVE_FS_FILE};
    return file_open_result;
}

static int read_rom(const char *path, uint64_t offset, void *out, size_t capacity, size_t *length)
{
    assert(!strcmp(path, "/app.rom"));
    if (offset >= rom_read_limit) return SOLAR_OS_NATIVE_ERROR_IO;
    size_t available = offset < rom_size ? rom_size - offset : 0;
    *length = available < capacity ? available : capacity;
    memset(out, 0x5a, *length);
    return SOLAR_OS_NATIVE_OK;
}

static int normalize(const char *path, char *out, size_t capacity)
{
    int written = snprintf(out, capacity, "%s", path);
    return written >= 0 && (size_t)written < capacity
        ? SOLAR_OS_NATIVE_OK : SOLAR_OS_NATIVE_ERROR_INVALID_SIZE;
}

static int resolve(const char *cwd, const char *path, char *out, size_t capacity)
{
    if (path[0] == '/') return normalize(path, out, capacity);
    if (!strcmp(path, ".")) return normalize(cwd, out, capacity);
    int written = snprintf(out, capacity, "%s%s%s", cwd, !strcmp(cwd, "/") ? "" : "/", path);
    return written >= 0 && (size_t)written < capacity
        ? SOLAR_OS_NATIVE_OK : SOLAR_OS_NATIVE_ERROR_INVALID_SIZE;
}

static int resolve_launch(const char *path, char *out, size_t capacity)
{
    return resolve(launch_directory, path, out, capacity);
}

static int mount_point(const char *path, char *out, size_t capacity)
{
    const char *mount = !strncmp(path, "/sdcard", 7) && (path[7] == '/' || !path[7])
        ? "/sdcard" : "/";
    return normalize(mount, out, capacity);
}

int main(void)
{
    static const solar_os_native_fs_api_v1_t fs = {
        .resolve = resolve, .normalize = normalize, .mount_point = mount_point,
        .read_at = read_rom, .truncate = file_truncate, .stat = file_metadata,
    };
    static const solar_os_native_foreground_api_v1_t worker = {.resolve_path = resolve_launch};
    static const solar_os_native_memory_api_v1_t memory = {.realloc_class = resize_screen_buffer};
    fs_service = &fs;
    foreground = &worker;
    memory_service = &memory;

    launch_directory = "/work";
    assert(uxn_platform_rom_open("/roms/app.rom"));
    assert(!strcmp(guest_resolve("save"), "/work/save"));
    assert(!guest_resolve("/work2/save"));

    launch_directory = "/";
    assert(uxn_platform_rom_open("/roms/app.rom"));
    assert(!strcmp(guest_resolve("save"), "/roms/save"));
    assert(!guest_resolve("/out"));
    assert(uxn_platform_rom_open("/app.rom"));
    assert(!strcmp(guest_resolve("save"), "/save"));
    assert(!guest_resolve("/sdcard/save"));

    launch_directory = "/sdcard";
    assert(uxn_platform_rom_open("/sdcard/roms/app.rom"));
    assert(!strcmp(guest_resolve("save"), "/sdcard/roms/save"));
    assert(!guest_resolve("/sdcard/save"));

    launch_directory = "/";
    assert(!system_boot("/app.rom", 0) && !rom_stream);
    rom_read_limit = SIZE_MAX;
    assert(!system_boot("/app.rom", 0) && !rom_stream);
    rom_size = BANKS_CAP - 0x100;
    assert(system_boot("/app.rom", 0) && !rom_stream && ram[BANKS_CAP - 1] == 0x5a);
    ++rom_size;
    assert(!system_boot("/app.rom", 0) && !rom_stream);
    rom_read_limit = 0xff00;
    assert(!system_boot("/app.rom", 0) && !rom_stream);

    assert(uxn_platform_file_open_write(0, "save", false) == UXN_FILE_FILE && !file_state(0)->offset);
    assert(uxn_platform_file_open_write(0, "save", true) == UXN_FILE_FILE && file_state(0)->offset == 10);
    file_open_result = SOLAR_OS_NATIVE_ERROR_IO;
    assert(uxn_platform_file_open_write(0, "save", false) == UXN_FILE_NONE && !file_state(0)->stream_open);
    assert(uxn_platform_file_open_write(0, "save", true) == UXN_FILE_NONE && !file_state(0)->stream_open);
    file_open_result = SOLAR_OS_NATIVE_ERROR_NOT_FOUND;
    assert(uxn_platform_file_open_write(0, "save", false) == UXN_FILE_FILE && !file_state(0)->offset);
    assert(uxn_platform_file_open_write(0, "save", true) == UXN_FILE_FILE && !file_state(0)->offset);

    solar_os_native_foreground_key_v1_t key = {.key = SOLAR_OS_KEY_UP, .usage = 0x52};
    handle_key(&key);
    assert(dev[0x82] == CONTROLLER_UP);
    key.action = SOLAR_OS_NATIVE_FOREGROUND_KEY_REPEAT;
    handle_key(&key);
    assert(dev[0x82] == CONTROLLER_UP);
    key.action = SOLAR_OS_NATIVE_FOREGROUND_KEY_RELEASE;
    handle_key(&key);
    assert(dev[0x82] == 0);

    screen_resize(32, 24);
    assert(screen_allocations == 2 && screen_width == 32 && screen_height == 24);
    screen_fail_after = 2;
    screen_resize(64, 48);
    assert(screen_allocations == 2 && screen_width == 32 && screen_height == 24);
    screen_release();
    assert(!screen_allocations && !screen_layers && !screen_pixels);
    key = (solar_os_native_foreground_key_v1_t){.usage = 0xe0, .modifiers = SOLAR_OS_INPUT_MOD_LEFT_CTRL};
    handle_key(&key);
    assert(dev[0x82] == VARVARA_MOD_CTRL);
    key.action = SOLAR_OS_NATIVE_FOREGROUND_KEY_RELEASE;
    key.modifiers = 0;
    handle_key(&key);
    assert(dev[0x82] == 0);
    puts("uxn_adapter_test: ok");
    return 0;
}
