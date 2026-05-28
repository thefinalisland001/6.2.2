cmake_minimum_required(VERSION 3.16)

set(POWER_HOLD_GPIO "10" CACHE STRING "GPIO driven high to hold system power")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(nfc_only_test)
