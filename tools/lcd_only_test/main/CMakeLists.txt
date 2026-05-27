idf_component_register(
    SRCS "lcd_only_test.c"
    INCLUDE_DIRS "."
    REQUIRES esp_lcd esp_driver_gpio esp_driver_spi esp_timer
)

target_compile_definitions(${COMPONENT_LIB} PRIVATE
    POWER_HOLD_GPIO=${POWER_HOLD_GPIO}
    LCD_PANEL_MASK=${LCD_PANEL_MASK})
