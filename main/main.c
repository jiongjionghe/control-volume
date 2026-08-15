#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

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
#include "nvs_flash.h"
#include "ssd1306.h"

#define ENCODER_A GPIO_NUM_32
#define ENCODER_B GPIO_NUM_33
#define ENCODER_KEY GPIO_NUM_25
#define HID_REPORT_ID_CONSUMER 3
#define HID_CONSUMER_VOLUME_UP 233
#define HID_CONSUMER_VOLUME_DOWN 234
#define HID_CONSUMER_MUTE 226

static const char *TAG = "volume_ble";
static esp_hidd_dev_t *hid_device;
static volatile bool connected;
static SemaphoreHandle_t state_lock;
static int volume_step = 8;
static bool muted;
static bool pairing_reset_notice;

// The shared Espressif GAP helper invokes this optional demo hook after pairing.
void ble_hid_task_start_up(void) {}

static const uint8_t consumer_report_map[] = {
    0x05,0x0c, 0x09,0x01, 0xa1,0x01, 0x85,HID_REPORT_ID_CONSUMER,
    0x09,0xe9, 0x09,0xea, 0x15,0x00, 0x25,0x01,
    0x75,0x01, 0x95,0x02, 0x81,0x02,
    0x09,0xe2, 0x75,0x01, 0x95,0x01, 0x81,0x02,
    0x75,0x05, 0x95,0x01, 0x81,0x03, 0xc0,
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

static void send_consumer(uint16_t usage)
{
    if (!connected || !hid_device) return;
    uint8_t report = 0;
    if (usage == HID_CONSUMER_VOLUME_UP) report = 0x01;
    else if (usage == HID_CONSUMER_VOLUME_DOWN) report = 0x02;
    else if (usage == HID_CONSUMER_MUTE) report = 0x04;
    if (!report) return;
    esp_hidd_dev_input_set(hid_device, 0, HID_REPORT_ID_CONSUMER, &report, 1);
    vTaskDelay(pdMS_TO_TICKS(20));
    report = 0;
    esp_hidd_dev_input_set(hid_device, 0, HID_REPORT_ID_CONSUMER, &report, 1);
}

static void clear_bonds(void)
{
    int count = esp_ble_get_bond_device_num();
    if (count > 0) {
        esp_ble_bond_dev_t *devices = calloc((size_t)count, sizeof(*devices));
        if (devices) {
            int actual = count;
            if (esp_ble_get_bond_device_list(&actual, devices) == ESP_OK) {
                for (int i = 0; i < actual; ++i) esp_ble_remove_bond_device(devices[i].bd_addr);
            }
            free(devices);
        }
    }
    pairing_reset_notice = true;
    esp_hid_ble_gap_adv_start();
}

static void hid_event_callback(void *args, esp_event_base_t base, int32_t id, void *data)
{
    (void)args; (void)base;
    esp_hidd_event_data_t *event = data;
    switch ((esp_hidd_event_t)id) {
        case ESP_HIDD_START_EVENT:
            ESP_LOGI(TAG, "BLE HID started");
            esp_hid_ble_gap_adv_start();
            break;
        case ESP_HIDD_CONNECT_EVENT:
            connected = event->connect.status == ESP_OK;
            pairing_reset_notice = false;
            ESP_LOGI(TAG, "Mac connected: %d", connected);
            break;
        case ESP_HIDD_DISCONNECT_EVENT:
            connected = false;
            ESP_LOGI(TAG, "Disconnected, advertising again");
            esp_hid_ble_gap_adv_start();
            break;
        default:
            break;
    }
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

    while (true) {
        int current = (gpio_get_level(ENCODER_A) << 1) | gpio_get_level(ENCODER_B);
        if (current != previous) {
            accumulator += transitions[(previous << 2) | current];
            previous = current;
            uint16_t usage = 0;
            xSemaphoreTake(state_lock, portMAX_DELAY);
            if (accumulator >= 4) {
                accumulator = 0;
                if (volume_step > 0) volume_step--;
                muted = false;
                usage = HID_CONSUMER_VOLUME_DOWN;
            } else if (accumulator <= -4) {
                accumulator = 0;
                if (volume_step < 16) volume_step++;
                muted = false;
                usage = HID_CONSUMER_VOLUME_UP;
            }
            xSemaphoreGive(state_lock);
            if (usage) send_consumer(usage);
        }

        int key = gpio_get_level(ENCODER_KEY);
        if (key != sampled_key) {
            sampled_key = key;
            key_changed = xTaskGetTickCount();
        } else if (key != stable_key && xTaskGetTickCount() - key_changed >= pdMS_TO_TICKS(30)) {
            stable_key = key;
            if (stable_key == 0) {
                key_down = xTaskGetTickCount();
            } else {
                TickType_t held = xTaskGetTickCount() - key_down;
                if (held >= pdMS_TO_TICKS(3000)) {
                    clear_bonds();
                } else {
                    xSemaphoreTake(state_lock, portMAX_DELAY);
                    muted = !muted;
                    xSemaphoreGive(state_lock);
                    send_consumer(HID_CONSUMER_MUTE);
                }
            }
        }
        /* CONFIG_FREERTOS_HZ is 100, so pdMS_TO_TICKS(1) rounds to zero. */
        vTaskDelay(1);
    }
}

static void display_task(void *unused)
{
    (void)unused;
    char text[24];
    while (true) {
        int step;
        bool is_muted;
        xSemaphoreTake(state_lock, portMAX_DELAY);
        step = volume_step;
        is_muted = muted;
        xSemaphoreGive(state_lock);

        ssd1306_clear();
        ssd1306_text(0, 0, connected ? "BLE:CONNECTED" : "BLE:PAIRING", true);
        snprintf(text, sizeof(text), "VOL:%d/16", step);
        ssd1306_text(0, 17, text, true);
        if (is_muted) ssd1306_text(88, 17, "MUTE", true);
        ssd1306_rect(0, 30, 128, 12, false);
        int width = is_muted ? 0 : step * 7;
        if (width > 0) ssd1306_rect(3, 33, width, 6, true);
        if (pairing_reset_notice) ssd1306_text(0, 50, "PAIR RESET", true);
        else if (!connected) ssd1306_text(0, 50, "SELECT BLE", true);
        else ssd1306_text(0, 50, "READY", true);
        ESP_ERROR_CHECK_WITHOUT_ABORT(ssd1306_show());
        vTaskDelay(pdMS_TO_TICKS(200));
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

    gpio_config_t inputs = {
        .pin_bit_mask = (1ULL << ENCODER_A) | (1ULL << ENCODER_B) | (1ULL << ENCODER_KEY),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&inputs));
    ESP_ERROR_CHECK(ssd1306_init());
    state_lock = xSemaphoreCreateMutex();
    ESP_ERROR_CHECK(state_lock ? ESP_OK : ESP_ERR_NO_MEM);

    ESP_ERROR_CHECK(esp_hid_gap_init(HIDD_BLE_MODE));
    ESP_ERROR_CHECK(esp_hid_ble_gap_adv_init(ESP_HID_APPEARANCE_GENERIC, hid_config.device_name));
    ESP_ERROR_CHECK(esp_ble_gatts_register_callback(esp_hidd_gatts_event_handler));
    ESP_ERROR_CHECK(esp_hidd_dev_init(&hid_config, ESP_HID_TRANSPORT_BLE, hid_event_callback, &hid_device));

    xTaskCreate(encoder_task, "encoder", 4096, NULL, 6, NULL);
    xTaskCreate(display_task, "display", 4096, NULL, 4, NULL);
}
