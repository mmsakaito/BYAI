#pragma once
#include "stdio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "soc/gpio_num.h"
#include "driver/spi_master.h"
/*include app*/
#include "app_test.h"

/*定义外设*/
#define PIN_SPI2_SCK GPIO_NUM_41
#define PIN_SPI2_MOSI GPIO_NUM_42
#define PIN_SPI2_CS GPIO_NUM_5
#define PIN_SPI2_RS GPIO_NUM_2
/* FT6336U INT 为低电平有效；空闲上拉，下降沿表示触摸事件。 */
#define PIN_FT6336_INT GPIO_NUM_40
/*定义一些常见函数*/
#define delay_ms(x) vTaskDelay(pdMS_TO_TICKS(x))

#define DISP_HOR 320
#define DISP_VER 240