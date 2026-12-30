/* Exercise the actual built-in job lifecycle and native service gate. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "solar_os_app_registry.h"
#include "solar_os_memory.h"
#include "solar_os_native_fs_abi.h"
#include "solar_os_native_plumb.h"
#include "solar_os_native_plumb_abi.h"
#include "solar_os_native_sessions_abi.h"
#include "solar_os_plumb_service.h"
#include "solar_os_shell_io.h"

static unsigned allocations, launches, config_reads;
static bool invalid_config, target_busy;
static solar_os_context_t caller;
static solar_os_shell_io_t port_io = {.kind = SOLAR_OS_SHELL_IO_KIND_PORT};
static const solar_os_app_t edit_app = {.name = "edit"};
static const solar_os_app_t less_app = {.name = "less"};
static const solar_os_app_registry_entry_t edit_entry = {
    .name = "edit", .app = &edit_app, .capabilities = SOLAR_OS_APP_CAP_PORT,
};
static const solar_os_app_registry_entry_t less_entry = {
    .name = "less", .app = &less_app, .capabilities = SOLAR_OS_APP_CAP_PORT,
};
static char last_target[16];

void *solar_os_memory_alloc(size_t size, solar_os_memory_class_t memory_class, const char *tag)
{
    (void)memory_class; (void)tag;
    void *result = malloc(size);
    if (result) allocations++;
    return result;
}
void *solar_os_memory_calloc(size_t count, size_t size, solar_os_memory_class_t memory_class, const char *tag)
{
    void *result = solar_os_memory_alloc(count * size, memory_class, tag);
    if (result) memset(result, 0, count * size);
    return result;
}
void solar_os_memory_free(void *memory)
{
    if (memory) { assert(allocations); allocations--; free(memory); }
}
esp_err_t solar_os_sessions_run_on_owner(esp_err_t (*operation)(void *), void *context)
{ return operation(context); }
solar_os_context_t *solar_os_application_context(void) { return &caller; }
solar_os_shell_io_t *solar_os_context_shell_io(solar_os_context_t *ctx)
{ assert(ctx == &caller); return &port_io; }
solar_os_shell_io_kind_t solar_os_shell_io_kind(const solar_os_shell_io_t *io)
{ return io ? io->kind : SOLAR_OS_SHELL_IO_KIND_NONE; }
esp_err_t solar_os_shell_io_printf(solar_os_shell_io_t *io, const char *format, ...)
{ (void)io; (void)format; return ESP_OK; }

const solar_os_app_registry_entry_t *solar_os_app_registry_find(const char *name)
{
    if (!strcmp(name, "edit")) return &edit_entry;
    if (!strcmp(name, "less")) return &less_entry;
    return NULL;
}
bool solar_os_app_registry_owner(const solar_os_app_t *app, char *owner, size_t capacity)
{ (void)app; (void)owner; (void)capacity; return target_busy; }
esp_err_t solar_os_app_registry_request_launch(solar_os_context_t *ctx, const char *name,
    size_t count, const char *const args[])
{
    assert(ctx == &caller && count == 1 && !strcmp(args[0], "/host/notes.txt"));
    snprintf(last_target, sizeof(last_target), "%s", name);
    launches++;
    return ESP_OK;
}
esp_err_t solar_os_sessions_get_display_focus(char *name, size_t capacity)
{ (void)name; (void)capacity; assert(0 && "port-capable app should launch in the port session"); return ESP_FAIL; }

static const solar_os_native_fs_api_v1_t fs = {.abi_version = 1, .struct_size = sizeof(fs)};
static const solar_os_native_sessions_api_v1_t sessions = {.abi_version = 1, .struct_size = sizeof(sessions)};
const void *solar_os_native_fs_get_service(const char *name, uint32_t abi, uint32_t minimum)
{ assert(!strcmp(name, "fs") && abi == 1 && minimum <= sizeof(fs)); return &fs; }
const void *solar_os_native_sessions_get_service(const char *name, uint32_t abi, uint32_t minimum)
{ assert(!strcmp(name, "sessions") && abi == 1 && minimum <= sizeof(sessions)); return &sessions; }
esp_err_t solar_os_storage_write_file_staged(const char *path, const void *data, size_t length)
{ (void)path; (void)data; (void)length; assert(0 && "unexpected staged file"); return ESP_FAIL; }
esp_err_t solar_os_storage_default_path(const char *relative, char *path, size_t capacity)
{ (void)relative; (void)path; (void)capacity; assert(0 && "unexpected ROM search"); return ESP_FAIL; }
esp_err_t solar_os_shell_resolve_path(solar_os_context_t *ctx, const char *arg, char *path, size_t capacity)
{
    assert(ctx == &caller && !strcmp(arg, "plumb.conf"));
    snprintf(path, capacity, "/host/%s", arg);
    return ESP_OK;
}
esp_err_t solar_os_storage_read_file(const char *path, void *buffer, size_t capacity, size_t *length)
{
    assert(!strcmp(path, "/host/plumb.conf"));
    const char *config = invalid_config ? "key broken\n" : "key ctrl+g\next .txt less\n";
    *length = strlen(config);
    assert(*length <= capacity);
    memcpy(buffer, config, *length);
    config_reads++;
    return ESP_OK;
}

static const solar_os_native_plumb_api_v1_t *service(void)
{
    return solar_os_native_plumb_get_service(SOLAR_OS_NATIVE_PLUMB_SERVICE,
        SOLAR_OS_NATIVE_PLUMB_ABI, sizeof(solar_os_native_plumb_api_v1_t));
}

int main(void)
{
    const solar_os_job_t *job = &solar_os_plumb_job;
    assert(job->kind == SOLAR_OS_JOB_KIND_BACKGROUND && !job->worker_stack_bytes && !job->event);
    char *defaults[] = {"plumb"};
    char *custom[] = {"plumb", "--config", "plumb.conf"};
    solar_os_native_plumb_request_v1_t request = {.path = "/host/notes.txt", .focus = true};
    solar_os_native_plumb_result_v1_t result;

    assert(!service() && !solar_os_plumb_service_key(0x10) && !allocations);
    assert(job->start(&caller, 1, defaults) == ESP_OK);
    assert(service() && solar_os_plumb_service_key(0x10) && allocations == 1 && !config_reads);
    assert(!solar_os_plumb_service_take_open("edit") && allocations == 1);
    const solar_os_native_plumb_api_v1_t *cached = service();
    assert(cached->dispatch(&request, &result) == SOLAR_OS_NATIVE_OK);
    assert(!strcmp(result.target, "edit") && !strcmp(last_target, "edit") && launches == 1 && allocations == 1);
    target_busy = true;
    assert(cached->dispatch(&request, &result) == SOLAR_OS_NATIVE_ERROR_BUSY);
    assert(launches == 1 && allocations == 1);
    target_busy = false;
    job->stop(&caller);
    assert(!service() && !solar_os_plumb_service_key(0x10) && !allocations);
    assert(cached->dispatch(&request, &result) == SOLAR_OS_NATIVE_ERROR_INVALID_STATE && !allocations);

    invalid_config = true;
    assert(job->start(&caller, 3, custom) == ESP_ERR_INVALID_ARG);
    assert(!service() && !allocations && config_reads == 1);
    invalid_config = false;
    assert(job->start(&caller, 3, custom) == ESP_OK);
    assert(!solar_os_plumb_service_key(0x10) && solar_os_plumb_service_key(7));
    assert(cached->dispatch(&request, &result) == SOLAR_OS_NATIVE_OK);
    assert(!strcmp(last_target, "less") && launches == 2 && config_reads == 2 && allocations == 1);
    job->stop(&caller);
    assert(!service() && !allocations);
    puts("plumb job lifecycle tests passed");
    return 0;
}
