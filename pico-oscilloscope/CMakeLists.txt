cmake_minimum_required(VERSION 3.13)

# PICO_SDK_PATH may be supplied as a CMake variable or environment variable.
if(NOT DEFINED PICO_SDK_PATH OR PICO_SDK_PATH STREQUAL "")
    if(DEFINED ENV{PICO_SDK_PATH})
        set(PICO_SDK_PATH "$ENV{PICO_SDK_PATH}")
    else()
        message(FATAL_ERROR
            "PICO_SDK_PATH is not set. Point it to your local pico-sdk directory."
        )
    endif()
endif()

include("${PICO_SDK_PATH}/external/pico_sdk_import.cmake")

project(pico_oscilloscope C CXX ASM)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

pico_sdk_init()

add_executable(pico_oscilloscope
    src/main.cpp
)

target_link_libraries(pico_oscilloscope
    pico_stdlib
    pico_multicore
    pico_util
    hardware_adc
    hardware_dma
)

pico_enable_stdio_usb(pico_oscilloscope 1)
pico_enable_stdio_uart(pico_oscilloscope 0)

pico_add_extra_outputs(pico_oscilloscope)
