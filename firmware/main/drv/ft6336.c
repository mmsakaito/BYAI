#include "ft6336.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "kernel.h"
#include "driver/gpio.h"

const char *TAG = "ft6336";
SemaphoreHandle_t semTouch;
touch_data_t *touch_data;
void app_readtouch(void *p)
{
    uint8_t buf[FT6336U_TOUCH_MAX_NUM * 6];
    while (1) {
        //wait touch ISR
        xSemaphoreTake(semTouch, pdMS_TO_TICKS(500));//must be a limited time,when not touch,no data feedback
        //I2C Register to x,y,num_touch struct

        //NULL Return
        if (touch_data == NULL)
            continue;
        xSemaphoreTake(semI2C,portMAX_DELAY);
        hal_i2c_read(FT6336U_ADDR,0x03,buf,6);
        hal_i2c_read(FT6336U_ADDR,0x09,buf+6,6);
        xSemaphoreGive(semI2C);

        for (uint16_t i = 0; i < FT6336U_TOUCH_MAX_NUM; ++i) {
            touch_data->y[i] = 319 - (((buf[i * 6] & 0x0f) << 8) | buf[i * 6 + 1])-80;
            touch_data->x[i] = (((buf[i * 6 + 2] & 0x0f) << 8) | buf[i * 6 + 3]);
            touch_data->event[i]=((buf[i * 6])>>6) & 0x03;
        }
    }

}
touch_data_t * ft6336u_read() {
    return touch_data;
}
void ft6336_touch_int_cb(void *arg)
{
    (void)arg;
    xSemaphoreGiveFromISR(semTouch, NULL);
}

void ft6336u_init()
{
    esp_err_t ret;
    //regist Touch ISR
    semTouch = xSemaphoreCreateBinary();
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
    touch_data = (touch_data_t *)calloc(1, sizeof(touch_data_t));
}

