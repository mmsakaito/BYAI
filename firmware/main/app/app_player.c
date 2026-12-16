#include "app_player.h"
#include "app_shell.h"
#include "ui_theme.h"

#include <dirent.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "driver/sdmmc_host.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "sysdef.h"
#include "wm8978.h"

#define CARD_PATH "/sdcard"
#define BUFFER_FRAMES 1024

typedef enum { CMD_SELECT, CMD_LAST, CMD_STOP, CMD_NEXT } command_type_t;
typedef struct { command_type_t type; size_t index; uint32_t sequence; } command_t;
typedef struct {
    uint32_t sample_rate;
    uint32_t data_size;
    uint16_t channels;
    uint16_t bits;
} wav_t;
typedef struct {
    char **names;
    size_t count;
    size_t selected;
    bool has_selection;
    bool ready;
    uint8_t volume;
    uint16_t peak;
    uint32_t sequence;
    char status[96];
} player_state_t;

static player_state_t state = {.volume = 3};
static QueueHandle_t commands;
static SemaphoreHandle_t state_lock;
static lv_obj_t *root, *file_list, *name_label, *status_label, *volume_label;
static lv_obj_t *left_level, *right_level;
static lv_timer_t *ui_timer;
static uint32_t next_sequence;
static bool list_shown;

static uint16_t le16(const uint8_t *p)
{
    return (uint16_t)p[0] | (uint16_t)p[1] << 8;
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* Validate every chunk against both the RIFF extent and the physical file. */
static const char *read_wav(FILE *file, wav_t *wav)
{
    uint8_t header[16];
    if (fseek(file, 0, SEEK_END) != 0) return "Cannot seek file";
    long length = ftell(file);
    if (length < 12 || fseek(file, 0, SEEK_SET) != 0 || fread(header, 1, 12, file) != 12 ||
        memcmp(header, "RIFF", 4) || memcmp(header + 8, "WAVE", 4)) return "Invalid WAV header";
    uint64_t end = (uint64_t)le32(header + 4) + 8;
    if (end < 12 || end > (uint64_t)length || end > LONG_MAX) return "Truncated WAV";
    bool have_fmt = false, have_data = false;
    long data_offset = 0;
    uint32_t data_size = 0;
    while ((uint64_t)ftell(file) < end) {
        long pos = ftell(file);
        if (pos < 0 || end - (uint64_t)pos < 8 || fread(header, 1, 8, file) != 8) return "Truncated WAV chunk";
        uint32_t size = le32(header + 4);
        uint64_t next = (uint64_t)pos + 8 + size + (size & 1u);
        if (next > end) return "Truncated WAV chunk";
        if (!memcmp(header, "fmt ", 4)) {
            if (have_fmt || size < 16 || fread(header, 1, 16, file) != 16) return "Invalid WAV format";
            uint16_t format = le16(header);
            wav->channels = le16(header + 2);
            wav->sample_rate = le32(header + 4);
            uint32_t byte_rate = le32(header + 8);
            uint16_t align = le16(header + 12);
            wav->bits = le16(header + 14);
            if (format != 1 || (wav->channels != 1 && wav->channels != 2) ||
                (wav->bits != 8 && wav->bits != 16 && wav->bits != 24 && wav->bits != 32)) return "Unsupported WAV format";
            if (!wav->sample_rate || wav->sample_rate > 48000 ||
                align != wav->channels * (wav->bits / 8) ||
                (uint64_t)wav->sample_rate * align != byte_rate) return "Invalid WAV format";
            have_fmt = true;
        } else if (!memcmp(header, "data", 4)) {
            if (have_data) return "Invalid WAV data";
            data_offset = pos + 8;
            data_size = size;
            have_data = true;
        }
        if (fseek(file, (long)next, SEEK_SET) != 0) return "Cannot seek WAV";
    }
    if (!have_fmt || !have_data || data_size % (wav->channels * (wav->bits / 8))) return "Invalid WAV data";
    wav->data_size = data_size;
    if (fseek(file, data_offset, SEEK_SET) != 0) return "Cannot seek WAV";
    return NULL;
}

static int compare_names(const void *a, const void *b)
{
    const char *left = *(char *const *)a, *right = *(char *const *)b;
    int order = strcasecmp(left, right);
    return order ? order : strcmp(left, right);
}

static bool is_wav(const char *name)
{
    size_t length = strlen(name);
    return length >= 4 && !strcasecmp(name + length - 4, ".wav");
}

static void publish(const char *status, uint32_t sequence, bool ready)
{
    xSemaphoreTake(state_lock, portMAX_DELAY);
    snprintf(state.status, sizeof(state.status), "%s", status);
    state.sequence = sequence;
    if (ready) state.ready = true;
    xSemaphoreGive(state_lock);
    ESP_LOGI("player", "%s", status);
}

static const char *load_files(void)
{
    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.max_freq_khz = SDMMC_FREQ_HIGHSPEED;
    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.width = 4;
    slot.clk = PIN_SD_CLK;
    slot.cmd = PIN_SD_CMD;
    slot.d0 = PIN_SD_D0;
    slot.d1 = PIN_SD_D1;
    slot.d2 = PIN_SD_D2;
    slot.d3 = PIN_SD_D3;
    slot.cd = GPIO_NUM_NC;
    slot.wp = GPIO_NUM_NC;
    esp_vfs_fat_sdmmc_mount_config_t config = {
        .format_if_mount_failed = false, .max_files = 4,
    };
    sdmmc_card_t *card;
    esp_err_t err = esp_vfs_fat_sdmmc_mount(CARD_PATH, &host, &slot, &config, &card);
    if (err != ESP_OK) return "TF card mount failed";
    DIR *dir = opendir(CARD_PATH);
    if (!dir) return "Cannot read TF card";
    struct dirent *entry;
    const char *error = NULL;
    while ((entry = readdir(dir)) != NULL) {
        if (!is_wav(entry->d_name)) continue;
        char path[sizeof(CARD_PATH) + sizeof(entry->d_name) + 1];
        snprintf(path, sizeof(path), CARD_PATH "/%s", entry->d_name);
        struct stat info;
        if (stat(path, &info) != 0 || !S_ISREG(info.st_mode)) continue;
        char *name = strdup(entry->d_name);
        if (!name) { error = "Out of memory"; break; }
        char **names = realloc(state.names, (state.count + 1) * sizeof(*names));
        if (!names) { free(name); error = "Out of memory"; break; }
        state.names = names;
        state.names[state.count++] = name;
    }
    closedir(dir);
    if (error) {
        for (size_t i = 0; i < state.count; i++) free(state.names[i]);
        free(state.names);
        state.names = NULL;
        state.count = 0;
        return error;
    }
    if (state.count) qsort(state.names, state.count, sizeof(*state.names), compare_names);
    return state.count ? "Select a WAV file" : "No WAV files";
}

static int16_t sample16(const uint8_t *p, unsigned bits)
{
    if (bits == 8) return (int16_t)(((int)p[0] - 128) * 256);
    if (bits == 16) return (int16_t)le16(p);
    if (bits == 24) return (int16_t)le16(p + 1);
    return (int16_t)le16(p + 2);
}

/**
 * @brief Scale PCM into dual-mono output and return its absolute peak (0..32768).
 * @param volume Linear amplitude percentage in the range 0 through 100.
 * Input and output are caller-owned buffers containing the given frame count.
 */
static uint16_t convert_pcm(const uint8_t *input, int16_t *output, size_t frames,
                            unsigned channels, unsigned bits, unsigned volume)
{
    size_t frame_size = channels * (bits / 8);
    uint16_t peak = 0;
    for (size_t i = 0; i < frames; i++) {
        const uint8_t *sample = input + i * frame_size;
        int32_t mono = sample16(sample, bits);
        if (channels == 2) {
            mono = (mono + sample16(sample + bits / 8, bits)) / 2;
        }
        mono = mono * (int32_t)volume / 100;
        output[i * 2] = (int16_t)mono;
        output[i * 2 + 1] = (int16_t)mono;
        uint16_t magnitude = (uint16_t)(mono < 0 ? -mono : mono);
        if (magnitude > peak) peak = magnitude;
    }
    return peak;
}

static size_t command_selection(command_t command, size_t selected, bool has_selection, size_t count)
{
    if (command.type == CMD_SELECT) return command.index;
    if (!has_selection) return 0;
    if (command.type == CMD_NEXT && selected + 1 < count) return selected + 1;
    if (command.type == CMD_LAST && selected > 0) return selected - 1;
    return selected;
}

static void worker(void *arg)
{
    (void)arg;
    const char *initial = load_files();
    publish(initial, 0, true);
    FILE *file = NULL;
    wav_t wav = {0};
    uint32_t remaining = 0, sequence = 0;
    size_t selected = 0;
    bool has_selection = false, codec_ready = false;
    /* Single worker owns these buffers without consuming its task stack. */
    static uint8_t input[BUFFER_FRAMES * 8];
    static int16_t output[BUFFER_FRAMES * 2];
    for (;;) {
        command_t command;
        if (xQueueReceive(commands, &command, file ? 0 : portMAX_DELAY) == pdTRUE) {
            sequence = command.sequence;
            if (file) {
                fclose(file);
                file = NULL;
            }
            if (codec_ready) {
                esp_err_t stop_err = wm8978_stop();
                if (stop_err != ESP_OK) {
                    publish("Codec stop failed", sequence, false);
                    continue;
                }
            }
            if (command.type == CMD_STOP) {
                publish("Stopped", sequence, false);
                continue;
            }
            if (!state.count || (command.type == CMD_SELECT && command.index >= state.count)) {
                publish("No WAV files", sequence, false);
                continue;
            }
            selected = command_selection(command, selected, has_selection, state.count);
            has_selection = true;
            xSemaphoreTake(state_lock, portMAX_DELAY);
            state.selected = selected;
            state.has_selection = true;
            xSemaphoreGive(state_lock);
            char path[sizeof(CARD_PATH) + 258];
            int path_length = snprintf(path, sizeof(path), CARD_PATH "/%s", state.names[selected]);
            if (path_length < 0 || (size_t)path_length >= sizeof(path) || !(file = fopen(path, "rb"))) {
                publish("Cannot open file", sequence, false);
                continue;
            }
            const char *error = read_wav(file, &wav);
            if (!error && !codec_ready) {
                esp_err_t err = wm8978_init();
                if (err == ESP_OK) codec_ready = true;
                else error = "Codec initialization failed";
            }
            if (!error) {
                esp_err_t err = wm8978_start(wav.sample_rate);
                if (err == ESP_ERR_NOT_SUPPORTED) error = "Unsupported sample rate";
                else if (err != ESP_OK) error = "Codec start failed";
            }
            if (error) {
                fclose(file);
                file = NULL;
                publish(error, sequence, false);
                continue;
            }
            remaining = wav.data_size;
            publish("Playing", sequence, false);
            continue;
        }
        if (!file) continue;
        if (!remaining) {
            memset(output, 0, sizeof(output));
            size_t silence = 2880 * 4;
            esp_err_t err = ESP_OK;
            unsigned stalled = 0;
            while (silence && !uxQueueMessagesWaiting(commands)) {
                size_t written = 0;
                size_t chunk = silence < sizeof(output) ? silence : sizeof(output);
                err = wm8978_write(output, chunk, &written, 50);
                stalled = written ? 0 : stalled + 1;
                if (stalled == 20) { err = ESP_ERR_TIMEOUT; break; }
                silence -= written;
                if (err != ESP_OK && err != ESP_ERR_TIMEOUT) break;
                if (err == ESP_OK && !written) { err = ESP_FAIL; break; }
            }
            if (uxQueueMessagesWaiting(commands)) continue;
            fclose(file);
            file = NULL;
            esp_err_t stop_err = wm8978_stop();
            if (err == ESP_ERR_TIMEOUT && !silence) err = ESP_OK;
            publish(err != ESP_OK ? "Audio write failed" :
                    stop_err == ESP_OK ? "Finished" : "Codec stop failed", sequence, false);
            continue;
        }
        size_t frame_size = wav.channels * (wav.bits / 8);
        size_t bytes = remaining < sizeof(input) ? remaining : sizeof(input);
        size_t max_bytes = BUFFER_FRAMES * frame_size;
        if (bytes > max_bytes) bytes = max_bytes;
        if (fread(input, 1, bytes, file) != bytes) {
            fclose(file);
            file = NULL;
            wm8978_stop();
            publish("WAV read failed", sequence, false);
            continue;
        }
        remaining -= bytes;
        size_t frames = bytes / frame_size;
        xSemaphoreTake(state_lock, portMAX_DELAY);
        unsigned volume = state.volume;
        xSemaphoreGive(state_lock);
        uint16_t peak = convert_pcm(input, output, frames, wav.channels, wav.bits, volume);
        size_t offset = 0, output_bytes = frames * 4;
        unsigned stalled = 0;
        while (offset < output_bytes) {
            size_t written = 0;
            esp_err_t err = wm8978_write((uint8_t *)output + offset, output_bytes - offset, &written, 50);
            stalled = written ? 0 : stalled + 1;
            if (stalled == 20) err = ESP_FAIL;
            offset += written;
            if (written) {
                xSemaphoreTake(state_lock, portMAX_DELAY);
                if (peak > state.peak) state.peak = peak;
                xSemaphoreGive(state_lock);
            }
            if (err != ESP_OK && err != ESP_ERR_TIMEOUT) {
                fclose(file);
                file = NULL;
                wm8978_stop();
                publish("Audio write failed", sequence, false);
                break;
            }
            if (uxQueueMessagesWaiting(commands)) break;
            if (!written && err == ESP_OK) {
                fclose(file);
                file = NULL;
                wm8978_stop();
                publish("Audio write failed", sequence, false);
                break;
            }
        }
    }
}

static void send_command(lv_event_t *event)
{
    command_t command = {0};
    uintptr_t value = (uintptr_t)lv_event_get_user_data(event);
    if (value < 3) command.type = (command_type_t)(value + CMD_LAST);
    else {
        command.type = CMD_SELECT;
        command.index = value - 3;
    }
    command.sequence = next_sequence + 1;
    if (xQueueSend(commands, &command, 0) == pdTRUE) {
        next_sequence = command.sequence;
        lv_label_set_text(status_label, "Working...");
    } else {
        lv_label_set_text(status_label, "Controls busy");
    }
}

/** @brief Publish the slider value without interrupting playback or queuing commands. */
static void change_volume(lv_event_t *event)
{
    unsigned volume = (unsigned)lv_slider_get_value(lv_event_get_target_obj(event));
    xSemaphoreTake(state_lock, portMAX_DELAY);
    state.volume = volume;
    xSemaphoreGive(state_lock);
    lv_label_set_text_fmt(volume_label, "Vol %u%%", volume);
}

static void update_ui(lv_timer_t *timer)
{
    if (lv_obj_is_hidden(root)) return;
    (void)timer;
    xSemaphoreTake(state_lock, portMAX_DELAY);
    player_state_t snapshot = {0};
    /* The worker publishes the immutable file list when ready becomes true. */
    if (state.ready) snapshot = state;
    state.peak = 0;
    xSemaphoreGive(state_lock);
    if (snapshot.ready && !list_shown) {
        for (size_t i = 0; i < snapshot.count; i++) {
            lv_obj_t *button = lv_button_create(file_list);
            lv_obj_set_width(button, lv_pct(100));
            lv_obj_set_height(button, 38);
            lv_obj_set_style_bg_color(button, lv_color_hex(0x202A42), 0);
            lv_obj_set_style_bg_color(button, lv_color_hex(0x354669), LV_STATE_PRESSED);
            lv_obj_set_style_text_color(button, lv_color_hex(0xE8EDFF), 0);
            lv_obj_set_style_radius(button, 12, 0);
            lv_obj_set_style_shadow_width(button, 0, 0);
            lv_obj_t *label = lv_label_create(button);
            lv_label_set_text(label, snapshot.names[i]);
            lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
            lv_obj_set_width(label, lv_pct(100));
            lv_obj_add_event_cb(button, send_command, LV_EVENT_CLICKED, (void *)(uintptr_t)(i + 3));
        }
        list_shown = true;
    }
    if (snapshot.sequence == next_sequence) {
        lv_label_set_text(status_label, snapshot.status);
        if (snapshot.has_selection) lv_label_set_text(name_label, snapshot.names[snapshot.selected]);
    }
    unsigned level = (unsigned)snapshot.peak * 100 / 32768;
    int32_t falling = lv_bar_get_value(left_level) - 10;
    if (falling > (int32_t)level) level = (unsigned)falling;
    lv_bar_set_value(left_level, (int32_t)level, LV_ANIM_OFF);
    lv_bar_set_value(right_level, (int32_t)level, LV_ANIM_OFF);
}

/** @brief Return through the shell on the sole LVGL owner task. */
static void return_to_apps(lv_event_t *event)
{
    (void)event;
    app_shell_show_apps();
}

void app_player_show(bool visible)
{
    if (!root) return;
    lv_obj_set_hidden(root, !visible);
}

esp_err_t app_player(void)
{
    if (commands) return ESP_ERR_INVALID_STATE;
    state_lock = xSemaphoreCreateMutex();
    if (!state_lock) return ESP_ERR_NO_MEM;
    commands = xQueueCreate(32, sizeof(command_t));
    if (!commands) {
        vSemaphoreDelete(state_lock);
        state_lock = NULL;
        return ESP_ERR_NO_MEM;
    }
    root = lv_obj_create(lv_screen_active());
    if (!root) goto fail;
    lv_obj_set_size(root, DISP_HOR, DISP_VER);
    lv_obj_set_pos(root, 0, 0);
    lv_obj_set_style_pad_all(root, 0, 0);
    lv_obj_set_style_border_width(root, 0, 0);
    lv_obj_set_style_radius(root, 0, 0);
    lv_obj_set_style_bg_color(root, lv_color_hex(0x080E1E), 0);
    lv_obj_set_style_text_color(root, lv_color_hex(0xE8EDFF), 0);
    lv_obj_set_scrollable(root, false);
    ui_theme_background(root);
    ui_theme_art(root, UI_ART_COVER, 16, 48);
    lv_obj_t *title = lv_label_create(root);
    lv_label_set_text(title, "Music");
    lv_obj_set_pos(title, 64, 13);
    lv_obj_t *back = lv_button_create(root);
    lv_obj_set_pos(back, 12, 4);
    lv_obj_set_size(back, 40, 36);
    lv_obj_set_style_bg_color(back, lv_color_hex(0x202A42), 0);
    lv_obj_set_style_radius(back, 18, 0);
    lv_obj_set_style_shadow_width(back, 0, 0);
    lv_obj_t *back_label = lv_label_create(back);
    lv_label_set_text(back_label, LV_SYMBOL_LEFT);
    lv_obj_center(back_label);
    lv_obj_add_event_cb(back, return_to_apps, LV_EVENT_CLICKED, NULL);
    name_label = lv_label_create(root);
    status_label = lv_label_create(root);
    file_list = lv_obj_create(root);
    if (!name_label || !status_label || !file_list) goto fail;
#if LV_FONT_SOURCE_HAN_SANS_SC_14_CJK
    lv_obj_set_style_text_font(name_label, &lv_font_source_han_sans_sc_14_cjk, 0);
    lv_obj_set_style_text_font(file_list, &lv_font_source_han_sans_sc_14_cjk, 0);
#endif
    lv_obj_set_pos(name_label, 96, 48);
    lv_obj_set_width(name_label, 208);
    lv_label_set_long_mode(name_label, LV_LABEL_LONG_DOT);
    lv_label_set_text(name_label, "No track selected");
    lv_obj_set_pos(status_label, 96, 72);
    lv_obj_set_width(status_label, 208);
    lv_obj_set_style_text_color(status_label, lv_color_hex(0xACBADD), 0);
    lv_label_set_long_mode(status_label, LV_LABEL_LONG_DOT);
    lv_label_set_text(status_label, "Mounting TF card...");
    lv_obj_set_pos(file_list, 16, 120);
    lv_obj_set_size(file_list, 288, 50);
    lv_obj_set_style_bg_color(file_list, lv_color_hex(0x131D32), 0);
    lv_obj_set_style_border_width(file_list, 0, 0);
    lv_obj_set_style_radius(file_list, 14, 0);
    lv_obj_set_style_pad_all(file_list, 4, 0);
    lv_obj_set_style_pad_row(file_list, 4, 0);
    lv_obj_set_flex_flow(file_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_t *left_label = lv_label_create(root);
    lv_obj_t *right_label = lv_label_create(root);
    left_level = lv_bar_create(root);
    right_level = lv_bar_create(root);
    volume_label = lv_label_create(root);
    lv_obj_t *volume_slider = lv_slider_create(root);
    if (!left_label || !right_label || !left_level || !right_level ||
        !volume_label || !volume_slider) goto fail;
    lv_label_set_text(left_label, "L");
    lv_label_set_text(right_label, "R");
    lv_obj_set_pos(left_label, 96, 91);
    lv_obj_set_pos(right_label, 96, 104);
    lv_obj_set_pos(left_level, 114, 97);
    lv_obj_set_pos(right_level, 114, 110);
    lv_obj_t *levels[] = {left_level, right_level};
    for (unsigned i = 0; i < 2; i++) {
        lv_obj_set_size(levels[i], 184, 4);
        lv_bar_set_range(levels[i], 0, 100);
        lv_obj_set_style_bg_color(levels[i], lv_color_hex(0x28344E), 0);
        lv_obj_set_style_bg_color(levels[i], lv_color_hex(0xB8C7FF), LV_PART_INDICATOR);
    }
    lv_obj_set_pos(volume_label, 16, 178);
    lv_label_set_text_fmt(volume_label, "Vol %u%%", (unsigned)state.volume);
    lv_obj_set_pos(volume_slider, 112, 184);
    lv_obj_set_size(volume_slider, 184, 6);
    lv_obj_set_style_bg_color(volume_slider, lv_color_hex(0x28344E), 0);
    lv_obj_set_style_bg_color(volume_slider, lv_color_hex(0xB8C7FF), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(volume_slider, lv_color_hex(0xE0E6FF), LV_PART_KNOB);
    lv_obj_set_ext_click_area(volume_slider, 10);
    lv_slider_set_range(volume_slider, 0, 100);
    lv_slider_set_value(volume_slider, state.volume, LV_ANIM_OFF);
    lv_obj_add_event_cb(volume_slider, change_volume, LV_EVENT_VALUE_CHANGED, NULL);
    const char *labels[] = {LV_SYMBOL_PREV, LV_SYMBOL_STOP, LV_SYMBOL_NEXT};
    for (uintptr_t i = 0; i < 3; i++) {
        lv_obj_t *button = lv_button_create(root);
        if (!button) goto fail;
        lv_obj_set_pos(button, 16 + (int32_t)(i * 100), 202);
        lv_obj_set_size(button, 88, 34);
        lv_obj_set_style_radius(button, 17, 0);
        lv_obj_set_style_shadow_width(button, 0, 0);
        lv_obj_set_style_bg_color(button, lv_color_hex(i == 1 ? 0xB8C7FF : 0x202A42), 0);
        lv_obj_set_style_text_color(button, lv_color_hex(i == 1 ? 0x152044 : 0xE8EDFF), 0);
        lv_obj_set_style_bg_color(button, lv_color_hex(0x53668D), LV_STATE_PRESSED);
        lv_obj_t *label = lv_label_create(button);
        if (!label) goto fail;
        lv_label_set_text(label, labels[i]);
        lv_obj_center(label);
        lv_obj_add_event_cb(button, send_command, LV_EVENT_CLICKED, (void *)i);
    }
    app_player_show(false);
    ui_timer = lv_timer_create(update_ui, 50, NULL);
    if (!ui_timer) goto fail;
    if (xTaskCreate(worker, "player", 6144, NULL, 6, NULL) != pdPASS) goto fail;
    return ESP_OK;

fail:
    if (ui_timer) { lv_timer_delete(ui_timer); ui_timer = NULL; }
    if (root) { lv_obj_delete(root); root = NULL; }
    vQueueDelete(commands);
    commands = NULL;
    vSemaphoreDelete(state_lock);
    state_lock = NULL;
    return ESP_ERR_NO_MEM;
}
