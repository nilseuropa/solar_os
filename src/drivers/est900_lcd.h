#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

esp_err_t solar_os_est900_lcd_init(const uint8_t *white_bits);
void solar_os_est900_lcd_write_frame(const uint8_t *white_bits);
void solar_os_est900_lcd_enable(bool enabled);
esp_err_t solar_os_est900_lcd_backlight(bool enabled);
