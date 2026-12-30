#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "driver/i2c_master.h"
#include "driver/spi_master.h"
#include "esp_err.h"
#include "solar_os_bus_types.h"
#include "solar_os_native_bus_abi.h"

typedef struct {
    uint32_t baud_rate;
    uint32_t measured_baud_rate;
    uint32_t edge_count;
} solar_os_bus_uart_autobaud_result_t;

esp_err_t solar_os_buses_init(void);
bool solar_os_bus_runtime_protocol_available(solar_os_bus_protocol_t protocol);
size_t solar_os_bus_runtime_endpoint_count(solar_os_bus_protocol_t protocol);
bool solar_os_bus_runtime_endpoint_get(solar_os_bus_protocol_t protocol,
                                       size_t index,
                                       int *endpoint);
esp_err_t solar_os_bus_register(const solar_os_bus_definition_t *definition);
esp_err_t solar_os_bus_unregister(const char *name);
esp_err_t solar_os_bus_attach(const char *name);
esp_err_t solar_os_bus_detach(const char *name);

size_t solar_os_bus_count(void);
size_t solar_os_bus_count_protocol(solar_os_bus_protocol_t protocol);
bool solar_os_bus_get(size_t index, solar_os_bus_info_t *info);
bool solar_os_bus_get_protocol(solar_os_bus_protocol_t protocol,
                               size_t index,
                               solar_os_bus_info_t *info);
bool solar_os_bus_find(const char *name,
                       solar_os_bus_protocol_t protocol,
                       solar_os_bus_info_t *info);

esp_err_t solar_os_bus_acquire(const char *name,
                               solar_os_bus_protocol_t protocol,
                               const char *owner);
esp_err_t solar_os_bus_release(const char *name,
                               solar_os_bus_protocol_t protocol,
                               const char *owner);
size_t solar_os_bus_release_owner(const char *owner);

esp_err_t solar_os_bus_i2c_set_speed(const char *name, uint32_t speed_hz);
esp_err_t solar_os_bus_i2c_probe(const char *name, uint8_t address);
/* Hold the named bus lease and controller mutex across a chip command sequence. */
esp_err_t solar_os_bus_i2c_with_device(const char *name, uint8_t address,
                                     uint32_t scl_wait_us,
                                     esp_err_t (*operation)(i2c_master_dev_handle_t, void *),
                                     void *context);
esp_err_t solar_os_bus_i2c_receive(const char *name,
                                   uint8_t address,
                                   uint8_t *data,
                                   size_t len);
esp_err_t solar_os_bus_i2c_transmit(const char *name,
                                    uint8_t address,
                                    const uint8_t *data,
                                    size_t len);
esp_err_t solar_os_bus_i2c_transmit_receive(const char *name,
                                            uint8_t address,
                                            const uint8_t *tx_data,
                                            size_t tx_len,
                                            uint8_t *rx_data,
                                            size_t rx_len);
esp_err_t solar_os_bus_i2c_read_reg(const char *name,
                                    uint8_t address,
                                    uint8_t reg,
                                    uint8_t *data,
                                    size_t len);
esp_err_t solar_os_bus_i2c_write_reg(const char *name,
                                     uint8_t address,
                                     uint8_t reg,
                                     const uint8_t *data,
                                     size_t len);
/* The caller must hold an I2C bus lease while it uses this driver handle. */
esp_err_t solar_os_bus_i2c_get_handle(const char *name,
                                      i2c_master_bus_handle_t *handle,
                                      int *port);

esp_err_t solar_os_bus_uart_write(const char *name,
                                  const uint8_t *data,
                                  size_t len,
                                  size_t *written);
esp_err_t solar_os_bus_uart_read(const char *name,
                                 uint8_t *data,
                                 size_t len,
                                 uint32_t timeout_ms,
                                 size_t *read_len);
esp_err_t solar_os_bus_uart_set_baud_rate(const char *name,
                                          uint32_t baud_rate,
                                          const char *owner);
esp_err_t solar_os_bus_uart_set_mode(const char *name, solar_os_uart_mode_t mode,
                                    const char *owner);
esp_err_t solar_os_bus_uart_autobaud_start(const char *name, const char *owner);
esp_err_t solar_os_bus_uart_autobaud_finish(const char *name,
                                            const char *owner,
                                            solar_os_bus_uart_autobaud_result_t *result);
esp_err_t solar_os_bus_uart_autobaud_cancel(const char *name, const char *owner);
esp_err_t solar_os_bus_uart_write_once(const char *name,
                                       const uint8_t *data,
                                       size_t len,
                                       size_t *written,
                                       const char *owner);
esp_err_t solar_os_bus_uart_read_once(const char *name,
                                      uint8_t *data,
                                      size_t len,
                                      uint32_t timeout_ms,
                                      size_t *read_len,
                                      const char *owner);

/* MIDI buses use the UART backend but retain a distinct public protocol. */
esp_err_t solar_os_bus_midi_write(const char *name,
                                  const uint8_t *data,
                                  size_t len,
                                  size_t *written);
esp_err_t solar_os_bus_midi_read(const char *name,
                                 uint8_t *data,
                                 size_t len,
                                 uint32_t timeout_ms,
                                 size_t *read_len);

esp_err_t solar_os_bus_onewire_reset(const char *name, bool *present);
esp_err_t solar_os_bus_onewire_scan(const char *name,
                                    uint64_t *addresses,
                                    size_t max_addresses,
                                    size_t *address_count);
esp_err_t solar_os_bus_onewire_transfer(const char *name,
                                        const uint8_t *tx_data,
                                        size_t tx_len,
                                        uint8_t *rx_data,
                                        size_t rx_len);

esp_err_t solar_os_bus_spi_add_device(const char *name,
                                      const spi_device_interface_config_t *device_config,
                                      spi_device_handle_t *device);
esp_err_t solar_os_bus_spi_transfer(const char *name,
                                    int cs_pin,
                                    uint8_t mode,
                                    uint32_t speed_hz,
                                    const uint8_t *tx_data,
                                    uint8_t *rx_data,
                                    size_t len);
esp_err_t solar_os_bus_spi_transfer_once(const char *name,
                                         int cs_pin,
                                         uint8_t mode,
                                         uint32_t speed_hz,
                                         const uint8_t *tx_data,
                                         uint8_t *rx_data,
                                         size_t len,
                                         const char *owner);

const char *solar_os_bus_protocol_name(solar_os_bus_protocol_t protocol);
const char *solar_os_bus_origin_name(solar_os_bus_origin_t origin);
const char *solar_os_bus_sharing_name(solar_os_bus_sharing_t sharing);
