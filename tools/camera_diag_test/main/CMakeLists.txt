idf_component_register(
    SRCS "gpio_pin_test.c"
    INCLUDE_DIRS "."
    REQUIRES esp_video esp_driver_gpio esp_driver_i2c esp_timer driver
)
