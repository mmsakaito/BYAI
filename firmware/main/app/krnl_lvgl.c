/**
 * @file krnl_lvgl.c
 * @brief LVGL 的 PSRAM 分配适配、异步 SPI DMA 刷新及触摸应用入口。
 *
 * @details 主任务串行执行刷新、动画、应用与电源标签定时器；采集任务发布快照。
 *          显示对象及缓冲随常驻任务保留至重启，LVGL 操作集中在主任务中。
 */
#include <stddef.h>
#include "krnl_lvgl.h"

#include <string.h>

#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "kernel.h"
#include "lvgl.h"
#include "sysdef.h"
#include "st7789.h"
#include "ft6336.h"
#include "app_player.h"
#include "app_shell.h"
#include "cpu_monitor.h"
lv_display_t *display;
lv_indev_t * indev_touchpad[FT6336U_TOUCH_MAX_NUM];
void* lv_malloc_core(size_t size) {
	return heap_caps_malloc(size, MALLOC_CAP_SPIRAM);
}
/**
 * @brief 调整 LVGL 的 PSRAM 分配。
 * @param ptr 原分配指针，可为 NULL；成功后不得再使用原指针。
 * @param size 新的字节数，语义沿用 heap_caps_realloc。
 * @return 调整后的指针；非零大小分配失败返回 NULL，原分配仍归调用方。
 */
void* lv_realloc_core(void* ptr, size_t size)
{
	return heap_caps_realloc(ptr, size, MALLOC_CAP_SPIRAM);
}

/**
 * @brief 将 LVGL 分配归还 ESP-IDF 堆。
 * @param ptr lv_malloc_core 或 lv_realloc_core 返回的指针，可为 NULL。
 */
void lv_free_core(void* ptr)
{
	return heap_caps_free(ptr);
}
/* LVGL 分配直接使用 ESP-IDF 堆，此初始化入口为空。 */
void  lv_mem_init(void){}

/** @brief Idle percentage sampled for each CPU by the LVGL monitor. */
static uint32_t cpu_idle_percent[portNUM_PROCESSORS] = {100, 100};
static configRUN_TIME_COUNTER_TYPE cpu_previous_time;
static configRUN_TIME_COUNTER_TYPE cpu_previous_idle[portNUM_PROCESSORS];
static bool cpu_sample_initialized;

/**
 * @brief Refresh both idle percentages using one shared sampling interval.
 * LVGL requests core 0 first and core 1 second for each performance update.
 */
static void sample_cpu_idle_percent(void)
{
    configRUN_TIME_COUNTER_TYPE now = portGET_RUN_TIME_COUNTER_VALUE();
    if (!cpu_sample_initialized) {
        for (BaseType_t core = 0; core < portNUM_PROCESSORS; ++core) {
            cpu_previous_idle[core] = ulTaskGetIdleRunTimeCounterForCore(core);
        }
        cpu_previous_time = now;
        cpu_sample_initialized = true;
        return;
    }
    configRUN_TIME_COUNTER_TYPE elapsed = now - cpu_previous_time;
    if (elapsed == 0) return;
    for (BaseType_t core = 0; core < portNUM_PROCESSORS; ++core) {
        configRUN_TIME_COUNTER_TYPE current = ulTaskGetIdleRunTimeCounterForCore(core);
        configRUN_TIME_COUNTER_TYPE idle = current - cpu_previous_idle[core];
        cpu_previous_idle[core] = current;
        if (idle > elapsed) idle = elapsed;
        cpu_idle_percent[core] = (uint32_t)((uint64_t)idle * 100 / elapsed);
    }
    cpu_previous_time = now;
}

uint32_t byai_cpu_core0_idle_percent(void)
{
    sample_cpu_idle_percent();
    return cpu_idle_percent[0];
}

uint32_t byai_cpu_core1_idle_percent(void)
{
    return cpu_idle_percent[1];
}

/* LVGL retains the draw buffer until the display task reclaims this transfer. */
static spi_transaction_t flush_transaction;

/**
 * @brief Wait for all pixel DMA transfers before LVGL reuses the draw buffer.
 * Runs in the LVGL task, where the SPI driver also releases DMA bounce buffers.
 */
static void cb_flush_wait(lv_display_t *disp_drv)
{
	spi_transaction_t *completed;
	ESP_ERROR_CHECK(spi_device_get_trans_result(hspi2, &completed, portMAX_DELAY));
	lv_display_flush_ready(disp_drv);
}

/**
 * @brief Queue RGB565 pixels for interrupt-driven SPI DMA without copying.
 * LVGL owns px_map until cb_flush_wait returns. The display task exclusively
 * owns the SPI device, and LVGL waits for the preceding flush before this call.
 */
void cb_flush(lv_display_t *disp_drv, const lv_area_t *area, uint8_t *px_map)
{
	(void)disp_drv;
	size_t bytes = (size_t)(area->y2 - area->y1 + 1) * (area->x2 - area->x1 + 1) * 2;
	LCD_Address_Set(area->x1, area->y1, area->x2, area->y2);
	flush_transaction = (spi_transaction_t){
		.length = bytes * 8,
		.tx_buffer = px_map,
	};
	ESP_ERROR_CHECK(spi_device_queue_trans(hspi2, &flush_transaction, portMAX_DELAY));
}
static void set_secondary_cursor_visible(bool visible)
{
    lv_obj_t *cursor = lv_indev_get_cursor(indev_touchpad[1]);
    if (cursor != NULL) lv_obj_set_hidden(cursor, !visible);
}

/**
 * @brief End the old press before an LVGL pointer slot starts a new contact.
 *
 * Runs only in the LVGL task. The worker can publish a release and a new press
 * between reads, so each contact sequence must start with a separate LVGL press.
 * Release retains LVGL's previous coordinates, then an immediate read can
 * deliver the new contact without treating it as a drag from the old position.
 */
void cb_touchpad(lv_indev_t *indev_drv, lv_indev_data_t *data)
{
    static bool pressed[FT6336U_TOUCH_MAX_NUM];
    static uint32_t last_sequence[FT6336U_TOUCH_MAX_NUM];
    data->state = LV_INDEV_STATE_RELEASED;
    data->continue_reading = false;
    for (unsigned i = 0; i < FT6336U_TOUCH_MAX_NUM; ++i) {
        if (indev_drv != indev_touchpad[i]) continue;
        touch_data_t touch = ft6336u_read();
        bool active = touch.event[i] == 0 || touch.event[i] == 2;
        if (pressed[i] && (!active || touch.sequence[i] != last_sequence[i])) {
            pressed[i] = false;
            data->continue_reading = active;
            if (i == 1) set_secondary_cursor_visible(false);
            return;
        }
        if (active) {
            pressed[i] = true;
            last_sequence[i] = touch.sequence[i];
            data->state = LV_INDEV_STATE_PRESSED;
            data->point.x = touch.x[i];
            data->point.y = touch.y[i];
            if (i == 1) set_secondary_cursor_visible(true);
        }
        if (!active && i == 1) set_secondary_cursor_visible(false);
        return;
    }
}
/** @brief Keep LVGL time advancing while the display task waits for DMA. */
static uint32_t lvgl_tick_ms(void)
{
	return (uint32_t)(esp_timer_get_time() / 1000);
}

/** @brief Wake the sole LVGL owner from the ESP timer task without calling LVGL. */
static void wake_lvgl(void *arg)
{
	xTaskNotifyGive((TaskHandle_t)arg);
}

void main_lvgl(void *p) {
	lv_init();
	lv_tick_set_cb(lvgl_tick_ms);
	const size_t buffer_size = DISP_HOR * 40 * 2;
	const uint32_t buffer_caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT;
	uint8_t *buffer1 = heap_caps_malloc(buffer_size, buffer_caps);
	uint8_t *buffer2 = heap_caps_malloc(buffer_size, buffer_caps);
	if (buffer1 == NULL || buffer2 == NULL) {
		heap_caps_free(buffer1);
		heap_caps_free(buffer2);
		ESP_LOGE("lvgl", "Display buffer allocation failed");
		vTaskDelete(NULL);
		return;
	}
	display = lv_display_create(DISP_HOR, DISP_VER);
	if (display == NULL) {
		heap_caps_free(buffer1);
		heap_caps_free(buffer2);
		ESP_LOGE("lvgl", "Display creation failed");
		vTaskDelete(NULL);
		return;
	}
	//set screen print function
	lv_display_set_flush_cb(display,cb_flush);
	lv_display_set_flush_wait_cb(display, cb_flush_wait);
	lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565_SWAPPED);
	lv_display_set_buffers(display, buffer1,buffer2,buffer_size,LV_DISPLAY_RENDER_MODE_PARTIAL);
#if LV_USE_SYSMON && LV_USE_PERF_MONITOR
	lv_sysmon_hide_performance(display);
	lv_sysmon_performance_pause(display);
#endif
    LV_IMG_DECLARE(mouse_cursor_icon);
    for (uint8_t i = 0; i < FT6336U_TOUCH_MAX_NUM; ++i) {
        indev_touchpad[i] = lv_indev_create();
        lv_indev_set_type(indev_touchpad[i], LV_INDEV_TYPE_POINTER);
        lv_indev_set_read_cb(indev_touchpad[i], cb_touchpad);
        lv_obj_t *cursor = lv_image_create(lv_screen_active());
        lv_image_set_src(cursor, &mouse_cursor_icon);
        lv_indev_set_cursor(indev_touchpad[i], cursor);
        if (i == 1) lv_obj_set_hidden(cursor, true);
    }
	esp_err_t err = app_player();
	if (err == ESP_OK) err = app_shell_init();
	if (err != ESP_OK) {
		ESP_LOGE("lvgl", "UI initialization failed: %s", esp_err_to_name(err));
	}
	esp_timer_handle_t wake_timer;
	const esp_timer_create_args_t timer_args = {
		.callback = wake_lvgl,
		.arg = xTaskGetCurrentTaskHandle(),
		.name = "lvgl_wake",
	};
	ESP_ERROR_CHECK(esp_timer_create(&timer_args, &wake_timer));
	while (1) {
		uint32_t delay_ms = lv_timer_handler();
		if (delay_ms == 0) delay_ms = 1;
		ESP_ERROR_CHECK(esp_timer_start_once(wake_timer, (uint64_t)delay_ms * 1000));
		ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
	}
}