cmake_minimum_required(VERSION 3.16)

set(POWER_HOLD_GPIO "10" CACHE STRING "GPIO driven high to hold system power")
set(LCD_PANEL_MASK "3" CACHE STRING "LCD panels to initialize: 1=CS1 GPIO0, 2=CS2 GPIO3, 3=both")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(lcd_only_test)
