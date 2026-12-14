#pragma once

/* compat.h for C and C++ alike: glibc before 2.38 has no strlcpy, which
 * host_platform.c then supplies. From 2.38 on <string.h> declares it, and
 * a second declaration here would not match its noexcept in C++. */

#include <stddef.h>
#include <string.h>

#if !defined(__GLIBC__) || !__GLIBC_PREREQ(2, 38)
#ifdef __cplusplus
extern "C" {
#endif

size_t strlcpy(char *dst, const char *src, size_t size);

#ifdef __cplusplus
}
#endif
#endif
