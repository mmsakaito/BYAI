#pragma once

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    UI_ART_FISH,   /**< 148 x 100 pixels. */
    UI_ART_MUSIC,  /**< 56 x 56 pixels. */
    UI_ART_COVER,  /**< 64 x 64 pixels. */
} ui_art_t;

/** @brief Add a parent-owned, noninteractive 320 x 240 bottom image from the LVGL task. */
void ui_theme_background(lv_obj_t *parent);

/** @brief Add parent-owned, noninteractive artwork at (x, y) from the LVGL task. */
lv_obj_t *ui_theme_art(lv_obj_t *parent, ui_art_t art, int32_t x, int32_t y);

#ifdef __cplusplus
}
#endif
