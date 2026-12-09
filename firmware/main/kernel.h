/**
 * @file kernel.h
 * @brief 显示 SPI 初始化入口及共享设备句柄。
 */
#pragma once
#include "sysdef.h"
#include "freertos/semphr.h"
#include "esp_err.h"
#include <stddef.h>
#include <stdint.h>

/* 历史板级内存地址及容量常量；运行时容量由堆接口查询，分配由调用方执行。 */
#define ADDR_PSRAM 0x3F800000
#define SIZE_PSRAM 8388608
#define SIZE_SRAM 64 * 1024
/** @brief SPI2 屏幕设备借用句柄；初始为 NULL，不得由使用方删除。 */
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
/**
 * @brief 借用共享 I2C 总线，初始化 80 MHz SPI2 及屏幕 D/C 输出。
 * @param p 未使用，传 NULL。
 * @note 启动流程串行调用一次，资源保留至重启；失败时记录错误并返回。
 *       调用后通过 hspi2 检查屏幕设备是否创建成功。
 */
void krnl_setup(void *p);
