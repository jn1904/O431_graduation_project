# MQ-5 可燃气体传感器（ADC 模拟量）。
target_sources(app PRIVATE mq5.cpp)
target_include_directories(app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
