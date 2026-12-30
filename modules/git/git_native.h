#pragma once

#include "solar_os_native_client.h"
#include "solar_os_native_memory_status_abi.h"

typedef struct {
    const solar_os_native_host_api_v1_t *host;
    const solar_os_native_foreground_api_v1_t *foreground;
    const solar_os_native_memory_api_v1_t *memory;
    const solar_os_native_libc_api_v1_t *libc;
    const solar_os_native_fs_api_v1_t *fs;
    const solar_os_native_file_io_api_v1_t *files;
    const solar_os_native_clock_api_v1_t *clock;
    const solar_os_native_crypto_api_v1_t *crypto;
    const solar_os_native_net_api_v1_t *net;
    const solar_os_native_ssh_exec_api_v1_t *ssh;
    char cwd[512];
} solar_os_git_native_t;

extern solar_os_git_native_t solar_os_git_native;
void *solar_os_memory_alloc(size_t bytes, solar_os_memory_class_t memory_class, const char *tag);
void *solar_os_memory_calloc(size_t count, size_t bytes, solar_os_memory_class_t memory_class, const char *tag);
void *solar_os_memory_realloc(void *ptr, size_t bytes, solar_os_memory_class_t memory_class, const char *tag);
void solar_os_memory_free(void *ptr);
int solar_os_git_native_getentropy(void *data, size_t length);
int solar_os_git_native_errno(int result);
