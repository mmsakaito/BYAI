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
lv_display_t *display;
lv_indev_t * indev_touchpad[FT6336U_TOUCH_MAX_NUM];
void* lv_malloc_core(size_t size_t) {
	return heap_caps_malloc(size_t, MALLOC_CAP_SPIRAM);
}
void* lv_realloc_core(void* ptr, size_t size)
{
	return heap_caps_realloc(ptr, size, MALLOC_CAP_SPIRAM);
}

void lv_free_core(void* ptr)
{
	return heap_caps_free(ptr);
}
void  lv_mem_init(void){}

void cb_flush(lv_display_t * disp_drv, const lv_area_t * area, uint8_t * px_map) {
	uint32_t cnt=(area->y2-area->y1+1)*(area->x2-area->x1+1)*2;
	LCD_Address_Set(area->x1,area->y1,area->x2,area->y2);
	while (cnt>0) {
		uint32_t cnt_max;
		if (cnt>=4000)
			cnt_max=4000;
		else
			cnt_max=cnt;
		spi_transaction_t t={
			.length=cnt_max*8,
			.tx_buffer = px_map,
		};
		ESP_ERROR_CHECK(spi_device_polling_transmit(hspi2,&t));
		px_map+=cnt_max;
		cnt-=cnt_max;
	}

	lv_display_flush_ready(disp_drv);
}
void cb_touchpad(lv_indev_t * indev_drv, lv_indev_data_t * data)
{
	touch_data_t *p;
	p=ft6336u_read();
	if (p==NULL) {
		return;
	}
	uint8_t i;
	for (i=0;i<FT6336U_TOUCH_MAX_NUM;i++) {
		if (indev_drv == indev_touchpad[i])
			break;
	}
	/*Save the pressed coordinates and the state*/
	if((p->event[i] & 0x03) == 0x00 || (p->event[i] & 0x03) == 0x02) {
		data->state = LV_INDEV_STATE_PRESSED;
	}
	else {
		data->state = LV_INDEV_STATE_RELEASED;
	}
	/*Set the last pressed coordinates*/
	data->point.x = p->x[i];
	data->point.y = p->y[i];
}
void main_lvgl(void *p) {
	lv_init();
	const size_t buffer_size = DISP_HOR * 20 * 2;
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
	lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565_SWAPPED);
	lv_display_set_buffers(display, buffer1,buffer2,buffer_size,LV_DISPLAY_RENDER_MODE_PARTIAL);
    //set touch input function
	LV_IMG_DECLARE(mouse_cursor_icon);
	for (uint8_t i=0 ;i<FT6336U_TOUCH_MAX_NUM;i++) {
		indev_touchpad[i] = lv_indev_create();
		lv_indev_set_type(indev_touchpad[i], LV_INDEV_TYPE_POINTER);
		lv_indev_set_read_cb(indev_touchpad[i], cb_touchpad);
		lv_obj_t *cur=lv_image_create(lv_screen_active());
		lv_image_set_src(cur, &mouse_cursor_icon);
		lv_indev_set_cursor(indev_touchpad[i],cur);
	}

	esp_err_t err = app_player();
	if (err != ESP_OK) {
		ESP_LOGE("lvgl", "Player initialization failed: %s", esp_err_to_name(err));
	}
	for (uint8_t i = 0; i < FT6336U_TOUCH_MAX_NUM; ++i) {
		lv_obj_move_foreground(lv_indev_get_cursor(indev_touchpad[i]));
	}
	int64_t last_tick = esp_timer_get_time();
	while (1) {
		int64_t now = esp_timer_get_time();
		uint32_t elapsed_ms = (uint32_t)((now - last_tick) / 1000);
		lv_tick_inc(elapsed_ms);
		last_tick += (int64_t)elapsed_ms * 1000;
		lv_task_handler();
		vTaskDelay(1);
	}
}