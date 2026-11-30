# 有源蜂鸣器（GPIO 驱动，载板 AO3400A 低边）。
target_sources(app PRIVATE buzzer.cpp)
target_include_directories(app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
