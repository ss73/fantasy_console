cmake_minimum_required(VERSION 3.13)

set(PICO_BOARD pico2 CACHE STRING "Board")            # must come before the SDK is imported

# Pico SDK: set PICO_SDK_PATH (". ~/pico/env.sh" does it), see README.md
include(pico_sdk_import.cmake)

project(fantasy_console C CXX ASM)
set(CMAKE_C_STANDARD 11)

pico_sdk_init()

add_executable(console
    src/main.c
    src/clocks.c
    src/dvi.c
    src/testcard.c
)
target_compile_options(console PRIVATE -Wall -Wextra -Wno-unused-parameter)
target_link_libraries(console
    pico_stdlib
    pico_multicore
    hardware_dma
    hardware_irq
    hardware_vreg
    hardware_clocks
)
# printf over the Pico's own USB port (a serial device on the computer), not the UART pins
pico_enable_stdio_usb(console 1)
pico_enable_stdio_uart(console 0)
pico_set_program_name(console "Pico Retro Console")
pico_add_extra_outputs(console)
