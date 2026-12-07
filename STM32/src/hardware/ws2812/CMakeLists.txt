# WS2812 状态灯（上游 led_strip / SPI2 MOSI）。
target_sources(app PRIVATE ws2812.cpp)
target_include_directories(app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
