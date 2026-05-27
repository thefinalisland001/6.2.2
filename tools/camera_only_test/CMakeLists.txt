cmake_minimum_required(VERSION 3.16)

set(POWER_HOLD_GPIO "10" CACHE STRING "GPIO driven high to hold system power")
set(CAMERA_XCLK_FREQ_HZ "20000000" CACHE STRING "Camera XCLK frequency")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(camera_only_test)
