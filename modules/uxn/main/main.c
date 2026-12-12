/* SolarOS Uxn module: Varvara 79K console core with a fs-service-backed
 * File device and foreground stdin/stdout. The vendored core lives in
 * vendor/uxn and is included from this single translation unit. */
#include "solar_os_native_abi.h"
#include "solar_os_native_app_abi.h"
#include "solar_os_native_client.h"
#include "solar_os_native_fs_abi.h"
#include <string.h>

#include "uxn_core.h"

static const solar_os_native_host_api_v1_t *host;
static const solar_os_native_fs_api_v1_t *fs_service;
static const solar_os_native_application_api_v1_t *application;
static const solar_os_native_foreground_api_v1_t *foreground;

SOLAR_OS_NATIVE_APP_MANIFEST = {
    .magic = SOLAR_OS_NATIVE_APP_MANIFEST_MAGIC,
    .lifecycle_abi = SOLAR_OS_NATIVE_APP_LIFECYCLE_ABI,
    .struct_size = sizeof(solar_os_native_app_manifest_v2_t),
    .app_class = SOLAR_OS_NATIVE_APP_CLASS_TUI,
    .flags = SOLAR_OS_NATIVE_APP_CONSOLE,
    .worker_stack_bytes = 12288,
    .worker_priority = 2,
    .minimum_psram_bytes = 1536U * 1024U,
    .tick_interval_ms = 20,
    .id = "uxn",
    .summary = "Uxn Varvara console",
    .file_extensions = ".rom",
};

/* Relative ROM and File-device paths resolve against the shell working
 * directory when the host provides one, otherwise against the directory of
 * the launched ROM. */
static char rom_dir[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
static char resolved_path[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
static char rom_path[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];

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
	const char *resolved = resolve_argument(path);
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
	const char *resolved = resolve_argument(path);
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
	const char *resolved = resolve_argument(path);
	if(!resolved) return UXN_FILE_NONE;
	memcpy(file->path, resolved, sizeof(file->path));
	file->stream_open = true, file->dir_open = false;
	file->offset = 0;
	if(append) {
		solar_os_native_fs_metadata_v1_t metadata;
		if(fs_service->stat(resolved, &metadata) == SOLAR_OS_NATIVE_OK)
			file->offset = metadata.bytes;
	} else if(fs_service->truncate(resolved, 0) == SOLAR_OS_NATIVE_OK)
		(void)0;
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
	const char *resolved = resolve_argument(path);
	if(!resolved) return 0;
	return fs_service->remove(resolved, false) == SOLAR_OS_NATIVE_OK;
}

unsigned
uxn_platform_file_make_dirs(const char *path)
{
	const char *resolved = resolve_argument(path);
	const char *slash;
	char parent[SOLAR_OS_NATIVE_FS_PATH_MAX + 1];
	if(!resolved) return 0;
	slash = last_slash(resolved);
	if(!slash) return 1;
	{
		size_t length = (size_t)(slash - resolved);
		if(length >= sizeof(parent)) return 0;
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
@| Application ------------------------------------------------------- */

static bool
wait_key(solar_os_native_foreground_key_v1_t *key, bool *available)
{
	while(!foreground->stop_requested()) {
		foreground->cooperate();
		if(foreground->read_key(key, available) != SOLAR_OS_NATIVE_OK) {
			*available = false;
			return false;
		}
		if(*available && !key->reset && key->action != SOLAR_OS_NATIVE_FOREGROUND_KEY_RELEASE)
			return true;
		foreground->sleep_ms(5);
	}
	*available = false;
	return false;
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
	if(!fs_service || !foreground) {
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
	if(uxn_eval(0x100) && console_vector) {
		uxn_cli_args(argc - 2, argv + 2);
		while(!dev[0x0f]) {
			solar_os_native_foreground_key_v1_t key;
			bool available;
			if(!wait_key(&key, &available)) break;
			console_input(key.key, CONSOLE_STD);
		}
		if(!dev[0x0f]) console_input('\n', CONSOLE_END);
	}
	out_flush();
	{
		const unsigned int status = dev[0x0f] & 0x7f;
		foreground->set_exit_code((int)status);
		return (int)status;
	}
}
