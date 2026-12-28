cmake_minimum_required(VERSION 3.13)

set(PICO_BOARD pico2 CACHE STRING "Board")            # must come before the SDK is imported

# Pico SDK: set PICO_SDK_PATH (". ~/pico/env.sh" does it), see README.md
include(pico_sdk_import.cmake)

project(fantasy_console C CXX ASM)
set(CMAKE_C_STANDARD 11)

pico_sdk_init()

# the emulator's portable core: for now only the VDP line compositor
set(CORE ${CMAKE_CURRENT_LIST_DIR}/../emulator/src/core)
set(ROM ${CMAKE_CURRENT_LIST_DIR}/../emulator/rom)

add_executable(console
    src/main.c
    src/clocks.c
    src/dvi.c
    src/hdmi.c
    src/testcard.c
    src/vdpdemo.c
    src/assets.S
    ${CORE}/vdp_render.c
)
target_include_directories(console PRIVATE ${CORE})
# palette.bin and font.bin for .incbin
set_source_files_properties(src/assets.S PROPERTIES COMPILE_OPTIONS "-Wa,-I${ROM}")
# run everything from SRAM: the video code must never wait for flash
pico_set_binary_type(console copy_to_ram)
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
