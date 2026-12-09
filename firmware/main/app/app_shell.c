#include "app_shell.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <time.h>

#include "app_player.h"
#include "driver/gpio.h"
#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "esp_intr_alloc.h"
#include "freertos/queue.h"
#include "lvgl.h"
#include "gui.h"
#include "sysdef.h"
#include "ui_theme.h"

#define BOOT_DEBOUNCE_MS 200
#define SHELL_TIMER_MS 50

static lv_obj_t *shell;
static lv_obj_t *lock_screen;
static lv_obj_t *apps_screen;
static lv_obj_t *clock_label;
static lv_obj_t *power_screen;
static lv_obj_t *time_hint;
static lv_timer_t *shell_timer;
static QueueHandle_t boot_events;
static TickType_t last_boot_tick;
static bool have_boot_tick;
static time_t last_clock_time;
static bool clock_initialized;

void app_shell_show_apps(void)
{
    if (!shell) return;
    lv_screen_load(lv_obj_get_screen(shell));
    app_player_show(false);
    lv_obj_set_hidden(lock_screen, true);
    lv_obj_set_hidden(apps_screen, false);
    lv_obj_set_hidden(shell, false);
}

static void unlock(lv_event_t *event)
{
    (void)event;
    app_shell_show_apps();
}

static void open_music(lv_event_t *event)
{
    (void)event;
    lv_obj_set_hidden(shell, true);
    app_player_show(true);
}

static void open_power(lv_event_t *event)
{
    (void)event;
    lv_screen_load(power_screen);
}

static void close_power(lv_event_t *event)
{
    (void)event;
    app_shell_show_apps();
}
static void animate_power_arc(void *object, int32_t angle)
{
    lv_arc_set_end_angle(object, angle);
}

static void IRAM_ATTR boot_isr(void *arg)
{
    (void)arg;
    TickType_t tick = xTaskGetTickCountFromISR();
    BaseType_t woken = pdFALSE;
    xQueueSendFromISR(boot_events, &tick, &woken);
    if (woken) portYIELD_FROM_ISR();
}

static void update_shell(lv_timer_t *timer)
{
    (void)timer;
    TickType_t tick;
    while (xQueueReceive(boot_events, &tick, 0) == pdTRUE) {
        if (!have_boot_tick || (TickType_t)(tick - last_boot_tick) >= pdMS_TO_TICKS(BOOT_DEBOUNCE_MS)) {
            app_shell_show_apps();
            last_boot_tick = tick;
            have_boot_tick = true;
        }
    }

    time_t now = time(NULL);
    if (clock_initialized && now == last_clock_time) return;
    last_clock_time = now;
    clock_initialized = true;
    struct tm local;
    char text[6] = "--:--";
    if (localtime_r(&now, &local) && local.tm_year >= 120) {
        lv_obj_set_hidden(time_hint, true);
        strftime(text, sizeof(text), "%H:%M", &local);
    } else {
        lv_obj_set_hidden(time_hint, false);
    }
    if (strcmp(lv_label_get_text(clock_label), text) != 0) lv_label_set_text(clock_label, text);
}

static lv_obj_t *create_page(lv_obj_t *parent)
{
    lv_obj_t *page = lv_obj_create(parent);
    if (!page) return NULL;
    lv_obj_set_size(page, DISP_HOR, DISP_VER);
    lv_obj_set_pos(page, 0, 0);
    lv_obj_set_style_pad_all(page, 0, 0);
    lv_obj_set_style_border_width(page, 0, 0);
    lv_obj_set_style_radius(page, 0, 0);
    lv_obj_set_style_bg_color(page, lv_color_hex(0x080E1E), 0);
    lv_obj_set_style_text_color(page, lv_color_hex(0xE8EDFF), 0);
    lv_obj_set_scrollable(page, false);
    ui_theme_background(page);
    return page;
}

esp_err_t app_shell_init(void)
{
    if (shell) return ESP_ERR_INVALID_STATE;
    esp_err_t err = ESP_ERR_NO_MEM;
    bool gpio_configured = false;

    boot_events = xQueueCreate(16, sizeof(TickType_t));
    if (!boot_events) return ESP_ERR_NO_MEM;
    shell = lv_obj_create(lv_screen_active());
    if (!shell) goto fail;
    lv_obj_set_size(shell, DISP_HOR, DISP_VER);
    lv_obj_set_pos(shell, 0, 0);
    lv_obj_set_style_pad_all(shell, 0, 0);
    lv_obj_set_style_border_width(shell, 0, 0);
    lv_obj_set_style_radius(shell, 0, 0);
    lv_obj_set_scrollable(shell, false);

    lock_screen = create_page(shell);
    if (!lock_screen) goto fail;
    lv_obj_add_event_cb(lock_screen, unlock, LV_EVENT_CLICKED, NULL);
    if (!ui_theme_art(lock_screen, UI_ART_FISH, 8, 137)) goto fail;
    clock_label = lv_label_create(lock_screen);
    if (!clock_label) goto fail;
    lv_label_set_text(clock_label, "--:--");
    lv_obj_set_style_text_font(clock_label, &lv_font_montserrat_48, 0);
    lv_obj_align(clock_label, LV_ALIGN_TOP_MID, 0, 52);
    time_hint = lv_label_create(lock_screen);
    if (!time_hint) goto fail;
    lv_label_set_text(time_hint, "Time not set");
    lv_obj_set_style_text_color(time_hint, lv_color_hex(0xB1BEDA), 0);
    lv_obj_align(time_hint, LV_ALIGN_TOP_MID, 0, 108);
    lv_obj_t *hint = lv_label_create(lock_screen);
    if (!hint) goto fail;
    lv_label_set_text(hint, "Tap to unlock");
    lv_obj_set_style_text_color(hint, lv_color_hex(0xB1BEDA), 0);
    lv_obj_align(hint, LV_ALIGN_BOTTOM_RIGHT, -20, -18);

    apps_screen = create_page(shell);
    if (!apps_screen) goto fail;
    lv_obj_t *title = lv_label_create(apps_screen);
    if (!title) goto fail;
    lv_label_set_text(title, "Apps");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_24, 0);
    lv_obj_set_pos(title, 24, 24);
    lv_obj_t *music = lv_button_create(apps_screen);
    if (!music) goto fail;
    lv_obj_set_pos(music, 24, 76);
    lv_obj_set_size(music, 80, 100);
    lv_obj_set_style_pad_all(music, 0, 0);
    lv_obj_set_style_radius(music, 16, 0);
    lv_obj_set_style_shadow_width(music, 0, 0);
    lv_obj_set_style_bg_color(music, lv_color_hex(0x202A42), 0);
    if (!ui_theme_art(music, UI_ART_MUSIC, 12, 8)) goto fail;
    lv_obj_t *music_label = lv_label_create(music);
    if (!music_label) goto fail;
    lv_label_set_text(music_label, "Music");
    lv_obj_align(music_label, LV_ALIGN_BOTTOM_MID, 0, -9);
    lv_obj_add_event_cb(music, open_music, LV_EVENT_CLICKED, NULL);
    lv_obj_set_hidden(apps_screen, true);
    lv_obj_t *power = lv_button_create(apps_screen);
    if (!power) goto fail;
    lv_obj_set_pos(power, 128, 76);
    lv_obj_set_size(power, 96, 100);
    lv_obj_set_style_radius(power, 16, 0);
    lv_obj_set_style_shadow_width(power, 0, 0);
    lv_obj_set_style_bg_color(power, lv_color_hex(0x202A42), 0);
    lv_obj_t *power_label = lv_label_create(power);
    if (!power_label) goto fail;
    lv_label_set_text(power_label, "Power");
    lv_obj_center(power_label);
    lv_obj_add_event_cb(power, open_power, LV_EVENT_CLICKED, NULL);

    shell_timer = lv_timer_create(update_shell, SHELL_TIMER_MS, NULL);
    if (!shell_timer) goto fail;
    update_shell(shell_timer);

    err = gpio_install_isr_service(ESP_INTR_FLAG_EDGE);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) goto fail;
    const gpio_config_t config = {
        .pin_bit_mask = 1ULL << PIN_BOOT0,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_NEGEDGE,
    };
    err = gpio_config(&config);
    if (err != ESP_OK) goto fail;
    gpio_configured = true;
    err = gpio_isr_handler_add(PIN_BOOT0, boot_isr, NULL);
    if (err != ESP_OK) goto fail;
    err = ESP_ERR_NO_MEM;

    power_screen = lv_obj_create(NULL);
    if (!power_screen) goto fail;
    lv_obj_set_scrollable(power_screen, false);
    lv_obj_t *back = lv_button_create(power_screen);
    if (!back) goto fail;
    lv_obj_set_pos(back, 8, 8);
    lv_obj_set_size(back, 72, 32);
    lv_obj_t *back_label = lv_label_create(back);
    if (!back_label) goto fail;
    lv_label_set_text(back_label, LV_SYMBOL_LEFT " Apps");
    lv_obj_center(back_label);
    lv_obj_add_event_cb(back, close_power, LV_EVENT_CLICKED, NULL);
    lv_obj_t *arc = lv_arc_create(power_screen);
    if (!arc) goto fail;
    lv_obj_set_size(arc, 40, 40);
    lv_obj_set_pos(arc, 24, 44);
    lv_obj_remove_style(arc, NULL, LV_PART_KNOB);
    lv_arc_set_bg_angles(arc, 0, 360);
    lv_arc_set_start_angle(arc, 0);
    lv_arc_set_end_angle(arc, 120);
    lv_anim_t animation;
    lv_anim_init(&animation);
    lv_anim_set_var(&animation, arc);
    lv_anim_set_exec_cb(&animation, animate_power_arc);
    lv_anim_set_values(&animation, 120, 480);
    lv_anim_set_duration(&animation, 1000);
    lv_anim_set_repeat_count(&animation, LV_ANIM_REPEAT_INFINITE);
    lv_anim_set_path_cb(&animation, lv_anim_path_linear);
    lv_anim_start(&animation);
    lv_screen_load(power_screen);
    gui_create_power_panel();
    lv_screen_load(lv_obj_get_screen(shell));
    return ESP_OK;

fail:
    if (gpio_configured) gpio_isr_handler_remove(PIN_BOOT0);
    if (power_screen) { lv_obj_delete(power_screen); power_screen = NULL; }
    if (gpio_configured) gpio_reset_pin(PIN_BOOT0);
    if (shell_timer) { lv_timer_delete(shell_timer); shell_timer = NULL; }
    if (shell) { lv_obj_delete(shell); shell = NULL; }
    lock_screen = NULL;
    apps_screen = NULL;
    clock_label = NULL;
    time_hint = NULL;
    vQueueDelete(boot_events);
    boot_events = NULL;
    have_boot_tick = false;
    clock_initialized = false;
    return err;
}
