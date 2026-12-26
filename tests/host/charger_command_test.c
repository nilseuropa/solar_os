#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "solar_os_charger.h"
#include "solar_os_shell_commands.h"
#include "solar_os_shell_common.h"

static char output[1024];
static solar_os_charger_status_t reported;

static void append(const char *fmt, va_list args)
{
    const size_t used = strlen(output);
    const int length = vsnprintf(output + used, sizeof(output) - used, fmt, args);
    assert(length >= 0 && (size_t)length < sizeof(output) - used);
}

solar_os_shell_io_t *solar_os_shell_command_io(solar_os_context_t *ctx)
{
    (void)ctx;
    return NULL;
}

esp_err_t solar_os_shell_io_printf(solar_os_shell_io_t *io, const char *fmt, ...)
{
    (void)io;
    va_list args;
    va_start(args, fmt);
    append(fmt, args);
    va_end(args);
    return ESP_OK;
}

esp_err_t solar_os_shell_io_table_printf(solar_os_shell_io_t *io, const char *fmt, ...)
{
    (void)io;
    va_list args;
    va_start(args, fmt);
    append(fmt, args);
    va_end(args);
    return ESP_OK;
}

esp_err_t solar_os_shell_io_writeln(solar_os_shell_io_t *io, const char *text)
{
    return solar_os_shell_io_printf(io, "%s\r\n", text);
}

esp_err_t solar_os_shell_io_table_writeln(solar_os_shell_io_t *io, const char *text)
{
    return solar_os_shell_io_printf(io, "%s\r\n", text);
}

esp_err_t solar_os_shell_io_table_write(solar_os_shell_io_t *io, const char *text)
{
    return solar_os_shell_io_printf(io, "%s", text);
}

const char *esp_err_to_name(esp_err_t err)
{
    (void)err;
    return "error";
}

static esp_err_t read_status(void *ctx, solar_os_charger_status_t *status)
{
    (void)ctx;
    *status = reported;
    return ESP_OK;
}

static esp_err_t set_enabled(void *ctx, bool enabled)
{
    (void)ctx;
    (void)enabled;
    return ESP_OK;
}

static esp_err_t set_value(void *ctx, uint16_t value)
{
    (void)ctx;
    (void)value;
    return ESP_OK;
}

static const solar_os_charger_ops_t ops = {
    .read_status = read_status,
    .set_enabled = set_enabled,
    .set_input_current_limit = set_value,
    .set_charge_current = set_value,
    .set_charge_voltage = set_value,
};

static const char *run(const char *subcommand)
{
    char command[] = "charger";
    char argument[16];
    assert(snprintf(argument, sizeof(argument), "%s", subcommand) <
           (int)sizeof(argument));
    char *argv[] = {command, argument, NULL};
    output[0] = '\0';
    solar_os_shell_cmd_charger(NULL, 2, argv);
    return output;
}

int main(void)
{
    solar_os_charger_registration_t registration = {
        .name = "charger0",
        .driver = "fake",
        .input_current_limit_ma = {100U, 500U, 50U},
        .charge_current_ma = {0U, 1024U, 64U},
        .charge_voltage_mv = {3840U, 4352U, 16U},
        .ops = &ops,
        .ctx = &reported,
    };

    /* A charger with registers keeps every measured value, zeros included. */
    assert(solar_os_charger_register(&registration) == ESP_OK);
    reported = (solar_os_charger_status_t){
        .enabled = true,
        .input_present = true,
        .power_good = true,
        .state = SOLAR_OS_CHARGER_STATE_FAST_CHARGE,
        .input_current_limit_ma = 500U,
        .charge_voltage_mv = 4208U,
    };
    assert(strcmp(run("status"),
                  "charger0 enabled=yes input=yes power-good=yes "
                  "state=fast-charge input-limit=500mA charge-current=0mA "
                  "charge-voltage=4208mV fault=0x00\r\n") == 0);
    assert(strcmp(run("list"),
                  "charger0  fake  input=100..500/50mA charge=0..1024/64mA "
                  "voltage=3840..4352/16mV \r\n") == 0);
    assert(solar_os_charger_unregister("charger0") == ESP_OK);

    /* A charger without them must not show unmeasured values as readings. */
    const solar_os_charger_range_t fixed = {0U, 0U, 1U};
    registration.input_current_limit_ma = fixed;
    registration.charge_current_ma = fixed;
    registration.charge_voltage_mv = fixed;
    assert(solar_os_charger_register(&registration) == ESP_OK);
    reported = (solar_os_charger_status_t){
        .enabled = true,
        .input_present = true,
        .state = SOLAR_OS_CHARGER_STATE_UNKNOWN,
        .telemetry_unavailable = true,
    };
    assert(strcmp(run("status"),
                  "charger0 enabled=yes input=yes power-good=n/a state=unknown "
                  "input-limit=n/a charge-current=n/a charge-voltage=n/a "
                  "fault=n/a\r\n") == 0);
    assert(strcmp(run("list"),
                  "charger0  fake  input=n/a charge=n/a voltage=n/a \r\n") == 0);
    puts("charger command tests: ok");
    return 0;
}
