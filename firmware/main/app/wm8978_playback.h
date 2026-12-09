/**
 * @file    wm8978_playback.h
 * @brief   使用共享 WM8978 驱动播放本地生成的 1 kHz 正弦波。
 *
 * @note    48 kHz / 16 bit / 立体声，经 LOUT1、ROUT1 和 LOUT2 输出。
 */
#pragma once

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 配置驱动并创建任务，循环输出 1 kHz 正弦波。
 * @return ESP_OK 表示任务已创建或已经运行，否则返回驱动或任务创建错误。
 * @note 由单一调用方串行启动。驱动借用板级共享 I2C 总线，先配置 codec，
 *       再启用 I2S。任务写入失败时静音并释放 I2S 通道。
 */
esp_err_t wm8978_playback_start(void);

#ifdef __cplusplus
}
#endif
