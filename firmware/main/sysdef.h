#pragma once
#include "stdio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "soc/gpio_num.h"
#include "driver/spi_master.h"

/*定义外设*/
#define PIN_SPI2_SCK GPIO_NUM_41
#define PIN_SPI2_MOSI GPIO_NUM_42
#define PIN_SPI2_CS GPIO_NUM_5
#define PIN_SPI2_RS GPIO_NUM_2
/* FT6336U INT 为低电平有效；空闲上拉，下降沿表示触摸事件。 */
#define PIN_FT6336_INT GPIO_NUM_40
/* BOOT button, active low. */
#define PIN_BOOT0 GPIO_NUM_0
/* WM8978 I2S and TF SDMMC wiring supplied for the target board. */
#define PIN_I2S_MCLK GPIO_NUM_17
#define PIN_I2S_BCLK GPIO_NUM_6
#define PIN_I2S_DOUT GPIO_NUM_16
#define PIN_I2S_DIN GPIO_NUM_15
#define PIN_I2S_LRCK GPIO_NUM_7
#define PIN_SD_CD GPIO_NUM_9
#define PIN_SD_D1 GPIO_NUM_10
#define PIN_SD_D0 GPIO_NUM_11
#define PIN_SD_CLK GPIO_NUM_12
#define PIN_SD_CMD GPIO_NUM_13
#define PIN_SD_D3 GPIO_NUM_14
#define PIN_SD_D2 GPIO_NUM_21
/*定义一些常见函数*/
#define delay_ms(x) vTaskDelay(pdMS_TO_TICKS(x))

#define DISP_HOR 320
#define DISP_VER 240