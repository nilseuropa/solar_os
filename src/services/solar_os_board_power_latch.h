#pragma once

#include "esp_err.h"

/* Call after early expansion has registered the latch GPIO controller. */
esp_err_t solar_os_board_boot_init_clocked_power_latch(void);
