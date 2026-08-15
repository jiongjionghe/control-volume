#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver/gpio.h"
#include "esp_bt.h"
#include "esp_check.h"
#include "esp_gap_ble_api.h"
#include "esp_gatts_api.h"
#include "esp_hid_gap.h"
#include "esp_hidd.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "ssd1306.h"

#define ENCODER_A GPIO_NUM_32
#define ENCODER_B GPIO_NUM_33
#define ENCODER_KEY GPIO_NUM_25
#define HID_REPORT_ID_CONSUMER 3
#define HID_CONSUMER_VOLUME_UP 233
#define HID_CONSUMER_VOLUME_DOWN 234
#define HID_CONSUMER_MUTE 226
#define HID_CONSUMER_NEXT_TRACK 181
#define HID_CONSUMER_PREV_TRACK 182
#define SETTINGS_COUNT 5
#define MULTI_CLICK_MS 400

static const char *TAG = "volume_ble";
static const uint8_t contrast_values[] = {32, 80, 160, 255};
static const uint16_t sleep_seconds[] = {0, 15, 30, 60, 120};

typedef struct {
    uint8_t brightness;
    uint8_t sleep_option;
    bool reverse_direction;
    uint8_t volume_step;
} device_settings_t;

typedef enum {
    BLE_STATUS_WAITING,
    BLE_STATUS_CONNECTED,
    BLE_STATUS_RECONNECTING,
} ble_status_t;

static esp_hidd_dev_t *hid_device;
static SemaphoreHandle_t state_lock;
static volatile bool connected;
static volatile ble_status_t ble_status = BLE_STATUS_WAITING;
static volatile bool pairing_clear_notice;
static TickType_t pairing_clear_time;
static bool settings_page;
static int settings_item;
static int volume_level = 8;
static bool muted;
static TickType_t last_activity;
static device_settings_t settings = {
    .brightness = 3,
    .sleep_option = 2,
    .reverse_direction = true,
    .volume_step = 1,
};

void ble_hid_task_start_up(void) {}

static const uint8_t consumer_report_map[] = {
    0x05,0x0c, 0x09,0x01, 0xa1,0x01, 0x85,HID_REPORT_ID_CONSUMER,
    0x09,0xe9, 0x09,0xea, 0x09,0xe2, 0x09,0xb5, 0x09,0xb6,
    0x15,0x00, 0x25,0x01, 0x75,0x01, 0x95,0x05, 0x81,0x02,
    0x75,0x03, 0x95,0x01, 0x81,0x03, 0xc0,
};

static esp_hid_raw_report_map_t report_maps[] = {{
    .data = consumer_report_map,
    .len = sizeof(consumer_report_map),
}};

static esp_hid_device_config_t hid_config = {
    .vendor_id = 0x303A,
    .product_id = 0x4001,
    .version = 0x0100,
    .device_name = "VolumeESP32",
    .manufacturer_name = "VolumeESP32",
    .serial_number = "VOL-ESP32-01",
    .report_maps = report_maps,
    .report_maps_len = 1,
};

static void load_settings(void)
{
    nvs_handle_t nvs;
    if (nvs_open("volume", NVS_READONLY, &nvs) != ESP_OK) return;
    uint8_t value;
    if (nvs_get_u8(nvs, "bright", &value) == ESP_OK && value < 4) settings.brightness = value;
    if (nvs_get_u8(nvs, "sleep", &value) == ESP_OK && value < 5) settings.sleep_option = value;
    if (nvs_get_u8(nvs, "reverse", &value) == ESP_OK) settings.reverse_direction = value != 0;
    if (nvs_get_u8(nvs, "step", &value) == ESP_OK && value >= 1 && value <= 4) settings.volume_step = value;
    nvs_close(nvs);
}

static void save_settings(void)
{
    nvs_handle_t nvs;
    if (nvs_open("volume", NVS_READWRITE, &nvs) != ESP_OK) return;
    nvs_set_u8(nvs, "bright", settings.brightness);
    nvs_set_u8(nvs, "sleep", settings.sleep_option);
    nvs_set_u8(nvs, "reverse", settings.reverse_direction);
    nvs_set_u8(nvs, "step", settings.volume_step);
    nvs_commit(nvs);
    nvs_close(nvs);
}

static void send_consumer(uint16_t usage, int repeats)
{
    if (!connected || !hid_device) return;
    uint8_t report = usage == HID_CONSUMER_VOLUME_UP ? 0x01 :
                     usage == HID_CONSUMER_VOLUME_DOWN ? 0x02 :
                     usage == HID_CONSUMER_MUTE ? 0x04 :
                     usage == HID_CONSUMER_NEXT_TRACK ? 0x08 :
                     usage == HID_CONSUMER_PREV_TRACK ? 0x10 : 0;
    for (int i = 0; report && i < repeats; ++i) {
        esp_hidd_dev_input_set(hid_device, 0, HID_REPORT_ID_CONSUMER, &report, 1);
        vTaskDelay(pdMS_TO_TICKS(20));
        uint8_t release = 0;
        esp_hidd_dev_input_set(hid_device, 0, HID_REPORT_ID_CONSUMER, &release, 1);
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

static void clear_bonds(void)
{
    int count = esp_ble_get_bond_device_num();
    if (count > 0) {
        esp_ble_bond_dev_t *devices = calloc((size_t)count, sizeof(*devices));
        if (devices) {
            int actual = count;
            if (esp_ble_get_bond_device_list(&actual, devices) == ESP_OK)
                for (int i = 0; i < actual; ++i) esp_ble_remove_bond_device(devices[i].bd_addr);
            free(devices);
        }
    }
    connected = false;
    ble_status = BLE_STATUS_WAITING;
    pairing_clear_notice = true;
    pairing_clear_time = xTaskGetTickCount();
    esp_hid_ble_gap_adv_start();
}

static void hid_event_callback(void *args, esp_event_base_t base, int32_t id, void *data)
{
    (void)args; (void)base;
    esp_hidd_event_data_t *event = data;
    switch ((esp_hidd_event_t)id) {
        case ESP_HIDD_START_EVENT:
            ESP_LOGI(TAG, "BLE HID started");
            ble_status = BLE_STATUS_WAITING;
            esp_hid_ble_gap_adv_start();
            break;
        case ESP_HIDD_CONNECT_EVENT:
            connected = event->connect.status == ESP_OK;
            if (connected) {
                ble_status = BLE_STATUS_CONNECTED;
                pairing_clear_notice = false;
            }
            ESP_LOGI(TAG, "Host connected: %d", connected);
            break;
        case ESP_HIDD_DISCONNECT_EVENT:
            connected = false;
            ble_status = pairing_clear_notice ? BLE_STATUS_WAITING : BLE_STATUS_RECONNECTING;
            ESP_LOGI(TAG, "Disconnected, advertising again");
            esp_hid_ble_gap_adv_start();
            break;
        default:
            break;
    }
}

static void settings_press(void)
{
    switch (settings_item) {
        case 0: settings.brightness = (settings.brightness + 1) % 4; break;
        case 1: settings.sleep_option = (settings.sleep_option + 1) % 5; break;
        case 2: settings.reverse_direction = !settings.reverse_direction; break;
        case 3: settings.volume_step = settings.volume_step % 4 + 1; break;
        case 4: clear_bonds(); break;
        default: break;
    }
    save_settings();
}

static void encoder_detent(int direction)
{
    last_activity = xTaskGetTickCount();
    xSemaphoreTake(state_lock, portMAX_DELAY);
    if (settings_page) {
        settings_item = (settings_item + direction + SETTINGS_COUNT) % SETTINGS_COUNT;
        xSemaphoreGive(state_lock);
        return;
    }
    bool increase = settings.reverse_direction ? direction < 0 : direction > 0;
    int step = settings.volume_step;
    volume_level += increase ? step : -step;
    if (volume_level > 16) volume_level = 16;
    if (volume_level < 0) volume_level = 0;
    muted = false;
    xSemaphoreGive(state_lock);
    send_consumer(increase ? HID_CONSUMER_VOLUME_UP : HID_CONSUMER_VOLUME_DOWN, step);
}

static void encoder_task(void *unused)
{
    (void)unused;
    static const int8_t transitions[16] = {0,-1,1,0, 1,0,0,-1, -1,0,0,1, 0,1,-1,0};
    int previous = (gpio_get_level(ENCODER_A) << 1) | gpio_get_level(ENCODER_B);
    int accumulator = 0;
    int stable_key = gpio_get_level(ENCODER_KEY);
    int sampled_key = stable_key;
    TickType_t key_changed = xTaskGetTickCount();
    TickType_t key_down = 0;
    TickType_t last_click = 0;
    int click_count = 0;

    while (true) {
        int current = (gpio_get_level(ENCODER_A) << 1) | gpio_get_level(ENCODER_B);
        if (current != previous) {
            accumulator += transitions[(previous << 2) | current];
            previous = current;
            if (accumulator >= 4) { accumulator = 0; encoder_detent(1); }
            else if (accumulator <= -4) { accumulator = 0; encoder_detent(-1); }
        }

        int key = gpio_get_level(ENCODER_KEY);
        if (key != sampled_key) {
            sampled_key = key;
            key_changed = xTaskGetTickCount();
        } else if (key != stable_key && xTaskGetTickCount() - key_changed >= pdMS_TO_TICKS(30)) {
            stable_key = key;
            if (stable_key == 0) {
                key_down = xTaskGetTickCount();
                last_activity = key_down;
            } else {
                TickType_t held = xTaskGetTickCount() - key_down;
                last_activity = xTaskGetTickCount();
                if (held >= pdMS_TO_TICKS(1500)) {
                    click_count = 0;
                    xSemaphoreTake(state_lock, portMAX_DELAY);
                    settings_page = !settings_page;
                    xSemaphoreGive(state_lock);
                    save_settings();
                } else if (settings_page) {
                    xSemaphoreTake(state_lock, portMAX_DELAY);
                    settings_press();
                    xSemaphoreGive(state_lock);
                } else {
                    click_count++;
                    last_click = xTaskGetTickCount();
                }
            }
        }
        if (click_count > 0 &&
            xTaskGetTickCount() - last_click >= pdMS_TO_TICKS(MULTI_CLICK_MS)) {
            if (click_count == 1) {
                xSemaphoreTake(state_lock, portMAX_DELAY);
                muted = !muted;
                xSemaphoreGive(state_lock);
                send_consumer(HID_CONSUMER_MUTE, 1);
            } else if (click_count == 2) {
                send_consumer(HID_CONSUMER_NEXT_TRACK, 1);
            } else {
                send_consumer(HID_CONSUMER_PREV_TRACK, 1);
            }
            click_count = 0;
        }
        vTaskDelay(1);
    }
}

static void draw_main_page(int level, bool is_muted, ble_status_t status, bool clear_notice)
{
    char number[12];
    int percent = (level * 100 + 8) / 16;
    snprintf(number, sizeof(number), "%d", percent);
    const char *status_text = clear_notice ? "BLE:CLEAR" :
                              status == BLE_STATUS_CONNECTED ? "BLE:ON" :
                              status == BLE_STATUS_RECONNECTING ? "BLE:RETRY" : "BLE:WAIT";
    int badge_width = (int)strlen(status_text) * 6 + 5;
    ssd1306_rect(0, 0, badge_width, 10, true);
    ssd1306_text(3, 1, status_text, false);
    if (is_muted) {
        ssd1306_rect(94, 0, 34, 10, true);
        ssd1306_text(99, 1, "MUTE", false);
    }
    int number_width = (int)strlen(number) * 18;
    int group_width = number_width + 10;
    int number_x = (128 - group_width) / 2;
    ssd1306_text_scaled(number_x, 13, number, 3);
    ssd1306_text(number_x + number_width + 2, 27, "%", true);
    ssd1306_rect(4, 39, 120, 12, false);
    int width = is_muted ? 0 : (level * 116) / 16;
    if (width > 0) ssd1306_rect(6, 41, width, 8, true);
    ssd1306_text(0, 56, clear_notice ? "PAIR CLEARED" :
                  status == BLE_STATUS_RECONNECTING ? "RECONNECTING" :
                  status == BLE_STATUS_WAITING ? "SELECT BLE" : "HOLD:SET", true);
}

static void draw_settings_page(int selected)
{
    static const char *labels[] = {"BRIGHT", "SLEEP", "DIR", "STEP", "CLEAR"};
    char value[12];
    ssd1306_rect(0, 0, 128, 9, true);
    ssd1306_text(39, 1, "SETTINGS", false);
    for (int i = 0; i < SETTINGS_COUNT; ++i) {
        int y = 11 + i * 10;
        if (i == 0) snprintf(value, sizeof(value), "%d", settings.brightness + 1);
        else if (i == 1) {
            if (sleep_seconds[settings.sleep_option] == 0) snprintf(value, sizeof(value), "OFF");
            else snprintf(value, sizeof(value), "%dS", sleep_seconds[settings.sleep_option]);
        } else if (i == 2) snprintf(value, sizeof(value), "%s", settings.reverse_direction ? "REV" : "NORM");
        else if (i == 3) snprintf(value, sizeof(value), "X%d", settings.volume_step);
        else snprintf(value, sizeof(value), "PRESS");
        bool selected_row = i == selected;
        if (selected_row) ssd1306_rect(1, y - 1, 126, 9, true);
        ssd1306_text(5, y, labels[i], !selected_row);
        ssd1306_text(88, y, value, !selected_row);
    }
}

static void display_task(void *unused)
{
    (void)unused;
    bool screen_on = true;
    uint8_t applied_contrast = 255;
    while (true) {
        int level, selected;
        bool is_muted, is_settings, clear_notice;
        ble_status_t status;
        uint8_t brightness, sleep_option;
        xSemaphoreTake(state_lock, portMAX_DELAY);
        level = volume_level;
        is_muted = muted;
        is_settings = settings_page;
        selected = settings_item;
        brightness = settings.brightness;
        sleep_option = settings.sleep_option;
        xSemaphoreGive(state_lock);

        clear_notice = pairing_clear_notice;
        if (clear_notice && xTaskGetTickCount() - pairing_clear_time >= pdMS_TO_TICKS(3000)) {
            pairing_clear_notice = false;
            ble_status = BLE_STATUS_WAITING;
            clear_notice = false;
        }
        status = ble_status;

        TickType_t idle = xTaskGetTickCount() - last_activity;
        bool should_sleep = !is_settings && sleep_seconds[sleep_option] > 0 &&
                            idle >= pdMS_TO_TICKS((uint32_t)sleep_seconds[sleep_option] * 1000U);
        if (should_sleep && screen_on) {
            ssd1306_set_power(false);
            screen_on = false;
        } else if (!should_sleep) {
            if (!screen_on) { ssd1306_set_power(true); screen_on = true; }
            if (applied_contrast != contrast_values[brightness]) {
                applied_contrast = contrast_values[brightness];
                ssd1306_set_contrast(applied_contrast);
            }
            ssd1306_clear();
            if (is_settings) draw_settings_page(selected);
            else draw_main_page(level, is_muted, status, clear_notice);
            ESP_ERROR_CHECK_WITHOUT_ABORT(ssd1306_show());
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

void app_main(void)
{
    esp_err_t error = nvs_flash_init();
    if (error == ESP_ERR_NVS_NO_FREE_PAGES || error == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        error = nvs_flash_init();
    }
    ESP_ERROR_CHECK(error);
    load_settings();

    gpio_config_t inputs = {
        .pin_bit_mask = (1ULL << ENCODER_A) | (1ULL << ENCODER_B) | (1ULL << ENCODER_KEY),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&inputs));
    ESP_ERROR_CHECK(ssd1306_init());
    ESP_ERROR_CHECK(ssd1306_set_contrast(contrast_values[settings.brightness]));
    state_lock = xSemaphoreCreateMutex();
    ESP_ERROR_CHECK(state_lock ? ESP_OK : ESP_ERR_NO_MEM);
    last_activity = xTaskGetTickCount();

    ESP_ERROR_CHECK(esp_hid_gap_init(HIDD_BLE_MODE));
    ESP_ERROR_CHECK(esp_hid_ble_gap_adv_init(ESP_HID_APPEARANCE_GENERIC, hid_config.device_name));
    ESP_ERROR_CHECK(esp_ble_gatts_register_callback(esp_hidd_gatts_event_handler));
    ESP_ERROR_CHECK(esp_hidd_dev_init(&hid_config, ESP_HID_TRANSPORT_BLE, hid_event_callback, &hid_device));

    xTaskCreate(encoder_task, "encoder", 4096, NULL, 6, NULL);
    xTaskCreate(display_task, "display", 4096, NULL, 4, NULL);
}
