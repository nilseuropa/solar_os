#include "library.h"

extern "C" int solar_os_reticulum_port_bind(const solar_os_reticulum_port_v1_t *port);
extern "C" int solar_os_espdl_port_bind(const solar_os_native_library_host_api_v1_t *host);
extern "C" void solar_os_espdl_port_cleanup(void);
extern "C" void solar_os_espdl_port_leave_task(void);
extern "C" void __register_frame_info(const void *, void *);
extern "C" void *__deregister_frame_info(const void *);
extern "C" void __cxa_finalize(void *);
extern "C" void *__dso_handle;
extern "C" unsigned char __module_eh_start[];
extern "C" void (*__module_ctor_start[])(), (*__module_ctor_end[])();
extern "C" void (*__module_dtor_start[])(), (*__module_dtor_end[])();
extern "C" esp_err_t solar_os_lxmf_shutdown(void);
extern "C" void solar_os_reticulum_random_shutdown(void);

namespace {

bool initialized;
alignas(16) unsigned char exception_frames[128];

/* No exception or exception TLS state crosses a C ABI boundary. */
struct ExceptionScope {
    ~ExceptionScope() { solar_os_espdl_port_leave_task(); }
};

template <auto Function, typename Result, typename... Args>
Result error_call(Args... args)
{
    ExceptionScope scope;
    try {
        return Function(args...);
    } catch (...) {
        return static_cast<Result>(ESP_FAIL);
    }
}

template <auto Function, typename... Args>
void void_call(Args... args)
{
    ExceptionScope scope;
    try {
        Function(args...);
    } catch (...) {
        SOLAR_OS_LOGE("reticulum", "provider operation failed");
    }
}

int prepare(const solar_os_reticulum_port_v1_t *port)
{
    if (initialized) {
        return SOLAR_OS_NATIVE_OK;
    }
    const int result = solar_os_reticulum_port_bind(port);
    if (result != SOLAR_OS_NATIVE_OK) {
        return result;
    }
    __register_frame_info(__module_eh_start, exception_frames);
    for (auto ctor = __module_ctor_start; ctor < __module_ctor_end; ++ctor) {
        if (*ctor && reinterpret_cast<uintptr_t>(*ctor) != UINT32_MAX) {
            (*ctor)();
        }
    }
    initialized = true;
    return SOLAR_OS_NATIVE_OK;
}

esp_err_t start(const solar_os_reticulum_config_t *config)
{
    const esp_err_t error = error_call<solar_os_lxmf_init, esp_err_t>();
    return error == ESP_OK ? error_call<solar_os_reticulum_start, esp_err_t>(config) : error;
}

size_t announces(solar_os_reticulum_announce_t *records, size_t capacity)
{
    ExceptionScope scope;
    try {
        return solar_os_reticulum_announce_snapshot(records, capacity);
    } catch (...) {
        return 0;
    }
}

int shutdown()
{
    if (!initialized) {
        return SOLAR_OS_NATIVE_OK;
    }
    if (error_call<solar_os_lxmf_shutdown, esp_err_t>() != ESP_OK) {
        return SOLAR_OS_NATIVE_ERROR_BUSY;
    }
    solar_os_reticulum_random_shutdown();
    for (auto dtor = __module_dtor_end; dtor != __module_dtor_start;) {
        --dtor;
        if (*dtor && reinterpret_cast<uintptr_t>(*dtor) != UINT32_MAX) {
            (*dtor)();
        }
    }
    __cxa_finalize(__dso_handle);
    __deregister_frame_info(__module_eh_start);
    solar_os_espdl_port_cleanup();
    initialized = false;
    return SOLAR_OS_NATIVE_OK;
}

const solar_os_reticulum_library_v1_t api = {
    .abi_version = SOLAR_OS_RETICULUM_LIBRARY_ABI,
    .struct_size = sizeof(api),
    .prepare = prepare,
    .start = start,
    .stop = error_call<solar_os_reticulum_stop, esp_err_t>,
    .step = void_call<solar_os_reticulum_loop_once>,
    .note_stack_watermark = void_call<solar_os_reticulum_note_stack_watermark>,
    .start_error = void_call<solar_os_reticulum_start_error>,
    .status = error_call<solar_os_reticulum_get_status, esp_err_t>,
    .identity_hash = error_call<solar_os_reticulum_identity_hash, esp_err_t>,
    .identity_generate = error_call<solar_os_reticulum_identity_generate, esp_err_t>,
    .identity_import = error_call<solar_os_reticulum_identity_import, esp_err_t>,
    .identity_export = error_call<solar_os_reticulum_identity_export_private, esp_err_t>,
    .announce = error_call<solar_os_reticulum_announce, esp_err_t>,
    .announces = announces,
    .lxmf_status = error_call<solar_os_lxmf_get_status, esp_err_t>,
    .lxmf_announce = error_call<solar_os_lxmf_announce, esp_err_t>,
    .lxmf_sync = error_call<solar_os_lxmf_sync, esp_err_t>,
    .lxmf_identity_generate = error_call<solar_os_lxmf_identity_generate, esp_err_t>,
    .lxmf_open = error_call<solar_os_lxmf_open, esp_err_t>,
    .lxmf_normalize_hash = solar_os_lxmf_normalize_hash,
    .lxmf_settings_get = void_call<solar_os_lxmf_settings_get>,
    .lxmf_settings_set = error_call<solar_os_lxmf_settings_set, esp_err_t>,
};

} // namespace

extern "C" int app_main(int, char **)
{
    const auto *host = solar_os_native_library_host_v1();
    if (solar_os_espdl_port_bind(host) != SOLAR_OS_NATIVE_OK) {
        return SOLAR_OS_NATIVE_ERROR_NOT_SUPPORTED;
    }
    const solar_os_native_library_descriptor_v1_t descriptor = {
        SOLAR_OS_NATIVE_LIBRARY_LIFECYCLE_ABI, sizeof(descriptor),
        SOLAR_OS_RETICULUM_LIBRARY_ID, "Reticulum and LXMF provider",
        reinterpret_cast<const solar_os_native_library_api_header_v1_t *>(&api), shutdown,
    };
    return host->register_library(&descriptor);
}
