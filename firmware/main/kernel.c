/**
 * @file kernel.c
 * @brief 配置显示使用的 SPI2 总线、设备及 D/C GPIO。
 * @copyright Copyright (c) <2026> <BYAI Group>
 */
#include "kernel.h"
#include "board_i2c.h"

#include <stddef.h>

#include "esp_log.h"
#include "driver/spi_master.h"
#include "sysdef.h"
#include "driver/i2c_master.h"
#include "ft6336.h"
#include "driver/gpio.h"
typedef void (*vptr)(void *);

SemaphoreHandle_t semI2C;
void SysLoadApp() {
	
}
extern void cb_spi2_irq(spi_transaction_t *t);
spi_device_handle_t hspi2;

static i2c_master_bus_handle_t s_i2c_bus;
void krnl_setup(void *p) {
	(void)p;
	esp_err_t ret = board_i2c_get_bus(&s_i2c_bus);
	if (ret != ESP_OK) {
		ESP_LOGE("kernel", "I2C bus initialization failed: %s", esp_err_to_name(ret));
		return;
	}
	semI2C = xQueueCreateMutex(queueQUEUE_TYPE_MUTEX);
	if (semI2C == NULL) {
		ESP_LOGE("kernel", "I2C mutex creation failed");
		return;
	}

	spi_bus_config_t scfg = {
		.miso_io_num = -1,
		.mosi_io_num = PIN_SPI2_MOSI,
		.sclk_io_num = PIN_SPI2_SCK,
		.quadhd_io_num = -1,
		.quadwp_io_num = -1,
		.max_transfer_sz = DISP_HOR * 40 * 2,
		.flags = SPICOMMON_BUSFLAG_MASTER,
	};
	ret = spi_bus_initialize(SPI2_HOST, &scfg, SPI_DMA_CH_AUTO);
	if (ret != ESP_OK) {
		ESP_LOGE("kernel", "SPI bus initialization failed: %s", esp_err_to_name(ret));
		return;
	}
	spi_device_interface_config_t scfg2 = {
		.mode = 0,
		.clock_speed_hz = SPI_MASTER_FREQ_80M,
		.queue_size = 8,
		.spics_io_num = PIN_SPI2_CS,
		.post_cb = NULL,
	};
	ret = spi_bus_add_device(SPI2_HOST, &scfg2, &hspi2);
	if (ret != ESP_OK) {
		ESP_LOGE("kernel", "SPI device initialization failed: %s", esp_err_to_name(ret));
		hspi2 = NULL;
		return;
	}
	gpio_config_t gc = {
		.pull_down_en = false,
		.pull_up_en = false,
		.intr_type = GPIO_INTR_DISABLE,
		.mode = GPIO_MODE_OUTPUT,
		.pin_bit_mask = (1ULL << PIN_SPI2_RS),
	};
	ret = gpio_config(&gc);
	if (ret == ESP_OK) ret = gpio_set_level(PIN_SPI2_RS, 1);
	if (ret != ESP_OK) ESP_LOGE("kernel", "D/C GPIO initialization failed: %s", esp_err_to_name(ret));
}

/** @brief Get a cached device handle while the caller holds semI2C. */
static esp_err_t i2c_get_device(uint8_t address, i2c_master_dev_handle_t *device)
{
    static i2c_master_dev_handle_t devices[128];
    if (devices[address] == NULL) {
        const i2c_device_config_t config = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address = address,
            .scl_speed_hz = 400000,
        };
        esp_err_t err = i2c_master_bus_add_device(s_i2c_bus, &config, &devices[address]);
        if (err != ESP_OK) return err;
    }
    *device = devices[address];
    return ESP_OK;
}

esp_err_t hal_i2c_read(uint8_t device_address, uint8_t reg_addr, uint8_t *data, size_t length)
{
    if (device_address > 0x7f || data == NULL || length == 0) return ESP_ERR_INVALID_ARG;
    if (s_i2c_bus == NULL || semI2C == NULL) return ESP_ERR_INVALID_STATE;
    if (xSemaphoreTake(semI2C, pdMS_TO_TICKS(100)) != pdTRUE) return ESP_ERR_TIMEOUT;
    i2c_master_dev_handle_t device;
    esp_err_t err = i2c_get_device(device_address, &device);
    if (err == ESP_OK) {
        err = i2c_master_transmit_receive(device, &reg_addr, 1, data, length, 100);
    }
    xSemaphoreGive(semI2C);
    return err;
}

esp_err_t hal_i2c_write(uint8_t device_address, uint8_t reg_addr, const uint8_t *data, size_t length)
{
    if (device_address > 0x7f || data == NULL || length == 0) return ESP_ERR_INVALID_ARG;
    if (s_i2c_bus == NULL || semI2C == NULL) return ESP_ERR_INVALID_STATE;
    if (xSemaphoreTake(semI2C, pdMS_TO_TICKS(100)) != pdTRUE) return ESP_ERR_TIMEOUT;
    i2c_master_dev_handle_t device;
    esp_err_t err = i2c_get_device(device_address, &device);
    if (err == ESP_OK) {
        i2c_master_transmit_multi_buffer_info_t buffers[] = {
            {.write_buffer = &reg_addr, .buffer_size = 1},
            {.write_buffer = data, .buffer_size = length},
        };
        err = i2c_master_multi_buffer_transmit(device, buffers, 2, 100);
    }
    xSemaphoreGive(semI2C);
    return err;
}
