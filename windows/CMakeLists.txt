cmake_minimum_required(VERSION 3.20)
project(phonebridge CXX)
set(CMAKE_CXX_STANDARD 17)
add_compile_definitions(_CRT_SECURE_NO_WARNINGS NOMINMAX)
option(PB_CANVAS_1080 "1920x1080 virtual-camera canvas (default 1280x720)" OFF)
if(PB_CANVAS_1080)
  add_compile_definitions(PB_CANVAS_1080)
endif()

add_executable(phonebridge main.cpp)
target_link_libraries(phonebridge ws2_32 ole32 uuid advapi32 mfplat mf mfuuid wmcodecdspuuid strmiids)

add_executable(phonebridge_gui WIN32 gui.cpp)
target_compile_definitions(phonebridge_gui PRIVATE UNICODE _UNICODE)
target_link_libraries(phonebridge_gui comctl32 shell32 user32 gdi32 ole32 uuid)

add_library(phonebridge_vcam SHARED vcam/vcam_source.cpp)
target_link_libraries(phonebridge_vcam mfplat mf mfuuid ole32 uuid advapi32 strmiids)
