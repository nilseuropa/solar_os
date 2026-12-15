/*
Uxn console core, adapted for SolarOS.

Copyright (c) 2021-2026 Devine Lu Linvega, Andrew Alderwick,
Andrew Richards, Eiríkr Åsheim, Sigrid Solveig Haflínudóttir

Permission to use, copy, modify, and distribute this software for any
purpose with or without fee is hereby granted, provided that the above
copyright notice and this permission notice appear in all copies.

THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
WITH REGARD TO THIS SOFTWARE.

Adapted from upstream Uxncli (Varvara 79K); see README.md for the local
changes. stdio, dirent and time are routed through uxn_platform.h and
main() moved to the integrating module. Include from one translation unit
after defining the uxn_platform functions.

cc -DNDEBUG -O2 src/uxn_cli.c -o uxn_cli
*/

#pragma once

#include <string.h>

typedef signed char Sint8;
typedef signed short Sint16;
typedef unsigned char Uint8;
typedef unsigned short Uint16;
typedef void (*deo_handler)(void);
typedef Uint8 (*dei_handler)(void);

#define BANKS 0x10U
#define BANK_SIZE 0x10000U
#define BANKS_CAP (BANKS * BANK_SIZE)

static Uint8 ram[BANK_SIZE], dev[0x100], ptr[2], stk[2][0x100];
static Uint8 *extra_banks[BANKS - 1U];
static unsigned int uxn_eval(Uint16 pc);
static int rL1, rL2;
static unsigned int console_vector;
static unsigned int screen_vector, controller_vector, mouse_vector;
static unsigned int screen_reqdraw;

#include "uxn_platform.h"

/* clang-format off */

static inline Uint16 peek2(const Uint8 *d) { return ((Uint16)d[0] << 8) | d[1]; }
static inline void poke2(Uint8 *d, Uint16 v) { d[0] = v >> 8, d[1] = v; }

/* clang-format on */

/*
@|System ------------------------------------------------------------ */

static void
err_byte(Uint8 c)
{
	uxn_platform_write_err(c);
}

static void
err_text(const char *s)
{
	while(*s) err_byte((Uint8)*s++);
}

static void
err_hex(Uint8 c)
{
	err_byte("0123456789abcdef"[c >> 4]);
	err_byte("0123456789abcdef"[c & 0xf]);
}

static void
system_print(char *name, int r)
{
	Uint8 i;
	err_text(name), err_byte(ptr[r] - 8 ? ' ' : '|');
	for(i = ptr[r] - 8; i != ptr[r]; i++) {
		err_hex(stk[r][i]);
		err_byte(i == 0xff ? '|' : ' ');
	}
	err_text("<"), err_hex(ptr[r]), err_byte('\n');
}

static int
system_load_region(Uint8 *dest, unsigned int capacity)
{
	unsigned int total = 0;
	while(total < capacity) {
		int length = uxn_platform_rom_read(dest + total, capacity - total);
		if(length < 0 || (unsigned int)length > capacity - total) return -1;
		if(!length) break;
		total += (unsigned int)length;
	}
	return (int)total;
}

static Uint8 *
expansion_bank(unsigned int bank, unsigned int allocate)
{
	if(!bank) return ram;
	if(bank >= BANKS) return NULL;
	Uint8 **slot = &extra_banks[bank - 1U];
	if(!*slot && allocate) *slot = uxn_platform_bank_alloc(BANK_SIZE);
	return *slot;
}

static void
system_release_banks(void)
{
	for(unsigned int i = 0; i < BANKS - 1U; i++) {
		if(extra_banks[i]) uxn_platform_bank_free(extra_banks[i]);
		extra_banks[i] = NULL;
	}
}

static unsigned int
system_load_rom(void)
{
	int length = system_load_region(ram + 0x100, BANK_SIZE - 0x100);
	if(length <= 0) return 0;
	if(length < (int)(BANK_SIZE - 0x100)) return 1;
	Uint8 first;
	for(unsigned int i = 1; i < BANKS; i++) {
		length = uxn_platform_rom_read(&first, 1);
		if(length != 1) return length == 0;
		Uint8 *bank = expansion_bank(i, 1);
		if(!bank) return 0;
		bank[0] = first;
		length = system_load_region(bank + 1, BANK_SIZE - 1);
		if(length < (int)(BANK_SIZE - 1)) return length >= 0;
	}
	return uxn_platform_rom_read(&first, 1) == 0;
}

static unsigned int
system_boot(const char *rom_path, const unsigned int has_args)
{
	system_release_banks();
	memset(ram, 0, sizeof(ram));
	memset(dev, 0, sizeof(dev));
	memset(ptr, 0, sizeof(ptr));
	console_vector = 0, screen_vector = 0;
	controller_vector = 0, mouse_vector = 0;
	screen_reqdraw = 0;
	dev[0x17] = has_args;
	if(!uxn_platform_rom_open(rom_path)) return 0;
	unsigned int loaded = system_load_rom();
	uxn_platform_rom_close();
	if(!loaded) system_release_banks();
	return loaded;
}

static Uint16
ram_peek2(Uint16 addr)
{
	return (Uint16)((ram[addr] << 8) | ram[(Uint16)(addr + 1)]);
}

static Uint8 *
expansion_write_bank(unsigned int bank, unsigned int allocate)
{
	Uint8 *dest = expansion_bank(bank, allocate);
	if(!dest && allocate) {
		err_text("Out of Uxn expansion memory\n");
		dev[0x0f] = 0x81;
	}
	return dest;
}

static void
system_deo_expansion(void)
{
	const Uint16 exp = peek2(dev + 2);
	unsigned int cmd = ram[exp];
	unsigned int length = ram_peek2((Uint16)(exp + 1));
	unsigned int bank = ram_peek2((Uint16)(exp + 3));
	unsigned int addr = ram_peek2((Uint16)(exp + 5));
	if(!length || bank >= BANKS) return;
	if(length > BANK_SIZE - addr) length = BANK_SIZE - addr;
	if(cmd == 0x0) {
		Uint8 value = ram[(Uint16)(exp + 7)];
		Uint8 *dest = expansion_write_bank(bank, value != 0);
		if(dest) memset(dest + addr, value, length);
	} else if(cmd == 1 || cmd == 2) {
		unsigned int dst_bank = ram_peek2((Uint16)(exp + 7));
		unsigned int dst_addr = ram_peek2((Uint16)(exp + 9));
		if(dst_bank >= BANKS) return;
		if(length > BANK_SIZE - dst_addr) length = BANK_SIZE - dst_addr;
		const Uint8 *src = expansion_bank(bank, 0);
		Uint8 *dest = expansion_write_bank(dst_bank, src != NULL);
		if(dest && src) memmove(dest + dst_addr, src + addr, length);
		if(dest && !src) memset(dest + dst_addr, 0, length);
	} else {
		err_text("Unknown expansion command ");
		err_hex(cmd);
		err_byte('\n');
	}
}

/* clang-format off */

static Uint8 system_dei_wst(void) { return ptr[0]; }
static Uint8 system_dei_rst(void) { return ptr[1]; }
static void system_deo_wst(void) { ptr[0] = dev[4]; }
static void system_deo_rst(void) { ptr[1] = dev[5]; }
static void system_deo_print(void) { system_print("WST", 0), system_print("RST", 1); }

/* clang-format on */

/*
@|Console ----------------------------------------------------------- */

#define CONSOLE_STD 0x1
#define CONSOLE_ARG 0x2
#define CONSOLE_EOA 0x3
#define CONSOLE_END 0x4

static void
console_input(int c, unsigned int type)
{
	dev[0x12] = c, dev[0x17] = type;
	if(console_vector && !dev[0x0f])
		uxn_eval(console_vector);
}

/* clang-format off */

static void console_deo_vector(void) { console_vector = peek2(&dev[0x10]); }
static void console_deo_controller_vector(void) { controller_vector = peek2(&dev[0x80]); }
static void console_deo_mouse_vector(void) { mouse_vector = peek2(&dev[0x90]); }
static void console_deo_stdout(void) { uxn_platform_write_out(dev[0x18]); }
static void console_deo_stderr(void) { uxn_platform_write_err(dev[0x19]); }
static void console_deo_debug1(void) { err_hex(dev[0x1a]), err_byte('\n'); }
static void console_deo_debug2(void) { err_hex(dev[0x1a]), err_hex(dev[0x1b]), err_byte('\n'); }

/* clang-format on */

/*
@|File -------------------------------------------------------------- */

typedef struct {
	char *filepath;
	enum { IDLE,
		FILE_READ,
		READ_END,
		FILE_WRITE,
		DIR_READ,
		DIR_WRITE } state;
} UxnFile;

static UxnFile ufs[2];

static inline unsigned int
put_text(Uint8 *dest, unsigned int *length, const char *text)
{
	Uint8 *anchor = dest;
	while(*text && *length) {
		*dest = *text++, dest++;
		*length = *length - 1;
	}
	*dest = 0;
	return dest - anchor;
}

static inline unsigned int
put_size(Uint8 *dest, unsigned int *length, unsigned int len, unsigned int size)
{
	unsigned int i;
	for(i = 0, dest += len; i < len && *length; i++) {
		*(--dest) = "0123456789abcdef"[(Uint8)(size & 0xf)];
		size >>= 4;
		*length = *length - 1;
	}
	return len;
}

static unsigned int
put_fill(Uint8 *dest, unsigned int *length, unsigned int len, char c)
{
	unsigned int i;
	for(i = 0; i < len && *length; i++) {
		*dest++ = c;
		*length = *length - 1;
	}
	return len;
}

static unsigned int
hexdigits(unsigned int size)
{
	int n;
	if (size == 0)
		n = 1;
	else
		for(n = 0; size > 0; n++, size >>= 4);
	return n;
}

static unsigned int
put_stat(Uint8 *dest, unsigned int *length, unsigned int len, unsigned int size, unsigned int err, unsigned int dir)
{
	if(dir)
		return put_fill(dest, length, len, '-');
	else if(err)
		return put_fill(dest, length, len, '!');
	else if(hexdigits(size) <= len)
		return put_size(dest, length, len, size);
	else
		return put_fill(dest, length, len, '?');
}

static unsigned int
put_statfile(Uint8 *dest, unsigned int *length, const char *basename, unsigned int size, unsigned int err, unsigned int dir)
{
	Uint8 *anchor = dest;
	dest += put_stat(dest, length, 4, size, err, dir);
	dest += put_text(dest, length, "\t");
	dest += put_text(dest, length, basename);
	dest += put_text(dest, length, dir ? "/\n" : "\n");
	return dest - anchor;
}

static unsigned int
is_dir_path(const char *p)
{
	const char *end = p;
	while(*end) end++;
	return end > p && end[-1] == '/';
}

static void
file_reset(unsigned int id)
{
	uxn_platform_file_close(id);
	ufs[id].state = IDLE;
}

static unsigned int
file_open(unsigned int id, unsigned int want_write, Uint8 flags)
{
	UxnFile *u = &ufs[id];
	unsigned int size, dir;
	if(want_write) {
		if(u->state == FILE_WRITE || u->state == DIR_WRITE)
			return 1;
		file_reset(id);
		if(is_dir_path(u->filepath)) {
			u->state = uxn_platform_file_stat(u->filepath, &size, &dir) && dir
				? DIR_WRITE : IDLE;
		} else if(uxn_platform_file_make_dirs(u->filepath) &&
			uxn_platform_file_open_write(id, u->filepath, flags & 0x01))
			u->state = FILE_WRITE;
	} else {
		if(u->state == FILE_READ || u->state == DIR_READ)
			return 1;
		if(u->state == READ_END)
			return 0;
		file_reset(id);
		switch(uxn_platform_file_open_read(id, u->filepath)) {
		case UXN_FILE_DIR: u->state = DIR_READ; return 1;
		case UXN_FILE_FILE: u->state = FILE_READ; return 1;
		default: u->state = READ_END; return 0;
		}
	}
	return u->state != IDLE;
}

static unsigned int
file_init(unsigned int id, Uint16 addr)
{
	file_reset(id);
	ufs[id].filepath = (char *)&ram[addr];
	return 0;
}

static unsigned int
file_read(unsigned int id, Uint16 addr, unsigned int len)
{
	Uint8 *dest = &ram[addr];
	unsigned int n, length = len;
	if(ufs[id].filepath == 0)
		return 0;
	if(addr + len > 0x10000)
		length = 0x10000 - addr;
	if(!length || !file_open(id, 0, 0))
		return 0;
	if(ufs[id].state == FILE_READ)
		n = ufs[id].filepath ? uxn_platform_file_read(id, dest, length) : 0;
	else {
		char name[0x100];
		unsigned int size, dir;
		Uint8 *p = dest, *end = dest + length - 1;
		while(p < end && uxn_platform_dir_entry(id, name, sizeof(name), &size, &dir))
			p += put_statfile(p, &length, name, size, 0, dir);
		*p = 0;
		n = p - dest;
	}
	if(n == 0) {
		uxn_platform_file_close(id);
		ufs[id].state = READ_END;
	}
	return n;
}

static unsigned int
file_write(unsigned int id, Uint16 addr, unsigned int len, Uint8 flags)
{
	unsigned int size, dir;
	if(ufs[id].filepath == 0)
		return 0;
	if(addr + len > 0x10000)
		len = 0x10000 - addr;
	if(!file_open(id, 1, flags))
		return 0;
	if(ufs[id].state == FILE_WRITE)
		return ufs[id].filepath ? uxn_platform_file_write(id, &ram[addr], len) : 0;
	return uxn_platform_file_stat(ufs[id].filepath, &size, &dir) && dir;
}

static unsigned int
file_stat(unsigned int id, Uint16 addr, unsigned int len)
{
	unsigned int err, dir = 0, size = 0, length;
	if(ufs[id].filepath == 0)
		return 0;
	if(addr + len > 0x10000)
		len = 0x10000 - addr;
	length = len;
	err = !uxn_platform_file_stat(ufs[id].filepath, &size, &dir);
	return put_stat(&ram[addr], &length, len, err ? 0 : size, err, dir);
}

static unsigned int
file_delete(unsigned int id)
{
	if(ufs[id].filepath == 0)
		return 0;
	return uxn_platform_file_delete(ufs[id].filepath);
}

/* clang-format off */

static void filea_deo_stat(void) { poke2(&dev[0xa2], file_stat(0, peek2(&dev[0xa4]), rL1)); }
static void filea_deo_delete(void) { poke2(&dev[0xa2], file_delete(0)); }
static void filea_deo_name(void) { poke2(&dev[0xa2], file_init(0, peek2(&dev[0xa8]))); }
static void filea_deo_length(void) { rL1 = peek2(&dev[0xaa]); }
static void filea_deo_read(void) { poke2(&dev[0xa2], file_read(0, peek2(&dev[0xac]), rL1)); }
static void filea_deo_write(void) { poke2(&dev[0xa2], file_write(0, peek2(&dev[0xae]), rL1, dev[0xa7])); }
static void fileb_deo_stat(void) { poke2(&dev[0xb2], file_stat(1, peek2(&dev[0xb4]), rL2)); }
static void fileb_deo_delete(void) { poke2(&dev[0xb2], file_delete(1)); }
static void fileb_deo_name(void) { poke2(&dev[0xb2], file_init(1, peek2(&dev[0xb8]))); }
static void fileb_deo_length(void) { rL2 = peek2(&dev[0xba]); }
static void fileb_deo_read(void) { poke2(&dev[0xb2], file_read(1, peek2(&dev[0xbc]), rL2)); }
static void fileb_deo_write(void) { poke2(&dev[0xb2], file_write(1, peek2(&dev[0xbe]), rL2, dev[0xb7])); }

/* clang-format on */

/*
@|Datetime ---------------------------------------------------------- */

static UxnDatetime datetime;

/* clang-format off */

static Uint8 datetime_dei_y(void) {
	uxn_platform_datetime(&datetime);
	dev[0xc1] = (Uint8)datetime.year;
	return datetime.year >> 8; }
static Uint8 datetime_dei_mon(void) { uxn_platform_datetime(&datetime); return datetime.mon; }
static Uint8 datetime_dei_day(void) { uxn_platform_datetime(&datetime); return datetime.day; }
static Uint8 datetime_dei_hou(void) { uxn_platform_datetime(&datetime); return datetime.hou; }
static Uint8 datetime_dei_min(void) { uxn_platform_datetime(&datetime); return datetime.min; }
static Uint8 datetime_dei_sec(void) { uxn_platform_datetime(&datetime); return datetime.sec; }
static Uint8 datetime_dei_wday(void) { uxn_platform_datetime(&datetime); return datetime.wday; }
static Uint8 datetime_dei_yday(void) {
	uxn_platform_datetime(&datetime);
	dev[0xc9] = (Uint8)datetime.yday;
	return datetime.yday >> 8; }
static Uint8 datetime_dei_dst(void) { uxn_platform_datetime(&datetime); return datetime.dst; }

/* clang-format on */

/*
@|Screen ------------------------------------------------------------ */

#define SCREEN_MARGIN 0x8

static int screen_width, screen_height;
static unsigned int screen_layer_stride;
static int rX, rY, rA, rMX, rMY, rMA, rML, rDX, rDY;
static Uint8 *screen_layers, *screen_pixels;

/* clang-format off */

static const Uint8 blend_lut[16][2][4] = {
	{{0, 0, 1, 2}, {0, 0, 4, 8}},
	{{0, 1, 2, 3}, {0, 4, 8, 12}},
	{{0, 2, 3, 1}, {0, 8, 12, 4}},
	{{0, 3, 1, 2}, {0, 12, 4, 8}},
	{{1, 0, 1, 2}, {4, 0, 4, 8}},
	{{1, 1, 2, 3}, {4, 4, 8, 12}},
	{{1, 2, 3, 1}, {4, 8, 12, 4}},
	{{1, 3, 1, 2}, {4, 12, 4, 8}},
	{{2, 0, 1, 2}, {8, 0, 4, 8}},
	{{2, 1, 2, 3}, {8, 4, 8, 12}},
	{{2, 2, 3, 1}, {8, 8, 12, 4}},
	{{2, 3, 1, 2}, {8, 12, 4, 8}},
	{{3, 0, 1, 2}, {12, 0, 4, 8}},
	{{3, 1, 2, 3}, {12, 4, 8, 12}},
	{{3, 2, 3, 1}, {12, 8, 12, 4}},
	{{3, 3, 1, 2}, {12, 12, 4, 8}}};

/* clang-format on */

static void
screen_free_buffers(void)
{
	if(screen_layers) uxn_platform_realloc(screen_layers, 0);
	if(screen_pixels) uxn_platform_realloc(screen_pixels, 0);
	screen_layers = NULL, screen_pixels = NULL;
}

static void
screen_resize(unsigned int width, unsigned int height)
{
	Uint8 *layers = NULL, *pixels = NULL;
	if(width > 1024U) width = 1024U;
	if(height > 1024U) height = 1024U;
	if(width == (unsigned int)screen_width && height == (unsigned int)screen_height)
		return;
	if(!uxn_platform_screen_open(width, height)) {
		poke2(&dev[0x22], (Uint16)screen_width);
		poke2(&dev[0x24], (Uint16)screen_height);
		return;
	}
	if(width && height) {
		unsigned int length = ((width + 0x11) / 2U) * (height + 0x10);
		layers = uxn_platform_realloc(NULL, length);
		if(layers) pixels = uxn_platform_realloc(NULL, (width * height + 3U) / 4U);
		if(!pixels) {
			if(layers) uxn_platform_realloc(layers, 0);
			poke2(&dev[0x22], (Uint16)screen_width);
			poke2(&dev[0x24], (Uint16)screen_height);
			return;
		}
		memset(layers, 0, length);
	}
	screen_free_buffers();
	screen_layers = layers, screen_pixels = pixels;
	screen_width = (int)width;
	screen_layer_stride = (width + 0x11) / 2U;
	poke2(&dev[0x22], (Uint16)screen_width);
	screen_height = (int)height;
	poke2(&dev[0x24], (Uint16)screen_height);
	screen_reqdraw = 1;
}

static void
screen_release(void)
{
	screen_free_buffers();
	screen_width = 0, screen_height = 0;
	uxn_platform_screen_close();
}

static void
system_deo_colorize(void)
{
	Uint8 colors[12];
	unsigned int i;
	for(i = 0; i < 4; i++) {
		colors[i * 3] = (dev[0x8 + i / 2] >> (i % 2 ? 0 : 4)) & 0xf;
		colors[i * 3 + 1] = (dev[0xa + i / 2] >> (i % 2 ? 0 : 4)) & 0xf;
		colors[i * 3 + 2] = (dev[0xc + i / 2] >> (i % 2 ? 0 : 4)) & 0xf;
	}
	uxn_platform_screen_palette(colors);
	screen_reqdraw = 1;
}

static inline Uint8
screen_shade(Uint8 layers)
{
	return layers >> 2 ? layers >> 2 : layers & 3;
}

static inline Uint8
screen_shades(Uint8 layers)
{
	return screen_shade(layers & 0xf) | (screen_shade(layers >> 4) << 2);
}

static void
screen_redraw(void)
{
	if(!screen_pixels || !screen_layers) return;
	if(screen_width % 4 == 0) {
		const unsigned int stride = (unsigned int)screen_width / 4U;
		for(int y = 0; y < screen_height; y++) {
			const Uint8 *src = screen_layers + (y + SCREEN_MARGIN) * screen_layer_stride + SCREEN_MARGIN / 2;
			Uint8 *dst = screen_pixels + y * stride;
			for(unsigned int x = 0; x < stride; x++, src += 2)
				dst[x] = screen_shades(src[0]) | (screen_shades(src[1]) << 4);
		}
	} else {
		unsigned int pixel = 0;
		memset(screen_pixels, 0, ((unsigned int)screen_width * screen_height + 3U) / 4U);
		for(int y = 0; y < screen_height; y++) {
			const Uint8 *src = screen_layers + (y + SCREEN_MARGIN) * screen_layer_stride + SCREEN_MARGIN / 2;
			for(int x = 0; x < screen_width; x++, pixel++) {
				Uint8 layers = (src[x / 2] >> ((x & 1) * 4)) & 0xf;
				screen_pixels[pixel / 4] |= screen_shade(layers) << ((pixel & 3U) * 2U);
			}
		}
	}
	uxn_platform_screen_present(screen_pixels, screen_width, screen_height);
	screen_reqdraw = 0;
}

/* Each nibble holds two background bits and two foreground bits. */
static inline unsigned int
screen_merge(Uint8 *dest, Uint8 mask, Uint8 color)
{
	Uint8 before = *dest, after = (before & mask) | color;
	*dest = after;
	return before != after;
}

static inline unsigned int
screen_put(Uint8 *row, unsigned int x, Uint8 mask, Uint8 color)
{
	unsigned int shift = (x & 1U) * 4U;
	return screen_merge(&row[x / 2U], (Uint8)~((0xfU ^ mask) << shift), color << shift);
}

static unsigned int
screen_fill_row(Uint8 *row, unsigned int start, unsigned int end, Uint8 mask, Uint8 color)
{
	unsigned int changed = 0;
	if(start >= end) return 0;
	if(start & 1U) changed |= screen_put(row, start++, mask, color);
	for(; start + 1U < end; start += 2U)
		changed |= screen_merge(&row[start / 2U], mask | (mask << 4), color | (color << 4));
	if(start < end) changed |= screen_put(row, start, mask, color);
	return changed;
}

static void
screen_deo_pixel(void)
{
	const int ctrl = dev[0x2e];
	const int hi = ctrl & 0x40;
	const int x = rX < 0 ? 0 : rX, y = rY < 0 ? 0 : rY;
	const Uint8 mask = hi ? 0x3 : 0xc;
	const Uint8 color = hi ? (Uint8)((ctrl & 0x3) << 2) : (Uint8)(ctrl & 0x3);
	if(!screen_layers || x >= screen_width || y >= screen_height) return;
	if(ctrl & 0x80) {
		int x1 = (ctrl & 0x10) ? 0 : x;
		int x2 = (ctrl & 0x10) ? x : screen_width;
		int y1 = (ctrl & 0x20) ? 0 : y;
		int y2 = (ctrl & 0x20) ? y : screen_height;
		for(int line = y1; line < y2; line++)
			screen_reqdraw |= screen_fill_row(screen_layers + (line + SCREEN_MARGIN) * screen_layer_stride,
				x1 + SCREEN_MARGIN, x2 + SCREEN_MARGIN, mask, color);
	} else {
		screen_reqdraw |= screen_put(screen_layers + (y + SCREEN_MARGIN) * screen_layer_stride,
			x + SCREEN_MARGIN, mask, color);
		if(rMX) rX += ctrl & 0x10 ? -1 : 1;
		if(rMY) rY += ctrl & 0x20 ? -1 : 1;
	}
}

static void
screen_deo_sprite(void)
{
	const int ctrl = dev[0x2f];
	const int flipx = ctrl & 0x10, flipy = ctrl & 0x20;
	const int dx = flipx ? -rDY : rDY, dy = flipy ? -rDX : rDX;
	const int row_start = flipx ? 0 : 7, row_delta = flipx ? 1 : -1;
	const int col_start = flipy ? 7 : 0, col_delta = flipy ? -1 : 1;
	const int layer = ctrl & 0x40, layer_mask = layer ? 0x3 : 0xc;
	const int is_2bpp = ctrl >> 7;
	const int addr_incr = rMA << is_2bpp;
	const int blend = ctrl & 0xf;
	const Uint8 opaque = blend % 5;
	const Uint8 *table = blend_lut[blend][layer >> 6];
	int x = rX, y = rY;
	if(!screen_layers) return;
	for(int i = 0; i <= rML; i++, x += dx, y += dy, rA = (rA + addr_incr) & 0xffff) {
		if(x < -SCREEN_MARGIN || y < -SCREEN_MARGIN || x > screen_width || y > screen_height) continue;
		Uint8 *dest = screen_layers + (y + SCREEN_MARGIN) * screen_layer_stride;
		for(int j = 0, col = col_start; j < 8; j++, dest += screen_layer_stride, col += col_delta) {
			const int ch1 = ram[(Uint16)(rA + col)];
			const int ch2 = is_2bpp ? ram[(Uint16)(rA + col + 8)] << 1 : 0;
			for(int k = 0, row = row_start; k < 8; k++, row += row_delta) {
				const int color = ((ch1 >> row) & 1) | ((ch2 >> row) & 2);
				if(opaque || color)
					screen_reqdraw |= screen_put(dest, x + SCREEN_MARGIN + k, layer_mask, table[color]);
			}
		}
	}
	if(rMX) rX += flipx ? -rDX : rDX;
	if(rMY) rY += flipy ? -rDY : rDY;
}

/* clang-format off */

static Uint8 screen_dei_width(void) { dev[0x23] = (Uint8)screen_width; return screen_width >> 8; }
static Uint8 screen_dei_height(void) { dev[0x25] = (Uint8)screen_height; return screen_height >> 8; }
static Uint8 screen_dei_rx(void) { dev[0x29] = (Uint8)rX; return rX >> 8; }
static Uint8 screen_dei_ry(void) { dev[0x2b] = (Uint8)rY; return rY >> 8; }
static Uint8 screen_dei_ra(void) { dev[0x2d] = (Uint8)rA; return rA >> 8; }
static void screen_deo_vector(void) { screen_vector = peek2(&dev[0x20]); }
static void screen_deo_width(void) { screen_resize(peek2(&dev[0x22]) & 0xfff, screen_height & 0xfff); }
static void screen_deo_height(void) { screen_resize(screen_width & 0xfff, peek2(&dev[0x24]) & 0xfff); }
static void screen_deo_auto(void) { rMX = dev[0x26] & 0x1, rMY = dev[0x26] & 0x2, rMA = (dev[0x26] & 0x4) << 1, rML = dev[0x26] >> 4, rDX = rMX << 3, rDY = rMY << 2; }
static void screen_deo_x(void) { rX = (Sint16)peek2(&dev[0x28]); }
static void screen_deo_y(void) { rY = (Sint16)peek2(&dev[0x2a]); }
static void screen_deo_addr(void) { rA = peek2(&dev[0x2c]); }

/* clang-format on */

/*
@|Controller / Mouse ------------------------------------------------ */

/* Standard Varvara Controller masks. */
#define CONTROLLER_A 0x01
#define CONTROLLER_B 0x02
#define CONTROLLER_SELECT 0x04
#define CONTROLLER_START 0x08
#define CONTROLLER_UP 0x10
#define CONTROLLER_DOWN 0x20
#define CONTROLLER_LEFT 0x40
#define CONTROLLER_RIGHT 0x80

static void
uxn_cli_buttons(Uint8 buttons)
{
	if(dev[0x82] == buttons) return;
	dev[0x82] = buttons;
	if(controller_vector && !dev[0x0f])
		uxn_eval(controller_vector);
}

static void
uxn_cli_button(Uint8 mask, unsigned int down)
{
	uxn_cli_buttons(down ? dev[0x82] | mask : dev[0x82] & (Uint8)~mask);
}

/* A character key with modifier bits (Ctrl 0x01, Alt 0x02, Shift 0x04,
 * Home 0x08); the key port clears after the vector, per the spec. */
static void
uxn_cli_key(Uint8 key, Uint8 mods)
{
	dev[0x82] = (dev[0x82] & 0xf0) | (mods & 0x0f);
	dev[0x83] = key;
	if(controller_vector && !dev[0x0f])
		uxn_eval(controller_vector);
	dev[0x83] = 0;
}

static void
uxn_cli_mouse(int x, int y, unsigned int buttons)
{
	dev[0x92] = (Uint8)(x >> 8), dev[0x93] = (Uint8)x;
	dev[0x94] = (Uint8)(y >> 8), dev[0x95] = (Uint8)y;
	dev[0x96] = (Uint8)(buttons & 0x7);
	if(mouse_vector && !dev[0x0f])
		uxn_eval(mouse_vector);
}

/* Runs one screen frame: evaluates the Screen vector, then redraws and
 * presents when the ROM drew. Call from the module frame loop. */
static void
uxn_cli_frame(void)
{
	if(screen_vector && !dev[0x0f])
		uxn_eval(screen_vector);
	if(screen_reqdraw)
		screen_redraw();
}

/*
@|Core -------------------------------------------------------------- */

static const dei_handler dei_handlers[256] = {
	[0x04] = system_dei_wst,
	[0x05] = system_dei_rst,
	[0x22] = screen_dei_width,
	[0x24] = screen_dei_height,
	[0x28] = screen_dei_rx,
	[0x2a] = screen_dei_ry,
	[0x2c] = screen_dei_ra,
	[0xc0] = datetime_dei_y,
	[0xc2] = datetime_dei_mon,
	[0xc3] = datetime_dei_day,
	[0xc4] = datetime_dei_hou,
	[0xc5] = datetime_dei_min,
	[0xc6] = datetime_dei_sec,
	[0xc7] = datetime_dei_wday,
	[0xc8] = datetime_dei_yday,
	[0xca] = datetime_dei_dst,
};

static const deo_handler deo_handlers[256] = {
	[0x03] = system_deo_expansion,
	[0x04] = system_deo_wst,
	[0x05] = system_deo_rst,
	[0x08] = system_deo_colorize,
	[0x09] = system_deo_colorize,
	[0x0a] = system_deo_colorize,
	[0x0b] = system_deo_colorize,
	[0x0c] = system_deo_colorize,
	[0x0d] = system_deo_colorize,
	[0x0e] = system_deo_print,
	[0x11] = console_deo_vector,
	[0x18] = console_deo_stdout,
	[0x19] = console_deo_stderr,
	[0x1a] = console_deo_debug1,
	[0x1b] = console_deo_debug2,
	[0x21] = screen_deo_vector,
	[0x22] = screen_deo_width,
	[0x23] = screen_deo_width,
	[0x24] = screen_deo_height,
	[0x25] = screen_deo_height,
	[0x26] = screen_deo_auto,
	[0x28] = screen_deo_x,
	[0x29] = screen_deo_x,
	[0x2a] = screen_deo_y,
	[0x2b] = screen_deo_y,
	[0x2c] = screen_deo_addr,
	[0x2d] = screen_deo_addr,
	[0x2e] = screen_deo_pixel,
	[0x2f] = screen_deo_sprite,
	[0x81] = console_deo_controller_vector,
	[0x91] = console_deo_mouse_vector,
	[0xa5] = filea_deo_stat,
	[0xa6] = filea_deo_delete,
	[0xa9] = filea_deo_name,
	[0xab] = filea_deo_length,
	[0xad] = filea_deo_read,
	[0xaf] = filea_deo_write,
	[0xb5] = fileb_deo_stat,
	[0xb6] = fileb_deo_delete,
	[0xb9] = fileb_deo_name,
	[0xbb] = fileb_deo_length,
	[0xbd] = fileb_deo_read,
	[0xbf] = fileb_deo_write};

static inline Uint8
emu_dei(const Uint8 port)
{
	dei_handler h = dei_handlers[port];
	return h ? h() : dev[port];
}

static inline void
emu_deo(const Uint8 port, const Uint8 value)
{
	deo_handler h = deo_handlers[port];
	dev[port] = value;
	if(h) h();
}

/* clang-format off */

/*
@|Uxn --------------------------------------------------------------- */

#define Lb(o)       stk[r][(Uint8)(_ptr[r]-o)]
#define Lx(m,o,o2)  m ? Lb(o2) << 8 | Lb(o2+1) : Lb(o)
#define Pb(s,v)     stk[s][_ptr[s]++] = v;
#define Px(m,s,v)   if(m) {const int t=(v);Pb(s,t>>8) Pb(s,t)} else Pb(s,v)
#define Lda(m,u,o)  Pb(r,_ram[o]) if(m) Pb(r,_ram[(u)(o+1)])
#define Sta(u,o,v)  if(d) _ram[o]=v>>8, _ram[(u)(o+1)]=v; else _ram[o]=v;
#define MUTE        (void)x;(void)y;(void)z;(void)r;(void)d;

#define OP(opc,X,Y,Z,k1,k2,P) \
	case opc|0x00: { const int d=0,r=0,x=X,y=Y,z=Z; _ptr[r]-=d?k2:k1; P MUTE } break; \
	case opc|0x20: { const int d=1,r=0,x=X,y=Y,z=Z; _ptr[r]-=d?k2:k1; P MUTE } break; \
	case opc|0x40: { const int d=0,r=1,x=X,y=Y,z=Z; _ptr[r]-=d?k2:k1; P MUTE } break; \
	case opc|0x60: { const int d=1,r=1,x=X,y=Y,z=Z; _ptr[r]-=d?k2:k1; P MUTE } break; \
	case opc|0x80: { const int d=0,r=0,x=X,y=Y,z=Z; P MUTE } break; \
	case opc|0xa0: { const int d=1,r=0,x=X,y=Y,z=Z; P MUTE } break; \
	case opc|0xc0: { const int d=0,r=1,x=X,y=Y,z=Z; P MUTE } break; \
	case opc|0xe0: { const int d=1,r=1,x=X,y=Y,z=Z; P MUTE } break;

static unsigned int
uxn_eval(Uint16 vector)
{
	Uint16 pc = vector;
	Uint8 *const _ram = ram, _ptr[2] = {ptr[0], ptr[1]};
	unsigned int instructions = 0;
	for(;;) {
	if((instructions++ & 0xfffU) == 0 && !uxn_platform_eval_continue()) {
		ptr[0] = _ptr[0], ptr[1] = _ptr[1];
		return 0;
	}
	switch(_ram[pc++]) {
	/* BRK */ case 0x00: ptr[0] = _ptr[0], ptr[1] = _ptr[1]; return 1;
	/* JCI */ case 0x20: { const Uint16 a=_ram[pc]<<8|_ram[(Uint16)(pc+1)]; pc+=2; if(stk[0][--_ptr[0]]) pc+=a; } break;
	/* JMI */ case 0x40: { const Uint16 a=_ram[pc]<<8|_ram[(Uint16)(pc+1)]; pc+=2+a; } break;
	/* JSI */ case 0x60: { const Uint16 a=_ram[pc]<<8|_ram[(Uint16)(pc+1)]; pc+=2; Px(1,1,pc); pc+=a; } break;
	/* LIT */ case 0x80: { const Uint8 r=0; Lda(0,Uint16,pc); pc+=1; } break;
	/* LI2 */ case 0xa0: { const Uint8 r=0; Lda(1,Uint16,pc); pc+=2; } break;
	/* LIr */ case 0xc0: { const Uint8 r=1; Lda(0,Uint16,pc); pc+=1; } break;
	/* L2r */ case 0xe0: { const Uint8 r=1; Lda(1,Uint16,pc); pc+=2; } break;
	/* INC */ OP(0x01, Lx(d,1,2), 0,         0,1,2, Px(d,r,x+1))
	/* POP */ OP(0x02, 0,         0,         0,1,2, {})
	/* NIP */ OP(0x03, Lx(d,1,2), 0,         0,2,4, Px(d,r,x))
	/* SWP */ OP(0x04, Lx(d,1,2), Lx(d,2,4), 0,2,4, Px(d,r,x) Px(d,r,y))
	/* ROT */ OP(0x05, Lx(d,1,2), Lx(d,2,4), Lx(d,3,6),3,6, Px(d,r,y) Px(d,r,x) Px(d,r,z))
	/* DUP */ OP(0x06, Lx(d,1,2), 0,         0,1,2, Px(d,r,x) Px(d,r,x))
	/* OVR */ OP(0x07, Lx(d,1,2), Lx(d,2,4), 0,2,4, Px(d,r,y) Px(d,r,x) Px(d,r,y))
	/* EQU */ OP(0x08, Lx(d,1,2), Lx(d,2,4), 0,2,4, Pb(r,x==y))
	/* NEQ */ OP(0x09, Lx(d,1,2), Lx(d,2,4), 0,2,4, Pb(r,y!=x))
	/* GTH */ OP(0x0a, Lx(d,1,2), Lx(d,2,4), 0,2,4, Pb(r,y>x))
	/* LTH */ OP(0x0b, Lx(d,1,2), Lx(d,2,4), 0,2,4, Pb(r,y<x))
	/* JMP */ OP(0x0c, Lx(d,1,2), 0,         0,1,2, pc=d?x:pc+(Sint8)x;)
	/* JCN */ OP(0x0d, Lx(d,1,2), Lb((d+2)), 0,2,3, if(y) pc=d?x:pc+(Sint8)x;)
	/* JSR */ OP(0x0e, Lx(d,1,2), 0,         0,1,2, Px(1,!r,pc) pc=d?x:pc+(Sint8)x;)
	/* STH */ OP(0x0f, Lx(d,1,2), 0,         0,1,2, Px(d,!r,x))
	/* LDZ */ OP(0x10, Lx(0,1,1), 0,         0,1,1, Lda(d,Uint8,x))
	/* STZ */ OP(0x11, Lx(0,1,1), Lx(d,2,3), 0,2,3, Sta(Uint8,x,y))
	/* LDR */ OP(0x12, Lx(0,1,1), 0,         0,1,1, Uint16 t=pc+(Sint8)x; Lda(d,Uint16,t))
	/* STR */ OP(0x13, Lx(0,1,1), Lx(d,2,3), 0,2,3, Uint16 t=pc+(Sint8)x; Sta(Uint16,t,y))
	/* LDA */ OP(0x14, Lx(1,2,2), 0,         0,2,2, Lda(d,Uint16,x))
	/* STA */ OP(0x15, Lx(1,2,2), Lx(d,3,4), 0,3,4, Sta(Uint16,x,y))
	/* DEI */ OP(0x16, Lx(0,1,1), 0,         0,1,1, Pb(r,emu_dei(x)) if(d) Pb(r,dev[(x+d)&0xff]))
	/* DEO */ OP(0x17, Lx(0,1,1), Lx(d,2,3), 0,2,3, if(d) dev[x]=y>>8; emu_deo(x+d,y);)
	/* ADD */ OP(0x18, Lx(d,1,2), Lx(d,2,4), 0,2,4, Px(d,r,y+x))
	/* SUB */ OP(0x19, Lx(d,1,2), Lx(d,2,4), 0,2,4, Px(d,r,y-x))
	/* MUL */ OP(0x1a, Lx(d,1,2), Lx(d,2,4), 0,2,4, Px(d,r,y*x))
	/* DIV */ OP(0x1b, Lx(d,1,2), Lx(d,2,4), 0,2,4, Px(d,r,x?y/x:0))
	/* AND */ OP(0x1c, Lx(d,1,2), Lx(d,2,4), 0,2,4, Px(d,r,y&x))
	/* ORA */ OP(0x1d, Lx(d,1,2), Lx(d,2,4), 0,2,4, Px(d,r,y|x))
	/* EOR */ OP(0x1e, Lx(d,1,2), Lx(d,2,4), 0,2,4, Px(d,r,y^x))
	/* SFT */ OP(0x1f, Lx(0,1,1), Lx(d,2,3), 0,2,3, Px(d,r,(y>>(x&0xf))<<(x>>4)))
	}
	}
	return 0;
}

/* clang-format on */

/* Feeds argv through the Console vector with upstream's ARG/EOA/END framing. */
static void
uxn_cli_args(int argc, char **argv)
{
	for(int i = 0; i < argc && !dev[0x0f]; i++) {
		char *p = argv[i];
		int c;
		while(!dev[0x0f] && (c = *p++))
			console_input(c, CONSOLE_ARG);
		console_input('\n', i == argc - 1 ? CONSOLE_END : CONSOLE_EOA);
	}
}
