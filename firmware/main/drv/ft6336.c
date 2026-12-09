#include "ft6336.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "kernel.h"
#include "driver/gpio.h"

static const char *TAG = "ft6336";
static SemaphoreHandle_t semTouch;
static portMUX_TYPE touch_lock = portMUX_INITIALIZER_UNLOCKED;
static touch_data_t touch_data = {.event = {3, 3}};
static uint8_t touch_ids[FT6336U_TOUCH_MAX_NUM] = {UINT8_MAX, UINT8_MAX};

/**
 * @brief Decode one controller frame and atomically publish both touch slots.
 *
 * Only the touch worker calls this function. Missing, released and out-of-range
 * contacts become released slots retaining their last valid coordinates.
 * Tracking IDs keep contacts in the same LVGL slots when report order changes.
 */
static void update_touch_data(const uint8_t *frame)
{
    touch_data_t next = ft6336u_read();
    touch_data_t contacts = {0};
    uint8_t ids[FT6336U_TOUCH_MAX_NUM] = {UINT8_MAX, UINT8_MAX};
    uint8_t next_ids[FT6336U_TOUCH_MAX_NUM] = {UINT8_MAX, UINT8_MAX};
    unsigned count = frame[0] & 0x0f;
    if (count > FT6336U_TOUCH_MAX_NUM) count = 0;
    unsigned active = 0;
    /* TD_STATUS counts active contacts, while either record can report lift. */
    for (unsigned i = 0; i < FT6336U_TOUCH_MAX_NUM && active < count; ++i) {
        const uint8_t *point = frame + 1 + i * 6;
        unsigned event = point[0] >> 6;
        unsigned raw_x = ((point[0] & 0x0f) << 8) | point[1];
        unsigned raw_y = ((point[2] & 0x0f) << 8) | point[3];
        if ((event != 0 && event != 2) || raw_x >= DISP_VER || raw_y >= DISP_HOR) continue;
        uint8_t id = point[2] >> 4;
        if (id == 0x0f || (active != 0 && ids[0] == id)) continue;
        ids[active] = id;
        contacts.x[active] = raw_y;
        contacts.y[active] = DISP_VER - 1 - raw_x;
        contacts.event[active] = event;
        ++active;
    }
    /* Preserve existing contacts before assigning slots to new contacts. */
    for (unsigned slot = 0; slot < FT6336U_TOUCH_MAX_NUM; ++slot) {
        next.event[slot] = 3;
        for (unsigned i = 0; i < active; ++i) {
            if (ids[i] == UINT8_MAX || ids[i] != touch_ids[slot]) continue;
            next.x[slot] = contacts.x[i];
            next.y[slot] = contacts.y[i];
            next.event[slot] = contacts.event[i];
            next_ids[slot] = ids[i];
            ids[i] = UINT8_MAX;
            break;
        }
    }
    for (unsigned i = 0; i < active; ++i) {
        if (ids[i] == UINT8_MAX) continue;
        for (unsigned slot = 0; slot < FT6336U_TOUCH_MAX_NUM; ++slot) {
            if (next_ids[slot] != UINT8_MAX) continue;
            next.x[slot] = contacts.x[i];
            next.y[slot] = contacts.y[i];
            next.event[slot] = contacts.event[i];
            ++next.sequence[slot];
            next_ids[slot] = ids[i];
            break;
        }
    }
    for (unsigned slot = 0; slot < FT6336U_TOUCH_MAX_NUM; ++slot) {
        touch_ids[slot] = next_ids[slot];
    }
    portENTER_CRITICAL(&touch_lock);
    touch_data = next;
    portEXIT_CRITICAL(&touch_lock);
}

/** @brief Read complete touch reports on interrupt or the periodic release check. */
void app_readtouch(void *p)
{
    (void)p;
    if (semTouch == NULL) {
        vTaskDelete(NULL);
        return;
    }
    uint8_t frame[1 + FT6336U_TOUCH_MAX_NUM * 6];
    for (;;) {
        xSemaphoreTake(semTouch, pdMS_TO_TICKS(20));
        if (hal_i2c_read(FT6336U_ADDR, FT6336U_TOUCH_NUM_REG, frame, sizeof(frame)) != ESP_OK) {
            /* Release stale presses after a failed transfer. */
            frame[0] = 0;
        }
        update_touch_data(frame);
    }
}

touch_data_t ft6336u_read(void)
{
    portENTER_CRITICAL(&touch_lock);
    touch_data_t snapshot = touch_data;
    portEXIT_CRITICAL(&touch_lock);
    return snapshot;
}

void ft6336_touch_int_cb(void *arg)
{
    (void)arg;
    BaseType_t task_woken = pdFALSE;
    xSemaphoreGiveFromISR(semTouch, &task_woken);
    if (task_woken) portYIELD_FROM_ISR();
}

void ft6336u_init()
{
    esp_err_t ret;
    //regist Touch ISR
    semTouch = xSemaphoreCreateBinary();
    if (semTouch == NULL) {
        ESP_LOGE(TAG, "Touch semaphore allocation failed");
        return;
    }
    ret = gpio_install_isr_service(ESP_INTR_FLAG_EDGE);
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        ESP_LOGE("kernel", "GPIO ISR service installation failed: %s", esp_err_to_name(ret));
        return;
    }
    const gpio_config_t touch_int_config = {
        .pin_bit_mask = 1ULL << PIN_FT6336_INT,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_NEGEDGE,
    };
    ret = gpio_config(&touch_int_config);
    if (ret == ESP_OK) ret = gpio_isr_handler_add(PIN_FT6336_INT, ft6336_touch_int_cb, NULL);
    if (ret != ESP_OK) {
        ESP_LOGE("kernel", "FT6336 INT GPIO initialization failed: %s", esp_err_to_name(ret));
        return;
    }

    uint8_t id = 0;
    esp_err_t err = hal_i2c_read(FT6336U_ADDR,FT6336U_ID_REG, &id, 1);
    if (err == ESP_OK) ESP_LOGI(TAG, "controller ID: 0x%02x", id);
    else ESP_LOGE(TAG, "controller ID read failed: %s", esp_err_to_name(err));
}

