cmake_minimum_required(VERSION 3.13)

set(EXE_NAME pico_client)

include(pico_sdk_import.cmake)

project(${EXE_NAME} C CXX ASM)

set(CMAKE_C_STANDARD 11)

pico_sdk_init()

add_executable(${EXE_NAME}
    src/main.c
)

target_include_directories(${EXE_NAME} PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/include
)

target_link_libraries(${EXE_NAME}
    hardware_gpio
    hardware_sync
    pico_stdlib
    hardware_pwm
    hardware_i2c
    hardware_dma
    hardware_pio
    hardware_adc
)

pico_enable_stdio_usb(${EXE_NAME} 1)
pico_enable_stdio_uart(${EXE_NAME} 0)

pico_add_extra_outputs(${EXE_NAME})
