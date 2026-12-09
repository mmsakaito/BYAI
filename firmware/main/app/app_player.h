#pragma once

#include <stdbool.h>
#include "esp_err.h"

/**
 * @brief Create the initially hidden player and start its storage/audio worker.
 *
 * Call once from the LVGL task after the display and input devices are ready.
 * Playback continues while the shell is visible.
 * @return ESP_OK on success, or an error if initialization fails.
 */
esp_err_t app_player(void);

/** @brief Show or hide the retained player from the sole LVGL task. */
void app_player_show(bool visible);
