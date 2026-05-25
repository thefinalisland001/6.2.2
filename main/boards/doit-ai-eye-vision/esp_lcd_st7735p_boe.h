#pragma once

#include <esp_err.h>
#include <esp_lcd_panel_io.h>

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t esp_lcd_panel_st7735p_boe_init(esp_lcd_panel_io_handle_t lcd_io);

#ifdef __cplusplus
}
#endif
