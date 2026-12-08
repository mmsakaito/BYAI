#pragma once
#include "sysdef.h"
#include "include/tlsf.h"
#include "esp_err.h"
#include <stddef.h>
#include <stdint.h>

#define ADDR_PSRAM 0x3F800000
#define SIZE_PSRAM 8388608
#define SIZE_SRAM 64*1024
extern spi_device_handle_t hspi2;
extern SemaphoreHandle_t semI2C;
esp_err_t hal_i2c_read(uint8_t device_address, uint8_t reg_addr, uint8_t *data, size_t length);
void krnl_setup(void *p);
