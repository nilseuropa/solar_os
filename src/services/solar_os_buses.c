#include "solar_os_buses.h"

#include <string.h>

#include "esp_attr.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "routed_spi_bus.h"
#include "solar_os_board.h"
#include "solar_os_board_caps.h"
#include "solar_os_config.h"
#include "solar_os_pins.h"
#include "solar_os_resources.h"
#if SOLAR_OS_PACKAGE_SERVICE_I2C && SOLAR_OS_BOARD_HAS_I2C
#include "i2c_bus.h"
#endif
#if SOLAR_OS_PACKAGE_SERVICE_ONEWIRE
#include "solar_os_onewire.h"
#endif
#if SOLAR_OS_PACKAGE_SERVICE_UART && SOLAR_OS_BOARD_HAS_UART
#include "solar_os_port.h"
#include "solar_os_uart.h"
#endif

#define SOLAR_OS_BUS_MAX 8
#define SOLAR_OS_BUS_LEASE_MAX 16

typedef struct {
    bool active;
    size_t bus_index;
    char owner[SOLAR_OS_BUS_OWNER_MAX];
    size_t ref_count;
#if SOLAR_OS_PACKAGE_SERVICE_UART && SOLAR_OS_BOARD_HAS_UART
    solar_os_port_handle_t port;
#endif
} solar_os_bus_lease_t;

typedef struct {
    size_t index;
    uint32_t generation;
    solar_os_bus_info_t info;
    SemaphoreHandle_t mutex;
#if SOLAR_OS_PACKAGE_SERVICE_I2C && SOLAR_OS_BOARD_HAS_I2C
    i2c_master_bus_handle_t i2c_handle;
#endif
#if SOLAR_OS_PACKAGE_SERVICE_UART && SOLAR_OS_BOARD_HAS_UART
    solar_os_port_handle_t uart_port;
#endif
} solar_os_bus_ref_t;

/* Registry metadata is task-only, not device-facing DMA/provider storage. */
static EXT_RAM_BSS_ATTR solar_os_bus_info_t buses[SOLAR_OS_BUS_MAX];
static EXT_RAM_BSS_ATTR solar_os_bus_lease_t leases[SOLAR_OS_BUS_LEASE_MAX];
static bool buses_initialized_here[SOLAR_OS_BUS_MAX];
static SemaphoreHandle_t bus_mutexes[SOLAR_OS_BUS_MAX];
static StaticSemaphore_t bus_mutex_buffers[SOLAR_OS_BUS_MAX];
static uint32_t bus_generations[SOLAR_OS_BUS_MAX];
static size_t bus_refs[SOLAR_OS_BUS_MAX];
#if SOLAR_OS_PACKAGE_SERVICE_I2C && SOLAR_OS_BOARD_HAS_I2C
static i2c_master_bus_handle_t buses_i2c_handles[SOLAR_OS_BUS_MAX];
#endif
static SemaphoreHandle_t buses_mutex;
static StaticSemaphore_t buses_mutex_buffer;
static bool buses_initialized;

static const solar_os_bus_definition_t board_buses[] = SOLAR_OS_BOARD_BUSES;

static bool protocol_valid(solar_os_bus_protocol_t protocol)
{
    return protocol >= SOLAR_OS_BUS_PROTOCOL_I2C &&
        protocol <= SOLAR_OS_BUS_PROTOCOL_MIDI;
}

static bool protocol_uart_backed(solar_os_bus_protocol_t protocol)
{
    return protocol == SOLAR_OS_BUS_PROTOCOL_UART ||
        protocol == SOLAR_OS_BUS_PROTOCOL_MIDI;
}

static bool name_valid(const char *name)
{
    return name != NULL &&
        name[0] != '\0' &&
        strnlen(name, SOLAR_OS_BUS_NAME_MAX) < SOLAR_OS_BUS_NAME_MAX;
}

static bool owner_valid(const char *owner)
{
    return owner != NULL &&
        owner[0] != '\0' &&
        strnlen(owner, SOLAR_OS_BUS_OWNER_MAX) < SOLAR_OS_BUS_OWNER_MAX;
}

static esp_err_t ensure_mutex(void)
{
    if (buses_mutex == NULL) {
        buses_mutex = xSemaphoreCreateMutexStatic(&buses_mutex_buffer);
    }
    if (buses_mutex == NULL) {
        return ESP_ERR_NO_MEM;
    }
    for (size_t i = 0; i < SOLAR_OS_BUS_MAX; i++) {
        if (bus_mutexes[i] == NULL) {
            bus_mutexes[i] = xSemaphoreCreateMutexStatic(&bus_mutex_buffers[i]);
        }
        if (bus_mutexes[i] == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }
    return ESP_OK;
}

static uint32_t next_bus_generation_locked(size_t index)
{
    bus_generations[index]++;
    if (bus_generations[index] == 0) {
        bus_generations[index]++;
    }
    return bus_generations[index];
}

static int find_bus_index_locked(const char *name)
{
    for (size_t i = 0; i < SOLAR_OS_BUS_MAX; i++) {
        if (buses[i].active && strcmp(buses[i].name, name) == 0) {
            return (int)i;
        }
    }
    return -1;
}

static size_t lease_count_locked(size_t bus_index)
{
    size_t count = 0;
    for (size_t i = 0; i < SOLAR_OS_BUS_LEASE_MAX; i++) {
        if (leases[i].active && leases[i].bus_index == bus_index) {
            count += leases[i].ref_count;
        }
    }
    return count;
}

static bool runtime_spi_host_allowed(int host)
{
    return host >= 0 && host < 32 &&
        (SOLAR_OS_BOARD_RUNTIME_SPI_HOST_MASK & (1U << (unsigned)host)) != 0;
}

static bool runtime_uart_port_allowed(int port)
{
    return port >= 0 && port < 32 &&
        (SOLAR_OS_BOARD_RUNTIME_UART_PORT_MASK & (1U << (unsigned)port)) != 0;
}

bool solar_os_bus_runtime_protocol_available(solar_os_bus_protocol_t protocol)
{
    switch (protocol) {
    case SOLAR_OS_BUS_PROTOCOL_I2C:
#if SOLAR_OS_PACKAGE_SERVICE_I2C && SOLAR_OS_BOARD_HAS_I2C
        return solar_os_board_has(SOLAR_OS_BOARD_CAP_EXPANSION_I2C) &&
            solar_os_bus_runtime_endpoint_count(protocol) != 0U;
#else
        return false;
#endif
    case SOLAR_OS_BUS_PROTOCOL_SPI:
#if SOLAR_OS_PACKAGE_SERVICE_SPI && SOLAR_OS_BOARD_HAS_SPI
        return solar_os_board_has(SOLAR_OS_BOARD_CAP_EXPANSION_SPI) &&
            solar_os_bus_runtime_endpoint_count(protocol) != 0U;
#else
        return false;
#endif
    case SOLAR_OS_BUS_PROTOCOL_UART:
    case SOLAR_OS_BUS_PROTOCOL_MIDI:
#if SOLAR_OS_PACKAGE_SERVICE_UART && SOLAR_OS_BOARD_HAS_UART
        return solar_os_board_has(SOLAR_OS_BOARD_CAP_EXPANSION_UART) &&
            solar_os_bus_runtime_endpoint_count(protocol) != 0U;
#else
        return false;
#endif
    case SOLAR_OS_BUS_PROTOCOL_ONEWIRE:
#if SOLAR_OS_PACKAGE_SERVICE_ONEWIRE
        return solar_os_board_has(SOLAR_OS_BOARD_CAP_EXPANSION_GPIO);
#else
        return false;
#endif
    case SOLAR_OS_BUS_PROTOCOL_PS2:
#if SOLAR_OS_PACKAGE_SERVICE_PS2
        return solar_os_board_has(SOLAR_OS_BOARD_CAP_EXPANSION_GPIO);
#else
        return false;
#endif
    default:
        return false;
    }
}

bool solar_os_bus_runtime_endpoint_get(solar_os_bus_protocol_t protocol,
                                       size_t index,
                                       int *endpoint)
{
    if (endpoint == NULL) {
        return false;
    }
    size_t current = 0U;
    for (int candidate = 0; candidate < 32; candidate++) {
        bool allowed = false;
        switch (protocol) {
        case SOLAR_OS_BUS_PROTOCOL_I2C:
#if SOLAR_OS_PACKAGE_SERVICE_I2C && SOLAR_OS_BOARD_HAS_I2C
            allowed = candidate < I2C_NUM_MAX;
#endif
            break;
        case SOLAR_OS_BUS_PROTOCOL_SPI:
            allowed = runtime_spi_host_allowed(candidate);
            break;
        case SOLAR_OS_BUS_PROTOCOL_UART:
        case SOLAR_OS_BUS_PROTOCOL_MIDI:
            allowed = runtime_uart_port_allowed(candidate);
            break;
        default:
            return false;
        }
        if (allowed && current++ == index) {
            *endpoint = candidate;
            return true;
        }
    }
    return false;
}

size_t solar_os_bus_runtime_endpoint_count(solar_os_bus_protocol_t protocol)
{
    size_t count = 0U;
    int endpoint = -1;
    while (solar_os_bus_runtime_endpoint_get(protocol, count, &endpoint)) {
        count++;
    }
    return count;
}

static bool spi_host_registered_locked(int host)
{
    for (size_t i = 0; i < SOLAR_OS_BUS_MAX; i++) {
        if (buses[i].active && buses[i].attached &&
            buses[i].protocol == SOLAR_OS_BUS_PROTOCOL_SPI &&
            buses[i].config.spi.host == host) {
            return true;
        }
    }
    return false;
}

static bool i2c_port_registered_locked(int port)
{
    for (size_t i = 0; i < SOLAR_OS_BUS_MAX; i++) {
        if (buses[i].active && buses[i].attached &&
            buses[i].protocol == SOLAR_OS_BUS_PROTOCOL_I2C &&
            buses[i].config.i2c.port == port) {
            return true;
        }
    }
    return false;
}

static bool uart_port_registered_locked(int port)
{
    for (size_t i = 0; i < SOLAR_OS_BUS_MAX; i++) {
        if (buses[i].active && buses[i].attached &&
            protocol_uart_backed(buses[i].protocol) &&
            buses[i].config.uart.port == port) {
            return true;
        }
    }
    return false;
}

static int available_runtime_uart_port_locked(void)
{
    for (int port = 0; port < 32; port++) {
        if (runtime_uart_port_allowed(port) &&
            !uart_port_registered_locked(port)) {
            return port;
        }
    }
    return -1;
}

static bool spi_cs_allowed(const solar_os_bus_spi_config_t *config, int pin)
{
    for (size_t i = 0; config != NULL && i < config->cs_count; i++) {
        if (config->cs[i].pin == pin) {
            return true;
        }
    }
    return false;
}

static void bus_resource_owner(const char *name, char *owner, size_t owner_size)
{
    if (owner == NULL || owner_size == 0) {
        return;
    }
    owner[0] = '\0';
    if (name != NULL) {
        strlcpy(owner, "bus:", owner_size);
        strlcat(owner, name, owner_size);
    }
}

static bool definition_signals_routable(const solar_os_bus_definition_t *definition)
{
    if (definition == NULL) {
        return false;
    }
    switch (definition->protocol) {
    case SOLAR_OS_BUS_PROTOCOL_I2C:
        return solar_os_pin_is_routable(definition->config.i2c.sda_pin) &&
            solar_os_pin_is_routable(definition->config.i2c.scl_pin);
    case SOLAR_OS_BUS_PROTOCOL_SPI:
        if (!solar_os_pin_is_routable(definition->config.spi.sclk_pin) ||
            !solar_os_pin_is_routable(definition->config.spi.mosi_pin) ||
            (definition->config.spi.miso_pin >= 0 &&
             !solar_os_pin_is_routable(definition->config.spi.miso_pin))) {
            return false;
        }
        for (size_t i = 0; i < definition->config.spi.cs_count; i++) {
            if (!solar_os_pin_is_routable(definition->config.spi.cs[i].pin)) {
                return false;
            }
        }
        return true;
    case SOLAR_OS_BUS_PROTOCOL_UART:
    case SOLAR_OS_BUS_PROTOCOL_MIDI:
        return solar_os_pin_is_routable(definition->config.uart.tx_pin) &&
            solar_os_pin_is_routable(definition->config.uart.rx_pin);
    case SOLAR_OS_BUS_PROTOCOL_ONEWIRE:
        return solar_os_pin_is_routable(definition->config.onewire.pin);
    case SOLAR_OS_BUS_PROTOCOL_PS2:
        return solar_os_pin_is_routable(definition->config.ps2.clock_pin) &&
            solar_os_pin_is_routable(definition->config.ps2.data_pin);
    default:
        return false;
    }
}

static size_t bus_resource_requests(const solar_os_bus_info_t *info,
                                    solar_os_resource_request_t *requests,
                                    size_t capacity)
{
    if (info == NULL || requests == NULL) {
        return 0;
    }
    size_t count = 0;
    switch (info->protocol) {
    case SOLAR_OS_BUS_PROTOCOL_I2C:
        if (capacity < 3) {
            return 0;
        }
        requests[count++] = (solar_os_resource_request_t) {
            .kind = SOLAR_OS_RESOURCE_I2C_PORT,
            .primary = info->config.i2c.port,
            .secondary = -1,
            .label = "i2c-port",
        };
        requests[count++] = (solar_os_resource_request_t) {
            .kind = SOLAR_OS_RESOURCE_GPIO_PIN,
            .primary = info->config.i2c.sda_pin,
            .secondary = -1,
            .label = "i2c-sda",
        };
        requests[count++] = (solar_os_resource_request_t) {
            .kind = SOLAR_OS_RESOURCE_GPIO_PIN,
            .primary = info->config.i2c.scl_pin,
            .secondary = -1,
            .label = "i2c-scl",
        };
        break;
    case SOLAR_OS_BUS_PROTOCOL_SPI:
        if (capacity < 3U + (info->config.spi.miso_pin >= 0 ? 1U : 0U)) {
            return 0;
        }
        requests[count++] = (solar_os_resource_request_t) {
            .kind = SOLAR_OS_RESOURCE_SPI_HOST,
            .primary = info->config.spi.host,
            .secondary = -1,
            .label = "spi-host",
        };
        requests[count++] = (solar_os_resource_request_t) {
            .kind = SOLAR_OS_RESOURCE_GPIO_PIN,
            .primary = info->config.spi.sclk_pin,
            .secondary = -1,
            .label = "spi-sclk",
        };
        requests[count++] = (solar_os_resource_request_t) {
            .kind = SOLAR_OS_RESOURCE_GPIO_PIN,
            .primary = info->config.spi.mosi_pin,
            .secondary = -1,
            .label = "spi-mosi",
        };
        if (info->config.spi.miso_pin >= 0) {
            requests[count++] = (solar_os_resource_request_t) {
                .kind = SOLAR_OS_RESOURCE_GPIO_PIN,
                .primary = info->config.spi.miso_pin,
                .secondary = -1,
                .label = "spi-miso",
            };
        }
        break;
    case SOLAR_OS_BUS_PROTOCOL_UART:
    case SOLAR_OS_BUS_PROTOCOL_MIDI:
        if (capacity < 3) {
            return 0;
        }
        requests[count++] = (solar_os_resource_request_t) {
            .kind = SOLAR_OS_RESOURCE_UART_PORT,
            .primary = info->config.uart.port,
            .secondary = -1,
            .label = info->protocol == SOLAR_OS_BUS_PROTOCOL_MIDI
                ? "midi-port" : "uart-port",
        };
        requests[count++] = (solar_os_resource_request_t) {
            .kind = SOLAR_OS_RESOURCE_GPIO_PIN,
            .primary = info->config.uart.tx_pin,
            .secondary = -1,
            .label = info->protocol == SOLAR_OS_BUS_PROTOCOL_MIDI
                ? "midi-tx" : "uart-tx",
        };
        requests[count++] = (solar_os_resource_request_t) {
            .kind = SOLAR_OS_RESOURCE_GPIO_PIN,
            .primary = info->config.uart.rx_pin,
            .secondary = -1,
            .label = info->protocol == SOLAR_OS_BUS_PROTOCOL_MIDI
                ? "midi-rx" : "uart-rx",
        };
        break;
    case SOLAR_OS_BUS_PROTOCOL_ONEWIRE:
        if (capacity < 1) {
            return 0;
        }
        requests[count++] = (solar_os_resource_request_t) {
            .kind = SOLAR_OS_RESOURCE_GPIO_PIN,
            .primary = info->config.onewire.pin,
            .secondary = -1,
            .label = "onewire",
        };
        break;
    case SOLAR_OS_BUS_PROTOCOL_PS2:
        if (capacity < 2) {
            return 0;
        }
        requests[count++] = (solar_os_resource_request_t) {
            .kind = SOLAR_OS_RESOURCE_GPIO_PIN,
            .primary = info->config.ps2.clock_pin,
            .secondary = -1,
            .label = "ps2-clock",
        };
        requests[count++] = (solar_os_resource_request_t) {
            .kind = SOLAR_OS_RESOURCE_GPIO_PIN,
            .primary = info->config.ps2.data_pin,
            .secondary = -1,
            .label = "ps2-data",
        };
        break;
    default:
        break;
    }
    return count;
}

static esp_err_t claim_bus_resources_locked(size_t bus_index)
{
    solar_os_resource_request_t requests[SOLAR_OS_RESOURCE_BUNDLE_MAX];
    const size_t request_count = bus_resource_requests(&buses[bus_index],
                                                       requests,
                                                       SOLAR_OS_RESOURCE_BUNDLE_MAX);
    if (request_count == 0) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    char owner[SOLAR_OS_RESOURCE_OWNER_MAX];
    bus_resource_owner(buses[bus_index].name, owner, sizeof(owner));
    return solar_os_resource_claim_bundle(requests, request_count, owner, NULL);
}

static void release_bus_resources_locked(size_t bus_index)
{
    char owner[SOLAR_OS_RESOURCE_OWNER_MAX];
    bus_resource_owner(buses[bus_index].name, owner, sizeof(owner));
    (void)solar_os_resource_release_owner(owner);
}

static bool definition_valid(const solar_os_bus_definition_t *definition)
{
    if (definition == NULL ||
        !name_valid(definition->name) ||
        !protocol_valid(definition->protocol) ||
        definition->origin > SOLAR_OS_BUS_ORIGIN_RUNTIME ||
        definition->sharing > SOLAR_OS_BUS_EXCLUSIVE) {
        return false;
    }

    bool config_valid = false;
    switch (definition->protocol) {
    case SOLAR_OS_BUS_PROTOCOL_I2C:
        config_valid = definition->config.i2c.port >= 0 &&
#if SOLAR_OS_PACKAGE_SERVICE_I2C && SOLAR_OS_BOARD_HAS_I2C
            definition->config.i2c.port < I2C_NUM_MAX &&
#endif
            definition->config.i2c.sda_pin >= 0 &&
            definition->config.i2c.scl_pin >= 0 &&
            definition->config.i2c.sda_pin != definition->config.i2c.scl_pin &&
            definition->config.i2c.speed_hz > 0 &&
            definition->config.i2c.speed_hz <= SOLAR_OS_BUS_I2C_MAX_SPEED_HZ;
        break;
    case SOLAR_OS_BUS_PROTOCOL_SPI:
        config_valid = definition->config.spi.host >= 0 &&
            definition->config.spi.sclk_pin >= 0 &&
            definition->config.spi.mosi_pin >= 0 &&
            definition->config.spi.miso_pin >= -1 &&
            definition->config.spi.sclk_pin != definition->config.spi.mosi_pin &&
            (definition->config.spi.miso_pin < 0 ||
             (definition->config.spi.miso_pin != definition->config.spi.sclk_pin &&
              definition->config.spi.miso_pin != definition->config.spi.mosi_pin)) &&
            definition->config.spi.max_transfer_size > 0 &&
            definition->config.spi.cs_count <= SOLAR_OS_BUS_SPI_CS_MAX;
        for (size_t i = 0; config_valid && i < definition->config.spi.cs_count; i++) {
            config_valid = name_valid(definition->config.spi.cs[i].name) &&
                definition->config.spi.cs[i].pin >= 0 &&
                definition->config.spi.cs[i].pin != definition->config.spi.sclk_pin &&
                definition->config.spi.cs[i].pin != definition->config.spi.mosi_pin &&
                definition->config.spi.cs[i].pin != definition->config.spi.miso_pin;
            for (size_t j = 0; config_valid && j < i; j++) {
                config_valid = definition->config.spi.cs[j].pin != definition->config.spi.cs[i].pin &&
                    strcmp(definition->config.spi.cs[j].name,
                           definition->config.spi.cs[i].name) != 0;
            }
        }
        break;
    case SOLAR_OS_BUS_PROTOCOL_UART:
    case SOLAR_OS_BUS_PROTOCOL_MIDI:
        config_valid = definition->config.uart.port >= 0 &&
#if SOLAR_OS_PACKAGE_SERVICE_UART && SOLAR_OS_BOARD_HAS_UART
            definition->config.uart.port < UART_NUM_MAX &&
#endif
            definition->config.uart.tx_pin >= 0 &&
            definition->config.uart.rx_pin >= 0 &&
            definition->config.uart.tx_pin != definition->config.uart.rx_pin &&
            definition->config.uart.baud_rate >= SOLAR_OS_BUS_UART_MIN_BAUD_RATE &&
            definition->config.uart.baud_rate <= SOLAR_OS_BUS_UART_MAX_BAUD_RATE;
        break;
    case SOLAR_OS_BUS_PROTOCOL_ONEWIRE:
        config_valid = definition->config.onewire.pin >= 0;
        break;
    case SOLAR_OS_BUS_PROTOCOL_PS2:
        config_valid = definition->config.ps2.clock_pin >= 0 &&
            definition->config.ps2.data_pin >= 0 &&
            definition->config.ps2.clock_pin != definition->config.ps2.data_pin;
        break;
    default:
        return false;
    }
    if (!config_valid || definition->origin == SOLAR_OS_BUS_ORIGIN_BOARD) {
        return config_valid;
    }

    switch (definition->protocol) {
    case SOLAR_OS_BUS_PROTOCOL_I2C:
        return solar_os_pin_is_routable(definition->config.i2c.sda_pin) &&
            solar_os_pin_is_routable(definition->config.i2c.scl_pin);
    case SOLAR_OS_BUS_PROTOCOL_SPI:
        if (definition->config.spi.cs_count == 0 ||
            !runtime_spi_host_allowed(definition->config.spi.host) ||
            !solar_os_pin_is_routable(definition->config.spi.sclk_pin) ||
            !solar_os_pin_is_routable(definition->config.spi.mosi_pin) ||
            (definition->config.spi.miso_pin >= 0 &&
             !solar_os_pin_is_routable(definition->config.spi.miso_pin))) {
            return false;
        }
        for (size_t i = 0; i < definition->config.spi.cs_count; i++) {
            if (!solar_os_pin_is_routable(definition->config.spi.cs[i].pin)) {
                return false;
            }
        }
        return true;
    case SOLAR_OS_BUS_PROTOCOL_UART:
    case SOLAR_OS_BUS_PROTOCOL_MIDI:
        return runtime_uart_port_allowed(definition->config.uart.port) &&
            solar_os_pin_is_routable(definition->config.uart.tx_pin) &&
            solar_os_pin_is_routable(definition->config.uart.rx_pin);
    case SOLAR_OS_BUS_PROTOCOL_ONEWIRE:
        return solar_os_pin_is_routable(definition->config.onewire.pin);
    case SOLAR_OS_BUS_PROTOCOL_PS2:
        return solar_os_pin_is_routable(definition->config.ps2.clock_pin) &&
            solar_os_pin_is_routable(definition->config.ps2.data_pin);
    default:
        return false;
    }
}

static bool protocol_service_available(solar_os_bus_protocol_t protocol)
{
    switch (protocol) {
    case SOLAR_OS_BUS_PROTOCOL_I2C:
#if SOLAR_OS_PACKAGE_SERVICE_I2C && SOLAR_OS_BOARD_HAS_I2C
        return true;
#else
        return false;
#endif
    case SOLAR_OS_BUS_PROTOCOL_SPI:
#if SOLAR_OS_PACKAGE_SERVICE_SPI && SOLAR_OS_BOARD_HAS_SPI
        return true;
#else
        return false;
#endif
    case SOLAR_OS_BUS_PROTOCOL_UART:
    case SOLAR_OS_BUS_PROTOCOL_MIDI:
#if SOLAR_OS_PACKAGE_SERVICE_UART && SOLAR_OS_BOARD_HAS_UART
        return true;
#else
        return false;
#endif
    case SOLAR_OS_BUS_PROTOCOL_ONEWIRE:
#if SOLAR_OS_PACKAGE_SERVICE_ONEWIRE && SOLAR_OS_BOARD_HAS_GPIO
        return true;
#else
        return false;
#endif
    case SOLAR_OS_BUS_PROTOCOL_PS2:
#if SOLAR_OS_PACKAGE_SERVICE_PS2 && SOLAR_OS_BOARD_HAS_GPIO
        return true;
#else
        return false;
#endif
    default:
        return false;
    }
}

static bool protocol_runtime_available(solar_os_bus_protocol_t protocol)
{
    if (!protocol_service_available(protocol)) {
        return false;
    }
    switch (protocol) {
    case SOLAR_OS_BUS_PROTOCOL_I2C:
        return SOLAR_OS_BOARD_HAS_EXPANSION_I2C;
    case SOLAR_OS_BUS_PROTOCOL_SPI:
        return SOLAR_OS_BOARD_HAS_EXPANSION_SPI;
    case SOLAR_OS_BUS_PROTOCOL_UART:
    case SOLAR_OS_BUS_PROTOCOL_MIDI:
        return SOLAR_OS_BOARD_HAS_EXPANSION_UART;
    case SOLAR_OS_BUS_PROTOCOL_ONEWIRE:
    case SOLAR_OS_BUS_PROTOCOL_PS2:
        return SOLAR_OS_BOARD_HAS_EXPANSION_GPIO;
    default:
        return false;
    }
}

static esp_err_t register_locked(const solar_os_bus_definition_t *definition)
{
    if (!definition_valid(definition)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (find_bus_index_locked(definition->name) >= 0) {
        return ESP_ERR_INVALID_STATE;
    }

    for (size_t i = 0; i < SOLAR_OS_BUS_MAX; i++) {
        if (buses[i].active) {
            continue;
        }
        buses[i] = (solar_os_bus_info_t) {
            .active = true,
            .detachable = definition->origin == SOLAR_OS_BUS_ORIGIN_RUNTIME ||
                definition_signals_routable(definition),
            .id = i,
            .protocol = definition->protocol,
            .origin = definition->origin,
            .sharing = definition->sharing,
            .config = definition->config,
        };
        (void)next_bus_generation_locked(i);
        strlcpy(buses[i].name, definition->name, sizeof(buses[i].name));
        return ESP_OK;
    }
    return ESP_ERR_NO_MEM;
}

static esp_err_t register_board_bus_locked(const solar_os_bus_definition_t *definition)
{
    if (definition == NULL || definition->name == NULL || definition->name[0] == '\0') {
        return ESP_OK;
    }
    if (!protocol_service_available(definition->protocol)) {
        /* A board manifest may describe optional buses that a lean flavor does
         * not expose. Fixed devices select their required protocol service via
         * package dependencies, so an unavailable protocol here means this bus
         * is unused and must not roll back unrelated board buses. */
        return ESP_OK;
    }
    if (definition->origin != SOLAR_OS_BUS_ORIGIN_BOARD) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t ret = register_locked(definition);
    if (ret != ESP_OK) {
        return ret;
    }
    const int index = find_bus_index_locked(definition->name);
    ret = index >= 0 ? claim_bus_resources_locked((size_t)index) : ESP_ERR_NOT_FOUND;
    if (ret == ESP_OK && definition->protocol == SOLAR_OS_BUS_PROTOCOL_SPI) {
        const solar_os_bus_spi_config_t *config = &definition->config.spi;
        /* Keep every shared-bus peripheral deselected before an early board
         * device can release its power rail. Preload the output latches first
         * so enabling the GPIO outputs cannot pulse a chip select low. */
        for (size_t i = 0; ret == ESP_OK && i < config->cs_count; i++) {
            ret = gpio_set_level((gpio_num_t)config->cs[i].pin, 1);
        }
        for (size_t i = 0; ret == ESP_OK && i < config->cs_count; i++) {
            ret = gpio_set_direction((gpio_num_t)config->cs[i].pin,
                                     GPIO_MODE_OUTPUT);
        }
        if (ret != ESP_OK) {
            release_bus_resources_locked((size_t)index);
        }
    }
#if SOLAR_OS_PACKAGE_SERVICE_UART && SOLAR_OS_BOARD_HAS_UART
    if (ret == ESP_OK && protocol_uart_backed(definition->protocol)) {
        ret = solar_os_uart_register_bus(definition->name,
                                         &definition->config.uart,
                                         true);
        if (ret != ESP_OK) {
            release_bus_resources_locked((size_t)index);
        }
    }
#endif
    if (ret == ESP_OK) {
        buses[index].attached = true;
    } else if (index >= 0) {
        memset(&buses[index], 0, sizeof(buses[index]));
    }
    return ret;
}

static esp_err_t start_i2c_locked(size_t bus_index)
{
#if SOLAR_OS_PACKAGE_SERVICE_I2C && SOLAR_OS_BOARD_HAS_I2C
    const solar_os_bus_i2c_config_t *config = &buses[bus_index].config.i2c;
    const i2c_bus_config_t driver_config = {
        .port = config->port,
        .sda_pin = (gpio_num_t)config->sda_pin,
        .scl_pin = (gpio_num_t)config->scl_pin,
        .speed_hz = config->speed_hz,
    };
    bool primary = false;
    /* Legacy drivers always use the board's primary wiring, regardless
     * of which named controller was acquired first. */
#if defined(SOLAR_OS_BOARD_I2C_PORT) && \
    defined(SOLAR_OS_BOARD_PIN_I2C_SDA) && defined(SOLAR_OS_BOARD_PIN_I2C_SCL)
    primary = buses[bus_index].origin == SOLAR_OS_BUS_ORIGIN_BOARD &&
        config->port == SOLAR_OS_BOARD_I2C_PORT &&
        config->sda_pin == SOLAR_OS_BOARD_PIN_I2C_SDA &&
        config->scl_pin == SOLAR_OS_BOARD_PIN_I2C_SCL;
#endif
    const esp_err_t ret = primary
        ? i2c_bus_start_default_config(&driver_config,
                                        &buses_i2c_handles[bus_index],
                                        &buses_initialized_here[bus_index])
        : i2c_bus_start_config(&driver_config,
                                buses[bus_index].origin == SOLAR_OS_BUS_ORIGIN_BOARD,
                                &buses_i2c_handles[bus_index],
                                &buses_initialized_here[bus_index]);
    if (ret == ESP_OK) {
        buses[bus_index].ready = true;
    }
    return ret;
#else
    (void)bus_index;
    return ESP_ERR_NOT_SUPPORTED;
#endif
}

static esp_err_t stop_i2c_locked(size_t bus_index)
{
#if SOLAR_OS_PACKAGE_SERVICE_I2C && SOLAR_OS_BOARD_HAS_I2C
    if (buses_i2c_handles[bus_index] == NULL) {
        buses[bus_index].ready = false;
        buses_initialized_here[bus_index] = false;
        return ESP_OK;
    }
    const solar_os_bus_i2c_config_t *config = &buses[bus_index].config.i2c;
    const i2c_bus_config_t driver_config = {
        .port = config->port,
        .sda_pin = (gpio_num_t)config->sda_pin,
        .scl_pin = (gpio_num_t)config->scl_pin,
        .speed_hz = config->speed_hz,
    };
    const esp_err_t ret = i2c_bus_stop_config(&driver_config,
                                               buses_i2c_handles[bus_index],
                                               buses_initialized_here[bus_index]);
    if (ret == ESP_OK) {
        buses_i2c_handles[bus_index] = NULL;
        buses[bus_index].ready = false;
        buses_initialized_here[bus_index] = false;
    }
    return ret;
#else
    (void)bus_index;
    return ESP_ERR_NOT_SUPPORTED;
#endif
}

static esp_err_t start_onewire_locked(size_t bus_index)
{
#if SOLAR_OS_PACKAGE_SERVICE_ONEWIRE
    const esp_err_t ret = solar_os_onewire_init();
    if (ret == ESP_OK) {
        buses[bus_index].ready = true;
    }
    return ret;
#else
    (void)bus_index;
    return ESP_ERR_NOT_SUPPORTED;
#endif
}

static esp_err_t attach_bus_locked(size_t bus_index, bool attach_uart)
{
    if (buses[bus_index].attached) {
        return ESP_OK;
    }
    esp_err_t ret = claim_bus_resources_locked(bus_index);
#if SOLAR_OS_PACKAGE_SERVICE_UART && SOLAR_OS_BOARD_HAS_UART
    if (ret == ESP_OK && attach_uart &&
        protocol_uart_backed(buses[bus_index].protocol)) {
        ret = solar_os_uart_bus_attach(buses[bus_index].name);
    }
#else
    (void)attach_uart;
#endif
    if (ret == ESP_OK) {
        buses[bus_index].attached = true;
    } else {
        release_bus_resources_locked(bus_index);
    }
    return ret;
}

static esp_err_t detach_bus_locked(size_t bus_index, bool detach_uart)
{
    if (!buses[bus_index].attached) {
        return ESP_OK;
    }
    if (lease_count_locked(bus_index) > 0 || bus_refs[bus_index] > 0) {
        return ESP_ERR_INVALID_STATE;
    }

    esp_err_t ret = ESP_OK;
#if SOLAR_OS_PACKAGE_SERVICE_UART && SOLAR_OS_BOARD_HAS_UART
    if (detach_uart && protocol_uart_backed(buses[bus_index].protocol)) {
        ret = solar_os_uart_bus_detach(buses[bus_index].name);
    }
#else
    (void)detach_uart;
#endif
    if (ret == ESP_OK && buses[bus_index].protocol == SOLAR_OS_BUS_PROTOCOL_I2C &&
        buses[bus_index].ready) {
        ret = stop_i2c_locked(bus_index);
    }
    if (ret == ESP_OK && buses[bus_index].protocol == SOLAR_OS_BUS_PROTOCOL_SPI &&
        buses[bus_index].ready) {
        ret = solar_os_routed_spi_stop(&buses[bus_index].config.spi,
                                       buses_initialized_here[bus_index]);
        if (ret == ESP_OK) {
            buses_initialized_here[bus_index] = false;
        }
    }
    if (ret != ESP_OK) {
        return ret;
    }
    release_bus_resources_locked(bus_index);
    buses[bus_index].attached = false;
    buses[bus_index].ready = false;
    return ESP_OK;
}

esp_err_t solar_os_buses_init(void)
{
    esp_err_t ret = ensure_mutex();
    if (ret != ESP_OK) {
        return ret;
    }

    xSemaphoreTake(buses_mutex, portMAX_DELAY);
    if (buses_initialized) {
        xSemaphoreGive(buses_mutex);
        return ESP_OK;
    }

    for (size_t i = 0; ret == ESP_OK && i < sizeof(board_buses) / sizeof(board_buses[0]); i++) {
        ret = register_board_bus_locked(&board_buses[i]);
    }
    if (ret == ESP_OK) {
        buses_initialized = true;
    } else {
        for (size_t i = 0; i < SOLAR_OS_BUS_MAX; i++) {
            if (buses[i].active && buses[i].attached) {
                release_bus_resources_locked(i);
            }
        }
        memset(buses, 0, sizeof(buses));
    }
    xSemaphoreGive(buses_mutex);
    return ret;
}

esp_err_t solar_os_bus_register(const solar_os_bus_definition_t *definition)
{
    esp_err_t ret = solar_os_buses_init();
    if (ret != ESP_OK) {
        return ret;
    }
    if (definition == NULL || definition->origin != SOLAR_OS_BUS_ORIGIN_RUNTIME) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!protocol_runtime_available(definition->protocol)) {
        return ESP_ERR_NOT_SUPPORTED;
    }

    xSemaphoreTake(buses_mutex, portMAX_DELAY);
    solar_os_bus_definition_t resolved = *definition;
    if (resolved.protocol == SOLAR_OS_BUS_PROTOCOL_MIDI &&
        resolved.config.uart.port < 0) {
        resolved.config.uart.port = available_runtime_uart_port_locked();
        if (resolved.config.uart.port < 0) {
            xSemaphoreGive(buses_mutex);
            return ESP_ERR_NOT_FOUND;
        }
    }
    if (!definition_valid(&resolved)) {
        xSemaphoreGive(buses_mutex);
        return ESP_ERR_INVALID_ARG;
    }
    const bool endpoint_registered = resolved.protocol == SOLAR_OS_BUS_PROTOCOL_SPI
        ? spi_host_registered_locked(resolved.config.spi.host)
        : resolved.protocol == SOLAR_OS_BUS_PROTOCOL_I2C
            ? i2c_port_registered_locked(resolved.config.i2c.port)
            : protocol_uart_backed(resolved.protocol)
                ? uart_port_registered_locked(resolved.config.uart.port)
                : false;
    if (find_bus_index_locked(resolved.name) >= 0 || endpoint_registered) {
        ret = ESP_ERR_INVALID_STATE;
    } else {
        ret = register_locked(&resolved);
        const int index = ret == ESP_OK
            ? find_bus_index_locked(resolved.name)
            : -1;
        if (ret == ESP_OK && index >= 0) {
            ret = claim_bus_resources_locked((size_t)index);
#if SOLAR_OS_PACKAGE_SERVICE_UART && SOLAR_OS_BOARD_HAS_UART
            if (ret == ESP_OK && protocol_uart_backed(resolved.protocol)) {
                ret = solar_os_uart_register_bus(resolved.name,
                                                 &resolved.config.uart,
                                                 false);
                if (ret != ESP_OK) {
                    release_bus_resources_locked((size_t)index);
                }
            }
#endif
            if (ret == ESP_OK) {
                buses[index].attached = true;
            } else {
                memset(&buses[index], 0, sizeof(buses[index]));
            }
        }
    }
    xSemaphoreGive(buses_mutex);
    return ret;
}

esp_err_t solar_os_bus_attach(const char *name)
{
    if (!name_valid(name)) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t ret = solar_os_buses_init();
    if (ret != ESP_OK) {
        return ret;
    }
    xSemaphoreTake(buses_mutex, portMAX_DELAY);
    const int index = find_bus_index_locked(name);
    if (index < 0) {
        ret = ESP_ERR_NOT_FOUND;
    } else if (buses[index].attached) {
        ret = ESP_OK;
    } else if (!buses[index].detachable) {
        ret = ESP_ERR_NOT_ALLOWED;
    } else {
        ret = attach_bus_locked((size_t)index, true);
    }
    xSemaphoreGive(buses_mutex);
    return ret;
}

esp_err_t solar_os_bus_detach(const char *name)
{
    if (!name_valid(name)) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t ret = solar_os_buses_init();
    if (ret != ESP_OK) {
        return ret;
    }
    xSemaphoreTake(buses_mutex, portMAX_DELAY);
    const int index = find_bus_index_locked(name);
    if (index < 0) {
        ret = ESP_ERR_NOT_FOUND;
    } else if (!buses[index].detachable) {
        ret = ESP_ERR_NOT_ALLOWED;
    } else {
        ret = detach_bus_locked((size_t)index, true);
    }
    xSemaphoreGive(buses_mutex);
    return ret;
}

esp_err_t solar_os_bus_unregister(const char *name)
{
    if (!name_valid(name)) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t ret = solar_os_buses_init();
    if (ret != ESP_OK) {
        return ret;
    }

    xSemaphoreTake(buses_mutex, portMAX_DELAY);
    const int index = find_bus_index_locked(name);
    if (index < 0) {
        ret = ESP_ERR_NOT_FOUND;
    } else if (buses[index].origin != SOLAR_OS_BUS_ORIGIN_RUNTIME) {
        ret = ESP_ERR_NOT_ALLOWED;
    } else if (lease_count_locked((size_t)index) > 0) {
        ret = ESP_ERR_INVALID_STATE;
    } else {
        ret = detach_bus_locked((size_t)index, true);
        if (ret != ESP_OK) {
            xSemaphoreGive(buses_mutex);
            return ret;
        }
#if SOLAR_OS_PACKAGE_SERVICE_UART && SOLAR_OS_BOARD_HAS_UART
        if (protocol_uart_backed(buses[index].protocol)) {
            ret = solar_os_uart_unregister_bus(buses[index].name);
            if (ret != ESP_OK) {
                xSemaphoreGive(buses_mutex);
                return ret;
            }
        }
#endif
        memset(&buses[index], 0, sizeof(buses[index]));
#if SOLAR_OS_PACKAGE_SERVICE_I2C && SOLAR_OS_BOARD_HAS_I2C
        buses_i2c_handles[index] = NULL;
#endif
        buses_initialized_here[index] = false;
        ret = ESP_OK;
    }
    xSemaphoreGive(buses_mutex);
    return ret;
}

size_t solar_os_bus_count(void)
{
    if (solar_os_buses_init() != ESP_OK) {
        return 0;
    }
    size_t count = 0;
    xSemaphoreTake(buses_mutex, portMAX_DELAY);
    for (size_t i = 0; i < SOLAR_OS_BUS_MAX; i++) {
        if (buses[i].active) {
            count++;
        }
    }
    xSemaphoreGive(buses_mutex);
    return count;
}

size_t solar_os_bus_count_protocol(solar_os_bus_protocol_t protocol)
{
    if (!protocol_valid(protocol) || solar_os_buses_init() != ESP_OK) {
        return 0;
    }
    size_t count = 0;
    xSemaphoreTake(buses_mutex, portMAX_DELAY);
    for (size_t i = 0; i < SOLAR_OS_BUS_MAX; i++) {
        if (buses[i].active && buses[i].protocol == protocol) {
            count++;
        }
    }
    xSemaphoreGive(buses_mutex);
    return count;
}

static void refresh_uart_config(solar_os_bus_info_t *info)
{
#if SOLAR_OS_PACKAGE_SERVICE_UART && SOLAR_OS_BOARD_HAS_UART
    if (info != NULL && protocol_uart_backed(info->protocol)) {
        solar_os_uart_status_t status;
        if (solar_os_uart_get_bus_status(info->name, &status)) {
            info->config.uart.baud_rate = status.baud_rate;
            info->ready = status.initialized;
        }
    }
#else
    (void)info;
#endif
}

bool solar_os_bus_get(size_t index, solar_os_bus_info_t *info)
{
    if (info == NULL || solar_os_buses_init() != ESP_OK) {
        return false;
    }
    size_t current = 0;
    bool found = false;
    xSemaphoreTake(buses_mutex, portMAX_DELAY);
    for (size_t i = 0; i < SOLAR_OS_BUS_MAX; i++) {
        if (!buses[i].active) {
            continue;
        }
        if (current++ == index) {
            *info = buses[i];
            info->lease_count = lease_count_locked(i);
            found = true;
            break;
        }
    }
    xSemaphoreGive(buses_mutex);
    if (found) {
        refresh_uart_config(info);
    }
    return found;
}

bool solar_os_bus_get_protocol(solar_os_bus_protocol_t protocol,
                               size_t index,
                               solar_os_bus_info_t *info)
{
    if (info == NULL || !protocol_valid(protocol) || solar_os_buses_init() != ESP_OK) {
        return false;
    }
    size_t current = 0;
    bool found = false;
    xSemaphoreTake(buses_mutex, portMAX_DELAY);
    for (size_t i = 0; i < SOLAR_OS_BUS_MAX; i++) {
        if (!buses[i].active || buses[i].protocol != protocol) {
            continue;
        }
        if (current++ == index) {
            *info = buses[i];
            info->lease_count = lease_count_locked(i);
            found = true;
            break;
        }
    }
    xSemaphoreGive(buses_mutex);
    if (found) {
        refresh_uart_config(info);
    }
    return found;
}

bool solar_os_bus_find(const char *name,
                       solar_os_bus_protocol_t protocol,
                       solar_os_bus_info_t *info)
{
    if (!name_valid(name) || !protocol_valid(protocol) || solar_os_buses_init() != ESP_OK) {
        return false;
    }
    bool found = false;
    xSemaphoreTake(buses_mutex, portMAX_DELAY);
    const int index = find_bus_index_locked(name);
    if (index >= 0 && buses[index].protocol == protocol) {
        if (info != NULL) {
            *info = buses[index];
            info->lease_count = lease_count_locked((size_t)index);
        }
        found = true;
    }
    xSemaphoreGive(buses_mutex);
    if (found && info != NULL) {
        refresh_uart_config(info);
    }
    return found;
}

esp_err_t solar_os_bus_i2c_get_handle(const char *name,
                                      i2c_master_bus_handle_t *handle,
                                      int *port)
{
    if (!name_valid(name) || handle == NULL ||
        solar_os_buses_init() != ESP_OK) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t ret = ESP_ERR_NOT_FOUND;
    xSemaphoreTake(buses_mutex, portMAX_DELAY);
    const int index = find_bus_index_locked(name);
    if (index >= 0 && buses[index].protocol == SOLAR_OS_BUS_PROTOCOL_I2C) {
#if SOLAR_OS_PACKAGE_SERVICE_I2C && SOLAR_OS_BOARD_HAS_I2C
        if (buses[index].ready && buses_i2c_handles[index] != NULL) {
            *handle = buses_i2c_handles[index];
            if (port != NULL) {
                *port = buses[index].config.i2c.port;
            }
            ret = ESP_OK;
        } else {
            ret = ESP_ERR_INVALID_STATE;
        }
#else
        ret = ESP_ERR_NOT_SUPPORTED;
#endif
    }
    xSemaphoreGive(buses_mutex);
    return ret;
}

esp_err_t solar_os_bus_acquire(const char *name,
                               solar_os_bus_protocol_t protocol,
                               const char *owner)
{
    if (!name_valid(name) || !protocol_valid(protocol) || !owner_valid(owner)) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t ret = solar_os_buses_init();
    if (ret != ESP_OK) {
        return ret;
    }

    xSemaphoreTake(buses_mutex, portMAX_DELAY);
    const int bus_index = find_bus_index_locked(name);
    if (bus_index < 0 || buses[bus_index].protocol != protocol) {
        xSemaphoreGive(buses_mutex);
        return ESP_ERR_NOT_FOUND;
    }
    if (!buses[bus_index].attached) {
        xSemaphoreGive(buses_mutex);
        return ESP_ERR_INVALID_STATE;
    }

    solar_os_bus_lease_t *free_lease = NULL;
    for (size_t i = 0; i < SOLAR_OS_BUS_LEASE_MAX; i++) {
        solar_os_bus_lease_t *lease = &leases[i];
        if (!lease->active) {
            if (free_lease == NULL) {
                free_lease = lease;
            }
            continue;
        }
        if (lease->bus_index != (size_t)bus_index) {
            continue;
        }
        if (strcmp(lease->owner, owner) == 0) {
            lease->ref_count++;
            xSemaphoreGive(buses_mutex);
            return ESP_OK;
        }
        if (buses[bus_index].sharing == SOLAR_OS_BUS_EXCLUSIVE) {
            xSemaphoreGive(buses_mutex);
            return ESP_ERR_INVALID_STATE;
        }
    }

    if (free_lease == NULL) {
        xSemaphoreGive(buses_mutex);
        return ESP_ERR_NO_MEM;
    }
#if SOLAR_OS_PACKAGE_SERVICE_UART && SOLAR_OS_BOARD_HAS_UART
    solar_os_port_handle_t uart_port = SOLAR_OS_PORT_HANDLE_INIT;
#endif
    if (lease_count_locked((size_t)bus_index) == 0) {
        if (buses[bus_index].protocol == SOLAR_OS_BUS_PROTOCOL_I2C) {
            if (!buses[bus_index].ready) {
                ret = start_i2c_locked((size_t)bus_index);
            }
        } else if (buses[bus_index].protocol == SOLAR_OS_BUS_PROTOCOL_SPI) {
            bool initialized_here = false;
            ret = solar_os_routed_spi_start(&buses[bus_index].config.spi,
                                            buses[bus_index].origin == SOLAR_OS_BUS_ORIGIN_BOARD,
                                            &initialized_here);
            if (ret == ESP_OK) {
                buses[bus_index].ready = true;
                buses_initialized_here[bus_index] = initialized_here;
            }
        } else if (buses[bus_index].protocol == SOLAR_OS_BUS_PROTOCOL_ONEWIRE) {
            ret = start_onewire_locked((size_t)bus_index);
        } else if (buses[bus_index].protocol == SOLAR_OS_BUS_PROTOCOL_PS2) {
            buses[bus_index].ready = true;
#if SOLAR_OS_PACKAGE_SERVICE_UART && SOLAR_OS_BOARD_HAS_UART
        } else if (protocol_uart_backed(buses[bus_index].protocol)) {
            ret = solar_os_port_claim(buses[bus_index].name, owner, &uart_port);
            if (ret == ESP_OK) {
                buses[bus_index].ready = true;
            }
#endif
        }
        if (ret != ESP_OK) {
            xSemaphoreGive(buses_mutex);
            return ret;
        }
    }
    *free_lease = (solar_os_bus_lease_t) {
        .active = true,
        .bus_index = (size_t)bus_index,
        .ref_count = 1,
#if SOLAR_OS_PACKAGE_SERVICE_UART && SOLAR_OS_BOARD_HAS_UART
        .port = uart_port,
#endif
    };
    strlcpy(free_lease->owner, owner, sizeof(free_lease->owner));
    xSemaphoreGive(buses_mutex);
    return ESP_OK;
}

esp_err_t solar_os_bus_release(const char *name,
                               solar_os_bus_protocol_t protocol,
                               const char *owner)
{
    if (!name_valid(name) || !protocol_valid(protocol) || !owner_valid(owner)) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t ret = solar_os_buses_init();
    if (ret != ESP_OK) {
        return ret;
    }

    xSemaphoreTake(buses_mutex, portMAX_DELAY);
    const int bus_index = find_bus_index_locked(name);
    if (bus_index < 0 || buses[bus_index].protocol != protocol) {
        xSemaphoreGive(buses_mutex);
        return ESP_ERR_NOT_FOUND;
    }
    for (size_t i = 0; i < SOLAR_OS_BUS_LEASE_MAX; i++) {
        solar_os_bus_lease_t *lease = &leases[i];
        if (!lease->active ||
            lease->bus_index != (size_t)bus_index ||
            strcmp(lease->owner, owner) != 0) {
            continue;
        }
        if (lease->ref_count == 1 &&
            lease_count_locked((size_t)bus_index) == 1 &&
            bus_refs[bus_index] > 0) {
            xSemaphoreGive(buses_mutex);
            return ESP_ERR_INVALID_STATE;
        }
        if (--lease->ref_count == 0) {
#if SOLAR_OS_PACKAGE_SERVICE_UART && SOLAR_OS_BOARD_HAS_UART
            if (protocol_uart_backed(buses[bus_index].protocol) &&
                solar_os_port_handle_valid(&lease->port)) {
                ret = solar_os_port_release(&lease->port);
                if (ret != ESP_OK) {
                    lease->ref_count = 1;
                    xSemaphoreGive(buses_mutex);
                    return ret;
                }
                buses[bus_index].ready = false;
            }
#endif
            if (lease_count_locked((size_t)bus_index) == 0 &&
                buses[bus_index].protocol == SOLAR_OS_BUS_PROTOCOL_SPI) {
                ret = solar_os_routed_spi_stop(&buses[bus_index].config.spi,
                                               buses_initialized_here[bus_index]);
                if (ret != ESP_OK) {
                    lease->ref_count = 1;
                    xSemaphoreGive(buses_mutex);
                    return ret;
                }
                buses[bus_index].ready = false;
                buses_initialized_here[bus_index] = false;
            } else if (lease_count_locked((size_t)bus_index) == 0 &&
                       buses[bus_index].protocol == SOLAR_OS_BUS_PROTOCOL_ONEWIRE) {
                buses[bus_index].ready = false;
            } else if (lease_count_locked((size_t)bus_index) == 0 &&
                       buses[bus_index].protocol == SOLAR_OS_BUS_PROTOCOL_PS2) {
                buses[bus_index].ready = false;
            }
            memset(lease, 0, sizeof(*lease));
        }
        xSemaphoreGive(buses_mutex);
        return ESP_OK;
    }
    xSemaphoreGive(buses_mutex);
    return ESP_ERR_NOT_FOUND;
}

size_t solar_os_bus_release_owner(const char *owner)
{
    if (!owner_valid(owner) || solar_os_buses_init() != ESP_OK) {
        return 0;
    }
    size_t released = 0;
    xSemaphoreTake(buses_mutex, portMAX_DELAY);
    for (size_t i = 0; i < SOLAR_OS_BUS_LEASE_MAX; i++) {
        if (!leases[i].active || strcmp(leases[i].owner, owner) != 0) {
            continue;
        }
        const size_t bus_index = leases[i].bus_index;
        if (lease_count_locked(bus_index) == leases[i].ref_count &&
            bus_refs[bus_index] > 0) {
            continue;
        }
#if SOLAR_OS_PACKAGE_SERVICE_UART && SOLAR_OS_BOARD_HAS_UART
        if (protocol_uart_backed(buses[bus_index].protocol) &&
            solar_os_port_handle_valid(&leases[i].port)) {
            if (solar_os_port_release(&leases[i].port) != ESP_OK) {
                continue;
            }
            buses[bus_index].ready = false;
        }
#endif
        if (lease_count_locked(bus_index) == leases[i].ref_count &&
            buses[bus_index].protocol == SOLAR_OS_BUS_PROTOCOL_SPI) {
            const esp_err_t ret = solar_os_routed_spi_stop(&buses[bus_index].config.spi,
                                                           buses_initialized_here[bus_index]);
            if (ret != ESP_OK) {
                continue;
            }
            buses[bus_index].ready = false;
            buses_initialized_here[bus_index] = false;
        } else if (lease_count_locked(bus_index) == leases[i].ref_count &&
                   buses[bus_index].protocol == SOLAR_OS_BUS_PROTOCOL_ONEWIRE) {
            buses[bus_index].ready = false;
        } else if (lease_count_locked(bus_index) == leases[i].ref_count &&
                   buses[bus_index].protocol == SOLAR_OS_BUS_PROTOCOL_PS2) {
            buses[bus_index].ready = false;
        }
        released += leases[i].ref_count;
        memset(&leases[i], 0, sizeof(leases[i]));
    }
    xSemaphoreGive(buses_mutex);
    return released;
}

static esp_err_t pin_ready_bus_owned(const char *name,
                                     solar_os_bus_protocol_t protocol,
                                     const char *owner,
                                     solar_os_bus_ref_t *pin)
{
    if (pin == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(pin, 0, sizeof(*pin));
#if SOLAR_OS_PACKAGE_SERVICE_UART && SOLAR_OS_BOARD_HAS_UART
    pin->uart_port = (solar_os_port_handle_t)SOLAR_OS_PORT_HANDLE_INIT;
#endif

    xSemaphoreTake(buses_mutex, portMAX_DELAY);
    const int index = find_bus_index_locked(name);
    if (index < 0 || buses[index].protocol != protocol) {
        xSemaphoreGive(buses_mutex);
        return ESP_ERR_NOT_FOUND;
    }
    if (!buses[index].ready || lease_count_locked((size_t)index) == 0) {
        xSemaphoreGive(buses_mutex);
        return ESP_ERR_INVALID_STATE;
    }
#if SOLAR_OS_PACKAGE_SERVICE_UART && SOLAR_OS_BOARD_HAS_UART
    if (protocol_uart_backed(protocol)) {
        bool found = false;
        for (size_t i = 0; i < SOLAR_OS_BUS_LEASE_MAX; i++) {
            if (leases[i].active &&
                leases[i].bus_index == (size_t)index &&
                (owner == NULL || strcmp(leases[i].owner, owner) == 0) &&
                solar_os_port_handle_valid(&leases[i].port)) {
                pin->uart_port = leases[i].port;
                found = true;
                break;
            }
        }
        if (!found) {
            xSemaphoreGive(buses_mutex);
            return ESP_ERR_INVALID_STATE;
        }
    }
#endif
    pin->index = (size_t)index;
    pin->generation = bus_generations[index];
    pin->info = buses[index];
    pin->mutex = bus_mutexes[index];
#if SOLAR_OS_PACKAGE_SERVICE_I2C && SOLAR_OS_BOARD_HAS_I2C
    pin->i2c_handle = buses_i2c_handles[index];
#endif
    bus_refs[index]++;
    xSemaphoreGive(buses_mutex);

    xSemaphoreTake(pin->mutex, portMAX_DELAY);

    /* A speed change can complete while an operation waits for this mutex.
     * Refresh its snapshot after serialization so it uses the new rate. */
    xSemaphoreTake(buses_mutex, portMAX_DELAY);
    if (pin->index >= SOLAR_OS_BUS_MAX ||
        !buses[pin->index].active ||
        buses[pin->index].protocol != protocol ||
        !buses[pin->index].ready ||
        lease_count_locked(pin->index) == 0U) {
        if (pin->index < SOLAR_OS_BUS_MAX && bus_refs[pin->index] > 0U) {
            bus_refs[pin->index]--;
        }
        xSemaphoreGive(buses_mutex);
        xSemaphoreGive(pin->mutex);
        memset(pin, 0, sizeof(*pin));
        return ESP_ERR_INVALID_STATE;
    }
    pin->generation = bus_generations[pin->index];
    pin->info = buses[pin->index];
#if SOLAR_OS_PACKAGE_SERVICE_I2C && SOLAR_OS_BOARD_HAS_I2C
    pin->i2c_handle = buses_i2c_handles[pin->index];
#endif
    xSemaphoreGive(buses_mutex);
    return ESP_OK;
}

static esp_err_t pin_ready_bus(const char *name,
                               solar_os_bus_protocol_t protocol,
                               solar_os_bus_ref_t *pin)
{
    return pin_ready_bus_owned(name, protocol, NULL, pin);
}

static void unpin_bus(solar_os_bus_ref_t *pin)
{
    if (pin == NULL || pin->mutex == NULL) {
        return;
    }
    xSemaphoreGive(pin->mutex);
    xSemaphoreTake(buses_mutex, portMAX_DELAY);
    if (pin->index < SOLAR_OS_BUS_MAX &&
        bus_generations[pin->index] == pin->generation &&
        bus_refs[pin->index] > 0) {
        bus_refs[pin->index]--;
    }
    xSemaphoreGive(buses_mutex);
    memset(pin, 0, sizeof(*pin));
}

esp_err_t solar_os_bus_i2c_set_speed(const char *name, uint32_t speed_hz)
{
    if (!name_valid(name) || speed_hz == 0U ||
        speed_hz > SOLAR_OS_BUS_I2C_MAX_SPEED_HZ) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t ret = solar_os_buses_init();
    if (ret != ESP_OK) {
        return ret;
    }

    xSemaphoreTake(buses_mutex, portMAX_DELAY);
    const int found = find_bus_index_locked(name);
    if (found < 0 || buses[found].protocol != SOLAR_OS_BUS_PROTOCOL_I2C) {
        xSemaphoreGive(buses_mutex);
        return ESP_ERR_NOT_FOUND;
    }
    const size_t bus_index = (size_t)found;
    if (buses[bus_index].config.i2c.speed_hz == speed_hz) {
        xSemaphoreGive(buses_mutex);
        return ESP_OK;
    }
    SemaphoreHandle_t bus_mutex = bus_mutexes[bus_index];
    bus_refs[bus_index]++;
    xSemaphoreGive(buses_mutex);

    xSemaphoreTake(bus_mutex, portMAX_DELAY);
    xSemaphoreTake(buses_mutex, portMAX_DELAY);
    if (!buses[bus_index].active ||
        buses[bus_index].protocol != SOLAR_OS_BUS_PROTOCOL_I2C) {
        ret = ESP_ERR_INVALID_STATE;
    } else {
#if SOLAR_OS_PACKAGE_SERVICE_I2C && SOLAR_OS_BOARD_HAS_I2C
        if (buses[bus_index].ready) {
            ret = i2c_bus_set_speed(buses_i2c_handles[bus_index], speed_hz);
        }
#else
        ret = ESP_ERR_NOT_SUPPORTED;
#endif
        if (ret == ESP_OK) {
            buses[bus_index].config.i2c.speed_hz = speed_hz;
        }
    }
    if (bus_refs[bus_index] > 0U) {
        bus_refs[bus_index]--;
    }
    xSemaphoreGive(buses_mutex);
    xSemaphoreGive(bus_mutex);
    return ret;
}

esp_err_t solar_os_bus_i2c_probe(const char *name, uint8_t address)
{
    if (!name_valid(name) || address > 0x7fU) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t ret = solar_os_buses_init();
    if (ret != ESP_OK) {
        return ret;
    }

    solar_os_bus_ref_t pin = {0};
    ret = pin_ready_bus(name, SOLAR_OS_BUS_PROTOCOL_I2C, &pin);
#if SOLAR_OS_PACKAGE_SERVICE_I2C && SOLAR_OS_BOARD_HAS_I2C
    if (ret == ESP_OK) {
        ret = i2c_bus_probe_handle(pin.i2c_handle, address);
    }
#else
    if (ret == ESP_OK) {
        ret = ESP_ERR_NOT_SUPPORTED;
    }
#endif
    if (pin.mutex != NULL) {
        unpin_bus(&pin);
    }
    return ret;
}

esp_err_t solar_os_bus_i2c_with_device(const char *name, uint8_t address,
                                     uint32_t scl_wait_us,
                                     esp_err_t (*operation)(i2c_master_dev_handle_t, void *),
                                     void *context)
{
    if (!name_valid(name) || address > 0x7fU || operation == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t ret = solar_os_buses_init();
    if (ret != ESP_OK) return ret;

    solar_os_bus_ref_t pin = {0};
    ret = pin_ready_bus(name, SOLAR_OS_BUS_PROTOCOL_I2C, &pin);
#if SOLAR_OS_PACKAGE_SERVICE_I2C && SOLAR_OS_BOARD_HAS_I2C
    if (ret == ESP_OK) {
        ret = i2c_bus_with_device(pin.i2c_handle, pin.info.config.i2c.speed_hz,
                                  address, scl_wait_us, operation, context);
    }
#else
    (void)scl_wait_us;
    (void)context;
    if (ret == ESP_OK) ret = ESP_ERR_NOT_SUPPORTED;
#endif
    unpin_bus(&pin);
    return ret;
}

esp_err_t solar_os_bus_i2c_receive(const char *name,
                                   uint8_t address,
                                   uint8_t *data,
                                   size_t len)
{
    if (!name_valid(name) || address > 0x7fU || data == NULL || len == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t ret = solar_os_buses_init();
    if (ret != ESP_OK) {
        return ret;
    }

    solar_os_bus_ref_t pin;
    ret = pin_ready_bus(name, SOLAR_OS_BUS_PROTOCOL_I2C, &pin);
#if SOLAR_OS_PACKAGE_SERVICE_I2C && SOLAR_OS_BOARD_HAS_I2C
    if (ret == ESP_OK) {
        ret = i2c_bus_receive_handle(pin.i2c_handle,
                                     pin.info.config.i2c.speed_hz,
                                     address,
                                     data,
                                     len);
    }
#else
    if (ret == ESP_OK) {
        ret = ESP_ERR_NOT_SUPPORTED;
    }
#endif
    if (pin.mutex != NULL) {
        unpin_bus(&pin);
    }
    return ret;
}

esp_err_t solar_os_bus_i2c_transmit(const char *name,
                                    uint8_t address,
                                    const uint8_t *data,
                                    size_t len)
{
    if (!name_valid(name) || address > 0x7fU || data == NULL || len == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t ret = solar_os_buses_init();
    if (ret != ESP_OK) {
        return ret;
    }

    solar_os_bus_ref_t pin = {0};
    ret = pin_ready_bus(name, SOLAR_OS_BUS_PROTOCOL_I2C, &pin);
#if SOLAR_OS_PACKAGE_SERVICE_I2C && SOLAR_OS_BOARD_HAS_I2C
    if (ret == ESP_OK) {
        ret = i2c_bus_transmit_handle(pin.i2c_handle,
                                      pin.info.config.i2c.speed_hz,
                                      address,
                                      data,
                                      len);
    }
#else
    if (ret == ESP_OK) {
        ret = ESP_ERR_NOT_SUPPORTED;
    }
#endif
    if (pin.mutex != NULL) {
        unpin_bus(&pin);
    }
    return ret;
}

esp_err_t solar_os_bus_i2c_transmit_receive(const char *name,
                                            uint8_t address,
                                            const uint8_t *tx_data,
                                            size_t tx_len,
                                            uint8_t *rx_data,
                                            size_t rx_len)
{
    if (!name_valid(name) || address > 0x7fU || tx_data == NULL || tx_len == 0 ||
        rx_data == NULL || rx_len == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t ret = solar_os_buses_init();
    if (ret != ESP_OK) {
        return ret;
    }

    solar_os_bus_ref_t pin = {0};
    ret = pin_ready_bus(name, SOLAR_OS_BUS_PROTOCOL_I2C, &pin);
#if SOLAR_OS_PACKAGE_SERVICE_I2C && SOLAR_OS_BOARD_HAS_I2C
    if (ret == ESP_OK) {
        ret = i2c_bus_transmit_receive_handle(pin.i2c_handle,
                                              pin.info.config.i2c.speed_hz,
                                              address,
                                              tx_data,
                                              tx_len,
                                              rx_data,
                                              rx_len);
    }
#else
    if (ret == ESP_OK) {
        ret = ESP_ERR_NOT_SUPPORTED;
    }
#endif
    if (pin.mutex != NULL) {
        unpin_bus(&pin);
    }
    return ret;
}

esp_err_t solar_os_bus_i2c_read_reg(const char *name,
                                    uint8_t address,
                                    uint8_t reg,
                                    uint8_t *data,
                                    size_t len)
{
    if (!name_valid(name) || address > 0x7fU || data == NULL || len == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t ret = solar_os_buses_init();
    if (ret != ESP_OK) {
        return ret;
    }

    solar_os_bus_ref_t pin;
    ret = pin_ready_bus(name, SOLAR_OS_BUS_PROTOCOL_I2C, &pin);
#if SOLAR_OS_PACKAGE_SERVICE_I2C && SOLAR_OS_BOARD_HAS_I2C
    if (ret == ESP_OK) {
        ret = i2c_bus_read_reg_handle(pin.i2c_handle,
                                      pin.info.config.i2c.speed_hz,
                                      address,
                                      reg,
                                      data,
                                      len);
    }
#else
    if (ret == ESP_OK) {
        ret = ESP_ERR_NOT_SUPPORTED;
    }
#endif
    if (pin.mutex != NULL) {
        unpin_bus(&pin);
    }
    return ret;
}

esp_err_t solar_os_bus_i2c_write_reg(const char *name,
                                     uint8_t address,
                                     uint8_t reg,
                                     const uint8_t *data,
                                     size_t len)
{
    if (!name_valid(name) || address > 0x7fU || data == NULL || len == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t ret = solar_os_buses_init();
    if (ret != ESP_OK) {
        return ret;
    }

    solar_os_bus_ref_t pin;
    ret = pin_ready_bus(name, SOLAR_OS_BUS_PROTOCOL_I2C, &pin);
#if SOLAR_OS_PACKAGE_SERVICE_I2C && SOLAR_OS_BOARD_HAS_I2C
    if (ret == ESP_OK) {
        ret = i2c_bus_write_reg_handle(pin.i2c_handle,
                                       pin.info.config.i2c.speed_hz,
                                       address,
                                       reg,
                                       data,
                                       len);
    }
#else
    if (ret == ESP_OK) {
        ret = ESP_ERR_NOT_SUPPORTED;
    }
#endif
    if (pin.mutex != NULL) {
        unpin_bus(&pin);
    }
    return ret;
}

esp_err_t solar_os_bus_uart_write(const char *name,
                                  const uint8_t *data,
                                  size_t len,
                                  size_t *written)
{
    if (written != NULL) {
        *written = 0;
    }
    if (!name_valid(name) || (data == NULL && len > 0)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (len == 0) {
        return ESP_OK;
    }
    esp_err_t ret = solar_os_buses_init();
    if (ret != ESP_OK) {
        return ret;
    }

    solar_os_bus_ref_t pin;
    ret = pin_ready_bus(name, SOLAR_OS_BUS_PROTOCOL_UART, &pin);
#if SOLAR_OS_PACKAGE_SERVICE_UART && SOLAR_OS_BOARD_HAS_UART
    if (ret == ESP_OK) {
        ret = solar_os_port_write(&pin.uart_port, data, len, written);
    }
#else
    if (ret == ESP_OK) {
        ret = ESP_ERR_NOT_SUPPORTED;
    }
#endif
    if (pin.mutex != NULL) {
        unpin_bus(&pin);
    }
    return ret;
}

esp_err_t solar_os_bus_uart_read(const char *name,
                                 uint8_t *data,
                                 size_t len,
                                 uint32_t timeout_ms,
                                 size_t *read_len)
{
    if (read_len != NULL) {
        *read_len = 0;
    }
    if (!name_valid(name) || (data == NULL && len > 0)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (len == 0) {
        return ESP_OK;
    }
    esp_err_t ret = solar_os_buses_init();
    if (ret != ESP_OK) {
        return ret;
    }

    solar_os_bus_ref_t pin;
    ret = pin_ready_bus(name, SOLAR_OS_BUS_PROTOCOL_UART, &pin);
#if SOLAR_OS_PACKAGE_SERVICE_UART && SOLAR_OS_BOARD_HAS_UART
    if (ret == ESP_OK) {
        ret = solar_os_port_read(&pin.uart_port, data, len, timeout_ms, read_len);
    }
#else
    if (ret == ESP_OK) {
        ret = ESP_ERR_NOT_SUPPORTED;
    }
#endif
    if (pin.mutex != NULL) {
        unpin_bus(&pin);
    }
    return ret;
}

esp_err_t solar_os_bus_uart_set_baud_rate(const char *name,
                                          uint32_t baud_rate,
                                          const char *owner)
{
    if (!name_valid(name) || !owner_valid(owner) ||
        baud_rate < SOLAR_OS_BUS_UART_MIN_BAUD_RATE ||
        baud_rate > SOLAR_OS_BUS_UART_MAX_BAUD_RATE) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t ret = solar_os_buses_init();
    if (ret != ESP_OK) {
        return ret;
    }

    solar_os_bus_ref_t pin;
    ret = pin_ready_bus_owned(name, SOLAR_OS_BUS_PROTOCOL_UART, owner, &pin);
#if SOLAR_OS_PACKAGE_SERVICE_UART && SOLAR_OS_BOARD_HAS_UART
    if (ret == ESP_OK) {
        ret = solar_os_uart_bus_set_baud_rate_owned(pin.info.name,
                                                    baud_rate,
                                                    owner);
    }
#else
    if (ret == ESP_OK) {
        ret = ESP_ERR_NOT_SUPPORTED;
    }
#endif
    if (pin.mutex != NULL) {
        unpin_bus(&pin);
    }
    return ret;
}

esp_err_t solar_os_bus_uart_set_mode(const char *name, solar_os_uart_mode_t mode,
                                    const char *owner)
{
    if (!name_valid(name) || !owner_valid(owner) ||
        (mode != SOLAR_OS_UART_MODE_RAW && mode != SOLAR_OS_UART_MODE_LINE)) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t ret = solar_os_buses_init();
    if (ret != ESP_OK) return ret;

    solar_os_bus_ref_t pin;
    ret = pin_ready_bus_owned(name, SOLAR_OS_BUS_PROTOCOL_UART, owner, &pin);
#if SOLAR_OS_PACKAGE_SERVICE_UART && SOLAR_OS_BOARD_HAS_UART
    if (ret == ESP_OK) ret = solar_os_uart_bus_set_mode_owned(pin.info.name, mode, owner);
#else
    if (ret == ESP_OK) ret = ESP_ERR_NOT_SUPPORTED;
#endif
    if (pin.mutex != NULL) unpin_bus(&pin);
    return ret;
}

esp_err_t solar_os_bus_midi_write(const char *name,
                                  const uint8_t *data,
                                  size_t len,
                                  size_t *written)
{
    if (written != NULL) {
        *written = 0;
    }
    if (!name_valid(name) || (data == NULL && len > 0)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (len == 0) {
        return ESP_OK;
    }
    esp_err_t ret = solar_os_buses_init();
    if (ret != ESP_OK) {
        return ret;
    }

    solar_os_bus_ref_t pin;
    ret = pin_ready_bus(name, SOLAR_OS_BUS_PROTOCOL_MIDI, &pin);
#if SOLAR_OS_PACKAGE_SERVICE_UART && SOLAR_OS_BOARD_HAS_UART
    if (ret == ESP_OK) {
        ret = solar_os_port_write(&pin.uart_port, data, len, written);
    }
#else
    if (ret == ESP_OK) {
        ret = ESP_ERR_NOT_SUPPORTED;
    }
#endif
    if (pin.mutex != NULL) {
        unpin_bus(&pin);
    }
    return ret;
}

esp_err_t solar_os_bus_midi_read(const char *name,
                                 uint8_t *data,
                                 size_t len,
                                 uint32_t timeout_ms,
                                 size_t *read_len)
{
    if (read_len != NULL) {
        *read_len = 0;
    }
    if (!name_valid(name) || (data == NULL && len > 0)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (len == 0) {
        return ESP_OK;
    }
    esp_err_t ret = solar_os_buses_init();
    if (ret != ESP_OK) {
        return ret;
    }

    solar_os_bus_ref_t pin;
    ret = pin_ready_bus(name, SOLAR_OS_BUS_PROTOCOL_MIDI, &pin);
#if SOLAR_OS_PACKAGE_SERVICE_UART && SOLAR_OS_BOARD_HAS_UART
    if (ret == ESP_OK) {
        ret = solar_os_port_read(&pin.uart_port, data, len, timeout_ms, read_len);
    }
#else
    if (ret == ESP_OK) {
        ret = ESP_ERR_NOT_SUPPORTED;
    }
#endif
    if (pin.mutex != NULL) {
        unpin_bus(&pin);
    }
    return ret;
}

esp_err_t solar_os_bus_uart_autobaud_start(const char *name, const char *owner)
{
    if (!name_valid(name) || !owner_valid(owner)) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t ret = solar_os_buses_init();
    if (ret != ESP_OK) {
        return ret;
    }

    solar_os_bus_ref_t pin;
    ret = pin_ready_bus_owned(name, SOLAR_OS_BUS_PROTOCOL_UART, owner, &pin);
#if SOLAR_OS_PACKAGE_SERVICE_UART && SOLAR_OS_BOARD_HAS_UART
    if (ret == ESP_OK) {
        ret = solar_os_uart_bus_autobaud_start(pin.info.name);
    }
#else
    if (ret == ESP_OK) {
        ret = ESP_ERR_NOT_SUPPORTED;
    }
#endif
    if (pin.mutex != NULL) {
        unpin_bus(&pin);
    }
    return ret;
}

esp_err_t solar_os_bus_uart_autobaud_finish(const char *name,
                                            const char *owner,
                                            solar_os_bus_uart_autobaud_result_t *result)
{
    if (result != NULL) {
        *result = (solar_os_bus_uart_autobaud_result_t) {0};
    }
    if (!name_valid(name) || !owner_valid(owner) || result == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t ret = solar_os_buses_init();
    if (ret != ESP_OK) {
        return ret;
    }

    solar_os_bus_ref_t pin;
    ret = pin_ready_bus_owned(name, SOLAR_OS_BUS_PROTOCOL_UART, owner, &pin);
#if SOLAR_OS_PACKAGE_SERVICE_UART && SOLAR_OS_BOARD_HAS_UART
    if (ret == ESP_OK) {
        solar_os_uart_autobaud_result_t uart_result;
        ret = solar_os_uart_bus_autobaud_finish(pin.info.name, &uart_result);
        if (ret == ESP_OK) {
            *result = (solar_os_bus_uart_autobaud_result_t) {
                .baud_rate = uart_result.baud_rate,
                .measured_baud_rate = uart_result.measured_baud_rate,
                .edge_count = uart_result.edge_count,
            };
        }
    }
#else
    if (ret == ESP_OK) {
        ret = ESP_ERR_NOT_SUPPORTED;
    }
#endif
    if (pin.mutex != NULL) {
        unpin_bus(&pin);
    }
    return ret;
}

esp_err_t solar_os_bus_uart_autobaud_cancel(const char *name, const char *owner)
{
    if (!name_valid(name) || !owner_valid(owner)) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t ret = solar_os_buses_init();
    if (ret != ESP_OK) {
        return ret;
    }

    solar_os_bus_ref_t pin;
    ret = pin_ready_bus_owned(name, SOLAR_OS_BUS_PROTOCOL_UART, owner, &pin);
#if SOLAR_OS_PACKAGE_SERVICE_UART && SOLAR_OS_BOARD_HAS_UART
    if (ret == ESP_OK) {
        ret = solar_os_uart_bus_autobaud_cancel(pin.info.name);
    }
#else
    if (ret == ESP_OK) {
        ret = ESP_ERR_NOT_SUPPORTED;
    }
#endif
    if (pin.mutex != NULL) {
        unpin_bus(&pin);
    }
    return ret;
}

esp_err_t solar_os_bus_uart_write_once(const char *name,
                                       const uint8_t *data,
                                       size_t len,
                                       size_t *written,
                                       const char *owner)
{
    esp_err_t ret = solar_os_bus_acquire(name, SOLAR_OS_BUS_PROTOCOL_UART, owner);
    if (ret != ESP_OK) {
        return ret;
    }
    ret = solar_os_bus_uart_write(name, data, len, written);
    const esp_err_t release_ret = solar_os_bus_release(name,
                                                       SOLAR_OS_BUS_PROTOCOL_UART,
                                                       owner);
    return ret == ESP_OK ? release_ret : ret;
}

esp_err_t solar_os_bus_uart_read_once(const char *name,
                                      uint8_t *data,
                                      size_t len,
                                      uint32_t timeout_ms,
                                      size_t *read_len,
                                      const char *owner)
{
    esp_err_t ret = solar_os_bus_acquire(name, SOLAR_OS_BUS_PROTOCOL_UART, owner);
    if (ret != ESP_OK) {
        return ret;
    }
    ret = solar_os_bus_uart_read(name, data, len, timeout_ms, read_len);
    const esp_err_t release_ret = solar_os_bus_release(name,
                                                       SOLAR_OS_BUS_PROTOCOL_UART,
                                                       owner);
    return ret == ESP_OK ? release_ret : ret;
}

esp_err_t solar_os_bus_onewire_reset(const char *name, bool *present)
{
    if (present == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
#if SOLAR_OS_PACKAGE_SERVICE_ONEWIRE
    esp_err_t ret = solar_os_buses_init();
    solar_os_bus_ref_t pin = {0};
    if (ret == ESP_OK) {
        ret = pin_ready_bus(name, SOLAR_OS_BUS_PROTOCOL_ONEWIRE, &pin);
    }
    if (ret == ESP_OK) {
        ret = solar_os_onewire_reset_configured(pin.info.config.onewire.pin, present);
    }
    if (pin.mutex != NULL) {
        unpin_bus(&pin);
    }
    return ret;
#else
    (void)name;
    *present = false;
    return ESP_ERR_NOT_SUPPORTED;
#endif
}

esp_err_t solar_os_bus_onewire_scan(const char *name,
                                    uint64_t *addresses,
                                    size_t max_addresses,
                                    size_t *address_count)
{
    if (address_count == NULL || (addresses == NULL && max_addresses > 0)) {
        return ESP_ERR_INVALID_ARG;
    }
#if SOLAR_OS_PACKAGE_SERVICE_ONEWIRE
    esp_err_t ret = solar_os_buses_init();
    solar_os_bus_ref_t pin = {0};
    if (ret == ESP_OK) {
        ret = pin_ready_bus(name, SOLAR_OS_BUS_PROTOCOL_ONEWIRE, &pin);
    }
    if (ret == ESP_OK) {
        ret = solar_os_onewire_scan_configured(pin.info.config.onewire.pin,
                                               addresses,
                                               max_addresses,
                                               address_count);
    }
    if (pin.mutex != NULL) {
        unpin_bus(&pin);
    }
    return ret;
#else
    (void)name;
    (void)addresses;
    (void)max_addresses;
    *address_count = 0;
    return ESP_ERR_NOT_SUPPORTED;
#endif
}

esp_err_t solar_os_bus_onewire_transfer(const char *name,
                                        const uint8_t *tx_data,
                                        size_t tx_len,
                                        uint8_t *rx_data,
                                        size_t rx_len)
{
#if SOLAR_OS_PACKAGE_SERVICE_ONEWIRE
    esp_err_t ret = solar_os_buses_init();
    solar_os_bus_ref_t pin = {0};
    if (ret == ESP_OK) {
        ret = pin_ready_bus(name, SOLAR_OS_BUS_PROTOCOL_ONEWIRE, &pin);
    }
    if (ret == ESP_OK) {
        ret = solar_os_onewire_transfer_configured(pin.info.config.onewire.pin,
                                                   tx_data,
                                                   tx_len,
                                                   rx_data,
                                                   rx_len);
    }
    if (pin.mutex != NULL) {
        unpin_bus(&pin);
    }
    return ret;
#else
    (void)name;
    (void)tx_data;
    (void)tx_len;
    (void)rx_data;
    (void)rx_len;
    return ESP_ERR_NOT_SUPPORTED;
#endif
}

esp_err_t solar_os_bus_spi_add_device(const char *name,
                                      const spi_device_interface_config_t *device_config,
                                      spi_device_handle_t *device)
{
    if (!name_valid(name) || device_config == NULL || device == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t ret = solar_os_buses_init();
    if (ret != ESP_OK) {
        return ret;
    }

    solar_os_bus_ref_t pin;
    ret = pin_ready_bus(name, SOLAR_OS_BUS_PROTOCOL_SPI, &pin);
    if (ret == ESP_OK) {
        ret = solar_os_routed_spi_add_device(&pin.info.config.spi,
                                             device_config,
                                             device);
    }
    if (pin.mutex != NULL) {
        unpin_bus(&pin);
    }
    return ret;
}

esp_err_t solar_os_bus_spi_transfer(const char *name,
                                    int cs_pin,
                                    uint8_t mode,
                                    uint32_t speed_hz,
                                    const uint8_t *tx_data,
                                    uint8_t *rx_data,
                                    size_t len)
{
    if (!name_valid(name)) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t ret = solar_os_buses_init();
    if (ret != ESP_OK) {
        return ret;
    }

    solar_os_bus_ref_t pin;
    ret = pin_ready_bus(name, SOLAR_OS_BUS_PROTOCOL_SPI, &pin);
    if (ret == ESP_OK && !spi_cs_allowed(&pin.info.config.spi, cs_pin)) {
        ret = ESP_ERR_INVALID_ARG;
    } else if (ret == ESP_OK) {
        ret = solar_os_routed_spi_transfer(&pin.info.config.spi,
                                           cs_pin,
                                           mode,
                                           speed_hz,
                                           tx_data,
                                           rx_data,
                                           len);
    }
    if (pin.mutex != NULL) {
        unpin_bus(&pin);
    }
    return ret;
}

esp_err_t solar_os_bus_spi_transfer_once(const char *name,
                                         int cs_pin,
                                         uint8_t mode,
                                         uint32_t speed_hz,
                                         const uint8_t *tx_data,
                                         uint8_t *rx_data,
                                         size_t len,
                                         const char *owner)
{
    solar_os_bus_info_t info;
    if (!owner_valid(owner) ||
        !solar_os_bus_find(name, SOLAR_OS_BUS_PROTOCOL_SPI, &info) ||
        !spi_cs_allowed(&info.config.spi, cs_pin) ||
        mode > 3 ||
        speed_hz == 0 ||
        speed_hz > SOLAR_OS_BUS_SPI_MAX_SPEED_HZ ||
        len == 0 ||
        len > info.config.spi.max_transfer_size ||
        (tx_data == NULL && rx_data == NULL)) {
        return ESP_ERR_INVALID_ARG;
    }

    const solar_os_resource_request_t requests[] = {
        {
            .kind = SOLAR_OS_RESOURCE_SPI_CS,
            .primary = cs_pin,
            .secondary = -1,
            .label = name,
        },
        {
            .kind = SOLAR_OS_RESOURCE_GPIO_PIN,
            .primary = cs_pin,
            .secondary = -1,
            .label = "spi-cs",
        },
    };
    solar_os_resource_claim_t existing;
    const bool had_spi_cs =
        solar_os_resource_find_claim(SOLAR_OS_RESOURCE_SPI_CS,
                                     cs_pin,
                                     -1,
                                     &existing) &&
        strcmp(existing.owner, owner) == 0;
    const bool had_gpio =
        solar_os_resource_find_claim(SOLAR_OS_RESOURCE_GPIO_PIN,
                                     cs_pin,
                                     -1,
                                     &existing) &&
        strcmp(existing.owner, owner) == 0;
    esp_err_t ret = solar_os_resource_claim_bundle(requests,
                                                    sizeof(requests) / sizeof(requests[0]),
                                                    owner,
                                                    NULL);
    if (ret != ESP_OK) {
        return ret;
    }
    ret = solar_os_bus_acquire(name, SOLAR_OS_BUS_PROTOCOL_SPI, owner);
    if (ret != ESP_OK) {
        if (!had_spi_cs) {
            (void)solar_os_resource_release(SOLAR_OS_RESOURCE_SPI_CS,
                                            cs_pin,
                                            -1,
                                            owner);
        }
        if (!had_gpio) {
            (void)solar_os_resource_release(SOLAR_OS_RESOURCE_GPIO_PIN,
                                            cs_pin,
                                            -1,
                                            owner);
        }
        return ret;
    }
    ret = solar_os_bus_spi_transfer(name,
                                    cs_pin,
                                    mode,
                                    speed_hz,
                                    tx_data,
                                    rx_data,
                                    len);
    const esp_err_t release_ret = solar_os_bus_release(name,
                                                       SOLAR_OS_BUS_PROTOCOL_SPI,
                                                       owner);
    if (!had_spi_cs) {
        (void)solar_os_resource_release(SOLAR_OS_RESOURCE_SPI_CS,
                                        cs_pin,
                                        -1,
                                        owner);
    }
    if (!had_gpio) {
        (void)solar_os_resource_release(SOLAR_OS_RESOURCE_GPIO_PIN,
                                        cs_pin,
                                        -1,
                                        owner);
    }
    return ret == ESP_OK ? release_ret : ret;
}

const char *solar_os_bus_protocol_name(solar_os_bus_protocol_t protocol)
{
    switch (protocol) {
    case SOLAR_OS_BUS_PROTOCOL_I2C:
        return "i2c";
    case SOLAR_OS_BUS_PROTOCOL_SPI:
        return "spi";
    case SOLAR_OS_BUS_PROTOCOL_UART:
        return "uart";
    case SOLAR_OS_BUS_PROTOCOL_ONEWIRE:
        return "onewire";
    case SOLAR_OS_BUS_PROTOCOL_PS2:
        return "ps2";
    case SOLAR_OS_BUS_PROTOCOL_MIDI:
        return "midi";
    default:
        return "unknown";
    }
}

const char *solar_os_bus_origin_name(solar_os_bus_origin_t origin)
{
    return origin == SOLAR_OS_BUS_ORIGIN_RUNTIME ? "runtime" : "board";
}

const char *solar_os_bus_sharing_name(solar_os_bus_sharing_t sharing)
{
    return sharing == SOLAR_OS_BUS_EXCLUSIVE ? "exclusive" : "shared";
}
