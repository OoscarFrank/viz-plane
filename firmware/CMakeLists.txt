cmake_minimum_required(VERSION 3.16)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
add_compile_options("-Wno-attributes")
# LVGL tracks up to 128 changed areas per frame (32 by default): past that it redraws the whole screen
# (~150 ms), which happened at every aircraft update and every card opened with 20 aircraft in view
add_compile_definitions(LV_INV_BUF_SIZE=128)
project(radar)
