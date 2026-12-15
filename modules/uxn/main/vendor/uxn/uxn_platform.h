/* Platform seam for the vendored Uxn console core.
 *
 * The core is upstream Uxncli; everything that touched stdio, dirent or time
 * is routed through the functions declared here. A port implements the seam
 * and includes uxn_core.h from exactly one translation unit.
 */
#pragma once

/* Console ports 0x18/0x19 and the 0x1a/0x1b debug and 0x0e stack dumps. */
void uxn_platform_write_out(Uint8 c);
void uxn_platform_write_err(Uint8 c);
/* Called between bounded batches of instructions. Zero cancels evaluation. */
int uxn_platform_eval_continue(void);

/* ROM image loading for system_boot. */
int uxn_platform_rom_open(const char *path);
/* Positive byte count, zero at EOF, or a negative I/O error. */
int uxn_platform_rom_read(Uint8 *dest, unsigned len);
void uxn_platform_rom_close(void);
/* Expansion banks hold zero bytes on first use. */
void *uxn_platform_bank_alloc(unsigned size);
void uxn_platform_bank_free(void *bank);

/* File device states, mirroring upstream FILE/DIR handling. The id selects
 * between the two Varvara File devices (0 and 1), which hold independent
 * open states. Opens are sequential: each read or write continues where the
 * last stopped until a close, a failed open, or an exhausted stream. */
#define UXN_FILE_NONE 0U
#define UXN_FILE_FILE 1U
#define UXN_FILE_DIR 2U

unsigned uxn_platform_file_open_read(unsigned id, const char *path);
unsigned uxn_platform_file_open_write(unsigned id, const char *path, unsigned append);
unsigned uxn_platform_file_read(unsigned id, Uint8 *dest, unsigned len);
unsigned uxn_platform_file_write(unsigned id, const Uint8 *src, unsigned len);
/* Next directory entry for an open read; returns 0 at the end. '.' and '..'
 * are skipped by the platform. Entry sizes are measured against the listed
 * directory, not the process working directory. */
unsigned uxn_platform_dir_entry(unsigned id, char *name, unsigned name_cap, unsigned *size,
	unsigned *dir);
void uxn_platform_file_close(unsigned id);
/* Returns 1 on success; size is the byte count, dir set for directories. */
unsigned uxn_platform_file_stat(const char *path, unsigned *size, unsigned *dir);
unsigned uxn_platform_file_delete(const char *path);
/* Creates missing parents of a write path. Returns 1 on success. */
unsigned uxn_platform_file_make_dirs(const char *path);

/* Host local calendar, Varvara Datetime port fields. */
typedef struct {
	int year, mon, day, hou, min, sec, wday, yday, dst;
} UxnDatetime;
void uxn_platform_datetime(UxnDatetime *datetime);

/* Guest bulk memory for the Screen buffers (PSRAM on SolarOS). A zero size
 * frees; a failed nonzero resize leaves the old allocation intact. */
void *uxn_platform_realloc(void *ptr, unsigned size);

/* Screen presentation. open is called on ROM resize (before the first
 * present); refused opens leave the previous dimensions in place.
 * palette carries the four Varvara shades as 12-bit RGB nibble triplets.
 * The frame packs four pixels per byte, least significant pixel first,
 * continuously across rows. */
int uxn_platform_screen_open(unsigned width, unsigned height);
void uxn_platform_screen_close(void);
void uxn_platform_screen_palette(const Uint8 *colors);
void uxn_platform_screen_present(const Uint8 *pixels, unsigned width, unsigned height);

/* Pointer, in Varvara screen coordinates; returns 0 when absent. */
int uxn_platform_read_pointer(int *x, int *y, unsigned *buttons);
