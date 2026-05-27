idf_component_register(
    SRCS "camera_only_test.c"
    INCLUDE_DIRS "."
    REQUIRES esp_video esp_driver_gpio esp_driver_i2c esp_timer
)

target_compile_definitions(${COMPONENT_LIB} PRIVATE
    POWER_HOLD_GPIO=${POWER_HOLD_GPIO}
    CAMERA_XCLK_FREQ_HZ=${CAMERA_XCLK_FREQ_HZ})
