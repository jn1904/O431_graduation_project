# AHT20 temperature / humidity sensor driver.
#
# The project is a Zephyr application, so there is no separate Zephyr
# library here: just add the source and its include dir to the app target.
target_sources(app PRIVATE aht20.cpp)
target_include_directories(app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
