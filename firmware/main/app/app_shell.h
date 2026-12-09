#pragma once

#include "esp_err.h"

/** Create the lock screen and initialize the BOOT0 navigation input. */
esp_err_t app_shell_init(void);

/** Show the application launcher from the sole LVGL owner task. */
void app_shell_show_apps(void);
