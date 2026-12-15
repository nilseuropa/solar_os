/* Guest path containment for the Uxn File device. A pure header so the
 * containment policy is unit-testable on the host; the module passes its
 * fs service normalizer, host tests pass a lexical one. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#ifndef UXN_WORKSPACE_PATH_MAX
#define UXN_WORKSPACE_PATH_MAX 160
#endif

/* True when `path` (absolute, lexically normalized by `normalize`) is the
 * workspace `root` itself or lives underneath it. An empty root jails
 * everything: without a known workspace no guest path is allowed. The
 * boundary test requires the character after the shared prefix to be the
 * end of the path or a separator, so /sdcard never contains /sdcard-other. */
/* Local bounded prefix compare with strncmp semantics; strncmp is
 * outside the component import set. */
static int
uxn_workspace_prefix_cmp(const char *path, const char *prefix, size_t length)
{
	size_t i;
	for(i = 0; i < length; i++) {
		if(path[i] != prefix[i])
			return (unsigned char)path[i] < (unsigned char)prefix[i] ? -1 : 1;
		if(!path[i]) return 0;
	}
	return 0;
}

static bool
uxn_workspace_contains(const char *root, const char *path,
	int (*normalize)(const char *path, char *out, size_t capacity))
{
	char normalized_root[UXN_WORKSPACE_PATH_MAX + 1];
	char normalized[UXN_WORKSPACE_PATH_MAX + 1];
	size_t length;
	if(!root || !path || !normalize) return false;
	if(!root[0]) return false;
	if(normalize(root, normalized_root, sizeof(normalized_root)) != 0)
		return false;
	if(normalize(path, normalized, sizeof(normalized)) != 0) return false;
	if(!normalized_root[0]) return false;
	length = strlen(normalized_root);
	if(uxn_workspace_prefix_cmp(normalized, normalized_root, length) != 0)
		return false;
	/* A root that carries its own separator (the filesystem root "/")
	 * already bounds the match: the next character begins an entry that
	 * lives under the root, so only the prefix needs to agree. */
	if(length > 0 && normalized_root[length - 1] == '/')
		return true;
	return normalized[length] == 0 || normalized[length] == '/';
}
