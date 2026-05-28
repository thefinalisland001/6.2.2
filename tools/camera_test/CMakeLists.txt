cmake_minimum_required(VERSION 3.16)

set(POWER_HOLD_GPIO "10" CACHE STRING "GPIO driven high to hold system power")
set(CAMERA_PIN_SDA "5" CACHE STRING "Camera I2C SDA pin")
set(CAMERA_PIN_SCL "4" CACHE STRING "Camera I2C SCL pin")
set(CAMERA_PIN_XCLK "2" CACHE STRING "Camera XCLK output pin")
set(CAMERA_XCLK_FREQ_HZ "20000000" CACHE STRING "Camera XCLK frequency in Hz")
set(CAMERA_I2C_ADDR "0x3C" CACHE STRING "Camera I2C 7-bit address")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(camera_test)
