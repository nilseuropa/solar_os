#include "solar_os_est900_keyboard_profile.h"

#include <string.h>

#include "solar_os_est900_keymap_generated.h"

esp_err_t solar_os_est900_keyboard_map(solar_os_input_keymap_t *map)
{
    const esp_err_t err = solar_os_input_keymap_init_matrix(map, SOLAR_OS_EST900_KEYMAP_ROWS,
        SOLAR_OS_EST900_KEYMAP_COLS, 1, SOLAR_OS_EST900_KEYMAP_COLS);
    if (err != ESP_OK) return err;
    for (unsigned layer = 0; layer < SOLAR_OS_INPUT_KEYMAP_LAYER_MAX; ++layer) {
        memcpy(map->keys[layer], solar_os_est900_default_keys[layer],
               sizeof(solar_os_est900_default_keys[layer]));
    }
    return ESP_OK;
}
