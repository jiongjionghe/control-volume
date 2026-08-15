#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#define OLED_WIDTH 128
#define OLED_HEIGHT 64

esp_err_t ssd1306_init(void);
void ssd1306_clear(void);
void ssd1306_text(int x, int y, const char *text, bool on);
void ssd1306_text_scaled(int x, int y, const char *text, int scale);
void ssd1306_rect(int x, int y, int width, int height, bool fill);
esp_err_t ssd1306_set_contrast(uint8_t contrast);
esp_err_t ssd1306_set_power(bool on);
esp_err_t ssd1306_show(void);
