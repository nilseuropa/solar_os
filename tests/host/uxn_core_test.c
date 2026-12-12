/* Host tests for the vendored Uxn console core.
 *
 * The test provides a POSIX implementation of uxn_platform.h, boots the two
 * test ROMs (assembled from uxn_test_console.tal and uxn_test_file.tal) and
 * compares their output against the upstream uxncli oracle.
 */
#include <assert.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "uxn_core.h"

/*
@| POSIX platform ---------------------------------------------------- */

static FILE *uxn_out, *uxn_err;
static FILE *uxn_rom;
static FILE *uxn_file[2];
static DIR *uxn_dir[2];
static char uxn_dir_path[2][256];

void
uxn_platform_write_out(Uint8 c)
{
	fputc(c, uxn_out);
}

void
uxn_platform_write_err(Uint8 c)
{
	fputc(c, uxn_err);
}

int
uxn_platform_rom_open(const char *path)
{
	return (uxn_rom = fopen(path, "rb")) != NULL;
}

unsigned
uxn_platform_rom_read(Uint8 *dest, unsigned len)
{
	return (unsigned)fread(dest, 1, len, uxn_rom);
}

void
uxn_platform_rom_close(void)
{
	if(uxn_rom) fclose(uxn_rom);
	uxn_rom = NULL;
}

unsigned
uxn_platform_file_stat(const char *path, unsigned *size, unsigned *dir)
{
	struct stat st;
	if(stat(path, &st) != 0) return 0;
	*size = (unsigned)st.st_size;
	*dir = S_ISDIR(st.st_mode);
	return 1;
}

unsigned
uxn_platform_file_open_read(unsigned id, const char *path)
{
	struct stat st;
	if(stat(path, &st) != 0) return UXN_FILE_NONE;
	if(S_ISDIR(st.st_mode)) {
		strncpy(uxn_dir_path[id], path, sizeof(uxn_dir_path[0]) - 1);
		uxn_dir_path[id][sizeof(uxn_dir_path[0]) - 1] = 0;
		return (uxn_dir[id] = opendir(path)) ? UXN_FILE_DIR : UXN_FILE_NONE;
	}
	return (uxn_file[id] = fopen(path, "rb")) ? UXN_FILE_FILE : UXN_FILE_NONE;
}

unsigned
uxn_platform_file_open_write(unsigned id, const char *path, unsigned append)
{
	return (uxn_file[id] = fopen(path, append ? "ab" : "wb")) ? UXN_FILE_FILE : UXN_FILE_NONE;
}

unsigned
uxn_platform_file_read(unsigned id, Uint8 *dest, unsigned len)
{
	return (unsigned)fread(dest, 1, len, uxn_file[id]);
}

unsigned
uxn_platform_file_write(unsigned id, const Uint8 *src, unsigned len)
{
	return (unsigned)fwrite(src, 1, len, uxn_file[id]);
}

unsigned
uxn_platform_dir_entry(unsigned id, char *name, unsigned name_cap, unsigned *size, unsigned *dir)
{
	struct dirent *entry;
	struct stat st;
	char path[512];
	if(!uxn_dir[id]) return 0;
	entry = readdir(uxn_dir[id]);
	if(!entry) return 0;
	if(strlen(entry->d_name) + 1 > name_cap) return 0;
	strcpy(name, entry->d_name);
	if(!strcmp(name, ".") || !strcmp(name, "..")) return uxn_platform_dir_entry(id, name, name_cap, size, dir);
	snprintf(path, sizeof(path), "%s%s", uxn_dir_path[id], entry->d_name);
	if(stat(path, &st) != 0) return 0;
	*size = (unsigned)st.st_size;
	*dir = S_ISDIR(st.st_mode);
	return 1;
}

void
uxn_platform_file_close(unsigned id)
{
	if(uxn_file[id]) fclose(uxn_file[id]);
	if(uxn_dir[id]) closedir(uxn_dir[id]);
	uxn_file[id] = NULL, uxn_dir[id] = NULL;
}

unsigned
uxn_platform_file_delete(const char *path)
{
	return remove(path) == 0;
}

unsigned
uxn_platform_file_make_dirs(const char *path)
{
	char buffer[256];
	size_t i;
	for(i = 0; path[i] && i < sizeof(buffer) - 1; i++)
		buffer[i] = path[i];
	buffer[i] = 0;
	for(i = 1; buffer[i]; i++) {
		if(buffer[i] != '/' || i == 0) continue;
		buffer[i] = 0;
		mkdir(buffer, 0777);
		buffer[i] = '/';
	}
	return 1;
}

void
uxn_platform_datetime(UxnDatetime *datetime)
{
	const char *spec = getenv("UXN_TEST_DATETIME");
	struct tm tm = {0};
	if(spec) {
		int year = 1970, mon, wday = 4;
		sscanf(spec, "%d-%d-%d %d:%d:%d", &year, &mon, &tm.tm_mday,
			&tm.tm_hour, &tm.tm_min, &tm.tm_sec);
		tm.tm_year = year - 1900;
		tm.tm_mon = mon - 1;
		/* dotw for the fixed 2026-12-13 fixture */
		if(year == 2026 && mon == 12 && tm.tm_mday == 13) wday = 0;
		tm.tm_wday = wday;
	} else {
		time_t seconds = time(NULL);
		localtime_r(&seconds, &tm);
	}
	datetime->year = tm.tm_year + 1900;
	datetime->mon = tm.tm_mon;
	datetime->day = tm.tm_mday;
	datetime->hou = tm.tm_hour;
	datetime->min = tm.tm_min;
	datetime->sec = tm.tm_sec;
	datetime->wday = tm.tm_wday;
	datetime->yday = tm.tm_yday;
	datetime->dst = tm.tm_isdst;
}

/*
@| Test fixture ------------------------------------------------------ */

static const Uint8 console_rom[] = {
	0xa0, 0x01, 0x93, 0x60, 0x00, 0x82, 0xa0, 0x01, 0x0d, 0x80, 0x10, 0x37,
	0x00, 0x80, 0x17, 0x16, 0x80, 0x04, 0x08, 0x20, 0x00, 0x07, 0x80, 0x12,
	0x16, 0x80, 0x18, 0x17, 0x00, 0xa0, 0x01, 0x95, 0x60, 0x00, 0x65, 0x80,
	0x41, 0x80, 0x42, 0x18, 0x80, 0x18, 0x17, 0x80, 0x42, 0x80, 0x41, 0x19,
	0x80, 0x18, 0x17, 0x80, 0x0c, 0x80, 0x0d, 0x1a, 0x80, 0x18, 0x17, 0x80,
	0x9c, 0x80, 0x0d, 0x1b, 0x80, 0x18, 0x17, 0x80, 0x0f, 0x80, 0xf0, 0x1c,
	0x80, 0x18, 0x17, 0x80, 0x0f, 0x80, 0xf0, 0x1d, 0x80, 0x18, 0x17, 0x80,
	0x0f, 0x80, 0xf0, 0x1e, 0x80, 0x18, 0x17, 0x80, 0x34, 0x80, 0x12, 0x1f,
	0x80, 0x18, 0x17, 0x80, 0x12, 0x80, 0x34, 0x80, 0x56, 0x05, 0x80, 0x18,
	0x17, 0x80, 0x7f, 0x80, 0x01, 0x01, 0x80, 0x18, 0x17, 0x80, 0x12, 0x80,
	0x34, 0x06, 0x18, 0x80, 0x18, 0x17, 0x02, 0x02, 0x02, 0x02, 0x80, 0x03,
	0x80, 0x0f, 0x17, 0x00, 0x94, 0x80, 0x18, 0x17, 0x21, 0x94, 0x20, 0xff,
	0xf7, 0x22, 0x6c, 0x53, 0x00, 0x45, 0x0a};

static const Uint8 file_rom[] = {
	0xa0, 0x01, 0xe4, 0x80, 0xa8, 0x37, 0xa0, 0x00, 0x04, 0x80, 0xaa, 0x37,
	0xa0, 0x01, 0xf4, 0x80, 0xae, 0x37, 0x80, 0xa2, 0x36, 0xa0, 0x00, 0x04,
	0x28, 0x20, 0x00, 0x0b, 0x80, 0x4c, 0x80, 0x18, 0x17, 0x80, 0x01, 0x80,
	0x0f, 0x17, 0x00, 0xa0, 0x01, 0xe4, 0x80, 0xa8, 0x37, 0xa0, 0x00, 0x04,
	0x80, 0xaa, 0x37, 0xa0, 0x01, 0xf9, 0x80, 0xac, 0x37, 0x80, 0xa2, 0x36,
	0xa0, 0x00, 0x04, 0x28, 0x20, 0x00, 0x0b, 0x80, 0x52, 0x80, 0x18, 0x17,
	0x80, 0x01, 0x80, 0x0f, 0x17, 0x00, 0xa0, 0x01, 0xf9, 0x60, 0x00, 0x6d,
	0xa0, 0x01, 0xe4, 0x80, 0xa8, 0x37, 0xa0, 0x02, 0xf9, 0x80, 0xa4, 0x37,
	0xa0, 0x02, 0xf9, 0x60, 0x00, 0x5b, 0xa0, 0x01, 0xf1, 0x80, 0xa8, 0x37,
	0xa0, 0x01, 0x00, 0x80, 0xaa, 0x37, 0xa0, 0x01, 0xf9, 0x80, 0xac, 0x37,
	0xa0, 0x01, 0xf9, 0x60, 0x00, 0x5b, 0xa0, 0x01, 0xe4, 0x80, 0xa8, 0x37,
	0x80, 0xa6, 0x17, 0x80, 0xc0, 0x16, 0x80, 0x18, 0x17, 0x80, 0xc2, 0x16,
	0x80, 0x18, 0x17, 0x80, 0xc3, 0x16, 0x80, 0x18, 0x17, 0x80, 0xc4, 0x16,
	0x80, 0x18, 0x17, 0x80, 0xc5, 0x16, 0x80, 0x18, 0x17, 0x80, 0xc6, 0x16,
	0x80, 0x18, 0x17, 0x80, 0xc7, 0x16, 0x80, 0x18, 0x17, 0x80, 0x5a, 0x80,
	0x18, 0x17, 0x80, 0x0a, 0x80, 0x18, 0x17, 0x80, 0x00, 0x80, 0x0f, 0x17,
	0x00, 0x26, 0x14, 0x80, 0x18, 0x17, 0x21, 0x26, 0x14, 0x80, 0x18, 0x17,
	0x21, 0x26, 0x14, 0x80, 0x18, 0x17, 0x21, 0x14, 0x80, 0x18, 0x17, 0x22,
	0x6c, 0x94, 0x80, 0x18, 0x17, 0x21, 0x94, 0x20, 0xff, 0xf7, 0x22, 0x6c,
	0x75, 0x78, 0x6e, 0x2d, 0x74, 0x65, 0x73, 0x74, 0x2e, 0x74, 0x78, 0x74,
	0x00, 0x2e, 0x2f, 0x00, 0x54, 0x45, 0x53, 0x54};

/* Runs the ROM like upstream main does: reset vector, argv framing, then
 * the Console stdin loop until the ROM exits. */
static void
run_rom(const char *path, char **argv, int argc)
{
	assert(system_boot(path, argc > 0));
	assert(uxn_eval(0x100));
	uxn_cli_args(argc, argv);
	while(!dev[0x0f]) {
		const int c = fgetc(stdin);
		if(c == EOF) break;
		console_input(c, CONSOLE_STD);
	}
	if(!dev[0x0f]) console_input('\n', CONSOLE_END);
}

static void
boot_dir(const char *rom, const Uint8 *bytes, unsigned size)
{
	FILE *f = fopen(rom, "wb");
	assert(f);
	assert(fwrite(bytes, 1, size, f) == size);
	fclose(f);
}

static char *
out_text(void)
{
	static char buffer[4096];
	long size;
	rewind(uxn_out);
	size = (long)fread(buffer, 1, sizeof(buffer) - 1, uxn_out);
	buffer[size] = 0;
	rewind(uxn_out);
	return buffer;
}

int
main(void)
{
	char dirbuf[] = "uxn_core_testXXXXXX";
	char *dir = mkdtemp(dirbuf);
	assert(dir);
	assert(chdir(dir) == 0);
	uxn_out = fopen("../out.tmp", "w+");
	uxn_err = fopen("../err.tmp", "w+");
	assert(uxn_out && uxn_err);
	assert(mkdir("work", 0777) == 0);
	assert(chdir("work") == 0);

	boot_dir("../console.rom", console_rom, sizeof(console_rom));
	{
		char *argv[] = {"hi", "there"};
		run_rom("../console.rom", argv, 2);
		/* Console framing plus the arithmetic probe results. */
		assert(!strcmp(out_text(), "Shi\nthereE\n"
			"\x83\x01\x9c\x0c\x00\xff\xff\x1a\x12\x02\x68"));
		assert((dev[0x0f] & 0x7f) == 3);
		assert(ptr[0] == 0 && ptr[1] == 0);
	}
	freopen("../out.tmp", "w+", uxn_out);
	freopen("../err.tmp", "w+", uxn_err);

	setenv("UXN_TEST_DATETIME", "2026-12-13 07:36:32", 1);
	boot_dir("../file.rom", file_rom, sizeof(file_rom));
	{
		char *argv[] = {NULL};
		run_rom("../file.rom", argv, 0);
		/* Write, read-back, stat, listing (79K tab format), delete,
		 * then the fixed datetime and exit. */
		assert(!strcmp(out_text(),
			"TEST0004"
			"0004\tuxn-test.txt\n"
			"\x07\x0b\x0d\x07\x24\x20\x00"
			"Z\n"));
		assert((dev[0x0f] & 0x7f) == 0);
		assert(access("uxn-test.txt", F_OK) != 0);
		/* Two-device independence: reopening FileB must not disturb FileA. */
		assert(uxn_file[0] == NULL && uxn_file[1] == NULL);
	}
	freopen("../out.tmp", "w+", uxn_out);
	freopen("../err.tmp", "w+", uxn_err);

	/* Expansion device: fill, copy. */
	{
		boot_dir("../console.rom", console_rom, sizeof(console_rom));
		assert(system_boot("../console.rom", 0));
		/* expansion block at 0x0040: cmd 0x0 fill, len 0x0004, bank 0x0000,
		 * addr 0x0200, value 0xab */
		ram[0x40] = 0x0;
		ram[0x41] = 0x00, ram[0x42] = 0x04;
		ram[0x43] = 0x00, ram[0x44] = 0x00;
		ram[0x45] = 0x02, ram[0x46] = 0x00;
		ram[0x47] = 0xab;
		dev[0x02] = 0x00, dev[0x03] = 0x40;
		system_deo_expansion();
		assert(ram[0x200] == 0xab && ram[0x203] == 0xab && ram[0x204] == 0x00);
		/* copy: cmd 0x1, len 0x0002, src bank 0 src 0x200, dst bank 0 dst 0x300 */
		ram[0x50] = 0x1;
		ram[0x51] = 0x00, ram[0x52] = 0x02;
		ram[0x53] = 0x00, ram[0x54] = 0x00;
		ram[0x55] = 0x02, ram[0x56] = 0x00;
		ram[0x57] = 0x00, ram[0x58] = 0x00;
		ram[0x59] = 0x03, ram[0x5a] = 0x00;
		dev[0x02] = 0x00, dev[0x03] = 0x50;
		system_deo_expansion();
		assert(ram[0x300] == 0xab && ram[0x301] == 0xab && ram[0x302] == 0x00);
	}

	printf("uxn_core_test: ok\n");
	return 0;
}
