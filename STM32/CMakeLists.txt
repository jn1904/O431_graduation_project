# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.28.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(o431_stm32)

target_sources(app PRIVATE src/main.cpp)

# Hardware drivers.
add_subdirectory(src/hardware/aht20)
add_subdirectory(src/hardware/ap3216)
add_subdirectory(src/hardware/ft6336)
add_subdirectory(src/hardware/mlx90642)
add_subdirectory(src/hardware/st7789v2)

# UI 页面（LVGL）+ 子集化中文字体。
add_subdirectory(src/ui)
