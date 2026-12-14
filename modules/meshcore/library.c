#include "library.h"
#include "engine/meshcore_instances.h"
#include "engine/meshcore_stream.h"

int solar_os_meshcore_port_bind(const solar_os_meshcore_port_v1_t *port);

static bool prepared, radio_available;

static int prepare(const solar_os_meshcore_port_v1_t *port)
{
    if (prepared) return SOLAR_OS_NATIVE_OK;
    int result = solar_os_meshcore_port_bind(port);
    if (result != SOLAR_OS_NATIVE_OK) return result;

    radio_available = port->radio;
    if (port->radio) solar_os_meshcore_install_backend();
    if (port->ble) solar_os_meshcore_ble_install_backend();
    prepared = true;
    return SOLAR_OS_NATIVE_OK;
}

static int shutdown(void)
{
    if (!prepared) return SOLAR_OS_NATIVE_OK;
    /* Messaging and Link use managed allocations while holding their own
     * locks. Reclaiming the provider from such a call could reenter them. */
    if (solar_os_meshcore_platform->reclaiming()) return SOLAR_OS_NATIVE_ERROR_BUSY;
    if (radio_available && solar_os_meshcore_stream_count() != 0) {
        return SOLAR_OS_NATIVE_ERROR_BUSY;
    }
    if (solar_os_meshcore_instances_shutdown() != ESP_OK) {
        return SOLAR_OS_NATIVE_ERROR_BUSY;
    }
    solar_os_meshcore_stream_shutdown();
    return SOLAR_OS_NATIVE_OK;
}

static const solar_os_meshcore_library_v1_t api = {
    .abi_version = SOLAR_OS_MESHCORE_LIBRARY_ABI,
    .struct_size = sizeof(api),
    .prepare = prepare,
    .init = solar_os_meshcore_instances_init,
    .bind = solar_os_meshcore_instances_bind,
    .poll = solar_os_meshcore_instances_poll,
    .cancel = solar_os_meshcore_instances_cancel,
    .stop = solar_os_meshcore_instances_stop,
    .begin = solar_os_meshcore_instance_begin,
    .end = solar_os_meshcore_legacy_end,
#define MESHCORE_CALL(group, result, name, params, args, fallback) .call_##name = name,
#include "api_calls.inc"
#undef MESHCORE_CALL
};

int app_main(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    const solar_os_native_library_host_api_v1_t *host = solar_os_native_library_host_v1();
    const solar_os_native_library_descriptor_v1_t descriptor = {
        SOLAR_OS_NATIVE_LIBRARY_LIFECYCLE_ABI, sizeof(descriptor),
        SOLAR_OS_MESHCORE_LIBRARY_ID, "MeshCore messaging provider",
        (const solar_os_native_library_api_header_v1_t *)&api, shutdown,
    };
    return host->register_library(&descriptor);
}
