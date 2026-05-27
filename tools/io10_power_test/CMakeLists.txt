cmake_minimum_required(VERSION 3.16)

set(OUTPUT_GPIO "10" CACHE STRING "GPIO driven high to hold system power")
set(INPUT_GPIO "46" CACHE STRING "Active-low key input GPIO")
set(INPUT_PULL_MODE "1" CACHE STRING "Enable internal pull-up for input GPIO: 1=yes, 0=no")
set(INPUT_SAMPLE_MS "20" CACHE STRING "Button polling interval in milliseconds")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(io10_power_test)
