#pragma once

#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

/**
 * @brief Configure stereo DAC playback through LOUT1, ROUT1 and LOUT2.
 *
 * Borrows the shared board I2C bus and retains a dedicated codec device handle.
 * Calls, including the first board bus initialization, must be serialized by
 * the audio worker.
 * Outputs remain muted until wm8978_start() enables the I2S clocks.
 * @return ESP_OK on success, otherwise the underlying I2C error.
 */
esp_err_t wm8978_init(void);

/**
 * @brief Start stereo, signed 16-bit PCM playback at the given sample rate.
 * @param sample_rate Sample rate in Hz.
 * @return ESP_OK on success, or an ESP-IDF error.
 */
esp_err_t wm8978_start(uint32_t sample_rate);

/**
 * @brief Write interleaved stereo PCM frames to the output.
 * @param data PCM data buffer.
 * @param length Number of bytes to write, in complete four-byte frames.
 * @param written Number of bytes accepted, including on timeout.
 * @param timeout_ms Maximum time to wait in milliseconds.
 * @return ESP_OK on success, or an ESP-IDF error.
 */
esp_err_t wm8978_write(const void *data, size_t length, size_t *written, uint32_t timeout_ms);

/**
 * @brief Mute LOUT1, ROUT1 and LOUT2, then discard queued samples.
 * @return ESP_OK on success, or the first codec or I2S error encountered.
 */
esp_err_t wm8978_stop(void);
