#pragma once

#include "esp_err.h"

/**
 * @brief Create the player UI and start its storage and audio worker.
 *
 * Call once from the LVGL task after the display and input devices are ready.
 * @return ESP_OK on success, or an error if initialization fails.
 */
esp_err_t app_player(void);
