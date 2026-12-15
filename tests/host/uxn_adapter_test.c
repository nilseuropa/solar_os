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
static unsigned file_reads;
static uint32_t file_revision;
static unsigned screen_allocations;
static unsigned screen_fail_after;
static unsigned allocated_banks;
static bool fail_bank_allocation;
static bool redraw_requested;
static solar_os_display_raster_t drawn_frame;
static uint16_t drawn_color;
static solar_os_native_foreground_pointer_v1_t pointer_event;

static void *allocate_bank(size_t count, size_t size, uint32_t memory_class, const char *tag)
{
    assert(count == 1 && size == BANK_SIZE && memory_class == SOLAR_OS_MEMORY_EXTERNAL_REQUIRED && tag);
    if (fail_bank_allocation) return NULL;
    ++allocated_banks;
    return calloc(count, size);
}

static void free_bank(void *bank)
{
    assert(bank && allocated_banks);
    --allocated_banks;
    free(bank);
}

static int display_size(uint16_t *width, uint16_t *height)
{
    *width = 320;
    *height = 240;
    return SOLAR_OS_NATIVE_OK;
}

static int display_acquire(solar_os_gfx_t **gfx)
{
    *gfx = (solar_os_gfx_t *)&drawn_frame;
    return SOLAR_OS_NATIVE_OK;
}

static int display_release(void)
{
    return SOLAR_OS_NATIVE_OK;
}

static bool session_request_absent(void)
{
    return false;
}

static bool display_take_redraw(void)
{
    const bool redraw = redraw_requested;
    redraw_requested = false;
    return redraw;
}

static bool display_supports(const solar_os_gfx_t *gfx, solar_os_display_format_t format)
{
    assert(gfx);
    return format == SOLAR_OS_DISPLAY_FORMAT_INDEX2;
}

static int draw_frame(solar_os_gfx_t *gfx, const solar_os_display_raster_t *frame)
{
    assert(gfx);
    drawn_frame = *frame;
    drawn_color = frame->palette_rgb565[0];
    return SOLAR_OS_NATIVE_OK;
}

static solar_os_gfx_color_t rgb(uint8_t r, uint8_t g, uint8_t b)
{
    return (uint32_t)r << 16 | (uint32_t)g << 8 | b;
}

static int pointer_read(solar_os_native_foreground_pointer_v1_t *pointer, bool *available)
{
    *pointer = pointer_event;
    *available = true;
    return SOLAR_OS_NATIVE_OK;
}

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
    if (!strcmp(path, "/save")) {
        const size_t available = offset < 2050 ? 2050 - offset : 0;
        *length = available < capacity ? available : capacity;
        for (size_t i = 0; i < *length; ++i)
            ((Uint8 *)out)[i] = (Uint8)(offset + i + file_revision);
        ++file_reads;
        return SOLAR_OS_NATIVE_OK;
    }
    assert(!strcmp(path, "/app.rom"));
    if (offset >= rom_read_limit) return SOLAR_OS_NATIVE_ERROR_IO;
    size_t available = offset < rom_size ? rom_size - offset : 0;
    *length = available < capacity ? available : capacity;
    memset(out, 0x5a, *length);
    return SOLAR_OS_NATIVE_OK;
}

static uint32_t storage_revision(void)
{
    return file_revision;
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
        .abi_version = 1, .struct_size = sizeof(fs),
        .resolve = resolve, .normalize = normalize, .mount_point = mount_point,
        .read_at = read_rom, .truncate = file_truncate, .stat = file_metadata, .revision = storage_revision,
    };
    static const solar_os_native_foreground_api_v1_t worker = {
        .abi_version = 1, .struct_size = sizeof(worker),
        .resolve_path = resolve_launch, .video_dimensions = display_size,
        .console_gfx_acquire = display_acquire, .console_gfx_release = display_release, .read_pointer = pointer_read,
        .stop_requested = session_request_absent, .suspend_requested = session_request_absent,
        .console_gfx_take_redraw = display_take_redraw,
    };
    static const solar_os_native_memory_api_v1_t memory = {
        .calloc_class = allocate_bank, .realloc_class = resize_screen_buffer, .free = free_bank,
    };
    static const solar_os_native_gfx_api_v1_t gfx = {
        .rgb = rgb, .supports_frame_format = display_supports, .present_frame = draw_frame,
    };
    fs_service = &fs;
    foreground = &worker;
    memory_service = &memory;
    graphics = &gfx;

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
    rom_size = 512;
    assert(system_boot("/app.rom", 0) && allocated_banks == 0);
    rom_size = BANKS_CAP - 0x100;
    fail_bank_allocation = true;
    assert(!system_boot("/app.rom", 0) && !rom_stream && allocated_banks == 0);
    fail_bank_allocation = false;
    assert(system_boot("/app.rom", 0) && !rom_stream && allocated_banks == BANKS - 1);
    assert(extra_banks[BANKS - 2][BANK_SIZE - 1] == 0x5a);
    ++rom_size;
    assert(!system_boot("/app.rom", 0) && !rom_stream && allocated_banks == 0);
    rom_read_limit = 0xff00;
    assert(!system_boot("/app.rom", 0) && !rom_stream);

    assert(uxn_platform_file_open_read(0, "save") == UXN_FILE_FILE);
    Uint8 sample[8];
    for (unsigned offset = 0; offset < 1024; offset += sizeof(sample)) {
        assert(uxn_platform_file_read(0, sample, sizeof(sample)) == sizeof(sample));
        assert(sample[0] == (Uint8)offset);
    }
    assert(file_reads == 1);
    assert(uxn_platform_file_read(0, sample, sizeof(sample)) == sizeof(sample));
    assert(file_reads == 2 && sample[0] == 0);
    ++file_revision;
    assert(uxn_platform_file_read(0, sample, sizeof(sample)) == sizeof(sample));
    assert(file_reads == 3 && sample[0] == 9);
    uxn_platform_file_close(0);
    assert(uxn_platform_file_open_read(0, "save") == UXN_FILE_FILE);
    assert(uxn_platform_file_read(0, sample, sizeof(sample)) == sizeof(sample));
    assert(file_reads == 4 && sample[0] == 1);
    uxn_platform_file_close(0);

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

    gamepad_keys = true;
    handle_key(&(solar_os_native_foreground_key_v1_t){.key = 'x'});
    assert(dev[0x82] == VARVARA_MOD_ALT);
    handle_key(&(solar_os_native_foreground_key_v1_t){.key = SOLAR_OS_KEY_RIGHT});
    assert(dev[0x82] == (VARVARA_MOD_ALT | CONTROLLER_RIGHT));
    handle_key(&(solar_os_native_foreground_key_v1_t){.key = 'x', .action = SOLAR_OS_NATIVE_FOREGROUND_KEY_RELEASE});
    assert(dev[0x82] == CONTROLLER_RIGHT);
    handle_key(&(solar_os_native_foreground_key_v1_t){.reset = true});
    assert(dev[0x82] == 0 && !gamepad_buttons);
    gamepad_keys = false;

    screen_resize(32, 24);
    assert(screen_allocations == 2 && screen_width == 32 && screen_height == 24);
    screen_fail_after = 2;
    screen_resize(64, 48);
    assert(screen_allocations == 2 && screen_width == 32 && screen_height == 24);
    screen_release();
    assert(!screen_allocations && !screen_layers && !screen_pixels);

    screen_resize(640, 320);
    const Uint8 white[12] = {15, 15, 15};
    uxn_platform_screen_palette(white);
    screen_redraw();
    assert(drawn_frame.width == 320 && drawn_frame.height == 160 && drawn_frame.y == 40);
    assert(drawn_frame.source_stride == 160 && drawn_frame.data_size == 51200 && drawn_color == 0xffff);
    const Uint8 red[12] = {15};
    uxn_platform_screen_palette(red);
    screen_redraw();
    assert(drawn_color == 0xf800);
    int x, y;
    unsigned buttons;
    pointer_event = (solar_os_native_foreground_pointer_v1_t){.x = 160, .y = 120, .buttons = 2};
    assert(uxn_platform_read_pointer(&x, &y, &buttons) && x == 320 && y == 160 && buttons == 4);
    screen_resize(160, 120);
    screen_redraw();
    assert(drawn_frame.width == 160 && drawn_frame.height == 120 && drawn_frame.x == 80 && drawn_frame.y == 60);
    assert(!screen_reqdraw);
    redraw_requested = true;
    assert(check_session() && screen_reqdraw);
    screen_redraw();
    assert(drawn_frame.clear_background && !screen_reqdraw);
    assert(check_session() && !screen_reqdraw);
    screen_release();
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
