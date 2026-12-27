#include "solar_os_config.h"

#if SOLAR_OS_PACKAGE_SERVICE_EXPANSION

#include "solar_os_shell_commands.h"
#include "solar_os_shell_common.h"
#include "solar_os_shell_expansion_internal.h"
#include "solar_os_shell_io.h"
#include "solar_os_shell_tui_apps.h"

#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver/spi_master.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/uart.h"
#include "esp_err.h"
#include "solar_os_board.h"
#include "solar_os_buses.h"
#include "solar_os_display.h"
#include "solar_os_expansion.h"
#include "solar_os_gpio_controller.h"
#include "solar_os_keys.h"
#include "solar_os_memory.h"
#include "solar_os_pins.h"
#include "solar_os_resources.h"
#include "solar_os_shell.h"
#include "solar_os_storage.h"
#include "solar_os_stream.h"
#if SOLAR_OS_PACKAGE_EXPANSION_SDSPI && !SOLAR_OS_BOARD_HAS_SD
#include "solar_os_sdspi.h"
#endif
#if SOLAR_OS_PACKAGE_SERVICE_UART
#include "solar_os_uart.h"
#endif

static const char * const expansion_subcommands[] = {
    "status", "layout", "scan", "drivers", "devices", "bus", "attach", "detach", "export",
};
static const char * const expansion_bus_subcommands[] = {"create", "attach", "detach", "remove", "xfer"};

static solar_os_shell_io_t *terminal(solar_os_context_t *ctx)
{
    return solar_os_shell_command_io(ctx);
}

static void expansion_print_usage(solar_os_shell_io_t *term)
{
    solar_os_shell_io_writeln(term, "usage:");
    solar_os_shell_io_writeln(term, "  expansion");
    solar_os_shell_io_writeln(term, "  expansion status");
    solar_os_shell_io_writeln(term, "  expansion layout [connector]");
    solar_os_shell_io_writeln(term, "  expansion scan");
    solar_os_shell_io_writeln(term, "  expansion drivers");
    solar_os_shell_io_writeln(term, "  expansion devices");
    solar_os_shell_io_writeln(term, "  expansion bus create i2c <name> port=<i2c0|i2c1> sda=<gpio> scl=<gpio> [speed=<hz>]");
    solar_os_shell_io_writeln(term, "  expansion bus create onewire <name> pin=<gpio>");
    solar_os_shell_io_writeln(term, "  expansion bus create ps2 <name> clock=<gpio> data=<gpio>");
    solar_os_shell_io_writeln(term, "  expansion bus create spi <name> host=<spi2|spi3> sclk=<gpio> mosi=<gpio> [miso=<gpio|none>] cs=<gpio> [cs=<gpio> ...] [max=<bytes>]");
    solar_os_shell_io_writeln(term, "  expansion bus create uart <name> port=<uart1|uart2> tx=<gpio> rx=<gpio> [baud=<rate>]");
    solar_os_shell_io_writeln(term, "  expansion bus create midi <name> tx=<gpio> rx=<gpio> [baud=<rate>]");
    solar_os_shell_io_writeln(term, "  expansion bus attach <name>");
    solar_os_shell_io_writeln(term, "  expansion bus detach <name>");
    solar_os_shell_io_writeln(term, "  expansion bus xfer <i2c-bus> <addr> [w <hex>] [d <ms>] [r <count>] ...");
    solar_os_shell_io_writeln(term, "  expansion bus remove <name>");
    solar_os_shell_io_writeln(term, "  expansion attach <driver> <name> <resource...>");
    solar_os_shell_io_writeln(term, "  expansion attach <board-device-name>");
    solar_os_shell_io_writeln(term, "  expansion detach <name>");
    solar_os_shell_io_writeln(term, "  expansion export <path>");
}

static void expansion_cmd_export(solar_os_context_t *ctx,
                                 solar_os_shell_io_t *term,
                                 int argc,
                                 char **argv)
{
    if (argc < 3) {
        solar_os_shell_diag_missing(term,
                                    "expansion export",
                                    "<path>",
                                    "expansion export <path>");
        return;
    }
    if (argc > 3) {
        solar_os_shell_diag_unexpected(term,
                                       "expansion export",
                                       argv[3],
                                       "expansion export <path>");
        return;
    }
    char path[SOLAR_OS_STORAGE_PATH_MAX];
    if (!solar_os_shell_resolve_path_for_command(ctx,
                                                 term,
                                                 "expansion export",
                                                 argv[2],
                                                 path,
                                                 sizeof(path))) {
        return;
    }
    size_t bus_count = 0U;
    size_t device_count = 0U;
    char unsupported[SOLAR_OS_EXPANSION_DEVICE_NAME_MAX] = {0};
    const esp_err_t err = solar_os_shell_expansion_export_manifest(
        path,
        &bus_count,
        &device_count,
        unsupported,
        sizeof(unsupported));
    if (err == ESP_ERR_NOT_SUPPORTED && unsupported[0] != '\0') {
        solar_os_shell_io_printf(
            term,
            "expansion export: device '%s' cannot be promoted; attach a catalog driver instead\n",
            unsupported);
        return;
    }
    if (err != ESP_OK) {
        solar_os_shell_io_printf(term,
                                 "expansion export: %s\n",
                                 solar_os_shell_error_text(err));
        return;
    }
    solar_os_shell_io_printf(term,
                             "exported %zu buses and %zu devices to %s\n",
                             bus_count,
                             device_count,
                             path);
}

static bool parse_int_arg(const char *text, int min, int max, int *value)
{
    if (text == NULL || text[0] == '\0' || value == NULL) {
        return false;
    }
    if (strncmp(text, "gpio", 4) == 0) {
        text += 4;
    }
    char *end = NULL;
    errno = 0;
    const long parsed = strtol(text, &end, 0);
    if (errno != 0 || end == text || *end != '\0' || parsed < min || parsed > max) {
        return false;
    }
    *value = (int)parsed;
    return true;
}

static bool parse_i2c_port(const char *text, int *port)
{
    if (text != NULL && strncmp(text, "i2c", 3) == 0) {
        text += 3;
    }
    return parse_int_arg(text, 0, 1, port);
}

static bool parse_i2s_port(const char *text, int *port)
{
    if (text != NULL && strncmp(text, "i2s", 3) == 0) {
        text += 3;
    }
    return parse_int_arg(text, 0, 1, port);
}

#if SOLAR_OS_PACKAGE_SERVICE_UART
static bool parse_uart_port(const char *text, int *port)
{
    if (text != NULL && strncmp(text, "uart", 4) == 0) {
        text += 4;
    }
    return parse_int_arg(text, 0, UART_NUM_MAX - 1, port);
}
#endif

static void print_cap(solar_os_shell_io_t *term, solar_os_board_capability_t cap, const char *name)
{
    solar_os_shell_io_table_printf(term, "%s%s", solar_os_board_has(cap) ? " " : "", solar_os_board_has(cap) ? name : "");
}

#if SOLAR_OS_PACKAGE_SERVICE_I2C || SOLAR_OS_PACKAGE_SERVICE_SPI || \
    SOLAR_OS_PACKAGE_SERVICE_UART || SOLAR_OS_PACKAGE_SERVICE_ONEWIRE || \
    SOLAR_OS_PACKAGE_SERVICE_PS2
static void print_bus_cap(solar_os_shell_io_t *term,
                          solar_os_board_capability_t runtime_capability,
                          solar_os_bus_protocol_t protocol,
                          const char *name)
{
    if (solar_os_board_has(runtime_capability) ||
        solar_os_bus_count_protocol(protocol) > 0) {
        solar_os_shell_io_table_printf(term, " %s", name);
    }
}
#endif

static void expansion_print_bus_meta(solar_os_shell_io_t *term,
                                     const char *name,
                                     solar_os_bus_protocol_t protocol)
{
    solar_os_bus_info_t info;
    if (!solar_os_bus_find(name, protocol, &info)) {
        return;
    }
    const char *state = !info.attached ? "detached" : info.ready ? "ready" : "attached";
    solar_os_shell_io_table_printf(term,
                             "\n  [%s %s %s %s leases=%u]\n",
                             solar_os_bus_origin_name(info.origin),
                             solar_os_bus_sharing_name(info.sharing),
                             info.detachable ? "detachable" : "fixed",
                             state,
                             (unsigned)info.lease_count);
}

static const char *spi_host_name(int host)
{
    switch (host) {
    case SPI2_HOST:
        return "spi2";
    case SPI3_HOST:
        return "spi3";
    default:
        return "unknown";
    }
}

static void expansion_print_resources(solar_os_shell_io_t *term)
{
    solar_os_shell_io_table_write(term, "Capabilities:");
    print_cap(term, SOLAR_OS_BOARD_CAP_EXPANSION_GPIO, "gpio");
#if SOLAR_OS_PACKAGE_SERVICE_I2C
    print_bus_cap(term,
                  SOLAR_OS_BOARD_CAP_EXPANSION_I2C,
                  SOLAR_OS_BUS_PROTOCOL_I2C,
                  "i2c");
#endif
#if SOLAR_OS_PACKAGE_SERVICE_SPI
    print_bus_cap(term,
                  SOLAR_OS_BOARD_CAP_EXPANSION_SPI,
                  SOLAR_OS_BUS_PROTOCOL_SPI,
                  "spi");
#endif
#if SOLAR_OS_PACKAGE_SERVICE_UART
    print_bus_cap(term,
                  SOLAR_OS_BOARD_CAP_EXPANSION_UART,
                  SOLAR_OS_BUS_PROTOCOL_UART,
                  "uart");
    print_bus_cap(term,
                  SOLAR_OS_BOARD_CAP_EXPANSION_UART,
                  SOLAR_OS_BUS_PROTOCOL_MIDI,
                  "midi");
#endif
#if SOLAR_OS_PACKAGE_SERVICE_ONEWIRE
    print_bus_cap(term,
                  SOLAR_OS_BOARD_CAP_EXPANSION_GPIO,
                  SOLAR_OS_BUS_PROTOCOL_ONEWIRE,
                  "onewire");
#endif
#if SOLAR_OS_PACKAGE_SERVICE_PS2
    print_bus_cap(term,
                  SOLAR_OS_BOARD_CAP_EXPANSION_GPIO,
                  SOLAR_OS_BUS_PROTOCOL_PS2,
                  "ps2");
#endif
    print_cap(term, SOLAR_OS_BOARD_CAP_EXPANSION_ADC, "adc");
    print_cap(term, SOLAR_OS_BOARD_CAP_EXPANSION_PWM, "pwm");
    print_cap(term, SOLAR_OS_BOARD_CAP_EXPANSION_I2S, "i2s");
    if (!solar_os_expansion_available()) {
        solar_os_shell_io_table_write(term, " none");
    }
    solar_os_shell_io_table_put_char(term, '\n');
    solar_os_shell_io_table_put_char(term, '\n');

    for (size_t i = 0; i < solar_os_gpio_controller_count(); i++) {
        solar_os_gpio_controller_info_t controller;
        if (solar_os_gpio_controller_get(i, &controller)) {
            solar_os_shell_io_table_printf(term,
                                     "GPIO %-5s lines 0..%u\n",
                                     controller.name,
                                     (unsigned)controller.line_count - 1U);
        }
    }

    for (size_t i = 0; i < solar_os_expansion_i2c_bus_count(); i++) {
        solar_os_expansion_i2c_bus_t bus;
        if (solar_os_expansion_get_i2c_bus(i, &bus)) {
            solar_os_shell_io_table_printf(term,
                                     "I2C %-6s port %d SDA GPIO%d SCL GPIO%d speed=%" PRIu32,
                                     bus.name,
                                     bus.port,
                                     bus.sda_pin,
                                     bus.scl_pin,
                                     bus.speed_hz);
            expansion_print_bus_meta(term, bus.name, SOLAR_OS_BUS_PROTOCOL_I2C);
            solar_os_shell_io_table_put_char(term, '\n');
        }
    }

    for (size_t i = 0; i < solar_os_expansion_spi_bus_count(); i++) {
        solar_os_expansion_spi_bus_t bus;
        if (!solar_os_expansion_get_spi_bus(i, &bus)) {
            continue;
        }
        solar_os_shell_io_table_printf(term,
                                 "SPI %-6s host %s SCK GPIO%d MISO ",
                                 bus.name,
                                 spi_host_name(bus.host),
                                 bus.sclk_pin);
        if (bus.miso_pin >= 0) {
            solar_os_shell_io_table_printf(term, "GPIO%d", bus.miso_pin);
        } else {
            solar_os_shell_io_table_write(term, "none");
        }
        solar_os_shell_io_table_printf(term, " MOSI GPIO%d CS", bus.mosi_pin);
        for (size_t cs = 0; cs < bus.cs_count && cs < SOLAR_OS_EXPANSION_SPI_CS_MAX; cs++) {
            solar_os_shell_io_table_printf(term, " %s(GPIO%d)", bus.cs[cs].name, bus.cs[cs].pin);
        }
        expansion_print_bus_meta(term, bus.name, SOLAR_OS_BUS_PROTOCOL_SPI);
        solar_os_shell_io_table_put_char(term, '\n');
    }

    for (size_t i = 0; i < solar_os_expansion_uart_port_count(); i++) {
        solar_os_expansion_uart_port_t port;
        if (solar_os_expansion_get_uart_port(i, &port)) {
            solar_os_shell_io_table_printf(term,
                                     "UART %-5s port %d TX GPIO%d RX GPIO%d baud=%" PRIu32,
                                     port.name,
                                     port.port,
                                     port.tx_pin,
                                     port.rx_pin,
                                     port.baud_rate);
            expansion_print_bus_meta(term, port.name, SOLAR_OS_BUS_PROTOCOL_UART);
            solar_os_shell_io_table_put_char(term, '\n');
        }
    }

    for (size_t i = 0; i < solar_os_bus_count_protocol(SOLAR_OS_BUS_PROTOCOL_MIDI); i++) {
        solar_os_bus_info_t bus;
        if (solar_os_bus_get_protocol(SOLAR_OS_BUS_PROTOCOL_MIDI, i, &bus)) {
            solar_os_shell_io_table_printf(term,
                                     "MIDI %-5s TX GPIO%d RX GPIO%d baud=%" PRIu32,
                                     bus.name,
                                     bus.config.uart.tx_pin,
                                     bus.config.uart.rx_pin,
                                     bus.config.uart.baud_rate);
            expansion_print_bus_meta(term, bus.name, SOLAR_OS_BUS_PROTOCOL_MIDI);
            solar_os_shell_io_table_put_char(term, '\n');
        }
    }

    for (size_t i = 0; i < solar_os_expansion_onewire_bus_count(); i++) {
        solar_os_expansion_onewire_bus_t bus;
        if (solar_os_expansion_get_onewire_bus(i, &bus)) {
            solar_os_shell_io_table_printf(term,
                                     "1WIRE %-4s GPIO%d",
                                     bus.name,
                                     bus.pin);
            expansion_print_bus_meta(term, bus.name, SOLAR_OS_BUS_PROTOCOL_ONEWIRE);
            solar_os_shell_io_table_put_char(term, '\n');
        }
    }

    for (size_t i = 0; i < solar_os_bus_count_protocol(SOLAR_OS_BUS_PROTOCOL_PS2); i++) {
        solar_os_bus_info_t bus;
        if (solar_os_bus_get_protocol(SOLAR_OS_BUS_PROTOCOL_PS2, i, &bus)) {
            solar_os_shell_io_table_printf(term,
                                     "PS2 %-6s CLOCK GPIO%d DATA GPIO%d",
                                     bus.name,
                                     bus.config.ps2.clock_pin,
                                     bus.config.ps2.data_pin);
            expansion_print_bus_meta(term, bus.name, SOLAR_OS_BUS_PROTOCOL_PS2);
            solar_os_shell_io_table_put_char(term, '\n');
        }
    }
}

static bool expansion_find_driver(const char *name, solar_os_expansion_driver_t *driver)
{
    if (name == NULL || driver == NULL) {
        return false;
    }
    for (size_t i = 0; i < solar_os_expansion_driver_count(); i++) {
        if (solar_os_expansion_get_driver(i, driver) && strcmp(driver->name, name) == 0) {
            return true;
        }
    }
    return false;
}

static bool expansion_binding_matches_spec(
    const solar_os_expansion_binding_t *binding,
    const solar_os_expansion_binding_spec_t *spec)
{
    if (binding == NULL || spec == NULL || binding->kind != spec->kind) {
        return false;
    }
    if (spec->kind == SOLAR_OS_EXPANSION_BINDING_I2C_ADDRESS &&
        spec->role == NULL) {
        return binding->role[0] == '\0';
    }
    return spec->role == NULL || strcmp(binding->role, spec->role) == 0;
}

static bool expansion_has_binding(const solar_os_expansion_binding_t *bindings,
                                  size_t binding_count,
                                  const solar_os_expansion_binding_spec_t *spec)
{
    for (size_t i = 0; i < binding_count; i++) {
        if (expansion_binding_matches_spec(&bindings[i], spec)) {
            return true;
        }
    }
    return false;
}

static void expansion_print_driver_usage(solar_os_shell_io_t *term,
                                         const solar_os_expansion_driver_t *driver)
{
    if (driver == NULL) {
        solar_os_shell_io_writeln(term, "usage: expansion attach <driver> <name> <resource...>");
        solar_os_shell_io_writeln(term, "run 'expansion drivers' to list available drivers");
        return;
    }

    solar_os_shell_io_printf(term, "usage: expansion attach %s <name>", driver->name);
    if (driver->allow_unlisted_bindings) {
        solar_os_shell_io_write(term, " <resource...>");
    } else {
        for (size_t i = 0; i < driver->binding_spec_count; i++) {
            const solar_os_expansion_binding_spec_t *spec = &driver->binding_specs[i];
            solar_os_shell_io_printf(term,
                                     " %s%s=<%s>%s",
                                     spec->required ? "" : "[",
                                     spec->key,
                                     spec->value_hint,
                                     spec->required ? "" : "]");
        }
    }
    solar_os_shell_io_put_char(term, '\n');
}

static void expansion_print_missing_bindings(solar_os_shell_io_t *term,
                                             const solar_os_expansion_driver_t *driver,
                                             const solar_os_expansion_binding_t *bindings,
                                             size_t binding_count)
{
    if (driver->allow_unlisted_bindings && binding_count == 0) {
        solar_os_shell_io_writeln(term, "expansion attach: at least one resource is required");
        return;
    }

    solar_os_shell_io_write(term, "expansion attach: missing required resource");
    bool plural = false;
    size_t missing = 0;
    for (size_t i = 0; i < driver->binding_spec_count; i++) {
        const solar_os_expansion_binding_spec_t *spec = &driver->binding_specs[i];
        if (spec->required && !expansion_has_binding(bindings, binding_count, spec)) {
            missing++;
        }
    }
    plural = missing != 1;
    solar_os_shell_io_printf(term, "%s:", plural ? "s" : "");
    for (size_t i = 0; i < driver->binding_spec_count; i++) {
        const solar_os_expansion_binding_spec_t *spec = &driver->binding_specs[i];
        if (spec->required && !expansion_has_binding(bindings, binding_count, spec)) {
            solar_os_shell_io_printf(term, " %s", spec->key);
        }
    }
    solar_os_shell_io_put_char(term, '\n');
}

static const char *expansion_driver_bus_type(const solar_os_expansion_driver_t *driver)
{
    if (driver == NULL) {
        return "-";
    }
    if (driver->allow_unlisted_bindings) {
        return "any";
    }
    for (size_t i = 0; i < driver->binding_spec_count; i++) {
        switch (driver->binding_specs[i].kind) {
        case SOLAR_OS_EXPANSION_BINDING_GPIO:
        case SOLAR_OS_EXPANSION_BINDING_GPIO_LINE:
            return "GPIO";
        case SOLAR_OS_EXPANSION_BINDING_I2S_PORT:
            return "I2S";
        case SOLAR_OS_EXPANSION_BINDING_I2C_BUS:
            return "I2C";
        case SOLAR_OS_EXPANSION_BINDING_SPI_BUS:
            return "SPI";
        case SOLAR_OS_EXPANSION_BINDING_UART_PORT:
            return "UART";
        case SOLAR_OS_EXPANSION_BINDING_PS2_BUS:
            return "PS/2";
        case SOLAR_OS_EXPANSION_BINDING_BYTE_STREAM:
        case SOLAR_OS_EXPANSION_BINDING_SCALAR_STREAM:
            return "STREAM";
        default:
            break;
        }
    }
    return "-";
}

static bool expansion_next_driver_in_category(
    solar_os_expansion_category_t category,
    const char *after,
    solar_os_expansion_driver_t *next)
{
    bool found = false;
    for (size_t i = 0; i < solar_os_expansion_driver_count(); i++) {
        solar_os_expansion_driver_t driver;
        if (!solar_os_expansion_get_driver(i, &driver) ||
            driver.category != category ||
            (after != NULL && strcmp(driver.name, after) <= 0)) {
            continue;
        }
        if (!found || strcmp(driver.name, next->name) < 0) {
            *next = driver;
            found = true;
        }
    }
    return found;
}

static void expansion_print_drivers(solar_os_shell_io_t *term)
{
    size_t driver_width = strlen("DRIVER");
    for (size_t i = 0; i < solar_os_expansion_driver_count(); i++) {
        solar_os_expansion_driver_t driver;
        if (solar_os_expansion_get_driver(i, &driver)) {
            const size_t width = strlen(driver.name);
            if (width > driver_width) {
                driver_width = width;
            }
        }
    }

    bool printed_category = false;
    for (solar_os_expansion_category_t category = SOLAR_OS_EXPANSION_CATEGORY_AUDIO;
         category < SOLAR_OS_EXPANSION_CATEGORY_COUNT;
         category++) {
        solar_os_expansion_driver_t driver;
        if (!expansion_next_driver_in_category(category, NULL, &driver)) {
            continue;
        }
        if (printed_category) {
            solar_os_shell_io_table_put_char(term, '\n');
        }
        solar_os_shell_io_table_printf_bold(
            term, "%s\n", solar_os_expansion_category_name(category));
        solar_os_shell_io_table_printf(term,
                                 "  %-*s %-5s %-6s %s\n",
                                 (int)driver_width,
                                 "DRIVER",
                                 "PROBE",
                                 "BUS",
                                 "SUMMARY");

        const char *after;
        do {
            solar_os_shell_io_table_printf(
                term,
                "  %-*s %-5s %-6s %s%s\n",
                (int)driver_width,
                driver.name,
                driver.probe_supported ? "yes" : "no",
                expansion_driver_bus_type(&driver),
                driver.summary,
                solar_os_expansion_driver_supported(driver.name) ? "" : " (unsupported)");
            after = driver.name;
        } while (expansion_next_driver_in_category(category, after, &driver));
        printed_category = true;
    }
}

static void expansion_print_binding(solar_os_shell_io_t *term, const solar_os_expansion_binding_t *binding)
{
    switch (binding->kind) {
    case SOLAR_OS_EXPANSION_BINDING_GPIO:
    case SOLAR_OS_EXPANSION_BINDING_ADC:
    case SOLAR_OS_EXPANSION_BINDING_PWM:
        solar_os_shell_io_table_printf(term,
                                 " %s:%s=GPIO%d",
                                 solar_os_expansion_binding_kind_name(binding->kind),
                                 binding->role,
                                 binding->value);
        break;
    case SOLAR_OS_EXPANSION_BINDING_GPIO_LINE:
        if (binding->target[0] == '\0') {
            solar_os_shell_io_table_printf(term,
                                     " gpio_line:%s=GPIO%d",
                                     binding->role,
                                     binding->value);
        } else {
            solar_os_shell_io_table_printf(term,
                                     " gpio_line:%s=%s:%d",
                                     binding->role,
                                     binding->target,
                                     binding->value);
        }
        break;
    case SOLAR_OS_EXPANSION_BINDING_I2S_PORT:
        solar_os_shell_io_table_printf(term, " i2s=i2s%d", binding->value);
        break;
    case SOLAR_OS_EXPANSION_BINDING_I2C_BUS:
    case SOLAR_OS_EXPANSION_BINDING_SPI_BUS:
    case SOLAR_OS_EXPANSION_BINDING_PS2_BUS:
        solar_os_shell_io_table_printf(term,
                                 " %s=%s",
                                 solar_os_expansion_binding_kind_name(binding->kind),
                                 binding->target);
        break;
    case SOLAR_OS_EXPANSION_BINDING_BYTE_STREAM:
    case SOLAR_OS_EXPANSION_BINDING_SCALAR_STREAM:
    case SOLAR_OS_EXPANSION_BINDING_DISPLAY_TARGET:
        solar_os_shell_io_table_printf(term,
                                 " %s=%s",
                                 binding->role,
                                 binding->target);
        break;
    case SOLAR_OS_EXPANSION_BINDING_I2C_ADDRESS:
        solar_os_shell_io_table_printf(term, " addr=0x%02x", binding->value);
        break;
    case SOLAR_OS_EXPANSION_BINDING_SPI_CS:
        solar_os_shell_io_table_printf(term, " cs:%s=GPIO%d", binding->target, binding->value);
        break;
    case SOLAR_OS_EXPANSION_BINDING_UART_PORT:
        solar_os_shell_io_table_printf(term, " uart=%s", binding->target);
        break;
    case SOLAR_OS_EXPANSION_BINDING_PARAMETER:
        solar_os_shell_io_table_printf(term, " %s=%d", binding->role, binding->value);
        break;
    default:
        break;
    }
}

static void expansion_print_devices(solar_os_shell_io_t *term)
{
    const size_t count = solar_os_expansion_device_count();
    if (count == 0) {
        solar_os_shell_io_table_writeln(term, "no expansion devices attached");
        return;
    }

    bool printed = false;
    for (size_t i = 0; i < count; i++) {
        solar_os_expansion_device_t device;
        if (!solar_os_expansion_get_device(i, &device)) {
            continue;
        }

        if (printed) {
            solar_os_shell_io_table_put_char(term, '\n');
        }
        solar_os_shell_io_table_write_bold(term, device.name);
        solar_os_shell_io_table_put_char(term, '\n');
        solar_os_shell_io_table_printf(term,
                                 "  driver: %s\n"
                                 "  origin: %s\n"
                                 "  ready: %s\n"
                                 "  startup: %s\n"
                                 "  attachment: %s\n"
                                 "  bindings:",
                                 device.driver,
                                 solar_os_expansion_origin_name(device.origin),
                                 device.ready ? "yes" : "no",
                                 device.autostart ? "automatic" : "manual",
                                 device.detachable ? "detachable" : "fixed");
        if (device.binding_count == 0) {
            solar_os_shell_io_table_write(term, " none");
        }
        for (size_t b = 0; b < device.binding_count; b++) {
            expansion_print_binding(term, &device.bindings[b]);
        }
        solar_os_shell_io_table_put_char(term, '\n');
        printed = true;
    }
}

static void expansion_print_claims(solar_os_shell_io_t *term)
{
    const size_t count = solar_os_resource_claim_count();
    if (count == 0) {
        solar_os_shell_io_table_writeln(term, "Claims: none");
        return;
    }

    solar_os_shell_io_table_writeln(term, "Claims:");
    for (size_t i = 0; i < count; i++) {
        solar_os_resource_claim_t claim;
        if (!solar_os_resource_get_claim(i, &claim)) {
            continue;
        }
        char resource[20];
        if (claim.secondary >= 0) {
            (void)snprintf(resource,
                           sizeof(resource),
                           "%d.%d",
                           claim.primary,
                           claim.secondary);
        } else {
            (void)snprintf(resource, sizeof(resource), "%d", claim.primary);
        }
        solar_os_shell_io_table_printf(term,
                                 "  %-10s %-8s %-24s%s%s\n",
                                 solar_os_resource_kind_name(claim.kind),
                                 resource,
                                 claim.owner,
                                 claim.label[0] != '\0' ? " " : "",
                                 claim.label);
    }
}

static void expansion_print_probe_drivers(solar_os_shell_io_t *term)
{
    bool any = false;

    solar_os_shell_io_write(term, "Probe drivers:");
    for (size_t i = 0; i < solar_os_expansion_driver_count(); i++) {
        solar_os_expansion_driver_t driver;
        if (!solar_os_expansion_get_driver(i, &driver) ||
            !driver.probe_supported ||
            !solar_os_expansion_driver_supported(driver.name)) {
            continue;
        }
        solar_os_shell_io_printf(term, " %s", driver.name);
        any = true;
    }
    if (!any) {
        solar_os_shell_io_write(term, " none");
    }
    solar_os_shell_io_put_char(term, '\n');
}

static void expansion_cmd_status(solar_os_shell_io_t *term)
{
    if (!solar_os_expansion_available()) {
        solar_os_shell_io_writeln(term, "expansion: no expansion resources on this board");
        return;
    }
    expansion_print_resources(term);
    expansion_print_devices(term);
    solar_os_shell_io_put_char(term, '\n');
    expansion_print_claims(term);
}

static bool expansion_layout_pin_matches(const solar_os_connector_pin_info_t *pin,
                                         const char *connector)
{
    return pin != NULL &&
        (connector == NULL ||
         (pin->connector != NULL && strcmp(pin->connector, connector) == 0));
}

static char expansion_layout_marker(const solar_os_connector_pin_info_t *pin)
{
    if (pin == NULL) {
        return ' ';
    }
    if (pin->kind == SOLAR_OS_CONNECTOR_PIN_POWER) {
        return '+';
    }
    if (pin->kind == SOLAR_OS_CONNECTOR_PIN_GROUND) {
        return '-';
    }
    if (pin->kind == SOLAR_OS_CONNECTOR_PIN_NC) {
        return 'x';
    }
    if (pin->kind != SOLAR_OS_CONNECTOR_PIN_GPIO || pin->pin < 0) {
        return '!';
    }

    solar_os_resource_claim_t claim;
    if (solar_os_resource_find_claim(SOLAR_OS_RESOURCE_GPIO_PIN,
                                     pin->pin,
                                     -1,
                                     &claim)) {
        return '@';
    }
    solar_os_pin_info_t info;
    if (!solar_os_pin_get_info_by_pin(pin->pin, &info) ||
        info.policy == SOLAR_OS_PIN_POLICY_FIXED) {
        return '!';
    }
    return info.policy == SOLAR_OS_PIN_POLICY_RELEASABLE ? '~' : '*';
}

static void expansion_layout_print_rule(solar_os_shell_io_t *term,
                                        size_t columns,
                                        int cell_width)
{
    for (size_t column = 0; column < columns; column++) {
        solar_os_shell_io_table_put_char(term, '+');
        for (int i = 0; i < cell_width; i++) {
            solar_os_shell_io_table_put_char(term, '-');
        }
    }
    solar_os_shell_io_table_writeln(term, "+");
}

static void expansion_layout_list_connectors(solar_os_shell_io_t *term)
{
    solar_os_shell_io_write(term, "connectors:");
    const char *last = NULL;
    for (size_t i = 0; i < solar_os_connector_pin_count(); i++) {
        solar_os_connector_pin_info_t pin;
        if (!solar_os_connector_pin_get_info(i, &pin) || pin.connector == NULL ||
            (last != NULL && strcmp(last, pin.connector) == 0)) {
            continue;
        }
        bool seen = false;
        for (size_t previous = 0; previous < i; previous++) {
            solar_os_connector_pin_info_t candidate;
            if (solar_os_connector_pin_get_info(previous, &candidate) &&
                candidate.connector != NULL &&
                strcmp(candidate.connector, pin.connector) == 0) {
                seen = true;
                break;
            }
        }
        if (!seen) {
            solar_os_shell_io_printf(term, " %s", pin.connector);
            last = pin.connector;
        }
    }
    solar_os_shell_io_put_char(term, '\n');
}

static void expansion_cmd_layout(solar_os_shell_io_t *term, int argc, char **argv)
{
    solar_os_connector_layout_info_t layout;
    if (!solar_os_connector_layout_get_info(&layout)) {
        solar_os_shell_io_table_writeln(term, "expansion layout: no physical connector map for this board");
        return;
    }
    if (argc > 3) {
        solar_os_shell_diag_unexpected(term, "expansion layout", argv[3],
                                       "expansion layout [connector]");
        return;
    }

    const char *connector = argc == 3 ? argv[2] : NULL;
    if (connector != NULL && !solar_os_connector_exists(connector)) {
        solar_os_shell_io_table_printf(term, "expansion layout: connector '%s' not found\n", connector);
        expansion_layout_list_connectors(term);
        return;
    }

    size_t min_row = layout.rows;
    size_t max_row = 0;
    size_t min_column = layout.columns;
    size_t max_column = 0;
    for (size_t i = 0; i < solar_os_connector_pin_count(); i++) {
        solar_os_connector_pin_info_t pin;
        if (!solar_os_connector_pin_get_info(i, &pin) ||
            !expansion_layout_pin_matches(&pin, connector)) {
            continue;
        }
        if (pin.row < min_row) min_row = pin.row;
        if (pin.row > max_row) max_row = pin.row;
        if (pin.column < min_column) min_column = pin.column;
        if (pin.column > max_column) max_column = pin.column;
    }

    const size_t visible_columns = max_column - min_column + 1U;
    const int cell_width = visible_columns <= 2U ? 18 : visible_columns <= 8U ? 8 : 6;
    solar_os_shell_io_table_printf(term, "%s — %s\n", SOLAR_OS_BOARD_NAME, layout.title);
    solar_os_shell_io_table_printf(term, "View: %s\n", layout.view);
    expansion_layout_print_rule(term, visible_columns, cell_width);
    for (size_t row = min_row; row <= max_row; row++) {
        for (size_t column = min_column; column <= max_column; column++) {
            solar_os_connector_pin_info_t pin;
            const bool found = solar_os_connector_pin_find(row, column, &pin, NULL) &&
                expansion_layout_pin_matches(&pin, connector);
            char cell[32] = "";
            if (found && visible_columns <= 2U) {
                snprintf(cell,
                         sizeof(cell),
                         "%c%s.%u %s",
                         expansion_layout_marker(&pin),
                         pin.connector != NULL ? pin.connector : "?",
                         (unsigned)pin.position,
                         pin.label != NULL ? pin.label : "?");
            } else if (found) {
                snprintf(cell,
                         sizeof(cell),
                         "%c%s",
                         expansion_layout_marker(&pin),
                         pin.label != NULL ? pin.label : "?");
            }
            solar_os_shell_io_table_printf(term,
                                     "| %-*.*s",
                                     cell_width - 1,
                                     cell_width - 1,
                                     cell);
        }
        solar_os_shell_io_table_writeln(term, "|");
        expansion_layout_print_rule(term, visible_columns, cell_width);
    }
    solar_os_shell_io_table_writeln(term,
                              "Legend: * free  ~ releasable  @ claimed  ! fixed/control  + power  - ground  x NC");
}

static bool binding_store(solar_os_expansion_binding_t *bindings,
                          size_t *binding_count,
                          solar_os_expansion_binding_kind_t kind,
                          const char *role,
                          const char *target,
                          int value,
                          int aux)
{
    if (*binding_count >= SOLAR_OS_EXPANSION_DEVICE_BINDING_MAX) {
        return false;
    }
    solar_os_expansion_binding_t *binding = &bindings[*binding_count];
    *binding = (solar_os_expansion_binding_t) {
        .kind = kind,
        .value = value,
        .aux = aux,
    };
    strlcpy(binding->role, role != NULL ? role : "", sizeof(binding->role));
    strlcpy(binding->target, target != NULL ? target : "", sizeof(binding->target));
    (*binding_count)++;
    return true;
}

bool solar_os_shell_expansion_parse_binding_token(
    const char *arg,
    solar_os_expansion_binding_t *bindings,
    size_t *binding_count)
{
    char key[16];
    const char *value = NULL;
    const char *eq = strchr(arg, '=');

    if (eq == NULL) {
        if (solar_os_expansion_find_i2c_bus(arg, NULL, NULL)) {
            return binding_store(bindings, binding_count, SOLAR_OS_EXPANSION_BINDING_I2C_BUS, "", arg, -1, -1);
        }
        if (solar_os_expansion_find_spi_bus(arg, NULL, NULL)) {
            return binding_store(bindings, binding_count, SOLAR_OS_EXPANSION_BINDING_SPI_BUS, "", arg, -1, -1);
        }
        if (solar_os_expansion_find_uart_port(arg, NULL, NULL)) {
            solar_os_expansion_uart_port_t port;
            (void)solar_os_expansion_find_uart_port(arg, &port, NULL);
            return binding_store(bindings,
                                 binding_count,
                                 SOLAR_OS_EXPANSION_BINDING_UART_PORT,
                                 "",
                                 arg,
                                 port.port,
                                 -1);
        }
        if (solar_os_bus_find(arg, SOLAR_OS_BUS_PROTOCOL_PS2, NULL)) {
            return binding_store(bindings,
                                 binding_count,
                                 SOLAR_OS_EXPANSION_BINDING_PS2_BUS,
                                 "",
                                 arg,
                                 -1,
                                 -1);
        }
        return false;
    }

    const size_t key_len = (size_t)(eq - arg);
    if (key_len == 0 || key_len >= sizeof(key)) {
        return false;
    }
    memcpy(key, arg, key_len);
    key[key_len] = '\0';
    value = eq + 1;

    if (strcmp(key, "i2c") == 0) {
        return solar_os_expansion_find_i2c_bus(value, NULL, NULL) &&
            binding_store(bindings, binding_count, SOLAR_OS_EXPANSION_BINDING_I2C_BUS, "", value, -1, -1);
    }
    if (strcmp(key, "spi") == 0) {
        return solar_os_expansion_find_spi_bus(value, NULL, NULL) &&
            binding_store(bindings, binding_count, SOLAR_OS_EXPANSION_BINDING_SPI_BUS, "", value, -1, -1);
    }
    if (strcmp(key, "uart") == 0) {
        solar_os_expansion_uart_port_t port;
        return solar_os_expansion_find_uart_port(value, &port, NULL) &&
            binding_store(bindings,
                          binding_count,
                          SOLAR_OS_EXPANSION_BINDING_UART_PORT,
                          "",
                          value,
                          port.port,
                          -1);
    }
    if (strcmp(key, "ps2") == 0) {
        return solar_os_bus_find(value, SOLAR_OS_BUS_PROTOCOL_PS2, NULL) &&
            binding_store(bindings,
                          binding_count,
                          SOLAR_OS_EXPANSION_BINDING_PS2_BUS,
                          "",
                          value,
                          -1,
                          -1);
    }
    if (strcmp(key, "i2s") == 0) {
        int port = -1;
        return parse_i2s_port(value, &port) &&
            binding_store(bindings, binding_count,
                          SOLAR_OS_EXPANSION_BINDING_I2S_PORT,
                          "", "", port, -1);
    }
    if (strcmp(key, "addr") == 0) {
        int address = 0;
        return parse_int_arg(value, 0x03, 0x77, &address) &&
            binding_store(bindings, binding_count, SOLAR_OS_EXPANSION_BINDING_I2C_ADDRESS, "", "", address, -1);
    }
    if (strcmp(key, "alt_addr") == 0) {
        int address = 0;
        return parse_int_arg(value, 0x03, 0x77, &address) &&
            binding_store(bindings, binding_count, SOLAR_OS_EXPANSION_BINDING_I2C_ADDRESS,
                          "alt_addr", "", address, -1);
    }
    solar_os_gpio_line_ref_t line;
    if (solar_os_gpio_line_parse(value, &line) &&
        ((solar_os_gpio_line_is_native(&line) && strcmp(key, "power") == 0) ||
         (!solar_os_gpio_line_is_native(&line) &&
          solar_os_gpio_controller_find(line.controller, NULL)))) {
        return binding_store(bindings,
                             binding_count,
                             SOLAR_OS_EXPANSION_BINDING_GPIO_LINE,
                             key,
                             line.controller,
                             line.line,
                             -1);
    }
    if ((strcmp(key, "x") == 0 || strcmp(key, "y") == 0)) {
        solar_os_stream_info_t info;
        return solar_os_stream_get_info(value, &info) == ESP_OK &&
            info.type == SOLAR_OS_STREAM_TYPE_SCALAR &&
            binding_store(bindings,
                          binding_count,
                          SOLAR_OS_EXPANSION_BINDING_SCALAR_STREAM,
                          key,
                          value,
                          -1,
                          -1);
    }
    if (strcmp(key, "count") == 0) {
        int count = 0;
        return parse_int_arg(value, 1, 4096, &count) &&
            binding_store(bindings,
                          binding_count,
                          SOLAR_OS_EXPANSION_BINDING_PARAMETER,
                          "count",
                          "",
                          count,
                          -1);
    }
    if (strcmp(key, "output") == 0 || strcmp(key, "direction") == 0) {
        int parameter = 0;
        return parse_int_arg(value, 0, UINT16_MAX, &parameter) &&
            binding_store(bindings,
                          binding_count,
                          SOLAR_OS_EXPANSION_BINDING_PARAMETER,
                          key,
                          "",
                          parameter,
                          -1);
    }
    if (strcmp(key, "active") == 0) {
        int active = 0;
        return parse_int_arg(value, 0, 1, &active) &&
            binding_store(bindings, binding_count,
                          SOLAR_OS_EXPANSION_BINDING_PARAMETER,
                          "active", "", active, -1);
    }
    if (strcmp(key, "min") == 0 || strcmp(key, "center") == 0 ||
        strcmp(key, "max") == 0 || strcmp(key, "deadzone") == 0) {
        int parameter = 0;
        const int minimum = strcmp(key, "deadzone") == 0 ? 0 : -1000000;
        return parse_int_arg(value, minimum, 1000000, &parameter) &&
            binding_store(bindings,
                          binding_count,
                          SOLAR_OS_EXPANSION_BINDING_PARAMETER,
                          key,
                          "",
                          parameter,
                          -1);
    }

    int pin = -1;
    if (!parse_int_arg(value, 0, 63, &pin)) {
        return false;
    }
    if (strncmp(key, "key:", 4) == 0 && key[4] != '\0') {
        uint8_t parsed_key = 0;
        return solar_os_key_parse(key + 4, &parsed_key) &&
            binding_store(bindings,
                          binding_count,
                          SOLAR_OS_EXPANSION_BINDING_GPIO,
                          key + 4,
                          "",
                          pin,
                          -1);
    }
    if (strcmp(key, "cs") == 0 || strcmp(key, "ce") == 0) {
        char spi_target[SOLAR_OS_EXPANSION_TARGET_MAX] = {0};
        for (size_t i = 0; i < *binding_count; i++) {
            if (bindings[i].kind == SOLAR_OS_EXPANSION_BINDING_SPI_BUS) {
                strlcpy(spi_target, bindings[i].target, sizeof(spi_target));
                break;
            }
        }
        return binding_store(bindings,
                             binding_count,
                             SOLAR_OS_EXPANSION_BINDING_SPI_CS,
                             "cs",
                             spi_target,
                             pin,
                             -1);
    }
    if (strcmp(key, "adc") == 0) {
        return binding_store(bindings, binding_count, SOLAR_OS_EXPANSION_BINDING_ADC, "adc", "", pin, -1);
    }
    if (strcmp(key, "pwm") == 0) {
        return binding_store(bindings, binding_count, SOLAR_OS_EXPANSION_BINDING_PWM, "pwm", "", pin, -1);
    }
    if (strcmp(key, "gpio") == 0 ||
        strcmp(key, "bck") == 0 ||
        strcmp(key, "din") == 0 ||
        strcmp(key, "rck") == 0 ||
        strcmp(key, "mclk") == 0 ||
        strcmp(key, "ws") == 0 ||
        strcmp(key, "dout") == 0 ||
        strcmp(key, "pa") == 0 ||
        strcmp(key, "pos") == 0 ||
        strcmp(key, "neg") == 0 ||
        strcmp(key, "amp") == 0 ||
        strcmp(key, "irq") == 0 ||
        strcmp(key, "reset") == 0 ||
        strcmp(key, "rst") == 0 ||
        strcmp(key, "data") == 0 ||
        strcmp(key, "dc") == 0 ||
        strcmp(key, "busy") == 0) {
        const char *role = strcmp(key, "rst") == 0 ? "reset" : key;
        return binding_store(bindings, binding_count, SOLAR_OS_EXPANSION_BINDING_GPIO, role, "", pin, -1);
    }

    return false;
}

static const solar_os_expansion_binding_spec_t *expansion_find_binding_spec(
    const solar_os_expansion_driver_t *driver,
    const char *key)
{
    if (driver == NULL || key == NULL) {
        return NULL;
    }
    for (size_t i = 0U; i < driver->binding_spec_count; i++) {
        if (strcmp(driver->binding_specs[i].key, key) == 0) {
            return &driver->binding_specs[i];
        }
    }
    return NULL;
}

static const char *expansion_spec_binding_role(
    const solar_os_expansion_binding_spec_t *spec)
{
    if (spec->role != NULL) {
        return spec->role;
    }
    switch (spec->kind) {
    case SOLAR_OS_EXPANSION_BINDING_GPIO:
    case SOLAR_OS_EXPANSION_BINDING_GPIO_LINE:
    case SOLAR_OS_EXPANSION_BINDING_ADC:
    case SOLAR_OS_EXPANSION_BINDING_PWM:
    case SOLAR_OS_EXPANSION_BINDING_SPI_CS:
    case SOLAR_OS_EXPANSION_BINDING_BYTE_STREAM:
    case SOLAR_OS_EXPANSION_BINDING_SCALAR_STREAM:
    case SOLAR_OS_EXPANSION_BINDING_DISPLAY_TARGET:
    case SOLAR_OS_EXPANSION_BINDING_PARAMETER:
        return spec->key;
    default:
        return "";
    }
}

static bool expansion_parse_driver_binding_token(
    const solar_os_expansion_driver_t *driver,
    const char *arg,
    solar_os_expansion_binding_t *bindings,
    size_t *binding_count)
{
    if (driver == NULL || arg == NULL || bindings == NULL ||
        binding_count == NULL) {
        return false;
    }
    if (driver->allow_unlisted_bindings) {
        return solar_os_shell_expansion_parse_binding_token(arg,
                                                            bindings,
                                                            binding_count);
    }

    const char *eq = strchr(arg, '=');
    if (eq == NULL) {
        return solar_os_shell_expansion_parse_binding_token(arg,
                                                            bindings,
                                                            binding_count);
    }
    char key[SOLAR_OS_EXPANSION_ROLE_MAX];
    const size_t key_len = (size_t)(eq - arg);
    if (key_len == 0U || key_len >= sizeof(key)) {
        return false;
    }
    memcpy(key, arg, key_len);
    key[key_len] = '\0';
    const solar_os_expansion_binding_spec_t *spec =
        expansion_find_binding_spec(driver, key);
    if (spec == NULL) {
        return false;
    }

    const char *value = eq + 1;
    const char *role = expansion_spec_binding_role(spec);
    int parsed = -1;
    switch (spec->kind) {
    case SOLAR_OS_EXPANSION_BINDING_I2C_BUS:
        return solar_os_expansion_find_i2c_bus(value, NULL, NULL) &&
            binding_store(bindings,
                          binding_count,
                          spec->kind,
                          role,
                          value,
                          -1,
                          -1);
    case SOLAR_OS_EXPANSION_BINDING_SPI_BUS:
        return solar_os_expansion_find_spi_bus(value, NULL, NULL) &&
            binding_store(bindings,
                          binding_count,
                          spec->kind,
                          role,
                          value,
                          -1,
                          -1);
    case SOLAR_OS_EXPANSION_BINDING_UART_PORT: {
        solar_os_expansion_uart_port_t port;
        return solar_os_expansion_find_uart_port(value, &port, NULL) &&
            binding_store(bindings,
                          binding_count,
                          spec->kind,
                          role,
                          value,
                          port.port,
                          -1);
    }
    case SOLAR_OS_EXPANSION_BINDING_PS2_BUS:
        return solar_os_bus_find(value, SOLAR_OS_BUS_PROTOCOL_PS2, NULL) &&
            binding_store(bindings,
                          binding_count,
                          spec->kind,
                          role,
                          value,
                          -1,
                          -1);
    case SOLAR_OS_EXPANSION_BINDING_DISPLAY_TARGET:
        return value[0] && strlen(value) < SOLAR_OS_EXPANSION_TARGET_MAX &&
            binding_store(bindings, binding_count, spec->kind, role, value, -1, -1);
    case SOLAR_OS_EXPANSION_BINDING_BYTE_STREAM:
    case SOLAR_OS_EXPANSION_BINDING_SCALAR_STREAM: {
        solar_os_stream_info_t stream;
        return solar_os_stream_get_info(value, &stream) == ESP_OK &&
            solar_os_expansion_stream_binding_valid(spec->kind, &stream) &&
            binding_store(bindings,
                          binding_count,
                          spec->kind,
                          role,
                          value,
                          -1,
                          -1);
    }
    case SOLAR_OS_EXPANSION_BINDING_I2S_PORT:
        return parse_i2s_port(value, &parsed) &&
            binding_store(bindings,
                          binding_count,
                          spec->kind,
                          role,
                          "",
                          parsed,
                          -1);
    case SOLAR_OS_EXPANSION_BINDING_I2C_ADDRESS:
        return parse_int_arg(value, 0x03, 0x77, &parsed) &&
            binding_store(bindings,
                          binding_count,
                          spec->kind,
                          role,
                          "",
                          parsed,
                          -1);
    case SOLAR_OS_EXPANSION_BINDING_GPIO_LINE: {
        solar_os_gpio_line_ref_t line;
        return solar_os_gpio_line_parse(value, &line) &&
            (solar_os_gpio_line_is_native(&line) ||
             solar_os_gpio_controller_find(line.controller, NULL)) &&
            binding_store(bindings,
                          binding_count,
                          spec->kind,
                          role,
                          line.controller,
                          line.line,
                          -1);
    }
    case SOLAR_OS_EXPANSION_BINDING_GPIO:
    case SOLAR_OS_EXPANSION_BINDING_ADC:
    case SOLAR_OS_EXPANSION_BINDING_PWM:
        return parse_int_arg(value, 0, 63, &parsed) &&
            binding_store(bindings,
                          binding_count,
                          spec->kind,
                          role,
                          "",
                          parsed,
                          -1);
    case SOLAR_OS_EXPANSION_BINDING_SPI_CS: {
        char spi_target[SOLAR_OS_EXPANSION_TARGET_MAX] = {0};
        for (size_t i = 0U; i < *binding_count; i++) {
            if (bindings[i].kind == SOLAR_OS_EXPANSION_BINDING_SPI_BUS) {
                strlcpy(spi_target,
                        bindings[i].target,
                        sizeof(spi_target));
                break;
            }
        }
        return spi_target[0] != '\0' &&
            parse_int_arg(value, 0, 63, &parsed) &&
            binding_store(bindings,
                          binding_count,
                          spec->kind,
                          role,
                          spi_target,
                          parsed,
                          -1);
    }
    case SOLAR_OS_EXPANSION_BINDING_PARAMETER:
        return parse_int_arg(value, INT_MIN, INT_MAX, &parsed) &&
            binding_store(bindings,
                          binding_count,
                          spec->kind,
                          role,
                          "",
                          parsed,
                          -1);
    default:
        return false;
    }
}

static void expansion_print_attach_error(solar_os_shell_io_t *term,
                                         const char *driver,
                                         const solar_os_expansion_binding_t *bindings,
                                         size_t binding_count,
                                         esp_err_t err)
{
    switch (err) {
    case ESP_ERR_NOT_SUPPORTED:
        solar_os_shell_io_writeln(term, "expansion attach: operation not supported");
        break;
    case ESP_ERR_NOT_FOUND:
        for (size_t i = 0U; i < binding_count; i++) {
            if (bindings[i].kind != SOLAR_OS_EXPANSION_BINDING_DISPLAY_TARGET) {
                continue;
            }
            solar_os_display_target_t target;
            const bool found = solar_os_display_find_target(bindings[i].target, &target);
            if (!found || !target.ready) {
                solar_os_shell_io_printf(term,
                                         "expansion attach: display target '%s' %s\n",
                                         bindings[i].target,
                                         found ? "is not ready" : "not found");
                solar_os_shell_io_writeln(term,
                                          "run 'display list' to list display targets");
                return;
            }
        }
        solar_os_shell_io_printf(term,
                                 "expansion attach: required resource not found for '%s'\n",
                                 driver);
        solar_os_shell_io_writeln(term,
                                  "run 'expansion status' to list available resources");
        break;
    case ESP_ERR_INVALID_STATE:
        solar_os_shell_io_writeln(term, "expansion attach: device name or resource already in use");
        break;
    case ESP_ERR_INVALID_ARG:
        solar_os_shell_io_writeln(term, "expansion attach: invalid device name or resource combination");
        break;
    case ESP_ERR_NO_MEM:
        solar_os_shell_io_writeln(
            term,
            "expansion attach: insufficient memory or no free resource or service slots");
        break;
    case ESP_ERR_NOT_ALLOWED:
        solar_os_shell_io_printf(term,
                                 "expansion attach: driver '%s' has reached its instance limit\n",
                                 driver);
        break;
    case ESP_ERR_INVALID_RESPONSE:
        solar_os_shell_io_writeln(term, "expansion attach: device probe failed");
        break;
    default:
        solar_os_shell_io_printf(term, "expansion attach failed: %s\n", solar_os_shell_error_text(err));
        break;
    }
}

static void expansion_print_attach_diagnostics(solar_os_shell_io_t *term, const char *driver)
{
#if SOLAR_OS_PACKAGE_EXPANSION_SDSPI && !SOLAR_OS_BOARD_HAS_SD
    if (driver != NULL && strcmp(driver, "sdspi") == 0) {
        char diagnostics[SOLAR_OS_SDSPI_DIAGNOSTICS_MAX];
        if (solar_os_sdspi_format_last_diagnostics(diagnostics, sizeof(diagnostics)) > 0) {
            solar_os_shell_io_write(term, diagnostics);
        }
    }
#else
    (void)term;
    (void)driver;
#endif
}

static void expansion_cmd_attach_with_bindings(solar_os_shell_io_t *term, int argc,
    char **argv, solar_os_expansion_binding_t *bindings)
{
    size_t binding_count = 0;
    solar_os_expansion_driver_t driver;

    if (argc < 3) {
        solar_os_shell_diag_missing(term, "expansion attach", "driver",
                                    "expansion attach <driver> <name> <resource...>");
        return;
    }
    if (argc == 3) {
        const esp_err_t ret = solar_os_expansion_attach_board_device(argv[2]);
        if (ret == ESP_OK) {
            solar_os_shell_io_printf(term, "attached %s (board)\n", argv[2]);
            return;
        }
        if (ret != ESP_ERR_NOT_FOUND) {
            expansion_print_attach_error(term, argv[2], NULL, 0U, ret);
            return;
        }
    }
    if (!expansion_find_driver(argv[2], &driver)) {
        solar_os_shell_io_printf(term, "expansion attach: unknown driver '%s'\n", argv[2]);
        solar_os_shell_io_writeln(term, "run 'expansion drivers' to list registered drivers");
        return;
    }
    if (!solar_os_expansion_driver_supported(driver.name)) {
        solar_os_shell_io_printf(
            term,
            "expansion attach: driver '%s' is registered but unsupported on this board\n",
            driver.name);
        solar_os_shell_io_writeln(term,
                                  "run 'expansion drivers' to inspect driver support");
        return;
    }
    if (argc < 4) {
        solar_os_shell_io_writeln(term, "expansion attach: missing device name");
        expansion_print_driver_usage(term, &driver);
        return;
    }

    for (int i = 4; i < argc; i++) {
        if (!expansion_parse_driver_binding_token(&driver,
                                                  argv[i],
                                                  bindings,
                                                  &binding_count)) {
            solar_os_shell_io_printf(term, "expansion attach: invalid resource syntax or value '%s'\n", argv[i]);
            expansion_print_driver_usage(term, &driver);
            return;
        }
    }

    solar_os_expansion_binding_validation_t validation;
    const esp_err_t validation_err = solar_os_expansion_validate_bindings(driver.name,
                                                                           bindings,
                                                                           binding_count,
                                                                           &validation);
    if (validation_err != ESP_OK) {
        switch (validation.reason) {
        case SOLAR_OS_EXPANSION_BINDINGS_MISSING:
            expansion_print_missing_bindings(term, &driver, bindings, binding_count);
            break;
        case SOLAR_OS_EXPANSION_BINDINGS_UNEXPECTED:
            solar_os_shell_io_printf(term,
                                     "expansion attach: resource '%s' is not used by %s\n",
                                     validation.key,
                                     driver.name);
            break;
        case SOLAR_OS_EXPANSION_BINDINGS_DUPLICATE:
            solar_os_shell_io_printf(term,
                                     "expansion attach: resource '%s' was specified more than once\n",
                                     validation.key);
            break;
        case SOLAR_OS_EXPANSION_BINDINGS_INVALID_VALUE:
            solar_os_shell_io_printf(term,
                                     "expansion attach: invalid value for '%s'\n",
                                     validation.key);
            break;
        case SOLAR_OS_EXPANSION_BINDINGS_UNAVAILABLE:
            solar_os_shell_io_printf(term,
                                     "expansion attach: resource '%s' is not available on this board\n",
                                     validation.key);
            solar_os_shell_io_writeln(term, "run 'expansion status' to list available resources");
            break;
        case SOLAR_OS_EXPANSION_BINDINGS_VALID:
        default:
            solar_os_shell_io_writeln(term, "expansion attach: invalid resources");
            break;
        }
        expansion_print_driver_usage(term, &driver);
        return;
    }

    const esp_err_t err = solar_os_expansion_attach(argv[2], argv[3], bindings, binding_count);
    expansion_print_attach_diagnostics(term, driver.name);
    if (err != ESP_OK) {
        expansion_print_attach_error(term, driver.name, bindings, binding_count, err);
        return;
    }
    solar_os_shell_io_printf(term, "attached %s using %s\n", argv[3], argv[2]);
}

static void expansion_cmd_attach(solar_os_shell_io_t *term, int argc, char **argv)
{
    /* Driver discovery and connection run below this frame on the 8 KiB main
     * stack when invoked from the display shell. Bindings live until attach
     * returns, including every validation and transport failure path. */
    solar_os_expansion_binding_t *bindings = solar_os_memory_alloc(
        SOLAR_OS_EXPANSION_DEVICE_BINDING_MAX * sizeof(*bindings),
        SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "expansion.attach.bindings");
    if (bindings == NULL) {
        solar_os_shell_diag_esp(term, "expansion attach", ESP_ERR_NO_MEM, NULL, NULL);
        return;
    }
    expansion_cmd_attach_with_bindings(term, argc, argv, bindings);
    solar_os_memory_free(bindings);
}

static void expansion_cmd_detach(solar_os_shell_io_t *term, int argc, char **argv)
{
    if (argc != 3) {
        if (argc < 3) {
            solar_os_shell_diag_missing(term, "expansion detach", "device name",
                                        "expansion detach <name>");
        } else {
            solar_os_shell_diag_unexpected(term, "expansion detach", argv[3],
                                           "expansion detach <name>");
        }
        return;
    }

    const esp_err_t err = solar_os_expansion_detach(argv[2]);
    if (err == ESP_OK) {
        solar_os_shell_io_printf(term, "detached %s\n", argv[2]);
    } else if (err == ESP_ERR_NOT_FOUND) {
        solar_os_shell_io_printf(term, "expansion detach: %s not found\n", argv[2]);
    } else if (err == ESP_ERR_INVALID_STATE) {
        solar_os_shell_io_printf(term, "expansion detach: %s is busy\n", argv[2]);
    } else {
        solar_os_shell_io_printf(term, "expansion detach failed: %s\n", solar_os_shell_error_text(err));
    }
}

static bool parse_spi_host(const char *text, int *host)
{
    if (text == NULL || host == NULL) {
        return false;
    }
    if (strcmp(text, "spi2") == 0) {
        *host = SPI2_HOST;
        return true;
    }
    if (strcmp(text, "spi3") == 0) {
        *host = SPI3_HOST;
        return true;
    }
    return false;
}

static void expansion_print_bus_error(solar_os_shell_io_t *term,
                                      const char *operation,
                                      esp_err_t err)
{
    switch (err) {
    case ESP_ERR_NOT_SUPPORTED:
        solar_os_shell_io_printf(term, "expansion bus %s: protocol is not runtime-routable yet\n", operation);
        break;
    case ESP_ERR_NOT_FOUND:
        solar_os_shell_io_printf(term, "expansion bus %s: bus not found\n", operation);
        break;
    case ESP_ERR_NOT_ALLOWED:
        solar_os_shell_io_printf(term,
                                 "expansion bus %s: bus is board-defined or uses fixed pins\n",
                                 operation);
        break;
    case ESP_ERR_INVALID_STATE:
        solar_os_shell_io_printf(term, "expansion bus %s: name, controller, host, or pin is already in use\n", operation);
        break;
    case ESP_ERR_INVALID_ARG:
        solar_os_shell_io_printf(term, "expansion bus %s: invalid port, host, or expansion pin assignment\n", operation);
        break;
    case ESP_ERR_NO_MEM:
        solar_os_shell_io_printf(term, "expansion bus %s: no free bus or resource slots\n", operation);
        break;
    default:
        solar_os_shell_io_printf(term,
                                 "expansion bus %s failed: %s\n",
                                 operation,
                                 solar_os_shell_error_text(err));
        break;
    }
}

static bool expansion_print_resource_conflict(solar_os_shell_io_t *term,
                                              const char *operation,
                                              solar_os_resource_kind_t kind,
                                              int primary,
                                              const char *resource)
{
    solar_os_resource_claim_t claim;
    if (!solar_os_resource_find_claim(kind, primary, -1, &claim)) {
        return false;
    }
    solar_os_shell_io_printf(term,
                             "expansion bus %s: %s is in use by %s\n",
                             operation,
                             resource,
                             claim.owner);
    return true;
}

static bool expansion_print_gpio_conflict(solar_os_shell_io_t *term,
                                          const char *operation,
                                          int pin)
{
    char resource[12];
    (void)snprintf(resource, sizeof(resource), "GPIO%d", pin);
    return expansion_print_resource_conflict(term,
                                             operation,
                                             SOLAR_OS_RESOURCE_GPIO_PIN,
                                             pin,
                                             resource);
}

static bool expansion_print_bus_resource_conflict(solar_os_shell_io_t *term,
                                                  const char *operation,
                                                  solar_os_bus_protocol_t protocol,
                                                  const solar_os_bus_config_t *config)
{
    char endpoint[12];
    switch (protocol) {
    case SOLAR_OS_BUS_PROTOCOL_I2C:
        (void)snprintf(endpoint, sizeof(endpoint), "i2c%d", config->i2c.port);
        if (expansion_print_resource_conflict(term,
                                              operation,
                                              SOLAR_OS_RESOURCE_I2C_PORT,
                                              config->i2c.port,
                                              endpoint) ||
            expansion_print_gpio_conflict(term, operation, config->i2c.sda_pin) ||
            expansion_print_gpio_conflict(term, operation, config->i2c.scl_pin)) {
            return true;
        }
        break;
    case SOLAR_OS_BUS_PROTOCOL_SPI:
        strlcpy(endpoint,
                spi_host_name(config->spi.host),
                sizeof(endpoint));
        if (expansion_print_resource_conflict(term,
                                              operation,
                                              SOLAR_OS_RESOURCE_SPI_HOST,
                                              config->spi.host,
                                              endpoint) ||
            expansion_print_gpio_conflict(term, operation, config->spi.sclk_pin) ||
            expansion_print_gpio_conflict(term, operation, config->spi.mosi_pin) ||
            (config->spi.miso_pin >= 0 &&
             expansion_print_gpio_conflict(term, operation, config->spi.miso_pin))) {
            return true;
        }
        for (size_t i = 0; i < config->spi.cs_count; i++) {
            if (expansion_print_gpio_conflict(term, operation, config->spi.cs[i].pin)) {
                return true;
            }
        }
        break;
    case SOLAR_OS_BUS_PROTOCOL_UART:
        (void)snprintf(endpoint, sizeof(endpoint), "uart%d", config->uart.port);
        if (expansion_print_resource_conflict(term,
                                              operation,
                                              SOLAR_OS_RESOURCE_UART_PORT,
                                              config->uart.port,
                                              endpoint) ||
            expansion_print_gpio_conflict(term, operation, config->uart.tx_pin) ||
            expansion_print_gpio_conflict(term, operation, config->uart.rx_pin)) {
            return true;
        }
        break;
    case SOLAR_OS_BUS_PROTOCOL_MIDI:
        if (expansion_print_gpio_conflict(term, operation, config->uart.tx_pin) ||
            expansion_print_gpio_conflict(term, operation, config->uart.rx_pin)) {
            return true;
        }
        break;
    case SOLAR_OS_BUS_PROTOCOL_ONEWIRE:
        if (expansion_print_gpio_conflict(term, operation, config->onewire.pin)) {
            return true;
        }
        break;
    case SOLAR_OS_BUS_PROTOCOL_PS2:
        if (expansion_print_gpio_conflict(term, operation, config->ps2.clock_pin) ||
            expansion_print_gpio_conflict(term, operation, config->ps2.data_pin)) {
            return true;
        }
        break;
    default:
        break;
    }
    return false;
}

static void expansion_print_bus_create_error(solar_os_shell_io_t *term,
                                             const solar_os_bus_definition_t *definition,
                                             esp_err_t err)
{
    if (err != ESP_ERR_INVALID_STATE || definition == NULL) {
        expansion_print_bus_error(term, "create", err);
        return;
    }

    for (size_t i = 0; i < solar_os_bus_count(); i++) {
        solar_os_bus_info_t info;
        if (solar_os_bus_get(i, &info) && strcmp(info.name, definition->name) == 0) {
            solar_os_shell_io_printf(term,
                                     "expansion bus create: bus name %s already exists\n",
                                     definition->name);
            return;
        }
    }
    if (expansion_print_bus_resource_conflict(term,
                                              "create",
                                              definition->protocol,
                                              &definition->config)) {
        return;
    }
    expansion_print_bus_error(term, "create", err);
}

static void expansion_print_bus_attach_error(solar_os_shell_io_t *term,
                                             const char *name,
                                             esp_err_t err)
{
    solar_os_bus_info_t info;
    if (err == ESP_ERR_INVALID_STATE &&
        solar_os_bus_find(name, SOLAR_OS_BUS_PROTOCOL_I2C, &info) == false &&
        solar_os_bus_find(name, SOLAR_OS_BUS_PROTOCOL_SPI, &info) == false &&
        solar_os_bus_find(name, SOLAR_OS_BUS_PROTOCOL_UART, &info) == false &&
        solar_os_bus_find(name, SOLAR_OS_BUS_PROTOCOL_MIDI, &info) == false &&
        solar_os_bus_find(name, SOLAR_OS_BUS_PROTOCOL_ONEWIRE, &info) == false &&
        solar_os_bus_find(name, SOLAR_OS_BUS_PROTOCOL_PS2, &info) == false) {
        expansion_print_bus_error(term, "attach", err);
        return;
    }
    if (err == ESP_ERR_INVALID_STATE &&
        expansion_print_bus_resource_conflict(term,
                                              "attach",
                                              info.protocol,
                                              &info.config)) {
        return;
    }
    expansion_print_bus_error(term, "attach", err);
}

static void expansion_cmd_bus_create_i2c(solar_os_shell_io_t *term,
                                         int argc,
                                         char **argv)
{
    if (argc < 8) {
        solar_os_shell_diag_problem(
            term, "expansion bus create i2c",
            "not enough arguments; port, sda, and scl options are required",
            "expansion bus create i2c <name> port=<i2c0|i2c1> sda=<gpio> scl=<gpio> [speed=<hz>]",
            NULL);
        return;
    }

    solar_os_bus_definition_t definition = {
        .name = argv[4],
        .protocol = SOLAR_OS_BUS_PROTOCOL_I2C,
        .origin = SOLAR_OS_BUS_ORIGIN_RUNTIME,
        .sharing = SOLAR_OS_BUS_SHARED,
        .config.i2c = {
            .port = -1,
            .sda_pin = -1,
            .scl_pin = -1,
            .speed_hz = SOLAR_OS_BUS_I2C_DEFAULT_SPEED_HZ,
        },
    };

    for (int i = 5; i < argc; i++) {
        const char *eq = strchr(argv[i], '=');
        if (eq == NULL || eq == argv[i] || eq[1] == '\0') {
            solar_os_shell_diag_invalid(term, "expansion bus create i2c", "option", argv[i],
                                        "key=value", NULL, false);
            return;
        }
        const size_t key_len = (size_t)(eq - argv[i]);
        const char *value = eq + 1;
        int parsed = -1;

        if (key_len == 4 && strncmp(argv[i], "port", key_len) == 0) {
            if (!parse_i2c_port(value, &definition.config.i2c.port)) {
                expansion_print_bus_error(term, "create", ESP_ERR_INVALID_ARG);
                return;
            }
        } else if (key_len == 3 && strncmp(argv[i], "sda", key_len) == 0) {
            if (!parse_int_arg(value, 0, 63, &definition.config.i2c.sda_pin)) {
                expansion_print_bus_error(term, "create", ESP_ERR_INVALID_ARG);
                return;
            }
        } else if (key_len == 3 && strncmp(argv[i], "scl", key_len) == 0) {
            if (!parse_int_arg(value, 0, 63, &definition.config.i2c.scl_pin)) {
                expansion_print_bus_error(term, "create", ESP_ERR_INVALID_ARG);
                return;
            }
        } else if (key_len == 5 && strncmp(argv[i], "speed", key_len) == 0) {
            if (!parse_int_arg(value, 1, 1000000, &parsed)) {
                expansion_print_bus_error(term, "create", ESP_ERR_INVALID_ARG);
                return;
            }
            definition.config.i2c.speed_hz = (uint32_t)parsed;
        } else {
            solar_os_shell_diag_unknown(term, "expansion bus create i2c", "option", argv[i],
                                        NULL, NULL);
            return;
        }
    }

    const esp_err_t err = solar_os_bus_register(&definition);
    if (err != ESP_OK) {
        expansion_print_bus_create_error(term, &definition, err);
        return;
    }
    solar_os_shell_io_printf(term,
                             "created I2C bus %s on i2c%d (idle until first transfer)\n",
                             definition.name,
                             definition.config.i2c.port);
}

static void expansion_cmd_bus_create_onewire(solar_os_shell_io_t *term,
                                             int argc,
                                             char **argv)
{
    if (argc != 6) {
        if (argc < 5) {
            solar_os_shell_diag_missing(term, "expansion bus create onewire", "<name>",
                                        "expansion bus create onewire <name> pin=<gpio>");
        } else if (argc < 6) {
            solar_os_shell_diag_missing(term, "expansion bus create onewire", "pin=<gpio>",
                                        "expansion bus create onewire <name> pin=<gpio>");
        } else {
            solar_os_shell_diag_unexpected(term, "expansion bus create onewire", argv[6],
                                           "expansion bus create onewire <name> pin=<gpio>");
        }
        return;
    }

    solar_os_bus_definition_t definition = {
        .name = argv[4],
        .protocol = SOLAR_OS_BUS_PROTOCOL_ONEWIRE,
        .origin = SOLAR_OS_BUS_ORIGIN_RUNTIME,
        .sharing = SOLAR_OS_BUS_EXCLUSIVE,
        .config.onewire = {
            .pin = -1,
        },
    };
    const char *eq = strchr(argv[5], '=');
    if (eq == NULL || (size_t)(eq - argv[5]) != 3 ||
        strncmp(argv[5], "pin", 3) != 0 ||
        !parse_int_arg(eq + 1, 0, 63, &definition.config.onewire.pin)) {
        expansion_print_bus_error(term, "create", ESP_ERR_INVALID_ARG);
        return;
    }

    const esp_err_t err = solar_os_bus_register(&definition);
    if (err != ESP_OK) {
        expansion_print_bus_create_error(term, &definition, err);
        return;
    }
    solar_os_shell_io_printf(term,
                             "created 1-Wire bus %s on GPIO%d\n",
                             definition.name,
                             definition.config.onewire.pin);
}

#if SOLAR_OS_PACKAGE_SERVICE_PS2
static void expansion_cmd_bus_create_ps2(solar_os_shell_io_t *term,
                                         int argc,
                                         char **argv)
{
    if (argc < 7) {
        solar_os_shell_diag_problem(
            term,
            "expansion bus create ps2",
            "clock and data options are required",
            "expansion bus create ps2 <name> clock=<gpio> data=<gpio>",
            NULL);
        return;
    }

    solar_os_bus_definition_t definition = {
        .name = argv[4],
        .protocol = SOLAR_OS_BUS_PROTOCOL_PS2,
        .origin = SOLAR_OS_BUS_ORIGIN_RUNTIME,
        .sharing = SOLAR_OS_BUS_EXCLUSIVE,
        .config.ps2 = {
            .clock_pin = -1,
            .data_pin = -1,
        },
    };
    for (int i = 5; i < argc; i++) {
        const char *eq = strchr(argv[i], '=');
        if (eq == NULL || eq == argv[i] || eq[1] == '\0') {
            solar_os_shell_diag_invalid(term,
                                        "expansion bus create ps2",
                                        "option",
                                        argv[i],
                                        "key=value",
                                        NULL,
                                        false);
            return;
        }
        const size_t key_len = (size_t)(eq - argv[i]);
        const char *value = eq + 1;
        int *pin = NULL;
        if ((key_len == 5 && strncmp(argv[i], "clock", key_len) == 0) ||
            (key_len == 3 && strncmp(argv[i], "clk", key_len) == 0)) {
            pin = &definition.config.ps2.clock_pin;
        } else if (key_len == 4 && strncmp(argv[i], "data", key_len) == 0) {
            pin = &definition.config.ps2.data_pin;
        } else {
            solar_os_shell_diag_unknown(term,
                                        "expansion bus create ps2",
                                        "option",
                                        argv[i],
                                        NULL,
                                        NULL);
            return;
        }
        if (!parse_int_arg(value, 0, 63, pin)) {
            expansion_print_bus_error(term, "create", ESP_ERR_INVALID_ARG);
            return;
        }
    }

    const esp_err_t err = solar_os_bus_register(&definition);
    if (err != ESP_OK) {
        expansion_print_bus_create_error(term, &definition, err);
        return;
    }
    solar_os_shell_io_printf(term,
                             "created PS/2 bus %s on CLOCK GPIO%d DATA GPIO%d\n",
                             definition.name,
                             definition.config.ps2.clock_pin,
                             definition.config.ps2.data_pin);
}
#endif

#if SOLAR_OS_PACKAGE_SERVICE_UART
static void expansion_cmd_bus_create_uart(solar_os_shell_io_t *term,
                                          int argc,
                                          char **argv)
{
    if (argc < 8) {
        solar_os_shell_diag_problem(
            term, "expansion bus create uart",
            "not enough arguments; port, tx, and rx options are required",
            "expansion bus create uart <name> port=<uart1|uart2> tx=<gpio> rx=<gpio> [baud=<rate>]",
            NULL);
        return;
    }

    solar_os_bus_definition_t definition = {
        .name = argv[4],
        .protocol = SOLAR_OS_BUS_PROTOCOL_UART,
        .origin = SOLAR_OS_BUS_ORIGIN_RUNTIME,
        .sharing = SOLAR_OS_BUS_EXCLUSIVE,
        .config.uart = {
            .port = -1,
            .tx_pin = -1,
            .rx_pin = -1,
            .baud_rate = SOLAR_OS_BUS_UART_DEFAULT_BAUD_RATE,
        },
    };

    for (int i = 5; i < argc; i++) {
        const char *eq = strchr(argv[i], '=');
        if (eq == NULL || eq == argv[i] || eq[1] == '\0') {
            solar_os_shell_diag_invalid(term, "expansion bus create uart", "option", argv[i],
                                        "key=value", NULL, false);
            return;
        }
        const size_t key_len = (size_t)(eq - argv[i]);
        const char *value = eq + 1;
        int parsed = -1;

        if (key_len == 4 && strncmp(argv[i], "port", key_len) == 0) {
            if (!parse_uart_port(value, &definition.config.uart.port)) {
                expansion_print_bus_error(term, "create", ESP_ERR_INVALID_ARG);
                return;
            }
        } else if (key_len == 2 && strncmp(argv[i], "tx", key_len) == 0) {
            if (!parse_int_arg(value, 0, 63, &definition.config.uart.tx_pin)) {
                expansion_print_bus_error(term, "create", ESP_ERR_INVALID_ARG);
                return;
            }
        } else if (key_len == 2 && strncmp(argv[i], "rx", key_len) == 0) {
            if (!parse_int_arg(value, 0, 63, &definition.config.uart.rx_pin)) {
                expansion_print_bus_error(term, "create", ESP_ERR_INVALID_ARG);
                return;
            }
        } else if (key_len == 4 && strncmp(argv[i], "baud", key_len) == 0) {
            if (!parse_int_arg(value,
                               SOLAR_OS_BUS_UART_MIN_BAUD_RATE,
                               SOLAR_OS_BUS_UART_MAX_BAUD_RATE,
                               &parsed)) {
                expansion_print_bus_error(term, "create", ESP_ERR_INVALID_ARG);
                return;
            }
            definition.config.uart.baud_rate = (uint32_t)parsed;
        } else {
            solar_os_shell_diag_unknown(term, "expansion bus create uart", "option", argv[i],
                                        NULL, NULL);
            return;
        }
    }

    const esp_err_t err = solar_os_bus_register(&definition);
    if (err != ESP_OK) {
        expansion_print_bus_create_error(term, &definition, err);
        return;
    }
    solar_os_shell_io_printf(term,
                             "created UART bus %s on uart%d (idle until first use)\n",
                             definition.name,
                             definition.config.uart.port);
}

static void expansion_cmd_bus_create_midi(solar_os_shell_io_t *term,
                                          int argc,
                                          char **argv)
{
    if (argc < 7) {
        solar_os_shell_diag_problem(
            term, "expansion bus create midi",
            "tx and rx options are required",
            "expansion bus create midi <name> tx=<gpio> rx=<gpio> [baud=<rate>]",
            NULL);
        return;
    }

    solar_os_bus_definition_t definition = {
        .name = argv[4],
        .protocol = SOLAR_OS_BUS_PROTOCOL_MIDI,
        .origin = SOLAR_OS_BUS_ORIGIN_RUNTIME,
        .sharing = SOLAR_OS_BUS_EXCLUSIVE,
        .config.uart = {
            .port = -1,
            .tx_pin = -1,
            .rx_pin = -1,
            .baud_rate = SOLAR_OS_BUS_MIDI_DEFAULT_BAUD_RATE,
        },
    };

    for (int i = 5; i < argc; i++) {
        const char *eq = strchr(argv[i], '=');
        if (eq == NULL || eq == argv[i] || eq[1] == '\0') {
            solar_os_shell_diag_invalid(term, "expansion bus create midi", "option", argv[i],
                                        "key=value", NULL, false);
            return;
        }
        const size_t key_len = (size_t)(eq - argv[i]);
        const char *value = eq + 1;
        int parsed = -1;
        if (key_len == 2 && strncmp(argv[i], "tx", key_len) == 0) {
            if (!parse_int_arg(value, 0, 63, &definition.config.uart.tx_pin)) {
                expansion_print_bus_error(term, "create", ESP_ERR_INVALID_ARG);
                return;
            }
        } else if (key_len == 2 && strncmp(argv[i], "rx", key_len) == 0) {
            if (!parse_int_arg(value, 0, 63, &definition.config.uart.rx_pin)) {
                expansion_print_bus_error(term, "create", ESP_ERR_INVALID_ARG);
                return;
            }
        } else if (key_len == 4 && strncmp(argv[i], "baud", key_len) == 0) {
            if (!parse_int_arg(value,
                               SOLAR_OS_BUS_UART_MIN_BAUD_RATE,
                               SOLAR_OS_BUS_UART_MAX_BAUD_RATE,
                               &parsed)) {
                expansion_print_bus_error(term, "create", ESP_ERR_INVALID_ARG);
                return;
            }
            definition.config.uart.baud_rate = (uint32_t)parsed;
        } else {
            solar_os_shell_diag_unknown(term, "expansion bus create midi", "option", argv[i],
                                        NULL, NULL);
            return;
        }
    }

    const esp_err_t err = solar_os_bus_register(&definition);
    if (err != ESP_OK) {
        expansion_print_bus_create_error(term, &definition, err);
        return;
    }
    solar_os_bus_info_t info;
    if (!solar_os_bus_find(definition.name, SOLAR_OS_BUS_PROTOCOL_MIDI, &info)) {
        expansion_print_bus_error(term, "create", ESP_ERR_NOT_FOUND);
        return;
    }
    solar_os_shell_io_printf(term,
                             "created MIDI bus %s on TX GPIO%d RX GPIO%d (backend uart%d)\n",
                             info.name,
                             info.config.uart.tx_pin,
                             info.config.uart.rx_pin,
                             info.config.uart.port);
}
#endif

static void expansion_cmd_bus_create_spi(solar_os_shell_io_t *term,
                                         int argc,
                                         char **argv)
{
    if (argc < 6) {
        solar_os_shell_diag_problem(
            term, "expansion bus create spi", "missing bus name or SPI options",
            "expansion bus create spi <name> host=<spi2|spi3> sclk=<gpio> mosi=<gpio> [miso=<gpio|none>] cs=<gpio> ...",
            NULL);
        return;
    }

    solar_os_bus_definition_t definition = {
        .name = argv[4],
        .protocol = SOLAR_OS_BUS_PROTOCOL_SPI,
        .origin = SOLAR_OS_BUS_ORIGIN_RUNTIME,
        .sharing = SOLAR_OS_BUS_SHARED,
        .config.spi = {
            .host = -1,
            .sclk_pin = -1,
            .miso_pin = -1,
            .mosi_pin = -1,
            .max_transfer_size = 4096,
        },
    };

    for (int i = 5; i < argc; i++) {
        const char *eq = strchr(argv[i], '=');
        if (eq == NULL || eq == argv[i] || eq[1] == '\0') {
            solar_os_shell_diag_invalid(term, "expansion bus create spi", "option", argv[i],
                                        "key=value", NULL, false);
            return;
        }
        const size_t key_len = (size_t)(eq - argv[i]);
        const char *value = eq + 1;
        int parsed = -1;

        if (key_len == 4 && strncmp(argv[i], "host", key_len) == 0) {
            if (!parse_spi_host(value, &definition.config.spi.host)) {
                expansion_print_bus_error(term, "create", ESP_ERR_INVALID_ARG);
                return;
            }
        } else if (key_len == 4 && strncmp(argv[i], "sclk", key_len) == 0) {
            if (!parse_int_arg(value, 0, 63, &definition.config.spi.sclk_pin)) {
                expansion_print_bus_error(term, "create", ESP_ERR_INVALID_ARG);
                return;
            }
        } else if (key_len == 4 && strncmp(argv[i], "mosi", key_len) == 0) {
            if (!parse_int_arg(value, 0, 63, &definition.config.spi.mosi_pin)) {
                expansion_print_bus_error(term, "create", ESP_ERR_INVALID_ARG);
                return;
            }
        } else if (key_len == 4 && strncmp(argv[i], "miso", key_len) == 0) {
            if (strcmp(value, "none") != 0 &&
                !parse_int_arg(value, 0, 63, &definition.config.spi.miso_pin)) {
                expansion_print_bus_error(term, "create", ESP_ERR_INVALID_ARG);
                return;
            }
        } else if (key_len == 2 && strncmp(argv[i], "cs", key_len) == 0) {
            if (definition.config.spi.cs_count >= SOLAR_OS_BUS_SPI_CS_MAX ||
                !parse_int_arg(value, 0, 63, &parsed)) {
                expansion_print_bus_error(term, "create", ESP_ERR_INVALID_ARG);
                return;
            }
            solar_os_bus_pin_t *cs =
                &definition.config.spi.cs[definition.config.spi.cs_count++];
            cs->pin = parsed;
            (void)snprintf(cs->name, sizeof(cs->name), "gpio%d", parsed);
        } else if (key_len == 3 && strncmp(argv[i], "max", key_len) == 0) {
            if (!parse_int_arg(value, 1, 65536, &parsed)) {
                expansion_print_bus_error(term, "create", ESP_ERR_INVALID_ARG);
                return;
            }
            definition.config.spi.max_transfer_size = (uint32_t)parsed;
        } else {
            solar_os_shell_diag_unknown(term, "expansion bus create spi", "option", argv[i],
                                        NULL, NULL);
            return;
        }
    }

    const esp_err_t err = solar_os_bus_register(&definition);
    if (err != ESP_OK) {
        expansion_print_bus_create_error(term, &definition, err);
        return;
    }
    solar_os_shell_io_printf(term,
                             "created SPI bus %s on %s (idle until first device attaches)\n",
                             definition.name,
                             spi_host_name(definition.config.spi.host));
}

/* Byte-level I2C probe for bring-up: an arbitrary bare write (STOP-terminated)
 * and/or a bare read without a register write, hex-dumped. Matches command
 * shapes like Hynitron's 16-bit-register protocols that register-addressed
 * helpers cannot express. */
static size_t expansion_hex_bytes(const char *text, uint8_t *out, size_t max)
{
    size_t count = 0;
    while (text[0] != '\0' && count < max) {
        if (text[0] == ',' || text[0] == ' ') {
            text++;
            continue;
        }
        char pair[3] = {text[0], text[1], '\0'};
        if (text[1] == '\0') return 0;
        char *end = NULL;
        const long value = strtol(pair, &end, 16);
        if (end != pair + 2 || value < 0 || value > 0xff) return 0;
        out[count++] = (uint8_t)value;
        text += 2;
    }
    return text[0] == '\0' ? count : 0;
}

static void expansion_print_hex(solar_os_shell_io_t *term, const uint8_t *data, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        solar_os_shell_io_printf(term, "%s%02x", i > 0 && i % 16 == 0 ? "\n" : " ", data[i]);
    }
    solar_os_shell_io_writeln(term, "");
}

static void expansion_cmd_bus_xfer(solar_os_shell_io_t *term, int argc, char **argv)
{
    if (argc < 5) {
        solar_os_shell_diag_missing(term, "expansion bus xfer", argc < 4 ? "<i2c-bus>" : "<addr>",
                                    "expansion bus xfer <i2c-bus> <addr> [w <hex>] [d <ms>] [r <count>] ...");
        return;
    }
    const char *bus = argv[3];
    char *end = NULL;
    const long address = strtol(argv[4], &end, 0);
    if (end == argv[4] || *end != '\0' || address < 0x08 || address > 0x77) {
        solar_os_shell_diag_unexpected(term, "expansion bus xfer", argv[4],
                                       "address 0x08..0x77");
        return;
    }
    const uint8_t addr = (uint8_t)address;
    /* Segments run in command order, so a whole timing-sensitive chip
     * sequence (writes, delays, reads) replays inside one shell command. */
    uint8_t write_buffer[64];
    uint8_t read_buffer[256];
    size_t read_total = 0;
    bool did_any = false;
    for (int i = 5; i < argc; i++) {
        if (strcmp(argv[i], "w") == 0 && i + 1 < argc) {
            const size_t write_len = expansion_hex_bytes(argv[i + 1], write_buffer, sizeof(write_buffer));
            if (write_len == 0) {
                solar_os_shell_diag_unexpected(term, "expansion bus xfer", argv[i + 1],
                                               "w <hex bytes>");
                return;
            }
            const esp_err_t err = solar_os_bus_i2c_transmit(bus, addr, write_buffer, write_len);
            if (err != ESP_OK) {
                solar_os_shell_io_printf(term, "write failed: %s\n", esp_err_to_name(err));
                return;
            }
            did_any = true;
            i++;
        } else if (strcmp(argv[i], "d") == 0 && i + 1 < argc) {
            const long delay_ms = strtol(argv[i + 1], &end, 0);
            if (end == argv[i + 1] || *end != '\0' || delay_ms < 0 || delay_ms > 10000) {
                solar_os_shell_diag_unexpected(term, "expansion bus xfer", argv[i + 1],
                                               "d <0..10000>");
                return;
            }
            if (delay_ms > 0) vTaskDelay(pdMS_TO_TICKS((uint32_t)delay_ms));
            i++;
        } else if (strcmp(argv[i], "r") == 0 && i + 1 < argc) {
            const long read_len = strtol(argv[i + 1], &end, 0);
            if (end == argv[i + 1] || *end != '\0' || read_len < 1 || read_len > 256 ||
                read_total + (size_t)read_len > sizeof(read_buffer)) {
                solar_os_shell_diag_unexpected(term, "expansion bus xfer", argv[i + 1],
                                               "r <1..256>");
                return;
            }
            const esp_err_t err = solar_os_bus_i2c_receive(bus, addr,
                                                           read_buffer + read_total,
                                                           (size_t)read_len);
            if (err != ESP_OK) {
                solar_os_shell_io_printf(term, "read failed: %s\n", esp_err_to_name(err));
                return;
            }
            read_total += (size_t)read_len;
            did_any = true;
            i++;
        } else {
            solar_os_shell_diag_unexpected(term, "expansion bus xfer", argv[i],
                                           "[w <hex>] [d <ms>] [r <count>]");
            return;
        }
    }
    if (did_any && read_total > 0) {
        expansion_print_hex(term, read_buffer, read_total);
    } else if (!did_any) {
        const esp_err_t err = solar_os_bus_i2c_probe(bus, addr);
        solar_os_shell_io_printf(term, "probe: %s\n", esp_err_to_name(err));
    }
}

static void expansion_cmd_bus(solar_os_shell_io_t *term, int argc, char **argv)
{
    if (argc >= 3 && strcmp(argv[2], "create") == 0) {
        if (argc < 4) {
            solar_os_shell_diag_missing(term, "expansion bus create", "<protocol>",
                                        "expansion bus create <i2c|midi|onewire|ps2|spi|uart> ...");
            return;
        }
        if (argc < 5) {
            solar_os_shell_diag_missing(term, "expansion bus create", "<name>",
                                        "expansion bus create <protocol> <name> <options...>");
            return;
        }
        if (strcmp(argv[3], "i2c") == 0) {
            expansion_cmd_bus_create_i2c(term, argc, argv);
            return;
        }
        if (strcmp(argv[3], "onewire") == 0) {
            expansion_cmd_bus_create_onewire(term, argc, argv);
            return;
        }
#if SOLAR_OS_PACKAGE_SERVICE_PS2
        if (strcmp(argv[3], "ps2") == 0) {
            expansion_cmd_bus_create_ps2(term, argc, argv);
            return;
        }
#endif
        if (strcmp(argv[3], "spi") == 0) {
            expansion_cmd_bus_create_spi(term, argc, argv);
            return;
        }
#if SOLAR_OS_PACKAGE_SERVICE_UART
        if (strcmp(argv[3], "midi") == 0) {
            expansion_cmd_bus_create_midi(term, argc, argv);
            return;
        }
        if (strcmp(argv[3], "uart") == 0) {
            expansion_cmd_bus_create_uart(term, argc, argv);
            return;
        }
#endif
        static const char * const protocols[] = {"i2c", "midi", "onewire", "ps2", "spi", "uart"};
        const char *suggestion = solar_os_shell_suggest(
            argv[3], protocols, sizeof(protocols) / sizeof(protocols[0]));
        solar_os_shell_diag_unknown(term, "expansion bus create", "protocol", argv[3],
                                    suggestion,
                                    "expansion bus create <i2c|midi|onewire|ps2|spi|uart> ...");
        return;
    }
    if (argc >= 3 && strcmp(argv[2], "attach") == 0) {
        if (argc != 4) {
            if (argc < 4) {
                solar_os_shell_diag_missing(term, "expansion bus attach", "<name>",
                                            "expansion bus attach <name>");
            } else {
                solar_os_shell_diag_unexpected(term, "expansion bus attach", argv[4],
                                               "expansion bus attach <name>");
            }
            return;
        }
        const esp_err_t err = solar_os_bus_attach(argv[3]);
        if (err != ESP_OK) {
            expansion_print_bus_attach_error(term, argv[3], err);
            return;
        }
        solar_os_shell_io_printf(term, "attached bus %s\n", argv[3]);
        return;
    }
    if (argc >= 3 && strcmp(argv[2], "xfer") == 0) {
        expansion_cmd_bus_xfer(term, argc, argv);
        return;
    }
    if (argc >= 3 && strcmp(argv[2], "detach") == 0) {
        if (argc != 4) {
            if (argc < 4) {
                solar_os_shell_diag_missing(term, "expansion bus detach", "<name>",
                                            "expansion bus detach <name>");
            } else {
                solar_os_shell_diag_unexpected(term, "expansion bus detach", argv[4],
                                               "expansion bus detach <name>");
            }
            return;
        }
        const esp_err_t err = solar_os_bus_detach(argv[3]);
        if (err != ESP_OK) {
            expansion_print_bus_error(term, "detach", err);
            return;
        }
        solar_os_shell_io_printf(term, "detached bus %s\n", argv[3]);
        return;
    }
    if (argc >= 3 && strcmp(argv[2], "remove") == 0) {
        if (argc != 4) {
            if (argc < 4) {
                solar_os_shell_diag_missing(term, "expansion bus remove", "<name>",
                                            "expansion bus remove <name>");
            } else {
                solar_os_shell_diag_unexpected(term, "expansion bus remove", argv[4],
                                               "expansion bus remove <name>");
            }
            return;
        }
        const esp_err_t err = solar_os_bus_unregister(argv[3]);
        if (err != ESP_OK) {
            expansion_print_bus_error(term, "remove", err);
            return;
        }
        solar_os_shell_io_printf(term, "removed bus %s\n", argv[3]);
        return;
    }
    if (argc < 3) {
        solar_os_shell_diag_missing(term, "expansion bus", "subcommand",
                                    "expansion bus <create|attach|detach|remove|xfer> ...");
    } else {
        const char *suggestion = solar_os_shell_suggest(argv[2], expansion_bus_subcommands,
                                                        sizeof(expansion_bus_subcommands) /
                                                            sizeof(expansion_bus_subcommands[0]));
        solar_os_shell_diag_unknown(term, "expansion bus", "subcommand", argv[2], suggestion,
                                    "expansion bus <create|attach|detach|remove|xfer> ...");
    }
}

void solar_os_shell_cmd_expansion(solar_os_context_t *ctx, int argc, char **argv)
{
    solar_os_shell_io_t *term = terminal(ctx);

    if (argc == 1) {
        const esp_err_t err = solar_os_shell_launch_expansion_tui(ctx);
        if (err != ESP_OK) {
            solar_os_shell_io_printf(term,
                                     "expansion: could not start TUI: %s\n",
                                     solar_os_shell_error_text(err));
        } else {
            solar_os_shell_session_prepare_foreground_launch(ctx, true);
        }
        return;
    }
    if (strcmp(argv[1], "status") == 0) {
        if (argc > 2) {
            solar_os_shell_diag_unexpected(term, "expansion status", argv[2], "expansion status");
            return;
        }
        expansion_cmd_status(term);
        return;
    }
    if (strcmp(argv[1], "scan") == 0) {
        if (argc != 2) {
            solar_os_shell_diag_unexpected(term, "expansion scan", argv[2], "expansion scan");
            return;
        }
        expansion_print_resources(term);
        expansion_print_probe_drivers(term);
        return;
    }
    if (strcmp(argv[1], "layout") == 0) {
        expansion_cmd_layout(term, argc, argv);
        return;
    }
    if (strcmp(argv[1], "drivers") == 0) {
        if (argc != 2) {
            solar_os_shell_diag_unexpected(term, "expansion drivers", argv[2], "expansion drivers");
            return;
        }
        expansion_print_drivers(term);
        return;
    }
    if (strcmp(argv[1], "devices") == 0) {
        if (argc != 2) {
            solar_os_shell_diag_unexpected(term, "expansion devices", argv[2], "expansion devices");
            return;
        }
        expansion_print_devices(term);
        return;
    }
    if (strcmp(argv[1], "bus") == 0) {
        expansion_cmd_bus(term, argc, argv);
        return;
    }
    if (strcmp(argv[1], "attach") == 0) {
        expansion_cmd_attach(term, argc, argv);
        return;
    }
    if (strcmp(argv[1], "detach") == 0) {
        expansion_cmd_detach(term, argc, argv);
        return;
    }
    if (strcmp(argv[1], "export") == 0) {
        expansion_cmd_export(ctx, term, argc, argv);
        return;
    }

    solar_os_shell_diag_subcommand(term, "expansion", argc, argv,
                                   "expansion [status|layout|scan|drivers|devices|bus|attach|detach|export] ...",
                                   expansion_subcommands,
                                   sizeof(expansion_subcommands) / sizeof(expansion_subcommands[0]));
}

#endif /* SOLAR_OS_PACKAGE_SERVICE_EXPANSION */
