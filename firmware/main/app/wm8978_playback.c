/**
 * @file wm8978_playback.c
 * @brief 使用共享 WM8978 驱动循环播放本地生成的 1 kHz 正弦波。
 */
#include "wm8978_playback.h"

#include <stdbool.h>
#include <stdint.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "wm8978.h"

static const char *TAG = "audio_sine";

#define AUDIO_SAMPLE_RATE_HZ 48000
#define TONE_FREQ_HZ 1000
#define TONE_PERIOD_SAMPLES (AUDIO_SAMPLE_RATE_HZ / TONE_FREQ_HZ)
#define TONE_PERIODS_PER_WRITE 20
#define TONE_BUF_SAMPLES (TONE_PERIOD_SAMPLES * 2 * TONE_PERIODS_PER_WRITE)
#define TONE_BUF_BYTES (TONE_BUF_SAMPLES * sizeof(int16_t))

/** 一个周期的 48 点正弦表，幅度 16384（约 -6 dBFS），避免削波 */
static const int16_t s_sine_period[TONE_PERIOD_SAMPLES] = {
        0,  2139,  4240,  6270,  8192,  9974, 11585, 12998,
    14189, 15137, 15826, 16244, 16384, 16244, 15826, 15137,
    14189, 12998, 11585,  9974,  8192,  6270,  4240,  2139,
        0, -2139, -4240, -6270, -8192, -9974, -11585, -12998,
   -14189, -15137, -15826, -16244, -16384, -16244, -15826, -15137,
   -14189, -12998, -11585, -9974, -8192, -6270, -4240, -2139,
};

/** 送 DMA 的缓冲：整数个周期，左右声道交织（L,R,L,R...） */
static int16_t s_tone_buf[TONE_BUF_SAMPLES];

static bool s_playing;

/** @brief 按周期展开正弦表；每次写整周期倍数的数据，相位不会随写入次数漂移。 */
static void wm8978_tone_fill(void)
{
    for (int p = 0; p < TONE_PERIODS_PER_WRITE; ++p) {
        for (int i = 0; i < TONE_PERIOD_SAMPLES; ++i) {
            const int idx = (p * TONE_PERIOD_SAMPLES + i) * 2;
            s_tone_buf[idx]     = s_sine_period[i];   /* 左声道 */
            s_tone_buf[idx + 1] = s_sine_period[i];   /* 右声道 */
        }
    }
}

/** @brief 循环写入 I2S TX；写满 DMA 后阻塞等待，天然与采样率同步。 */
static void wm8978_tone_task(void *arg)
{
    (void)arg;
    esp_err_t err = ESP_OK;

    ESP_LOGI(TAG, "开始循环播放：%d Hz 正弦，%d Hz / 16 bit / 立体声，每次 %u ms",
             TONE_FREQ_HZ, AUDIO_SAMPLE_RATE_HZ,
             (unsigned)(TONE_PERIODS_PER_WRITE * 1000 / TONE_FREQ_HZ));

    while (true) {
        size_t written = 0;
        size_t offset = 0;
        while (offset < TONE_BUF_BYTES) {
            err = wm8978_write((const uint8_t *)s_tone_buf + offset,
                               TONE_BUF_BYTES - offset, &written, 1000);
            offset += written;
            if (err != ESP_OK || written == 0) {
                if (err == ESP_OK) {
                    err = ESP_FAIL;
                }
                break;
            }
        }
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "正弦数据写入失败: %s，已写入 %u 字节，停止播放",
                     esp_err_to_name(err), (unsigned)offset);
            break;
        }
    }

    esp_err_t stop_err = wm8978_stop();
    if (stop_err != ESP_OK) {
        ESP_LOGE(TAG, "停止播放失败: %s", esp_err_to_name(stop_err));
    }
    s_playing = false;
    vTaskDelete(NULL);
}

/* 启动前完成驱动配置，任务只负责连续送入正弦数据。 */
esp_err_t wm8978_playback_start(void)
{
    if (s_playing) {
        return ESP_OK;
    }

    esp_err_t err = wm8978_init();
    if (err != ESP_OK) {
        return err;
    }
    err = wm8978_start(AUDIO_SAMPLE_RATE_HZ);
    if (err != ESP_OK) {
        return err;
    }

    wm8978_tone_fill();
    s_playing = true;
    if (xTaskCreate(wm8978_tone_task, "audio_tone", 4096, NULL, 5, NULL) != pdPASS) {
        ESP_LOGE(TAG, "音频任务创建失败");
        s_playing = false;
        esp_err_t stop_err = wm8978_stop();
        if (stop_err != ESP_OK) {
            ESP_LOGE(TAG, "任务创建失败后停止播放失败: %s", esp_err_to_name(stop_err));
        }
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
