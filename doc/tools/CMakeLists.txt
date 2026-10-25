# C++ 版叠加工具（系统安装的 OpenCV 4.x）
cmake_minimum_required(VERSION 3.16)
project(o431_doc_tools CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(OpenCV REQUIRED COMPONENTS core imgproc imgcodecs)

add_executable(overlay_thermal overlay_thermal.cpp)
target_link_libraries(overlay_thermal PRIVATE ${OpenCV_LIBS})
