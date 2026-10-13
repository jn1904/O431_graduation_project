# ST7789V/V2 panel driver (2.0" 240x320 LCD).
#
# The project is a Zephyr application, so there is no separate Zephyr
# library here: just add the source and its include dir to the app target.
target_sources(app PRIVATE st7789.cpp)
target_include_directories(app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
