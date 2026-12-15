/* Host unit test for the uxn module's guest workspace containment policy
 * (modules/uxn/main/uxn_workspace.h). Exercises the boundary rule that
 * guards the Varvara File device: guests may reach the workspace itself
 * and anything under it, never siblings or parents. */
#include <assert.h>
#include <stddef.h>
#include <string.h>

#include "uxn_workspace.h"

/* Lexical normalizer mirroring solar_os_storage_normalize_path: collapses
 * duplicate slashes, resolves "." and ".." segments, keeps the root slash. */
static int
normalize_path(const char *path, char *out, size_t capacity)
{
	size_t used = 0;
	size_t depth = 0;
	const char *p = path;
	if(!path || !path[0] || path[0] != '/') return -1;
	out[used++] = '/';
	while(*p) {
		const char *start;
		size_t length;
		while(*p == '/') p++;
		if(!*p) break;
		start = p;
		while(*p && *p != '/') p++;
		length = (size_t)(p - start);
		if(length == 1 && start[0] == '.') continue;
		if(length == 2 && start[0] == '.' && start[1] == '.') {
			if(!depth) return -1;
			while(used > 1 && out[used - 1] != '/') used--;
			if(used > 1) used--;
			depth--;
			continue;
		}
		if(used + length + 2 > capacity) return -1;
		if(depth) out[used++] = '/';
		memcpy(out + used, start, length);
		used += length;
		depth++;
	}
	out[used] = 0;
	return 0;
}

int
main(void)
{
	/* No workspace jails everything, even the workspace-less root itself. */
	assert(!uxn_workspace_contains("", "/sdcard", normalize_path));
	assert(!uxn_workspace_contains("", "/", normalize_path));

	/* The workspace itself and its subtree are reachable. */
	assert(uxn_workspace_contains("/sdcard", "/sdcard", normalize_path));
	assert(uxn_workspace_contains("/sdcard", "/sdcard/roms/nx.rom", normalize_path));
	assert(uxn_workspace_contains("/sdcard/roms", "/sdcard/roms/nx.rom", normalize_path));

	/* The filesystem root carries its own separator and contains every
	 * absolute path. */
	assert(uxn_workspace_contains("/", "/", normalize_path));
	assert(uxn_workspace_contains("/", "/foo.txt", normalize_path));
	assert(uxn_workspace_contains("/", "/system/config", normalize_path));

	/* Sibling prefixes must not match. */
	assert(!uxn_workspace_contains("/sdcard", "/sdcard-other", normalize_path));
	assert(!uxn_workspace_contains("/sdcard/roms", "/sdcard/roms2/x", normalize_path));

	/* Parents and traversal escapes stay outside. */
	assert(!uxn_workspace_contains("/sdcard/roms", "/sdcard", normalize_path));
	assert(!uxn_workspace_contains("/sdcard/roms", "/system/config", normalize_path));
	assert(!uxn_workspace_contains("/sdcard/roms", "/sdcard/roms/../secret", normalize_path));

	/* Non-absolute paths and normalization failures are refused. */
	assert(!uxn_workspace_contains("/sdcard", "roms/nx.rom", normalize_path));
	assert(!uxn_workspace_contains("/sdcard", "/sdcard/../../..", normalize_path));
	assert(!uxn_workspace_contains(NULL, "/sdcard", normalize_path));
	assert(!uxn_workspace_contains("/sdcard", NULL, normalize_path));
	assert(!uxn_workspace_contains("/sdcard", "/sdcard/x", NULL));
	return 0;
}
