#include "ssd1306.h"

#include <ctype.h>
#include <string.h>
#include "driver/i2c_master.h"
#include "esp_check.h"

#define OLED_SDA GPIO_NUM_21
#define OLED_SCL GPIO_NUM_22
#define OLED_ADDRESS 0x3C

static i2c_master_bus_handle_t bus;
static i2c_master_dev_handle_t dev;
static uint8_t buffer[OLED_WIDTH * OLED_HEIGHT / 8];

static esp_err_t command(uint8_t value)
{
    uint8_t data[] = {0x00, value};
    return i2c_master_transmit(dev, data, sizeof(data), 100);
}

static void pixel(int x, int y, bool on)
{
    if (x < 0 || x >= OLED_WIDTH || y < 0 || y >= OLED_HEIGHT) return;
    uint8_t *cell = &buffer[x + (y / 8) * OLED_WIDTH];
    uint8_t mask = 1U << (y & 7);
    if (on) *cell |= mask;
    else *cell &= (uint8_t)~mask;
}

static void glyph(char c, uint8_t out[5])
{
    memset(out, 0, 5);
    if (c >= 'a' && c <= 'z') c = (char)toupper((unsigned char)c);
    switch (c) {
        case '0': { uint8_t v[] = {0x3e,0x51,0x49,0x45,0x3e}; memcpy(out,v,5); break; }
        case '1': { uint8_t v[] = {0x00,0x42,0x7f,0x40,0x00}; memcpy(out,v,5); break; }
        case '2': { uint8_t v[] = {0x42,0x61,0x51,0x49,0x46}; memcpy(out,v,5); break; }
        case '3': { uint8_t v[] = {0x21,0x41,0x45,0x4b,0x31}; memcpy(out,v,5); break; }
        case '4': { uint8_t v[] = {0x18,0x14,0x12,0x7f,0x10}; memcpy(out,v,5); break; }
        case '5': { uint8_t v[] = {0x27,0x45,0x45,0x45,0x39}; memcpy(out,v,5); break; }
        case '6': { uint8_t v[] = {0x3c,0x4a,0x49,0x49,0x30}; memcpy(out,v,5); break; }
        case '7': { uint8_t v[] = {0x01,0x71,0x09,0x05,0x03}; memcpy(out,v,5); break; }
        case '8': { uint8_t v[] = {0x36,0x49,0x49,0x49,0x36}; memcpy(out,v,5); break; }
        case '9': { uint8_t v[] = {0x06,0x49,0x49,0x29,0x1e}; memcpy(out,v,5); break; }
        case 'A': { uint8_t v[] = {0x7e,0x11,0x11,0x11,0x7e}; memcpy(out,v,5); break; }
        case 'B': { uint8_t v[] = {0x7f,0x49,0x49,0x49,0x36}; memcpy(out,v,5); break; }
        case 'C': { uint8_t v[] = {0x3e,0x41,0x41,0x41,0x22}; memcpy(out,v,5); break; }
        case 'D': { uint8_t v[] = {0x7f,0x41,0x41,0x22,0x1c}; memcpy(out,v,5); break; }
        case 'E': { uint8_t v[] = {0x7f,0x49,0x49,0x49,0x41}; memcpy(out,v,5); break; }
        case 'F': { uint8_t v[] = {0x7f,0x09,0x09,0x09,0x01}; memcpy(out,v,5); break; }
        case 'G': { uint8_t v[] = {0x3e,0x41,0x49,0x49,0x7a}; memcpy(out,v,5); break; }
        case 'H': { uint8_t v[] = {0x7f,0x08,0x08,0x08,0x7f}; memcpy(out,v,5); break; }
        case 'I': { uint8_t v[] = {0x00,0x41,0x7f,0x41,0x00}; memcpy(out,v,5); break; }
        case 'L': { uint8_t v[] = {0x7f,0x40,0x40,0x40,0x40}; memcpy(out,v,5); break; }
        case 'M': { uint8_t v[] = {0x7f,0x02,0x0c,0x02,0x7f}; memcpy(out,v,5); break; }
        case 'N': { uint8_t v[] = {0x7f,0x04,0x08,0x10,0x7f}; memcpy(out,v,5); break; }
        case 'O': { uint8_t v[] = {0x3e,0x41,0x41,0x41,0x3e}; memcpy(out,v,5); break; }
        case 'P': { uint8_t v[] = {0x7f,0x09,0x09,0x09,0x06}; memcpy(out,v,5); break; }
        case 'R': { uint8_t v[] = {0x7f,0x09,0x19,0x29,0x46}; memcpy(out,v,5); break; }
        case 'S': { uint8_t v[] = {0x46,0x49,0x49,0x49,0x31}; memcpy(out,v,5); break; }
        case 'T': { uint8_t v[] = {0x01,0x01,0x7f,0x01,0x01}; memcpy(out,v,5); break; }
        case 'U': { uint8_t v[] = {0x3f,0x40,0x40,0x40,0x3f}; memcpy(out,v,5); break; }
        case 'V': { uint8_t v[] = {0x1f,0x20,0x40,0x20,0x1f}; memcpy(out,v,5); break; }
        case 'W': { uint8_t v[] = {0x7f,0x20,0x18,0x20,0x7f}; memcpy(out,v,5); break; }
        case 'X': { uint8_t v[] = {0x63,0x14,0x08,0x14,0x63}; memcpy(out,v,5); break; }
        case 'Y': { uint8_t v[] = {0x07,0x08,0x70,0x08,0x07}; memcpy(out,v,5); break; }
        case '%': { uint8_t v[] = {0x63,0x13,0x08,0x64,0x63}; memcpy(out,v,5); break; }
        case ':': { uint8_t v[] = {0x00,0x36,0x36,0x00,0x00}; memcpy(out,v,5); break; }
        case '-': { uint8_t v[] = {0x08,0x08,0x08,0x08,0x08}; memcpy(out,v,5); break; }
        case '>': { uint8_t v[] = {0x00,0x41,0x22,0x14,0x08}; memcpy(out,v,5); break; }
        default: break;
    }
}

esp_err_t ssd1306_init(void)
{
    i2c_master_bus_config_t bus_config = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = OLED_SDA,
        .scl_io_num = OLED_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    ESP_RETURN_ON_ERROR(i2c_new_master_bus(&bus_config, &bus), "oled", "create I2C bus");
    i2c_device_config_t device_config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = OLED_ADDRESS,
        .scl_speed_hz = 400000,
    };
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(bus, &device_config, &dev), "oled", "add OLED");
    const uint8_t init[] = {0xae,0xd5,0x80,0xa8,0x3f,0xd3,0x00,0x40,0x8d,0x14,
                            0x20,0x00,0xa1,0xc8,0xda,0x12,0x81,0xcf,0xd9,0xf1,
                            0xdb,0x40,0xa4,0xa6,0xaf};
    for (size_t i = 0; i < sizeof(init); ++i) ESP_RETURN_ON_ERROR(command(init[i]), "oled", "init");
    ssd1306_clear();
    return ssd1306_show();
}

void ssd1306_clear(void) { memset(buffer, 0, sizeof(buffer)); }

void ssd1306_text(int x, int y, const char *text, bool on)
{
    for (; *text; ++text, x += 6) {
        uint8_t columns[5];
        glyph(*text, columns);
        for (int col = 0; col < 5; ++col)
            for (int row = 0; row < 7; ++row)
                if (columns[col] & (1U << row)) pixel(x + col, y + row, on);
    }
}

void ssd1306_text_scaled(int x, int y, const char *text, int scale)
{
    if (scale < 1) scale = 1;
    for (; *text; ++text, x += 6 * scale) {
        uint8_t columns[5];
        glyph(*text, columns);
        for (int col = 0; col < 5; ++col) {
            for (int row = 0; row < 7; ++row) {
                if (!(columns[col] & (1U << row))) continue;
                for (int dx = 0; dx < scale; ++dx)
                    for (int dy = 0; dy < scale; ++dy)
                        pixel(x + col * scale + dx, y + row * scale + dy, true);
            }
        }
    }
}

void ssd1306_rect(int x, int y, int width, int height, bool fill)
{
    for (int yy = y; yy < y + height; ++yy)
        for (int xx = x; xx < x + width; ++xx)
            if (fill || yy == y || yy == y + height - 1 || xx == x || xx == x + width - 1) pixel(xx, yy, true);
}

esp_err_t ssd1306_set_contrast(uint8_t contrast)
{
    ESP_RETURN_ON_ERROR(command(0x81), "oled", "contrast command");
    return command(contrast);
}

esp_err_t ssd1306_set_power(bool on)
{
    return command(on ? 0xaf : 0xae);
}

esp_err_t ssd1306_show(void)
{
    uint8_t packet[OLED_WIDTH + 1];
    packet[0] = 0x40;
    for (int page = 0; page < 8; ++page) {
        ESP_RETURN_ON_ERROR(command((uint8_t)(0xb0 + page)), "oled", "page");
        ESP_RETURN_ON_ERROR(command(0x00), "oled", "column low");
        ESP_RETURN_ON_ERROR(command(0x10), "oled", "column high");
        memcpy(packet + 1, buffer + page * OLED_WIDTH, OLED_WIDTH);
        ESP_RETURN_ON_ERROR(i2c_master_transmit(dev, packet, sizeof(packet), 100), "oled", "pixels");
    }
    return ESP_OK;
}
