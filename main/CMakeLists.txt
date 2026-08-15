idf_component_register(
    SRCS "main.c" "ssd1306.c" "esp_hid_gap.c"
    INCLUDE_DIRS "."
    REQUIRES esp_driver_gpio esp_driver_i2c esp_hid bt nvs_flash
)
