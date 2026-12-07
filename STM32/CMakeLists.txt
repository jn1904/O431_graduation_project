# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.28.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(o431_stm32)

target_sources(app PRIVATE src/main.cpp)

# 统一遥测帧格式（与 ESP32 / 后端共用同一份定义）
target_include_directories(app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../shared/telemetry)

# Hardware drivers.
#（AHT20 不在其中：走上游 sensor 驱动 aosong,dht20，见 prj.conf）
add_subdirectory(src/hardware/ap3216)
add_subdirectory(src/hardware/buzzer)
add_subdirectory(src/hardware/ft6336)
add_subdirectory(src/hardware/gas)
add_subdirectory(src/hardware/mlx90642)
add_subdirectory(src/hardware/st7789v2)
add_subdirectory(src/hardware/ws2812)

# UI 页面（LVGL）+ 子集化中文字体。
add_subdirectory(src/ui)

# 板间遥测：USART2 -> ESP32-CAM
add_subdirectory(src/telemetry)
