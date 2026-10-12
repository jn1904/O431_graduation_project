# AP3216C minimal I2C driver.
#
# The project is a Zephyr application, so there is no separate Zephyr
# library here: just add the source and its include dir to the app target.
target_sources(app PRIVATE st7789v2.cpp)
target_include_directories(app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
