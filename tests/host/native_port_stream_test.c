#define main stream_baseline_checks
#include "native_stream_api_test.c"
#undef main
#include <pthread.h>
#include "solar_os_port.h"
#include "solar_os_native_port_provider.h"
#include "solar_os_native_port_provider_abi.h"

static unsigned port_opened, port_closed, close_attempts;
static bool refuse_close;
static esp_err_t port_open(void *user)
{ assert(user == &port_opened); port_opened++; return ESP_OK; }
static esp_err_t port_close(void *user)
{
    assert(user == &port_opened); close_attempts++;
    if (refuse_close) return ESP_ERR_TIMEOUT;
    port_closed++; return ESP_OK;
}
static esp_err_t port_read(void *user, uint8_t *data, size_t capacity, uint32_t timeout, size_t *count)
{
    assert(user == &port_opened); (void)timeout;
    *count = capacity ? 1 : 0; if (capacity) data[0] = 42; return ESP_OK;
}
static unsigned flush_calls;
static uint32_t flush_timeout;
static void *flush_user;

static esp_err_t port_write(void *user, const uint8_t *data, size_t len,
                            size_t *written)
{
    assert(user == &port_opened);
    (void)data;
    *written = len;
    return ESP_OK;
}

static esp_err_t port_flush_ok(void *user, uint32_t timeout_ms)
{
    assert(user == &port_opened);
    flush_calls++;
    flush_timeout = timeout_ms;
    flush_user = user;
    return ESP_OK;
}

static esp_err_t port_flush_timeout(void *user, uint32_t timeout_ms)
{
    assert(user == &port_opened);
    assert(timeout_ms == 5);
    return ESP_ERR_TIMEOUT;
}

static esp_err_t port_flush_zero_timeout(void *user, uint32_t timeout_ms)
{
    assert(user == &port_opened);
    assert(timeout_ms == 0);
    return ESP_ERR_TIMEOUT;
}

static esp_err_t port_flush_fail(void *user, uint32_t timeout_ms)
{
    assert(user == &port_opened);
    assert(timeout_ms == 9);
    return ESP_FAIL;
}

static solar_os_port_handle_t release_handle;
static unsigned release_close_calls;

static esp_err_t port_close_release(void *user)
{
    assert(user == &release_handle);
    ++release_close_calls;
    return ESP_OK;
}

static esp_err_t port_flush_release(void *user, uint32_t timeout_ms)
{
    assert(user == &release_handle);
    assert(timeout_ms == 0);
    /* The flush callback owns the live connection state. */
    assert(solar_os_port_release(&release_handle) == ESP_ERR_INVALID_STATE);
    assert(release_handle.index >= 0);
    assert(solar_os_port_unregister("flush-release") == ESP_ERR_INVALID_STATE);
    return ESP_OK;
}

static solar_os_port_handle_t close_handle;
static unsigned close_then_flush_calls;

static esp_err_t port_close_then_flush(void *user)
{
    assert(user == &close_handle);
    ++close_then_flush_calls;
    /* retiring is set before close: a new flush must be rejected. */
    assert(solar_os_port_flush(&close_handle, 0) == ESP_ERR_INVALID_STATE);
    return ESP_OK;
}

static solar_os_port_handle_t nested_handle;
static unsigned nested_depth;

static pthread_mutex_t concurrent_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t concurrent_cond = PTHREAD_COND_INITIALIZER;
static unsigned concurrent_active;
static unsigned concurrent_started;
static unsigned concurrent_release[2];
static unsigned concurrent_close_calls;
static solar_os_port_handle_t concurrent_handle;

static esp_err_t port_close_concurrent(void *user)
{
    assert(user == &port_opened);
    ++concurrent_close_calls;
    return ESP_OK;
}

static esp_err_t port_flush_concurrent(void *user, uint32_t timeout_ms)
{
    assert(user == &port_opened);
    (void)timeout_ms;
    pthread_mutex_lock(&concurrent_mutex);
    const unsigned index = concurrent_started++;
    assert(index < 2);
    ++concurrent_active;
    pthread_cond_broadcast(&concurrent_cond);
    while (!concurrent_release[index]) {
        pthread_cond_wait(&concurrent_cond, &concurrent_mutex);
    }
    --concurrent_active;
    pthread_cond_broadcast(&concurrent_cond);
    pthread_mutex_unlock(&concurrent_mutex);
    return ESP_OK;
}

static void *concurrent_flush_thread(void *arg)
{
    (void)arg;
    assert(!solar_os_port_flush(&concurrent_handle, 1000));
    return NULL;
}

static esp_err_t port_flush_nested(void *user, uint32_t timeout_ms)
{
    assert(user == &nested_handle);
    (void)timeout_ms;
    ++nested_depth;
    assert(solar_os_port_release(&nested_handle) == ESP_ERR_INVALID_STATE);
    if (nested_depth == 1) {
        assert(!solar_os_port_flush(&nested_handle, 0));
        assert(nested_depth == 1);
        assert(solar_os_port_release(&nested_handle) == ESP_ERR_INVALID_STATE);
    }
    --nested_depth;
    return ESP_OK;
}

static void check_port_flush(void)
{
    const solar_os_port_driver_t drivers[] = {
        {.name = "flush0", .label = "flush", .capabilities = SOLAR_OS_PORT_CAP_WRITE,
         .write = port_write, .flush = port_flush_ok, .user = &port_opened},
        {.name = "flush-null", .label = "flush null", .capabilities = SOLAR_OS_PORT_CAP_WRITE,
         .write = port_write, .user = &port_opened},
        {.name = "flush-timeout", .label = "flush timeout", .capabilities = SOLAR_OS_PORT_CAP_WRITE,
         .write = port_write, .flush = port_flush_timeout, .user = &port_opened},
        {.name = "flush-zero", .label = "flush zero", .capabilities = SOLAR_OS_PORT_CAP_WRITE,
         .write = port_write, .flush = port_flush_zero_timeout, .user = &port_opened},
        {.name = "flush-fail", .label = "flush fail", .capabilities = SOLAR_OS_PORT_CAP_WRITE,
         .write = port_write, .flush = port_flush_fail, .user = &port_opened},
        {.name = "flush-release", .label = "flush release", .capabilities = SOLAR_OS_PORT_CAP_WRITE,
         .write = port_write, .flush = port_flush_release, .close = port_close_release,
         .user = &release_handle},
        {.name = "close-flush", .label = "close flush", .capabilities = SOLAR_OS_PORT_CAP_WRITE,
         .write = port_write, .flush = port_flush_ok, .close = port_close_then_flush,
         .user = &close_handle},
        {.name = "flush-nested", .label = "flush nested", .capabilities = SOLAR_OS_PORT_CAP_WRITE,
         .write = port_write, .flush = port_flush_nested, .user = &nested_handle},
    };
    assert(!solar_os_port_register_many(drivers, 8));

    solar_os_port_handle_t handle = SOLAR_OS_PORT_HANDLE_INIT;
    assert(!solar_os_port_claim("flush0", "test", &handle));
    assert(!solar_os_port_flush(&handle, 47));
    assert(flush_calls == 1 && flush_timeout == 47 && flush_user == &port_opened);
    const solar_os_port_handle_t stale = handle;
    assert(!solar_os_port_release(&handle));

    /* Reusing the slot must issue a new token; the old handle stays dead. */
    assert(!solar_os_port_claim("flush0", "test", &handle));
    assert(handle.index == stale.index && handle.token != stale.token);
    assert(solar_os_port_flush(&stale, 0) == ESP_ERR_INVALID_ARG);
    assert(flush_calls == 1);
    assert(!solar_os_port_flush(&handle, 0));
    assert(flush_calls == 2);
    assert(!solar_os_port_release(&handle));

    assert(!solar_os_port_claim("flush-null", "test", &handle));
    assert(!solar_os_port_flush(&handle, 0));
    assert(flush_calls == 2);
    assert(!solar_os_port_release(&handle));

    assert(!solar_os_port_claim("flush-timeout", "test", &handle));
    assert(solar_os_port_flush(&handle, 5) == ESP_ERR_TIMEOUT);
    assert(!solar_os_port_release(&handle));

    assert(!solar_os_port_claim("flush-zero", "test", &handle));
    assert(solar_os_port_flush(&handle, 0) == ESP_ERR_TIMEOUT);
    assert(!solar_os_port_release(&handle));

    assert(!solar_os_port_claim("flush-fail", "test", &handle));
    assert(solar_os_port_flush(&handle, 9) == ESP_FAIL);
    assert(!solar_os_port_release(&handle));

    release_handle = (solar_os_port_handle_t)SOLAR_OS_PORT_HANDLE_INIT;
    assert(!solar_os_port_claim("flush-release", "test", &release_handle));
    assert(!solar_os_port_flush(&release_handle, 0));
    assert(release_handle.index >= 0);
    assert(!solar_os_port_release(&release_handle));
    assert(release_handle.index == -1);
    assert(release_close_calls == 1);

    close_handle = (solar_os_port_handle_t)SOLAR_OS_PORT_HANDLE_INIT;
    assert(!solar_os_port_claim("close-flush", "test", &close_handle));
    assert(!solar_os_port_release(&close_handle));
    assert(close_then_flush_calls == 1);

    nested_handle = (solar_os_port_handle_t)SOLAR_OS_PORT_HANDLE_INIT;
    assert(!solar_os_port_claim("flush-nested", "test", &nested_handle));
    assert(!solar_os_port_flush(&nested_handle, 0));
    assert(nested_depth == 0);
    assert(!solar_os_port_release(&nested_handle));

    solar_os_port_handle_t invalid = SOLAR_OS_PORT_HANDLE_INIT;
    assert(solar_os_port_flush(&invalid, 0) == ESP_ERR_INVALID_ARG);

    const char *names[] = {"flush0", "flush-null", "flush-timeout", "flush-zero",
                           "flush-fail", "flush-release", "close-flush", "flush-nested"};
    assert(!solar_os_port_unregister_many(names, 8));

    const solar_os_port_driver_t concurrent_driver = {
        .name = "flush-parallel", .label = "flush concurrent",
        .capabilities = SOLAR_OS_PORT_CAP_WRITE, .write = port_write,
        .flush = port_flush_concurrent, .close = port_close_concurrent,
        .user = &port_opened};
    assert(!solar_os_port_register(&concurrent_driver));
    concurrent_handle = (solar_os_port_handle_t)SOLAR_OS_PORT_HANDLE_INIT;
    assert(!solar_os_port_claim("flush-parallel", "test", &concurrent_handle));
    pthread_t first;
    pthread_t second;
    assert(!pthread_create(&first, NULL, concurrent_flush_thread, NULL));
    assert(!pthread_create(&second, NULL, concurrent_flush_thread, NULL));
    pthread_mutex_lock(&concurrent_mutex);
    while (concurrent_active < 2) {
        pthread_cond_wait(&concurrent_cond, &concurrent_mutex);
    }
    pthread_mutex_unlock(&concurrent_mutex);
    assert(solar_os_port_release(&concurrent_handle) == ESP_ERR_INVALID_STATE);
    assert(concurrent_close_calls == 0);

    pthread_mutex_lock(&concurrent_mutex);
    concurrent_release[0] = 1;
    pthread_cond_broadcast(&concurrent_cond);
    while (concurrent_active > 1) {
        pthread_cond_wait(&concurrent_cond, &concurrent_mutex);
    }
    pthread_mutex_unlock(&concurrent_mutex);
    assert(solar_os_port_release(&concurrent_handle) == ESP_ERR_INVALID_STATE);
    assert(concurrent_close_calls == 0);

    pthread_mutex_lock(&concurrent_mutex);
    concurrent_release[1] = 1;
    pthread_cond_broadcast(&concurrent_cond);
    while (concurrent_active > 0) {
        pthread_cond_wait(&concurrent_cond, &concurrent_mutex);
    }
    pthread_mutex_unlock(&concurrent_mutex);
    assert(!pthread_join(first, NULL));
    assert(!pthread_join(second, NULL));
    assert(concurrent_active == 0);
    assert(concurrent_close_calls == 0);
    assert(!solar_os_port_release(&concurrent_handle));
    assert(concurrent_close_calls == 1);
    assert(!solar_os_port_unregister("flush-parallel"));
    puts("Port flush: lifetime rejected release, close/flush exclusion and counters verified");
}

static void check_port_group(void)
{
    solar_os_port_driver_t drivers[] = {
        {.name = "batch0", .capabilities = SOLAR_OS_PORT_CAP_READ, .read = port_read, .user = &port_opened},
        {.name = "batch1", .capabilities = SOLAR_OS_PORT_CAP_READ, .read = port_read, .user = &port_opened},
    };
    const char *names[] = {"batch0", "batch1"};
    solar_os_stream_driver_t occupied = {
        .info = {.id = "batch1", .provider = "test", .format = "f32", .type = SOLAR_OS_STREAM_TYPE_SCALAR,
            .direction = SOLAR_OS_STREAM_DIRECTION_SOURCE, .sharing = SOLAR_OS_STREAM_SHARING_SHARED},
        .read_scalar_sample = sample,
    };
    assert(!solar_os_stream_register(&occupied));
    assert(solar_os_port_register_many(drivers, 2) == ESP_ERR_INVALID_STATE);
    solar_os_port_info_t info;
    solar_os_stream_info_t stream;
    assert(solar_os_port_get_info("batch0", &info) == ESP_ERR_NOT_FOUND);
    assert(solar_os_port_get_info("batch1", &info) == ESP_ERR_NOT_FOUND);
    assert(solar_os_stream_get_info("batch0", &stream) == ESP_ERR_NOT_FOUND);
    assert(!allocations);
    assert(!solar_os_stream_unregister("batch1"));
    assert(!solar_os_port_register_many(drivers, 2));
    assert(!allocations);
    solar_os_port_handle_t handle = SOLAR_OS_PORT_HANDLE_INIT;
    assert(!solar_os_port_claim("batch1", "probe", &handle));
    assert(solar_os_port_unregister_many(names, 2) == ESP_ERR_INVALID_STATE);
    assert(!solar_os_port_get_info("batch0", &info));
    assert(!solar_os_port_release(&handle));
    assert(!solar_os_port_unregister_many(names, 2));
    assert(solar_os_stream_get_info("batch0", &stream) == ESP_ERR_NOT_FOUND);
    assert(solar_os_stream_get_info("batch1", &stream) == ESP_ERR_NOT_FOUND);
}

static int native_port_read(void *user, uint8_t *data, size_t capacity,
                            uint32_t timeout_ms, size_t *count)
{
    assert(provider_leases == 1 && user == &port_opened && timeout_ms == 0);
    *count = capacity ? 1 : 0;
    if (capacity) data[0] = 71;
    return SOLAR_OS_NATIVE_OK;
}

static int native_serial_get(void *user, solar_os_native_serial_config_v1_t *config)
{
    assert(provider_leases == 1 && user == &port_opened);
    *config = (solar_os_native_serial_config_v1_t){.baud_rate = 9600, .data_bits = 8, .dtr = 1};
    return SOLAR_OS_NATIVE_OK;
}

static void check_native_port_group(void)
{
    const solar_os_native_port_provider_api_v1_t *abi = solar_os_native_port_provider_get_service(
        SOLAR_OS_NATIVE_PORT_PROVIDER_SERVICE, SOLAR_OS_NATIVE_PORT_PROVIDER_ABI, sizeof(*abi));
    assert(abi && !solar_os_native_port_provider_get_service(
        SOLAR_OS_NATIVE_PORT_PROVIDER_SERVICE, SOLAR_OS_NATIVE_PORT_PROVIDER_ABI + 1, sizeof(*abi)));
    char name[] = "native0";
    const solar_os_native_port_provider_endpoint_v1_t endpoints[] = {
        {.name = name, .capabilities = SOLAR_OS_NATIVE_PORT_READ | SOLAR_OS_NATIVE_PORT_SERIAL,
            .callbacks = {.read = native_port_read, .serial_get = native_serial_get, .user = &port_opened}},
        {.name = "native1", .capabilities = SOLAR_OS_NATIVE_PORT_READ,
            .callbacks = {.read = native_port_read, .user = &port_opened}},
    };
    solar_os_native_handle_t registration;
    assert(abi->register_many(0, endpoints, 2, &registration) == SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT);
    assert(!registration && !provider_leases && !allocations);
    assert(!abi->register_many(6, endpoints, 2, &registration));
    assert(registration && allocations == 1 && provider_leases == 1);
    name[0] = 'X';

    solar_os_port_handle_t port = SOLAR_OS_PORT_HANDLE_INIT;
    assert(!solar_os_port_claim("native0", "serial", &port));
    assert(abi->close(registration) == SOLAR_OS_NATIVE_ERROR_BUSY);
    uint8_t byte = 0;
    size_t received;
    assert(!solar_os_port_read(&port, &byte, 1, 0, &received) && received == 1 && byte == 71);
    solar_os_port_serial_config_t config;
    assert(!solar_os_port_serial_get(&port, &config));
    assert(config.baud_rate == 9600 && config.data_bits == 8 && config.dtr);
    assert(!solar_os_port_release(&port));

    /* Independent replacements with the same names survive owner cleanup. */
    assert(!solar_os_port_unregister("native1"));
    const solar_os_port_driver_t replacement = {
        .name = "native1", .capabilities = SOLAR_OS_PORT_CAP_READ, .read = port_read, .user = &port_opened,
    };
    assert(!solar_os_port_register(&replacement));
    assert(!solar_os_stream_unregister("native0"));
    const solar_os_stream_driver_t independent = {
        .info = {.id = "native0", .provider = "test", .format = "f32", .type = SOLAR_OS_STREAM_TYPE_SCALAR,
            .direction = SOLAR_OS_STREAM_DIRECTION_SOURCE, .sharing = SOLAR_OS_STREAM_SHARING_SHARED},
        .read_scalar_sample = sample,
    };
    assert(!solar_os_stream_register(&independent));
    assert(!abi->close(registration));
    assert(!allocations && !provider_leases && !solar_os_native_handle_count());
    solar_os_port_info_t info;
    solar_os_stream_info_t stream;
    assert(solar_os_port_get_info("native0", &info) == ESP_ERR_NOT_FOUND);
    assert(!solar_os_port_get_info("native1", &info));
    assert(!solar_os_stream_get_info("native0", &stream));
    assert(stream.type == SOLAR_OS_STREAM_TYPE_SCALAR);
    assert(!solar_os_port_unregister("native1"));
    assert(!solar_os_stream_unregister("native0"));
}

static char progress_wire[64];
static size_t progress_len;
static unsigned progress_flush_calls;

static esp_err_t progress_read(void *user, uint8_t *data, size_t capacity,
                               uint32_t timeout_ms, size_t *read_len)
{
    (void)user; (void)data; (void)capacity; (void)timeout_ms; (void)read_len;
    assert(false && "autonomous write must not require read");
    return ESP_FAIL;
}

static esp_err_t progress_write(void *user, const uint8_t *data, size_t len,
                                size_t *written)
{
    assert(user == &progress_len);
    assert(progress_len + len <= sizeof(progress_wire));
    memcpy(progress_wire + progress_len, data, len);
    progress_len += len;
    *written = len;
    return ESP_OK;
}

static esp_err_t progress_flush(void *user, uint32_t timeout_ms)
{
    assert(user == &progress_len);
    (void)timeout_ms;
    ++progress_flush_calls;
    return ESP_OK;
}

static void check_autonomous_write_progress(void)
{
    const solar_os_port_driver_t driver = {
        .name = "auto-progress", .label = "autonomous progress",
        .capabilities = SOLAR_OS_PORT_CAP_WRITE, .read = progress_read,
        .write = progress_write, .flush = progress_flush, .user = &progress_len,
    };
    assert(!solar_os_port_register(&driver));
    solar_os_port_handle_t handle = SOLAR_OS_PORT_HANDLE_INIT;
    assert(!solar_os_port_claim("auto-progress", "producer", &handle));
    size_t written = 0;
    assert(!solar_os_port_write(&handle, (const uint8_t *)"wire", 4, &written));
    assert(written == 4 && progress_len == 4 && !memcmp(progress_wire, "wire", 4));
    assert(progress_flush_calls == 0);
    assert(!solar_os_port_release(&handle));
    assert(!solar_os_port_unregister("auto-progress"));
}

int main(int argc, char **argv)
{
    check_autonomous_write_progress();
    if (argc > 1 && strcmp(argv[1], "flush") == 0) {
        check_port_flush();
        return 0;
    }
    assert(!stream_baseline_checks());
    check_port_group();
    check_native_port_group();
    const solar_os_native_stream_api_v1_t *api = solar_os_native_stream_get_service("stream", 1, sizeof(*api));
    solar_os_port_driver_t port = {.name="port0", .label="Retry test", .user=&port_opened,
        .capabilities=SOLAR_OS_PORT_CAP_READ, .open=port_open, .close=port_close, .read=port_read};
    assert(!solar_os_port_register(&port));
    solar_os_native_handle_t handle;
    assert(!api->open("port0", "native", NULL, &handle));
    assert(port_opened == 1 && allocations == 1 && solar_os_native_handle_count() == 1);
    refuse_close = true;
    assert(api->close(handle) == SOLAR_OS_NATIVE_ERROR_TIMEOUT);
    assert(api->valid(handle) && allocations == 1 && solar_os_native_handle_count() == 1);
    solar_os_native_stream_info_v1_t info;
    assert(!api->find("port0", &info) && info.active_handles == 1 && !strcmp(info.owner, "native"));
    solar_os_port_info_t port_info;
    assert(!solar_os_port_get_info("port0", &port_info) && port_info.claimed);
    assert(!strcmp(port_info.owner, "native"));
    uint8_t byte; size_t count;
    assert(!api->read(handle, &byte, 1, 0, &count) && byte == 42 && count == 1);
    solar_os_port_handle_t other = SOLAR_OS_PORT_HANDLE_INIT;
    assert(solar_os_port_claim("port0", "other", &other) == ESP_ERR_INVALID_STATE);
    assert(solar_os_port_unregister("port0") == ESP_ERR_INVALID_STATE);
    refuse_close = false;
    assert(!api->close(handle) && !allocations && !solar_os_native_handle_count());
    assert(port_closed == 1 && close_attempts == 2 && !api->valid(handle));
    assert(!api->find("port0", &info) && !info.active_handles && !info.owner[0]);
    assert(!solar_os_port_get_info("port0", &port_info) && !port_info.claimed);
    assert(api->close(handle) == SOLAR_OS_NATIVE_ERROR_NOT_FOUND);
    solar_os_stream_handle_t direct = SOLAR_OS_STREAM_HANDLE_INIT;
    assert(!solar_os_stream_open_ex("port0", "direct", NULL, &direct));
    uintptr_t token = direct.private_data[1];
    refuse_close = true;
    assert(solar_os_stream_close_ex(&direct) == ESP_ERR_TIMEOUT);
    assert(solar_os_stream_handle_valid(&direct) && direct.private_data[1] == token);
    refuse_close = false;
    assert(!solar_os_stream_close_ex(&direct));
    assert(port_opened == 2 && port_closed == 2 && close_attempts == 4);
    assert(!solar_os_port_unregister("port0"));
    puts("Port stream close: refusal preserves native, stream and port claims; retry releases all three");
    return 0;
}
