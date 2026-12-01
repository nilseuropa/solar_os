#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "solar_os_board_caps.h"
#include "solar_os_buses.h"
#include "solar_os_expansion.h"
#include "solar_os_native_expansion.h"
#include "solar_os_native_expansion_abi.h"
#include "solar_os_gpio_controller.h"
#include "solar_os_memory.h"
#include "solar_os_pins.h"
#include "solar_os_resources.h"
#include "solar_os_stream.h"
#include "solar_os_task.h"

#ifndef SOLAR_OS_TEST_BOUND_DRIVER
void vTaskDelay(TickType_t ticks)
{
    (void)ticks;
    assert(false);
}
#endif

void vTaskDelete(void *handle)
{
    (void)handle;
    assert(false);
}

int solar_os_task_create_pinned_internal(void (*task)(void *), const char *name,
                                        uint32_t stack, void *args,
                                        unsigned priority, void **handle,
                                        int core, solar_os_task_role_t role)
{
    (void)task; (void)name; (void)stack; (void)args;
    (void)priority; (void)handle; (void)core; (void)role;
    assert(false); /* This fixture has only synchronous board defaults. */
    return 0;
}

static size_t live_allocations;
#ifdef SOLAR_OS_TEST_BOUND_DRIVER
static const char sensor_name[] = "external0";
static unsigned bus_refs;
#endif
static size_t allocation_requests;
static solar_os_memory_class_t last_memory_class;
static bool fail_allocation;
static esp_err_t claim_result = ESP_OK;
static solar_os_resource_request_t last_claim_requests[SOLAR_OS_RESOURCE_BUNDLE_MAX];
static size_t last_claim_request_count;

size_t solar_os_gpio_controller_count(void)
{
    return 0U;
}

bool solar_os_gpio_controller_find(const char *name,
                                   solar_os_gpio_controller_info_t *info)
{
    (void)name;
    (void)info;
    return false;
}

size_t strlcpy(char *dst, const char *src, size_t size)
{
    const size_t len = strlen(src);
    if (size > 0) {
        const size_t copy = len < size - 1 ? len : size - 1;
        memcpy(dst, src, copy);
        dst[copy] = '\0';
    }
    return len;
}

const char *esp_err_to_name(esp_err_t err)
{
    (void)err;
    return "error";
}

void *solar_os_memory_calloc(size_t count,
                             size_t size,
                             solar_os_memory_class_t memory_class,
                             const char *tag)
{
#ifdef SOLAR_OS_TEST_BOUND_DRIVER
    assert(tag != NULL);
#else
    assert(tag != NULL && strcmp(tag, "expansion.device") == 0);
#endif
    allocation_requests++;
    last_memory_class = memory_class;
    if (fail_allocation) {
        return NULL;
    }
    void *ptr = calloc(count, size);
    if (ptr != NULL) {
        live_allocations++;
    }
    return ptr;
}

void solar_os_memory_free(void *ptr)
{
    if (ptr != NULL) {
        assert(live_allocations > 0);
        live_allocations--;
    }
    free(ptr);
}

solar_os_board_capabilities_t solar_os_board_capabilities(void)
{
    return SOLAR_OS_BOARD_CAP_EXPANSION_GPIO | SOLAR_OS_BOARD_CAP_GFX |
        SOLAR_OS_BOARD_CAP_EXPANSION_SPI;
}

bool solar_os_board_has(solar_os_board_capability_t capability)
{
    return (solar_os_board_capabilities() & capability) == capability;
}

bool solar_os_pin_is_direct_gpio(int pin)
{
    return pin >= 0 && pin < 64;
}

bool solar_os_pin_get_info_by_pin(int pin, solar_os_pin_info_t *info)
{
    (void)info;
    return solar_os_pin_is_direct_gpio(pin);
}

esp_err_t solar_os_resources_init(void)
{
    return ESP_OK;
}

esp_err_t solar_os_resource_claim_bundle(const solar_os_resource_request_t *requests,
                                         size_t request_count,
                                         const char *owner,
                                         solar_os_resource_conflict_t *conflict)
{
    (void)owner;
    (void)conflict;
    assert(request_count <= SOLAR_OS_RESOURCE_BUNDLE_MAX);
    memcpy(last_claim_requests, requests, request_count * sizeof(requests[0]));
    last_claim_request_count = request_count;
    return claim_result;
}

size_t solar_os_resource_release_owner(const char *owner)
{
    (void)owner;
    return 0;
}

esp_err_t solar_os_buses_init(void)
{
    return ESP_OK;
}

size_t solar_os_bus_count_protocol(solar_os_bus_protocol_t protocol)
{
    return protocol == SOLAR_OS_BUS_PROTOCOL_I2C ||
        protocol == SOLAR_OS_BUS_PROTOCOL_SPI ? 1U : 0U;
}

bool solar_os_bus_get_protocol(solar_os_bus_protocol_t protocol,
                               size_t index,
                               solar_os_bus_info_t *info)
{
    if (protocol == SOLAR_OS_BUS_PROTOCOL_SPI && index == 0U && info != NULL) {
        return solar_os_bus_find("spi0", protocol, info);
    }
    if (protocol != SOLAR_OS_BUS_PROTOCOL_I2C || index != 0U || info == NULL) {
        return false;
    }
    *info = (solar_os_bus_info_t) {
        .active = true,
        .attached = true,
        .ready = true,
        .id = 0U,
        .protocol = SOLAR_OS_BUS_PROTOCOL_I2C,
        .config.i2c = {
            .port = 0,
            .sda_pin = 18,
            .scl_pin = 8,
            .speed_hz = 400000U,
        },
    };
    strlcpy(info->name, "i2c0", sizeof(info->name));
    return true;
}

bool solar_os_bus_find(const char *name,
                       solar_os_bus_protocol_t protocol,
                       solar_os_bus_info_t *info)
{
    if (name != NULL && strcmp(name, "spi0") == 0 &&
        protocol == SOLAR_OS_BUS_PROTOCOL_SPI) {
        if (info != NULL) {
            *info = (solar_os_bus_info_t) {
                .active = true, .attached = true, .ready = true, .id = 1U,
                .protocol = SOLAR_OS_BUS_PROTOCOL_SPI,
                .config.spi = {
                    .host = 1, .sclk_pin = 11, .mosi_pin = 12, .miso_pin = -1,
                    .cs_count = 1U, .cs = {{.pin = 10}},
                    .max_transfer_size = 4096U,
                },
            };
            strlcpy(info->name, name, sizeof(info->name));
        }
        return true;
    }
    if (name == NULL || strcmp(name, "i2c0") != 0 ||
        protocol != SOLAR_OS_BUS_PROTOCOL_I2C) {
        return false;
    }
    return info == NULL || solar_os_bus_get_protocol(protocol, 0U, info);
}

esp_err_t solar_os_bus_acquire(const char *name,
                               solar_os_bus_protocol_t protocol,
                               const char *owner)
{
    (void)name;
    (void)protocol;
    (void)owner;
#ifdef SOLAR_OS_TEST_BOUND_DRIVER
    if (!strcmp(owner, sensor_name)) {
        assert(!strcmp(name, "i2c0") && protocol == SOLAR_OS_BUS_PROTOCOL_I2C && !bus_refs);
        ++bus_refs;
    }
#endif
    return ESP_OK;
}

size_t solar_os_bus_release_owner(const char *owner)
{
    (void)owner;
#ifdef SOLAR_OS_TEST_BOUND_DRIVER
    if (!strcmp(owner, sensor_name)) {
        assert(bus_refs == 1);
        --bus_refs;
        return 1;
    }
#endif
    return 0;
}

esp_err_t solar_os_stream_get_info(const char *id, solar_os_stream_info_t *info)
{
    if (!strcmp(id, "fixture.bytes")) {
        *info = (solar_os_stream_info_t){ .type = SOLAR_OS_STREAM_TYPE_BYTES,
            .direction = SOLAR_OS_STREAM_DIRECTION_DUPLEX, .sharing = SOLAR_OS_STREAM_SHARING_EXCLUSIVE };
        return ESP_OK;
    }
    return ESP_ERR_NOT_FOUND;
}

static solar_os_expansion_binding_t gpio_binding(int pin)
{
    solar_os_expansion_binding_t binding = {
        .kind = SOLAR_OS_EXPANSION_BINDING_GPIO,
        .value = pin,
    };
    strlcpy(binding.role, "pin", sizeof(binding.role));
    return binding;
}

static esp_err_t test_i2c_attach(const char *name,
                                 const solar_os_expansion_binding_t *bindings,
                                 size_t binding_count)
{
    (void)name;
    (void)bindings;
    (void)binding_count;
    return ESP_OK;
}

static esp_err_t test_i2c_detach(const char *name)
{
    (void)name;
    return ESP_OK;
}

esp_err_t solar_os_ssd1677_attach(const char *name,
                                  const solar_os_expansion_binding_t *bindings,
                                  size_t binding_count)
{
    assert(strcmp(name, "panel0") == 0);
    assert(bindings != NULL && binding_count == 7U);
    return ESP_OK;
}

esp_err_t solar_os_ssd1677_detach(const char *name)
{
    assert(strcmp(name, "panel0") == 0);
    return ESP_OK;
}

static unsigned flaky_attach_failures = 1U;
static unsigned flaky_attach_calls;
static bool check_refresh_reservation;

static esp_err_t test_flaky_attach(const char *name,
                                   const solar_os_expansion_binding_t *bindings,
                                   size_t binding_count)
{
    flaky_attach_calls++;
    (void)name;
    (void)bindings;
    (void)binding_count;
    if (check_refresh_reservation) {
        assert(strcmp(name, "board8") == 0);
        assert(solar_os_expansion_detach(name) == ESP_ERR_INVALID_STATE);
    }
    if (flaky_attach_failures > 0U) {
        flaky_attach_failures--;
        return ESP_ERR_TIMEOUT;
    }
    return ESP_OK;
}

const solar_os_expansion_driver_t test_flaky_expansion_driver = {
    .name = "test-flaky",
    .summary = "test delayed board device",
    .board_only = true,
    .category = SOLAR_OS_EXPANSION_CATEGORY_STORAGE,
    .required_capabilities = SOLAR_OS_BOARD_CAP_EXPANSION_GPIO,
    .allow_unlisted_bindings = true,
    .attach = test_flaky_attach,
    .detach = test_i2c_detach,
};

static const int test_i2c_addresses[] = {0x5d, 0x14};
static bool reject_binding_combination;
static esp_err_t test_i2c_validate(const solar_os_expansion_binding_t *bindings,
                                   size_t count,
                                   solar_os_expansion_binding_validation_t *validation)
{
    (void)bindings;
    (void)count;
    if (!reject_binding_combination) return ESP_OK;
    if (validation != NULL) {
        validation->reason = SOLAR_OS_EXPANSION_BINDINGS_INVALID_VALUE;
        strcpy(validation->key, "addr/alt_addr");
    }
    return ESP_ERR_INVALID_ARG;
}
static const solar_os_expansion_binding_spec_t test_i2c_specs[] = {
    {
        .key = "i2c",
        .value_hint = "bus",
        .kind = SOLAR_OS_EXPANSION_BINDING_I2C_BUS,
        .required = true,
    },
    {
        .key = "addr",
        .value_hint = "address",
        .kind = SOLAR_OS_EXPANSION_BINDING_I2C_ADDRESS,
        .required = true,
        .allowed_values = test_i2c_addresses,
        .allowed_value_count = 2,
    },
    {
        .key = "alt_addr",
        .value_hint = "address",
        .kind = SOLAR_OS_EXPANSION_BINDING_I2C_ADDRESS,
        .role = "alt_addr",
        .allowed_values = test_i2c_addresses,
        .allowed_value_count = 2,
    },
};

const solar_os_expansion_driver_t test_i2c_expansion_driver = {
    .name = "test-i2c",
    .summary = "test I2C device",
    .category = SOLAR_OS_EXPANSION_CATEGORY_INPUT,
    .required_capabilities = SOLAR_OS_BOARD_CAP_EXPANSION_I2C,
    .binding_specs = test_i2c_specs,
    .binding_spec_count = sizeof(test_i2c_specs) / sizeof(test_i2c_specs[0]),
    .validate_bindings = test_i2c_validate,
    .attach = test_i2c_attach,
    .detach = test_i2c_detach,
};

static const solar_os_expansion_driver_t *validating_driver;

static esp_err_t test_dynamic_validate(const solar_os_expansion_binding_t *bindings,
    size_t count, solar_os_expansion_binding_validation_t *validation)
{
    (void)validation;
    assert(!bindings && !count && validating_driver);
    assert(solar_os_expansion_unregister_driver(validating_driver) == ESP_ERR_INVALID_STATE);
    return ESP_OK;
}

static void assert_device(size_t index,
                          const char *name,
                          solar_os_expansion_origin_t origin,
                          bool autostart,
                          bool detachable)
{
    solar_os_expansion_device_t device;
    assert(solar_os_expansion_get_device(index, &device));
    assert(strcmp(device.name, name) == 0);
    assert(device.origin == origin);
    assert(device.autostart == autostart);
    assert(device.detachable == detachable);
    assert(device.active);
    assert(device.ready);
}

#ifdef SOLAR_OS_TEST_BOUND_DRIVER
#include "bound_driver_test.inc"
#endif

int main(void)
{
#ifdef SOLAR_OS_TEST_BOUND_DRIVER
    test_bound_driver();
#endif
    const solar_os_native_expansion_api_v1_t *abi = solar_os_native_expansion_get_service("expansion", 1, sizeof(*abi));
    assert(abi && abi->available() && abi->driver_count() == 3);
    assert(!solar_os_native_expansion_get_service("expansion", 1, sizeof(*abi) + 1));
    assert(abi->driver_supported("manual") && !abi->driver_supported("absent"));
    solar_os_expansion_driver_info_t driver_info;
    assert(!abi->driver_info(0, &driver_info) && !strcmp(driver_info.name, "manual"));
    assert(driver_info.allow_unlisted_bindings && !driver_info.binding_spec_count);
    assert(abi->driver_find("test-flaky", &driver_info) == SOLAR_OS_NATIVE_ERROR_NOT_FOUND);
    assert(!abi->driver_find("test-i2c", &driver_info) && driver_info.binding_spec_count == 3);
    assert(driver_info.category == SOLAR_OS_EXPANSION_CATEGORY_INPUT);
    solar_os_expansion_binding_spec_info_t spec;
    int addresses[2] = {-1, -1};
    assert(!abi->driver_binding("test-i2c", 1, &spec, NULL, 0));
    assert(!strcmp(spec.key, "addr") && spec.required && !spec.has_role && spec.has_value_hint);
    assert(spec.allowed_value_count == 2 && spec.kind == SOLAR_OS_EXPANSION_BINDING_I2C_ADDRESS);
    assert(abi->driver_binding("test-i2c", 1, &spec, addresses, 1) == SOLAR_OS_NATIVE_ERROR_INVALID_SIZE);
    assert(addresses[0] == -1 && spec.allowed_value_count == 2);
    assert(!abi->driver_binding("test-i2c", 1, &spec, addresses, 2));
    assert(addresses[0] == 0x5d && addresses[1] == 0x14);
    assert(!strcmp(abi->label(SOLAR_OS_NATIVE_EXPANSION_LABEL_BINDING, SOLAR_OS_EXPANSION_BINDING_GPIO), "gpio"));
    assert(!abi->label(SOLAR_OS_NATIVE_EXPANSION_LABEL_ORIGIN, UINT32_MAX));
    assert(abi->binding_pin_supported(SOLAR_OS_EXPANSION_BINDING_GPIO, NULL, 5));
    assert(!abi->stream_binding_valid(SOLAR_OS_EXPANSION_BINDING_BYTE_STREAM, "unknown"));
    assert(abi->stream_binding_valid(SOLAR_OS_EXPANSION_BINDING_BYTE_STREAM, "fixture.bytes"));
    assert(!abi->stream_binding_valid(SOLAR_OS_EXPANSION_BINDING_SCALAR_STREAM, "fixture.bytes"));
    solar_os_expansion_binding_t fixture = gpio_binding(5);
    solar_os_expansion_binding_validation_t abi_validation;
    memset(fixture.role, 'x', sizeof(fixture.role));
    assert(abi->validate("manual", &fixture, 1, &abi_validation) == SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT);
    assert(abi_validation.reason == SOLAR_OS_EXPANSION_BINDINGS_INVALID_VALUE);
    fixture = gpio_binding(5);
    assert(!abi->validate("manual", &fixture, 1, &abi_validation));
    assert(!abi->attach("manual", "abi-device", &fixture, 1));
    assert(!abi->set_ready("abi-device", false));
    solar_os_expansion_device_t snapshot;
    assert(abi->device_count() == 1 && abi->device_info(0, &snapshot) && !snapshot.ready);
    assert(!strcmp(snapshot.name, "abi-device") && snapshot.origin == SOLAR_OS_EXPANSION_ORIGIN_RUNTIME);
    assert(snapshot.binding_count == 1 && snapshot.bindings[0].value == 5);
    assert(!abi->detach("abi-device") && abi->device_count() == 0);
    assert(!strcmp(snapshot.name, "abi-device") && !abi->device_info(0, &snapshot));

    assert(solar_os_expansion_binding_pin_supported(
        SOLAR_OS_EXPANSION_BINDING_GPIO, NULL, 5));
    assert(solar_os_expansion_binding_pin_supported(
        SOLAR_OS_EXPANSION_BINDING_GPIO_LINE, NULL, 5));
    assert(!solar_os_expansion_binding_pin_supported(
        SOLAR_OS_EXPANSION_BINDING_GPIO, NULL, 64));
    assert(!solar_os_expansion_binding_pin_supported(
        SOLAR_OS_EXPANSION_BINDING_ADC, NULL, 5));
    assert(!solar_os_expansion_binding_pin_supported(
        SOLAR_OS_EXPANSION_BINDING_I2C_BUS, NULL, 5));

    const char *expected_categories[SOLAR_OS_EXPANSION_CATEGORY_COUNT] = {
        "Audio", "Display", "Input", "Power",
        "Radio", "Sensor", "Storage", "Utility",
    };
    for (solar_os_expansion_category_t category = SOLAR_OS_EXPANSION_CATEGORY_AUDIO;
         category < SOLAR_OS_EXPANSION_CATEGORY_COUNT;
         category++) {
        assert(strcmp(solar_os_expansion_category_name(category),
                      expected_categories[category]) == 0);
    }
    solar_os_expansion_driver_t manual_driver;
    assert(solar_os_expansion_get_driver(0, &manual_driver));
    assert(manual_driver.category == SOLAR_OS_EXPANSION_CATEGORY_UTILITY);
    assert(solar_os_expansion_driver_count() == 3);
    for (size_t i = 0; i < solar_os_expansion_driver_count(); i++) {
        assert(solar_os_expansion_get_driver(i, &manual_driver));
        assert(!manual_driver.board_only);
        assert(strcmp(manual_driver.name, "test-flaky") != 0);
    }
    assert(!solar_os_expansion_get_driver(solar_os_expansion_driver_count(), &manual_driver));
    solar_os_expansion_driver_t dynamic_driver = {
        .name = "test-dynamic", .summary = "test dynamic driver", .board_only = true,
        .validate_bindings = test_dynamic_validate,
    };
    assert(solar_os_expansion_register_driver(&dynamic_driver) == ESP_ERR_INVALID_ARG);
    dynamic_driver.board_only = false;
    validating_driver = &dynamic_driver;
    assert(solar_os_expansion_register_driver(&dynamic_driver) == ESP_OK);
    assert(solar_os_expansion_driver_count() == 4);
    assert(solar_os_expansion_get_driver(3, &manual_driver));
    assert(strcmp(manual_driver.name, "test-dynamic") == 0);
    assert(!solar_os_expansion_get_driver(4, &manual_driver));
    solar_os_expansion_driver_t duplicate = dynamic_driver;
    assert(solar_os_expansion_register_driver(&duplicate) == ESP_ERR_INVALID_STATE);
    assert(solar_os_expansion_validate_bindings(dynamic_driver.name, NULL, 0, NULL) == ESP_OK);
    assert(solar_os_expansion_attach(dynamic_driver.name, "fixture", NULL, 0) == ESP_OK);
    assert(solar_os_expansion_unregister_driver(&dynamic_driver) == ESP_ERR_INVALID_STATE);
    assert(solar_os_expansion_unregister_driver(&duplicate) == ESP_ERR_NOT_FOUND);
    assert(solar_os_expansion_driver_count() == 4);
    assert(solar_os_expansion_detach("fixture") == ESP_OK);
    assert(!abi->driver_find(dynamic_driver.name, &driver_info));
    assert(solar_os_expansion_unregister_driver(&dynamic_driver) == ESP_OK);
    assert(!strcmp(driver_info.name, "test-dynamic"));
    assert(!strcmp(driver_info.summary, "test dynamic driver"));
    duplicate.name = "this-driver-name-does-not-fit-device-snapshots";
    assert(solar_os_expansion_register_driver(&duplicate) == ESP_ERR_INVALID_ARG);
    const solar_os_expansion_binding_t board_binding = {
        .kind = SOLAR_OS_EXPANSION_BINDING_GPIO, .value = 5,
    };
    assert(solar_os_expansion_validate_bindings("test-flaky", &board_binding, 1, NULL) ==
           ESP_ERR_NOT_SUPPORTED);
    assert(solar_os_expansion_attach("test-flaky", "manual-selector", &board_binding, 1) ==
           ESP_ERR_NOT_SUPPORTED);
    assert(flaky_attach_calls == 0 && live_allocations == 0);

    assert(solar_os_expansion_init_early() == ESP_OK);
    assert(solar_os_expansion_device_count() == 0);

    assert(solar_os_expansion_init() == ESP_ERR_TIMEOUT);
    assert(flaky_attach_calls == 1);
    assert(solar_os_expansion_device_count() == 8);
    assert(live_allocations == 8);
    assert(abi->detach("board0") == SOLAR_OS_NATIVE_OK);
    assert(solar_os_expansion_device_count() == 7);
    solar_os_expansion_poll(100U);
    solar_os_expansion_poll(599U);
    assert(solar_os_expansion_device_count() == 7);
    solar_os_expansion_poll(600U);
    assert(solar_os_expansion_device_count() == 8);
    assert(live_allocations == 8);
    assert(last_memory_class == SOLAR_OS_MEMORY_EXTERNAL_PREFERRED);
    for (size_t i = 0; i < 8; i++) {
        char name[16];
        snprintf(name, sizeof(name), "board%u", (unsigned)i + 1U);
        assert_device(i,
                      name,
                      SOLAR_OS_EXPANSION_ORIGIN_BOARD,
                      true,
                      false);
    }
    assert(solar_os_expansion_detach("board8") == ESP_ERR_NOT_SUPPORTED);
    assert(solar_os_expansion_attach_board_device(NULL) == ESP_ERR_INVALID_ARG);
    assert(solar_os_expansion_attach_board_device("missing") == ESP_ERR_NOT_FOUND);
    claim_result = ESP_ERR_INVALID_STATE;
    assert(solar_os_expansion_attach_board_device("board0") == ESP_ERR_INVALID_STATE);
    claim_result = ESP_OK;
    assert(solar_os_expansion_init() == ESP_OK);
    assert(solar_os_expansion_device_count() == 8); /* Failed restore stays detached. */
    assert(solar_os_expansion_attach_board_device("board0") == ESP_OK);
    assert_device(8, "board0", SOLAR_OS_EXPANSION_ORIGIN_BOARD, true, true);
    assert(solar_os_expansion_attach_board_device("board0") == ESP_ERR_INVALID_STATE);
    assert(solar_os_expansion_device_count() == 9 && live_allocations == 9);
    size_t allocations_before_refresh = allocation_requests;
    check_refresh_reservation = true;
    flaky_attach_failures = 1;
    assert(abi->attach_board_device("board8") == SOLAR_OS_NATIVE_ERROR_TIMEOUT);
    solar_os_expansion_device_t refreshed;
    assert(solar_os_expansion_get_device(7, &refreshed));
    assert(!strcmp(refreshed.name, "board8") && refreshed.active && !refreshed.ready);
    assert(abi->attach_board_device("board8") == SOLAR_OS_NATIVE_OK);
    assert(solar_os_expansion_get_device(7, &refreshed) && refreshed.ready);
    assert(allocation_requests == allocations_before_refresh && live_allocations == 9);
    check_refresh_reservation = false;

    solar_os_expansion_binding_t native_line = {
        .kind = SOLAR_OS_EXPANSION_BINDING_GPIO_LINE,
        .role = "power",
        .value = 23,
    };
    last_claim_request_count = 0U;
    assert(solar_os_expansion_attach("manual", "native-line", &native_line, 1) == ESP_OK);
    assert(last_claim_request_count == 1U);
    assert(last_claim_requests[0].kind == SOLAR_OS_RESOURCE_GPIO_PIN);
    assert(last_claim_requests[0].primary == 23);
    assert(last_claim_requests[0].secondary == -1);
    assert(solar_os_expansion_detach("native-line") == ESP_OK);

    /* A panel references the PMIC service rather than claiming its address.
     * Exercise the real SSD1677 descriptor and expansion claim builder. */
    const solar_os_expansion_binding_t panel[] = {
        {.kind = SOLAR_OS_EXPANSION_BINDING_SPI_BUS, .target = "spi0"},
        {.kind = SOLAR_OS_EXPANSION_BINDING_SPI_CS, .target = "spi0", .value = 10},
        {.kind = SOLAR_OS_EXPANSION_BINDING_GPIO, .role = "dc", .value = 9},
        {.kind = SOLAR_OS_EXPANSION_BINDING_GPIO_LINE, .role = "reset", .value = 46},
        {.kind = SOLAR_OS_EXPANSION_BINDING_GPIO, .role = "busy", .value = 3},
        {.kind = SOLAR_OS_EXPANSION_BINDING_I2C_BUS, .role = "power", .target = "i2c0"},
        {.kind = SOLAR_OS_EXPANSION_BINDING_PARAMETER, .role = "power_addr", .value = 0x34},
    };
    last_claim_request_count = 0U;
    assert(solar_os_expansion_attach("ssd1677", "panel0", panel, 7U) == ESP_OK);
    assert(last_claim_request_count == 5U);
    for (size_t i = 0; i < last_claim_request_count; i++) {
        assert(last_claim_requests[i].kind != SOLAR_OS_RESOURCE_I2C_ADDRESS);
    }
    assert(solar_os_expansion_detach("panel0") == ESP_OK);

    solar_os_expansion_binding_t dual_i2c[] = {
        {
            .kind = SOLAR_OS_EXPANSION_BINDING_I2C_BUS,
            .target = "i2c0",
        },
        {
            .kind = SOLAR_OS_EXPANSION_BINDING_I2C_ADDRESS,
            .value = 0x5d,
        },
        {
            .kind = SOLAR_OS_EXPANSION_BINDING_I2C_ADDRESS,
            .role = "alt_addr",
            .value = 0x14,
        },
    };
    solar_os_expansion_binding_validation_t validation;
    reject_binding_combination = true;
    assert(solar_os_expansion_validate_bindings("test-i2c", dual_i2c, 3U,
                                                &validation) == ESP_ERR_INVALID_ARG);
    assert(validation.reason == SOLAR_OS_EXPANSION_BINDINGS_INVALID_VALUE);
    assert(strcmp(validation.key, "addr/alt_addr") == 0);
    const size_t before_validation = live_allocations;
    assert(solar_os_expansion_attach("test-i2c", "rejected", dual_i2c, 3U)
           == ESP_ERR_INVALID_ARG);
    assert(live_allocations == before_validation);
    reject_binding_combination = false;
    assert(solar_os_expansion_validate_bindings("test-i2c",
                                                dual_i2c,
                                                3,
                                                &validation) == ESP_OK);
    last_claim_request_count = 0U;
    assert(solar_os_expansion_attach("test-i2c", "dual-i2c", dual_i2c, 3) == ESP_OK);
    assert(last_claim_request_count == 2U);
    assert(last_claim_requests[0].kind == SOLAR_OS_RESOURCE_I2C_ADDRESS);
    assert(last_claim_requests[0].primary == 0);
    assert(last_claim_requests[0].secondary == 0x5d);
    assert(last_claim_requests[1].kind == SOLAR_OS_RESOURCE_I2C_ADDRESS);
    assert(last_claim_requests[1].primary == 0);
    assert(last_claim_requests[1].secondary == 0x14);
    assert(solar_os_expansion_detach("dual-i2c") == ESP_OK);

    assert(solar_os_expansion_validate_bindings("test-i2c",
                                                dual_i2c,
                                                1,
                                                &validation) == ESP_ERR_INVALID_ARG);
    assert(validation.reason == SOLAR_OS_EXPANSION_BINDINGS_MISSING);
    assert(strcmp(validation.key, "addr") == 0);

    for (int i = 0; i < 3; i++) {
        char name[16];
        snprintf(name, sizeof(name), "runtime%d", i);
        const solar_os_expansion_binding_t binding = gpio_binding(16 + i);
        assert(solar_os_expansion_attach("manual", name, &binding, 1) == ESP_OK);
    }
    assert(solar_os_expansion_device_count() == 12);
    assert(live_allocations == 12);
    assert_device(11,
                  "runtime2",
                  SOLAR_OS_EXPANSION_ORIGIN_RUNTIME,
                  false,
                  true);

    const solar_os_expansion_binding_t binding = gpio_binding(24);
    const size_t before_duplicate = live_allocations;
    assert(solar_os_expansion_attach("manual", "runtime2", &binding, 1) ==
           ESP_ERR_INVALID_STATE);
    assert(live_allocations == before_duplicate);

    fail_allocation = true;
    assert(solar_os_expansion_attach("manual", "no-memory", &binding, 1) ==
           ESP_ERR_NO_MEM);
    fail_allocation = false;
    assert(solar_os_expansion_device_count() == 12);

    claim_result = ESP_ERR_INVALID_STATE;
    assert(solar_os_expansion_attach("manual", "claim-failure", &binding, 1) ==
           ESP_ERR_INVALID_STATE);
    claim_result = ESP_OK;
    assert(live_allocations == 12);
    assert(solar_os_expansion_attach("manual", "claim-failure", &binding, 1) == ESP_OK);
    assert(solar_os_expansion_device_count() == 13);
    assert(solar_os_expansion_detach("claim-failure") == ESP_OK);
    assert(solar_os_expansion_device_count() == 12);
    assert(live_allocations == 12);

    assert(solar_os_expansion_detach("runtime1") == ESP_OK);
    assert(solar_os_expansion_device_count() == 11);
    assert(live_allocations == 11);
    assert(allocation_requests >= 16);

    puts("expansion registry tests passed");
    return 0;
}
