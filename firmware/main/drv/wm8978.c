/**
 * @file wm8978.c
 * @brief Stereo DAC playback with a dedicated device on the shared board I2C bus.
 *
 * wm8978_init() obtains the borrowed bus through board_i2c_get_bus(), which
 * initializes it on first use. The driver retains its codec device handle and
 * leaves the board-owned bus available to the other peripherals.
 */
#include "wm8978.h"

#include <stdbool.h>

#include "driver/i2s_std.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "board_i2c.h"
#include "sysdef.h"

#define WM8978_ADDRESS 0x1a
#define WM8978_I2C_FREQ_HZ 100000
#define WM8978_I2C_TIMEOUT_MS 500

/* Register numbers and values from WM8978 production datasheet rev. 4.5. */
enum {
    REG_RESET = 0,
    REG_POWER1 = 1,
    REG_POWER2 = 2,
    REG_POWER3 = 3,
    REG_INTERFACE = 4,
    REG_CLOCK = 6,
    REG_SAMPLE_RATE = 7,
    REG_DAC_CONTROL = 10,
    REG_LEFT_MIXER = 50,
    REG_RIGHT_MIXER = 51,
    REG_LEFT_HEADPHONE = 52,
    REG_RIGHT_HEADPHONE = 53,
    REG_LEFT_SPEAKER = 54,
};

#define DAC_SOFT_MUTE 0x040
#define OUTPUT_MUTE_0DB 0x079
#define OUTPUT_UPDATE_0DB 0x139

static const char *TAG = "wm8978";
static bool initialized;
static i2c_master_dev_handle_t codec_device;
static i2s_chan_handle_t tx_channel;

static esp_err_t codec_write(uint8_t reg, uint16_t value)
{
    const uint8_t frame[] = {
        (uint8_t)((reg << 1) | ((value >> 8) & 1)),
        (uint8_t)(value & 0xff),
    };
    esp_err_t err = i2c_master_transmit(codec_device, frame, sizeof(frame), WM8978_I2C_TIMEOUT_MS);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "I2C address 0x%02x R%02u = 0x%03x failed: %s",
                 WM8978_ADDRESS, (unsigned)reg, (unsigned)value, esp_err_to_name(err));
    }
    return err;
}

/** @brief Update all active output mutes, preserving the first I2C error. */
static esp_err_t mute_outputs(bool mute)
{
    static const uint8_t registers[] = {
        REG_LEFT_HEADPHONE, REG_RIGHT_HEADPHONE, REG_LEFT_SPEAKER,
    };
    uint16_t value = mute ? OUTPUT_MUTE_0DB | 0x100 : OUTPUT_UPDATE_0DB;
    esp_err_t result = ESP_OK;
    for (size_t i = 0; i < sizeof(registers) / sizeof(registers[0]); ++i) {
        esp_err_t err = codec_write(registers[i], value);
        if (result == ESP_OK) {
            result = err;
        }
    }
    return result;
}

esp_err_t wm8978_init(void)
{
    if (initialized) {
        return ESP_OK;
    }

    esp_err_t err;
    if (codec_device == NULL) {
        i2c_master_bus_handle_t bus;
        err = board_i2c_get_bus(&bus);
        if (err != ESP_OK) {
            return err;
        }
        const i2c_device_config_t device_config = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address = WM8978_ADDRESS,
            .scl_speed_hz = WM8978_I2C_FREQ_HZ,
        };
        err = i2c_master_bus_add_device(bus, &device_config, &codec_device);
        if (err != ESP_OK) {
            return err;
        }
    }

    /* Mute outputs before powering the DAC and output mixers. */
    static const struct {
        uint8_t reg;
        uint16_t value;
    } setup[] = {
        {REG_RESET, 0},
        {REG_LEFT_HEADPHONE, OUTPUT_MUTE_0DB | 0x100},
        {REG_RIGHT_HEADPHONE, OUTPUT_MUTE_0DB | 0x100},
        {REG_LEFT_SPEAKER, OUTPUT_MUTE_0DB | 0x100},
        {REG_DAC_CONTROL, DAC_SOFT_MUTE},
        {REG_INTERFACE, 0x010}, /* I2S, 16-bit, stereo */
        {REG_CLOCK, 0x000},     /* MCLK / 1, codec slave */
        {REG_LEFT_MIXER, 0x001},
        {REG_RIGHT_MIXER, 0x001},
        {REG_POWER3, 0x00f},   /* DACs and output mixers */
        {REG_POWER1, 0x007},   /* VMID 5k, unused I/O buffer */
    };
    for (size_t i = 0; i < sizeof(setup) / sizeof(setup[0]); ++i) {
        err = codec_write(setup[i].reg, setup[i].value);
        if (err != ESP_OK) {
            goto fail;
        }
    }

    /* VMID settling time depends on the board's external capacitor. */
    vTaskDelay(pdMS_TO_TICKS(100));
    static const struct {
        uint8_t reg;
        uint16_t value;
    } outputs[] = {
        {REG_POWER1, 0x00d},   /* bias, I/O buffer, VMID 75k */
        {REG_POWER2, 0x180},   /* LOUT1 and ROUT1 */
        {REG_POWER3, 0x06f},   /* LOUT2, ROUT2, mixers and DACs */
    };
    for (size_t i = 0; i < sizeof(outputs) / sizeof(outputs[0]); ++i) {
        err = codec_write(outputs[i].reg, outputs[i].value);
        if (err != ESP_OK) {
            goto fail;
        }
    }
    initialized = true;
    ESP_LOGI(TAG, "LOUT1, ROUT1 and LOUT2 configured: outputs muted, gain 0 dB");
    return ESP_OK;

fail:
    /* A reset returns every power block to its disabled state. */
    (void)codec_write(REG_RESET, 0);
    return err;
}

esp_err_t wm8978_start(uint32_t sample_rate)
{
    if (!initialized || tx_channel != NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    uint16_t filter_rate;
    switch (sample_rate) {
    case 8000:  filter_rate = 5; break;
    case 11025:
    case 12000: filter_rate = 4; break;
    case 16000: filter_rate = 3; break;
    case 22050:
    case 24000: filter_rate = 2; break;
    case 32000: filter_rate = 1; break;
    case 44100:
    case 48000: filter_rate = 0; break;
    default: return ESP_ERR_NOT_SUPPORTED;
    }

    esp_err_t err = codec_write(REG_SAMPLE_RATE, filter_rate << 1);
    if (err != ESP_OK) {
        return err;
    }

    i2s_chan_config_t channel_config = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_AUTO, I2S_ROLE_MASTER);
    channel_config.dma_desc_num = 6;
    channel_config.dma_frame_num = 480;
    channel_config.auto_clear_after_cb = true;
    err = i2s_new_channel(&channel_config, &tx_channel, NULL);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "I2S channel creation failed: %s", esp_err_to_name(err));
        return err;
    }
    i2s_std_config_t config = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(sample_rate),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = PIN_I2S_MCLK,
            .bclk = PIN_I2S_BCLK,
            .ws = PIN_I2S_LRCK,
            .dout = PIN_I2S_DOUT,
            .din = I2S_GPIO_UNUSED,
        },
    };
    err = i2s_channel_init_std_mode(tx_channel, &config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "I2S standard mode setup failed: %s", esp_err_to_name(err));
        goto delete_channel;
    }
    err = i2s_channel_enable(tx_channel);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "I2S channel enable failed: %s", esp_err_to_name(err));
        goto delete_channel;
    }
    /* Start with silent DMA buffers while the codec clocks settle. */
    vTaskDelay(pdMS_TO_TICKS(10));
    err = mute_outputs(false);
    if (err != ESP_OK) {
        goto disable_channel;
    }
    err = codec_write(REG_DAC_CONTROL, 0);
    if (err != ESP_OK) {
        goto disable_channel;
    }
    ESP_LOGI(TAG, "Playback started: %lu Hz, 16-bit stereo, MCLK %lu Hz",
             (unsigned long)sample_rate, (unsigned long)sample_rate * 256);
    return ESP_OK;

disable_channel:
    (void)mute_outputs(true);
    (void)codec_write(REG_DAC_CONTROL, DAC_SOFT_MUTE);
    (void)i2s_channel_disable(tx_channel);
delete_channel:
    (void)i2s_del_channel(tx_channel);
    tx_channel = NULL;
    return err;
}

esp_err_t wm8978_write(const void *data, size_t length, size_t *written, uint32_t timeout_ms)
{
    if (written != NULL) {
        *written = 0;
    }
    if (data == NULL || written == NULL || length % 4 != 0) {
        return ESP_ERR_INVALID_ARG;
    }
    if (tx_channel == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    return i2s_channel_write(tx_channel, data, length, written, timeout_ms);
}

esp_err_t wm8978_stop(void)
{
    if (tx_channel == NULL) {
        return ESP_OK;
    }
    esp_err_t err = mute_outputs(true);
    esp_err_t mute_err = codec_write(REG_DAC_CONTROL, DAC_SOFT_MUTE);
    if (err == ESP_OK) {
        err = mute_err;
    }
    esp_err_t result = i2s_channel_disable(tx_channel);
    if (err == ESP_OK) {
        err = result;
    }
    if (result == ESP_OK) {
        result = i2s_del_channel(tx_channel);
        if (result == ESP_OK) {
            tx_channel = NULL;
        }
        if (err == ESP_OK) {
            err = result;
        }
    }
    return err;
}
