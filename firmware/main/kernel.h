#pragma once
#include "sysdef.h"
#include "freertos/semphr.h"
#include "esp_err.h"
#include <stddef.h>
#include <stdint.h>

#define ADDR_PSRAM 0x3F800000
#define SIZE_PSRAM 8388608
#define SIZE_SRAM 64*1024
extern spi_device_handle_t hspi2;
extern SemaphoreHandle_t semI2C;
/**
 * @brief Read a register block on the shared I2C bus.
 * @param device_address Seven-bit slave address.
 * @param reg_addr Register address sent before the repeated-start read.
 * @param data Caller-owned destination, valid until this synchronous call returns.
 * @param length Number of bytes to read.
 * @return ESP_OK or the bus/argument error. Serializes callers with semI2C.
 */
esp_err_t hal_i2c_read(uint8_t device_address, uint8_t reg_addr, uint8_t *data, size_t length);
/**
 * @brief Write a register byte followed by a caller-owned payload.
 * @param device_address Seven-bit slave address.
 * @param reg_addr First byte of the device command.
 * @param data Payload, valid until this synchronous call returns.
 * @param length Payload length in bytes.
 * @return ESP_OK or the bus/argument error. Serializes callers with semI2C.
 */
esp_err_t hal_i2c_write(uint8_t device_address, uint8_t reg_addr, const uint8_t *data, size_t length);
void krnl_setup(void *p);
