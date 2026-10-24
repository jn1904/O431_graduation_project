# USART2 遥测链路（F407 -> ESP32-CAM）
target_sources(app PRIVATE telemetry.cpp)
target_include_directories(app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
