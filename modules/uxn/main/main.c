/* SolarOS Uxn module: Varvara 79K console core with a fs-service-backed
 * File device and foreground stdin/stdout. The vendored core lives in
 * vendor/uxn and is included from this single translation unit. */
#include "solar_os_key_codes.h"
#include "solar_os_input_types_v1.h"
#include "solar_os_native_abi.h"
#include "solar_os_native_app_abi.h"
#include "solar_os_native_client.h"
#include "solar_os_native_fs_abi.h"
#include <string.h>

#include "uxn_workspace.h"
#include "uxn_core.h"

static const solar_os_native_host_api_v1_t *host;
static const solar_os_native_fs_api_v1_t *fs_service;
static const solar_os_native_application_api_v1_t *application;
static const solar_os_native_memory_api_v1_t *memory_service;
static const solar_os_native_foreground_api_v1_t *foreground;

SOLAR_OS_NATIVE_APP_MANIFEST = {
    .magic = SOLAR_OS_NATIVE_APP_MANIFEST_MAGIC,
    .lifecycle_abi = SOLAR_OS_NATIVE_APP_LIFECYCLE_ABI,
    .struct_size = sizeof(solar_os_native_app_manifest_v2_t),
    .app_class = SOLAR_OS_NATIVE_APP_CLASS_TUI,
    .flags = SOLAR_OS_NATIVE_APP_CONSOLE | SOLAR_OS_NATIVE_APP_POINTER_EVENTS,
    .worker_stack_bytes = 12288,
    .worker_priority = 2,
    .minimum_psram_bytes = 1536U * 1024U,
    .tick_interval_ms = 20,
#ifdef UXN_CLI_MODE
    /* The console runner never reports a Screen device: ROMs probing
     * .Screen/width at reset select their console front-end, as on
     * upstream uxncli. */
    .id = "uxncli",
    .summary = "Uxn Varvara console runner",
#else
    .id = "uxn",
    .summary = "Uxn Varvara console",
    .file_extensions = ".rom",
#endif
};

/* Relative ROM and File-device paths resolve against the shell working
 * directory when the host provides one, otherwise against the directory of
 * the launched ROM. The File device is jailed to that workspace: guest
 * paths that escape it are refused, so a ROM can only touch the files of
 * the session that launched it. */
static char rom_dir[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
static char resolved_path[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
static char rom_path[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
static char guest_path[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
static char workspace_root[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];

/* strrchr is outside the component import set; scan locally. */
static const char *
last_slash(const char *path)
{
	const char *slash = NULL;
	while(*path)
		slash = *path == '/' ? path : slash, path++;
	return slash;
}

static const char *
resolve_argument(const char *path)
{
	const char *cwd = application && application->cwd() ? application->cwd() : rom_dir;
	if(fs_service->resolve(cwd, path, resolved_path, sizeof(resolved_path)) !=
		SOLAR_OS_NATIVE_OK)
		return NULL;
	return resolved_path;
}

/* Record the guest workspace: the shell working directory the module was
 * launched from, or the ROM's directory when the host provides none. The
 * ROM image itself is host-provided argv, so it resolves ungated; the jail
 * applies to the File device the guest drives. */
static void
workspace_note(void)
{
	const char *cwd = application && application->cwd() && *application->cwd()
		? application->cwd() : rom_dir;
	size_t length = 0;
	while(cwd[length] && length < sizeof(workspace_root) - 1)
		workspace_root[length] = cwd[length], length++;
	workspace_root[length] = 0;
}

static const char *
guest_resolve(const char *path)
{
	const char *resolved = resolve_argument(path);
	if(!resolved) return NULL;
	if(!uxn_workspace_contains(workspace_root, resolved, fs_service->normalize))
		return NULL;
	return memcpy(guest_path, resolved, sizeof(guest_path));
}

/*
@| Console output ---------------------------------------------------- */

static char out_buffer[128];
static unsigned out_length;

static void
out_flush(void)
{
	if(out_length) {
		host->write_utf8(out_buffer, out_length);
		out_length = 0;
	}
}

void
uxn_platform_write_out(Uint8 c)
{
	out_buffer[out_length++] = (char)c;
	if(out_length == sizeof(out_buffer) || c == '\n') out_flush();
}

void
uxn_platform_write_err(Uint8 c)
{
	/* The module has one console stream; stderr joins stdout. */
	uxn_platform_write_out(c);
}

/*
@| ROM image --------------------------------------------------------- */

static bool rom_stream;
static uint64_t rom_offset;

static void
rom_dir_note(const char *resolved)
{
	const char *slash = last_slash(resolved);
	size_t length;
	rom_dir[0] = 0;
	if(!(slash = last_slash(resolved))) return;
	length = (size_t)(slash - resolved);
	if(length >= sizeof(rom_dir)) return;
	memcpy(rom_dir, resolved, length);
	rom_dir[length] = 0;
}

int
uxn_platform_rom_open(const char *path)
{
	const char *resolved = resolve_argument(path);
	if(!resolved) return 0;
	memcpy(rom_path, resolved, sizeof(rom_path));
	rom_dir_note(resolved);
	workspace_note();
	rom_offset = 0;
	rom_stream = true;
	return 1;
}

unsigned
uxn_platform_rom_read(Uint8 *dest, unsigned len)
{
	size_t read_length = 0;
	if(!rom_stream) return 0;
	if(fs_service->read_at(rom_path, rom_offset, dest, len, &read_length) !=
		SOLAR_OS_NATIVE_OK)
		read_length = 0;
	rom_offset += read_length;
	return (unsigned)read_length;
}

void
uxn_platform_rom_close(void)
{
	rom_stream = false;
}

/*
@| File device ------------------------------------------------------- */

typedef struct {
	bool stream_open, dir_open;
	uint64_t offset;
	char path[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
	uint64_t cursor;
	solar_os_native_fs_entry_v1_t entries[16];
	uint32_t count, index;
	bool more;
} platform_file_t;

static platform_file_t platform_files[2];

static platform_file_t *
file_state(unsigned id)
{
	return &platform_files[id & 1];
}

unsigned
uxn_platform_file_stat(const char *path, unsigned *size, unsigned *dir)
{
	const char *resolved = guest_resolve(path);
	solar_os_native_fs_metadata_v1_t metadata;
	*size = 0, *dir = 0;
	if(!resolved) return 0;
	if(fs_service->stat(resolved, &metadata) != SOLAR_OS_NATIVE_OK) return 0;
	*size = (unsigned)metadata.bytes;
	*dir = metadata.type == SOLAR_OS_NATIVE_FS_DIRECTORY;
	return 1;
}

unsigned
uxn_platform_file_open_read(unsigned id, const char *path)
{
	platform_file_t *file = file_state(id);
	const char *resolved = guest_resolve(path);
	solar_os_native_fs_metadata_v1_t metadata;
	if(!resolved) return UXN_FILE_NONE;
	file->stream_open = false, file->dir_open = false;
	file->offset = 0, file->index = 0, file->count = 0, file->more = false;
	if(fs_service->stat(resolved, &metadata) != SOLAR_OS_NATIVE_OK) return UXN_FILE_NONE;
	if(metadata.type == SOLAR_OS_NATIVE_FS_DIRECTORY) {
		memcpy(file->path, resolved, sizeof(file->path));
		file->dir_open = true;
		file->cursor = 0;
		file->more = true;
		return UXN_FILE_DIR;
	}
	memcpy(file->path, resolved, sizeof(file->path));
	file->stream_open = true;
	return UXN_FILE_FILE;
}

unsigned
uxn_platform_file_open_write(unsigned id, const char *path, unsigned append)
{
	platform_file_t *file = file_state(id);
	const char *resolved = guest_resolve(path);
	if(!resolved) return UXN_FILE_NONE;
	memcpy(file->path, resolved, sizeof(file->path));
	file->stream_open = true, file->dir_open = false;
	file->offset = 0;
	if(append) {
		solar_os_native_fs_metadata_v1_t metadata;
		if(fs_service->stat(resolved, &metadata) == SOLAR_OS_NATIVE_OK)
			file->offset = metadata.bytes;
	} else {
		fs_service->truncate(resolved, 0);
	}
	return UXN_FILE_FILE;
}

unsigned
uxn_platform_file_read(unsigned id, Uint8 *dest, unsigned len)
{
	platform_file_t *file = file_state(id);
	size_t read_length = 0;
	if(!file->stream_open) return 0;
	if(fs_service->read_at(file->path, file->offset, dest, len, &read_length) !=
		SOLAR_OS_NATIVE_OK)
		read_length = 0;
	file->offset += read_length;
	return (unsigned)read_length;
}

unsigned
uxn_platform_file_write(unsigned id, const Uint8 *src, unsigned len)
{
	platform_file_t *file = file_state(id);
	size_t written = 0;
	if(!file->stream_open) return 0;
	if(fs_service->write_at(file->path, file->offset, src, len, true, &written) !=
		SOLAR_OS_NATIVE_OK)
		written = 0;
	file->offset += written;
	return (unsigned)written;
}

unsigned
uxn_platform_dir_entry(unsigned id, char *name, unsigned name_cap, unsigned *size,
	unsigned *dir)
{
	platform_file_t *file = file_state(id);
	if(!file->dir_open) return 0;
	while(file->index >= file->count) {
		if(!file->more) return 0;
		file->count = 0, file->index = 0;
		if(fs_service->scandir(file->path, file->cursor, 16, file->entries,
			&file->count, &file->cursor, &file->more) != SOLAR_OS_NATIVE_OK)
			return 0;
	}
	{
		solar_os_native_fs_entry_v1_t *entry = &file->entries[file->index++];
		size_t i = 0;
		while(entry->name[i] && i < name_cap - 1)
			name[i] = entry->name[i], i++;
		name[i] = 0;
		*size = (unsigned)entry->metadata.bytes;
		*dir = entry->metadata.type == SOLAR_OS_NATIVE_FS_DIRECTORY;
	}
	return 1;
}

void
uxn_platform_file_close(unsigned id)
{
	platform_file_t *file = file_state(id);
	file->stream_open = false, file->dir_open = false;
}

unsigned
uxn_platform_file_delete(const char *path)
{
	const char *resolved = guest_resolve(path);
	if(!resolved) return 0;
	return fs_service->remove(resolved, false) == SOLAR_OS_NATIVE_OK;
}

unsigned
uxn_platform_file_make_dirs(const char *path)
{
	const char *resolved = guest_resolve(path);
	const char *slash;
	char parent[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
	if(!resolved) return 0;
	slash = last_slash(resolved);
	if(!slash) return 1;
	{
		size_t length = (size_t)(slash - resolved);
		if(length >= sizeof(parent)) return 0;
		if(length == 0) return 1; /* directly under the root: nothing to create */
		memcpy(parent, resolved, length);
		parent[length] = 0;
	}
	return fs_service->mkdir(parent, true, true) == SOLAR_OS_NATIVE_OK;
}

/*
@| Datetime ---------------------------------------------------------- */

void
uxn_platform_datetime(UxnDatetime *datetime)
{
	solar_os_native_foreground_calendar_v1_t calendar = {0};
	uint8_t rtc[5] = {0};
	datetime->year = 0, datetime->mon = 0, datetime->day = 0, datetime->hou = 0,
		datetime->min = 0, datetime->sec = 0, datetime->wday = 0,
		datetime->yday = 0, datetime->dst = 0;
	if(foreground->calendar_read(&calendar) != SOLAR_OS_NATIVE_OK) return;
	datetime->year = calendar.year;
	datetime->mon = calendar.month ? calendar.month - 1 : 0;
	datetime->day = calendar.day;
	datetime->hou = calendar.hour;
	datetime->min = calendar.minute;
	datetime->sec = calendar.second;
	datetime->wday = calendar.weekday;
	if(foreground->rtc_read(rtc) == SOLAR_OS_NATIVE_OK)
		datetime->yday = rtc[3] | (rtc[4] << 8);
}

/*
@| Guest bulk memory ------------------------------------------------ */

void *
uxn_platform_realloc(void *ptr, unsigned size)
{
	return memory_service->realloc_class(ptr, size,
		SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "uxn-screen");
}

/*
@| Screen presentation ---------------------------------------------- */

#define SCREEN_FPS 60U

static bool screen_presented_once;
static unsigned screen_open_width, screen_open_height;
/* Varvara ROMs set the System palette before drawing; this default only
 * covers shades shown before the first write. */
static uint16_t screen_palette_rgb565[4] = {0xffff, 0x0000, 0x7bef, 0x0000};

static uint16_t
rgb12_to_rgb565(const Uint8 *rgb)
{
	const unsigned r = rgb[0], g = rgb[1], b = rgb[2];
	const unsigned rgb888 = (r << 20U) | (r << 16U) | (g << 12U) | (g << 8U) |
		(b << 4U) | b;
	return (uint16_t)(((rgb888 >> 8) & 0xf800U) | ((rgb888 >> 5) & 0x7e0U) |
		((rgb888 >> 3) & 0x1fU));
}

void
uxn_platform_screen_palette(const Uint8 *colors)
{
	unsigned int i;
	for(i = 0; i < 4; i++)
		screen_palette_rgb565[i] = rgb12_to_rgb565(colors + i * 3);
}

int
uxn_platform_screen_open(unsigned width, unsigned height)
{
	if(!width || !height || width > 1024U || height > 1024U) return 0;
	screen_open_width = width, screen_open_height = height;
	return 1;
}

void
uxn_platform_screen_close(void)
{
	screen_open_width = 0, screen_open_height = 0;
}

void
uxn_platform_screen_present(const Uint8 *pixels, unsigned width, unsigned height)
{
#ifdef UXN_CLI_MODE
	(void)pixels, (void)width, (void)height;
#else
	uint16_t palette[256];
	unsigned i;
	if(!pixels || !width || !height) return;
	memset(palette, 0, sizeof(palette));
	if(!screen_presented_once) {
		solar_os_gfx_t *gfx = NULL;
		for(i = 0; i < 256; i++)
			palette[i] = screen_palette_rgb565[i & 3];
		if(foreground->console_gfx_acquire(&gfx) != SOLAR_OS_NATIVE_OK)
			return;
		if(foreground->video_open((uint16_t)width, (uint16_t)height, palette,
			SCREEN_FPS) != SOLAR_OS_NATIVE_OK) {
			(void)foreground->console_gfx_release();
			return;
		}
		screen_presented_once = true;
	}
	if(width != screen_open_width || height != screen_open_height) return;
	(void)foreground->present(pixels, (size_t)width * (size_t)height);
#endif
}

/*
@| Pointer ----------------------------------------------------------- */

int
uxn_platform_read_pointer(int *x, int *y, unsigned *buttons)
{
	solar_os_native_foreground_pointer_v1_t pointer;
	bool available;
	uint16_t surface_width, surface_height;
	int scaled_x, scaled_y, offset_x;
	unsigned scale;
	*x = 0, *y = 0, *buttons = 0;
	if(foreground->read_pointer(&pointer, &available) != SOLAR_OS_NATIVE_OK || !available)
		return 0;
	if(pointer.mode != SOLAR_OS_NATIVE_POINTER_ABSOLUTE || !screen_open_width) return 0;
	/* The presenter fits the frame to the display height; map the surface
	 * coordinates into that fitted rectangle. */
	if(foreground->video_dimensions(&surface_width, &surface_height) !=
		SOLAR_OS_NATIVE_OK)
		return 0;
	if(!surface_height) return 0;
	scale = (unsigned)surface_height / screen_open_height;
	if(!scale) return 0;
	offset_x = ((int)surface_width - (int)(screen_open_width * scale)) / 2;
	scaled_x = ((int)pointer.x - offset_x) / (int)scale;
	scaled_y = (int)pointer.y / (int)scale;
	if(scaled_x < 0) scaled_x = 0;
	if(scaled_y < 0) scaled_y = 0;
	*x = scaled_x, *y = scaled_y;
	*buttons = pointer.buttons & 0x3U;
	return 1;
}

/*
@| Input / frame loop ------------------------------------------------ */

/* Varvara Controller modifier bits (Ctrl/Alt/Shift/Home share the A, B,
 * Select and Start masks per the spec). */
#define VARVARA_MOD_CTRL 0x01U
#define VARVARA_MOD_ALT 0x02U
#define VARVARA_MOD_SHIFT 0x04U
#define VARVARA_MOD_HOME 0x08U

static Uint8
key_modifiers(const solar_os_native_foreground_key_v1_t *key)
{
	Uint8 mods = 0;
	if(key->modifiers & (SOLAR_OS_INPUT_MOD_LEFT_CTRL | SOLAR_OS_INPUT_MOD_RIGHT_CTRL))
		mods |= VARVARA_MOD_CTRL;
	if(key->modifiers & (SOLAR_OS_INPUT_MOD_LEFT_ALT | SOLAR_OS_INPUT_MOD_RIGHT_ALT))
		mods |= VARVARA_MOD_ALT;
	if(key->modifiers & (SOLAR_OS_INPUT_MOD_LEFT_SHIFT | SOLAR_OS_INPUT_MOD_RIGHT_SHIFT))
		mods |= VARVARA_MOD_SHIFT;
	if(key->modifiers & (SOLAR_OS_INPUT_MOD_LEFT_GUI | SOLAR_OS_INPUT_MOD_RIGHT_GUI))
		mods |= VARVARA_MOD_HOME;
	return mods;
}

static void
handle_key(const solar_os_native_foreground_key_v1_t *key)
{
	const Uint8 mods = key_modifiers(key);
	const bool down = key->action == SOLAR_OS_NATIVE_FOREGROUND_KEY_PRESS;
	/* Bare modifier presses and releases map into the 79K Controller
	 * button byte (Ctrl 0x01, Alt 0x02, Shift 0x04, Home 0x08), where
	 * they chord with the key byte that follows: Alt+E arrives as
	 * button 0x02 with key 0x65, which is how menubar softkeys and the
	 * manifest vocabulary read the chord. */
	if(key->key == 0U && mods) {
		uxn_cli_button(mods, down);
		return;
	}
	if(key->reset) {
		dev[0x82] = 0;
		return;
	}
	if(key->action == SOLAR_OS_NATIVE_FOREGROUND_KEY_RELEASE) return;
	switch(key->key) {
	case SOLAR_OS_KEY_UP:
	case SOLAR_OS_KEY_CTRL_UP:
	case SOLAR_OS_KEY_SHIFT_UP:
	case SOLAR_OS_KEY_CTRL_SHIFT_UP:
		uxn_cli_button(CONTROLLER_UP, down);
		return;
	case SOLAR_OS_KEY_DOWN:
	case SOLAR_OS_KEY_CTRL_DOWN:
	case SOLAR_OS_KEY_SHIFT_DOWN:
	case SOLAR_OS_KEY_CTRL_SHIFT_DOWN:
		uxn_cli_button(CONTROLLER_DOWN, down);
		return;
	case SOLAR_OS_KEY_LEFT:
	case SOLAR_OS_KEY_CTRL_LEFT:
	case SOLAR_OS_KEY_SHIFT_LEFT:
	case SOLAR_OS_KEY_CTRL_SHIFT_LEFT:
		uxn_cli_button(CONTROLLER_LEFT, down);
		return;
	case SOLAR_OS_KEY_RIGHT:
	case SOLAR_OS_KEY_CTRL_RIGHT:
	case SOLAR_OS_KEY_SHIFT_RIGHT:
	case SOLAR_OS_KEY_CTRL_SHIFT_RIGHT:
		uxn_cli_button(CONTROLLER_RIGHT, down);
		return;
	default: break;
	}
	if(key->key == SOLAR_OS_KEY_APP_EXIT) {
		dev[0x0f] |= 0x80U;
		return;
	}
	/* Printable characters and control keys reach the Controller device
	 * only, matching upstream uxn2 keyboard semantics: SDL_TEXTINPUT feeds
	 * controller_key and never the Console stream. Bridging keys into the
	 * Console as well double-delivers text into ROMs that set both
	 * vectors. The console runner feeds them into the Console stream
	 * instead, like upstream uxncli's stdin. SolarOS marks Enter as '\n'
	 * while the 79K Controller delivers it as '\r' (upstream get_key
	 * passes the raw SDL keysym). */
	{
		Uint8 ch = key->key;
#ifndef UXN_CLI_MODE
		if(ch == '\n') ch = '\r';
#endif
		if((ch >= 32 && ch <= 255) || ch == '\n' || ch == '\r' ||
			ch == 0x08 || ch == 0x1b) {
#ifdef UXN_CLI_MODE
			console_input(ch, CONSOLE_STD);
#else
			uxn_cli_key(ch, mods);
#endif
		}
	}
}

static void
drain_input(void)
{
	solar_os_native_foreground_key_v1_t key;
	bool available;
	while(!dev[0x0f] && foreground->read_key(&key, &available) == SOLAR_OS_NATIVE_OK &&
		available)
		handle_key(&key);
}

int
main(int argc, char **argv)
{
	if(!(host = solar_os_native_host_get(
		SOLAR_OS_NATIVE_THROUGH(solar_os_native_host_api_v1_t, write_utf8))) ||
		!host->get_service || !host->write_utf8)
		return 1;
	fs_service = solar_os_native_fs_get(host->get_service,
		SOLAR_OS_NATIVE_THROUGH(solar_os_native_fs_api_v1_t, read_at));
	application = solar_os_native_application_get(host->get_service,
		SOLAR_OS_NATIVE_THROUGH(solar_os_native_application_api_v1_t, argv));
	foreground = solar_os_native_foreground_get(host->get_service,
		SOLAR_OS_NATIVE_THROUGH(solar_os_native_foreground_api_v1_t, console_gfx_release));
	memory_service = solar_os_native_memory_get(host->get_service,
		SOLAR_OS_NATIVE_THROUGH(solar_os_native_memory_api_v1_t, realloc_class));
	if(!fs_service || !memory_service || !foreground) {
		static const char message[] = "Uxn requires a compatible SolarOS firmware.\n";
		host->write_utf8(message, sizeof(message) - 1U);
		return 1;
	}
	if(argc < 2) {
		static const char usage[] = "usage: uxn file.rom [args..]\n";
		host->write_utf8(usage, sizeof(usage) - 1U);
		return 1;
	}
	if(!system_boot(argv[1], argc > 2)) {
		static const char message[] = "Could not load ROM.\n";
		out_flush();
		host->write_utf8(message, sizeof(message) - 1U);
		return 1;
	}
	/* Screen front-ends probe .Screen/width at reset to choose GUI vs
	 * console mode; upstream uxn2 pre-resizes to 512x320 before eval.
	 * Report the host display surface so GUI ROMs lay out to it; on a
	 * console-only session the device stays zeroed, which reports no
	 * screen and selects the console front-end, as on uxncli. The
	 * uxncli runner never reports a screen regardless of session. */
#ifndef UXN_CLI_MODE
	{
		Uint16 w = 0, h = 0;
		if(foreground->video_dimensions &&
			foreground->video_dimensions(&w, &h) == SOLAR_OS_NATIVE_OK && w && h)
			screen_resize(w, h);
	}
#endif
	if(uxn_eval(0x100) && (console_vector || screen_vector || controller_vector ||
		mouse_vector)) {
		uint64_t next_frame_us = foreground->time_us();
		uxn_cli_args(argc - 2, argv + 2);
		while(!dev[0x0f] && !foreground->stop_requested()) {
			const uint64_t now = foreground->time_us();
			if(foreground->suspend_requested()) {
				dev[0x82] = 0;
				if(foreground->suspend() != SOLAR_OS_NATIVE_OK) break;
				if(foreground->stop_requested()) break;
				dev[0x82] = 0;
				next_frame_us = foreground->time_us();
				if(screen_presented_once) screen_redraw();
				continue;
			}
			drain_input();
			{
				int px, py;
				unsigned buttons;
				if(uxn_platform_read_pointer(&px, &py, &buttons))
					uxn_cli_mouse(px, py, buttons);
			}
			if(now >= next_frame_us) {
				uxn_cli_frame();
				next_frame_us = foreground->time_us() + 16667U;
				continue;
			}
			foreground->cooperate();
			foreground->sleep_ms(2);
		}
		if(!dev[0x0f]) console_input('\n', CONSOLE_END);
		screen_redraw();
	}
	out_flush();
	{
		const unsigned int status = dev[0x0f] & 0x7f;
		foreground->set_exit_code((int)status);
		return (int)status;
	}
}
