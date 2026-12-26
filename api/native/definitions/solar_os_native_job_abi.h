#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SOLAR_OS_NATIVE_JOB_LIFECYCLE_ABI 1U

typedef struct {
    uint32_t abi_version;
    uint32_t struct_size;
    const char *id;
    const char *summary;
    uint32_t tick_interval_ms;
    uint32_t tick_deadline_ms;
    int (*start)(int argc, char **argv);
    void (*stop)(void);
    bool (*tick)(uint32_t now_ms);
} solar_os_native_job_descriptor_v1_t;

/* Pass &base with base.struct_size set to sizeof(this descriptor) to give
 * the job a public name independent of the installed artifact ID. The
 * scheduler owns a copy of the name and rejects duplicate job names. */
typedef struct {
    solar_os_native_job_descriptor_v1_t base;
    const char *name;
} solar_os_native_named_job_descriptor_v1_t;

/* Optional status output. The writer and user are valid only for the
 * duration of the detail callback. */
typedef int (*solar_os_native_job_write_fn)(const char *text, size_t size, void *user);
typedef struct {
    solar_os_native_named_job_descriptor_v1_t named;
    void (*detail)(solar_os_native_job_write_fn write, void *user);
} solar_os_native_detailed_job_descriptor_v1_t;

/* Optional start options that take a secret, such as "--password --pin".
 * Names are separated by spaces and the scheduler owns a copy. The shell hides
 * the value after each option, or after "option=", from its command history.
 * NULL declares no secrets; firmware without this descriptor ignores it. */
#define SOLAR_OS_NATIVE_JOB_SECRET_OPTIONS_MAX 96U
typedef struct {
    solar_os_native_detailed_job_descriptor_v1_t detailed;
    const char *secret_options;
} solar_os_native_secret_job_descriptor_v1_t;

typedef struct {
    uint32_t abi_version;
    uint32_t struct_size;
    const char *target;
    const char *firmware_version;
    int (*register_job)(const solar_os_native_job_descriptor_v1_t *descriptor);
    const void *(*get_service)(const char *name, uint32_t abi_version,
                               uint32_t minimum_struct_size);
} solar_os_native_job_host_api_v1_t;

const solar_os_native_job_host_api_v1_t *solar_os_native_job_host_v1(void);

#ifdef __cplusplus
}
#endif
