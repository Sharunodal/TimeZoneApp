cmake_minimum_required(VERSION 3.20)
project(TimeZoneApp LANGUAGES CXX)

if(NOT WIN32)
    message(FATAL_ERROR "TimeZoneApp requires Windows.")
endif()

add_executable(TimeZoneApp WIN32 main.cpp country_zones.h)
target_compile_features(TimeZoneApp PRIVATE cxx_std_17)
target_link_libraries(TimeZoneApp PRIVATE user32 gdi32 comctl32)

if(MSVC)
    target_compile_options(TimeZoneApp PRIVATE /W4 /permissive-)
endif()
