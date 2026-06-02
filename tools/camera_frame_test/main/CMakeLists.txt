idf_component_register(
    SRCS "camera_frame_test.c"
    INCLUDE_DIRS "."
    REQUIRES esp_video nvs_flash esp_timer driver
)
