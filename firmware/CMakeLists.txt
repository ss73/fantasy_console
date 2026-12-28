cmake_minimum_required(VERSION 3.13)

set(PICO_BOARD pico2 CACHE STRING "Board")            # must come before the SDK is imported

# Pico SDK: set PICO_SDK_PATH (". ~/pico/env.sh" does it), see README.md
include(pico_sdk_import.cmake)

project(fantasy_console C CXX ASM)
set(CMAKE_C_STANDARD 11)

pico_sdk_init()

# the emulator's portable core: the chips' machine-free parts
set(CORE ${CMAKE_CURRENT_LIST_DIR}/../emulator/src/core)
set(ROM ${CMAKE_CURRENT_LIST_DIR}/../emulator/rom)

add_executable(console
    src/main.c
    src/clocks.c
    src/dvi.c
    src/hdmi.c
    src/testcard.c
    src/vdpdemo.c
    src/stress.c
    src/audio.c
    src/blit.c
    src/bus.c
    src/assets.S
    ${CORE}/vdp_render.c
    ${CORE}/apu_synth.c
    ${CORE}/blit_ops.c
    ${CORE}/vdp_regs.c
)
target_include_directories(console PRIVATE ${CORE})
# palette.bin and font.bin for .incbin
set_source_files_properties(src/assets.S PROPERTIES COMPILE_OPTIONS "-Wa,-I${ROM}")
# run everything from SRAM: the video code must never wait for flash
pico_set_binary_type(console copy_to_ram)
pico_use_xip_cache_as_ram(console)          # the XIP cache as 16 KB of SRAM on its own port (hdmi.c)
target_compile_options(console PRIVATE -Wall -Wextra -Wno-unused-parameter)
# what runs: the VDP demo, the teapot, the DVI test card or the compositor stress test; HDMI audio or
# plain DVI
set(CONSOLE_TESTCARD 0 CACHE STRING "1: show the DVI test card")
set(CONSOLE_STRESS 0 CACHE STRING "1: run the VDP compositor stress test")
set(CONSOLE_TEAPOT 0 CACHE STRING "1: the teapot demo, drawn through the chips' registers")
set(CONSOLE_SID 0 CACHE STRING "1: the SID player, playing CONSOLE_SID_FILE")
set(CONSOLE_SID_FILE ${CMAKE_CURRENT_LIST_DIR}/sid/console_test.sid CACHE FILEPATH "The SID player's tune (PSID)")
set(CONSOLE_HDMI 1 CACHE STRING "0: plain DVI without audio")
target_compile_definitions(console PRIVATE CONSOLE_TESTCARD=${CONSOLE_TESTCARD}
    CONSOLE_STRESS=${CONSOLE_STRESS} CONSOLE_TEAPOT=${CONSOLE_TEAPOT} CONSOLE_SID=${CONSOLE_SID}
    CONSOLE_HDMI=${CONSOLE_HDMI})
# the programs on core 0 are built only when chosen, so their memory goes to the one that runs
if(CONSOLE_TEAPOT)
    target_sources(console PRIVATE src/teapot.c src/teapot_geom.c)
endif()
if(CONSOLE_SID)
    target_sources(console PRIVATE src/sidplayer.c src/sidplay.c src/sid_tune.S ${CORE}/cpu65c02.c)
    set_source_files_properties(src/sid_tune.S PROPERTIES
        COMPILE_DEFINITIONS "SID_FILE=\"${CONSOLE_SID_FILE}\""
        OBJECT_DEPENDS ${CONSOLE_SID_FILE})
endif()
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
