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
target_compile_options(console PRIVATE -Wall -Wextra -Wno-unused-parameter)
# what runs: the VDP demo, the teapot, the DVI test card or the compositor stress test; HDMI audio or
# plain DVI
set(CONSOLE_TESTCARD 0 CACHE STRING "1: show the DVI test card")
set(CONSOLE_STRESS 0 CACHE STRING "1: run the VDP compositor stress test")
set(CONSOLE_TEAPOT 0 CACHE STRING "1: the teapot demo, drawn through the chips' registers")
set(CONSOLE_CPUBENCH 0 CACHE STRING "1: benchmark the 65C02 core on core 0 (Klaus Dormann's test)")
set(CONSOLE_SID 0 CACHE STRING "1: the SID player, playing CONSOLE_SID_FILE")
set(CONSOLE_SID_FILE ${CMAKE_CURRENT_LIST_DIR}/sid/console_test.sid CACHE FILEPATH "The SID player's tune (PSID)")
set(CONSOLE_MACHINE 0 CACHE STRING "1: the 65C02 console: kernal, BASIC and the demo carts, with a launcher")
# the emulator's build has the ROMs and carts: make -C ../emulator
set(CONSOLE_EMU_BUILD ${CMAKE_CURRENT_LIST_DIR}/../emulator/build CACHE PATH "The emulator's build directory")
# the carts live on the microSD card (/carts); any named here are built into the firmware as well
set(CONSOLE_CARTS "" CACHE STRING "Carts built into flash, from CONSOLE_EMU_BUILD (e.g. \"padtest bobs\")")
set(CONSOLE_HDMI 1 CACHE STRING "0: plain DVI without audio")
# the XIP cache as 16 KB of SRAM on its own port (hdmi.c), except in the 65C02 console: it keeps its
# cold code in flash (ld/), which needs the cache to run at a reasonable speed
if(NOT CONSOLE_MACHINE)
    pico_use_xip_cache_as_ram(console)
else()
    pico_add_linker_script_override_path(console ${CMAKE_CURRENT_LIST_DIR}/ld)
endif()
target_compile_definitions(console PRIVATE CONSOLE_TESTCARD=${CONSOLE_TESTCARD}
    CONSOLE_STRESS=${CONSOLE_STRESS} CONSOLE_TEAPOT=${CONSOLE_TEAPOT} CONSOLE_SID=${CONSOLE_SID}
    CONSOLE_CPUBENCH=${CONSOLE_CPUBENCH} CONSOLE_MACHINE=${CONSOLE_MACHINE}
    CONSOLE_HDMI=${CONSOLE_HDMI})
# the programs on core 0 are built only when chosen, so their memory goes to the one that runs
if(CONSOLE_TEAPOT)
    target_sources(console PRIVATE src/teapot.c src/teapot_geom.c)
endif()
if(CONSOLE_CPUBENCH)
    set(CPUBENCH_FILE ${CMAKE_CURRENT_LIST_DIR}/../emulator/tests/data/6502_functional_test.bin)
    target_sources(console PRIVATE src/cpubench.c src/cpubench_bin.S ${CORE}/cpu65c02.c)
    set_source_files_properties(src/cpubench_bin.S PROPERTIES
        COMPILE_DEFINITIONS "CPUBENCH_FILE=\"${CPUBENCH_FILE}\""
        OBJECT_DEPENDS ${CPUBENCH_FILE})
endif()
if(CONSOLE_SID)
    target_sources(console PRIVATE src/sidplayer.c ../emulator/src/emu/sidplay.c src/sid_tune.S ${CORE}/cpu65c02.c)
    target_include_directories(console PRIVATE ../emulator/src/emu)
    set_source_files_properties(src/sid_tune.S PROPERTIES
        COMPILE_DEFINITIONS "SID_FILE=\"${CONSOLE_SID_FILE}\""
        OBJECT_DEPENDS ${CONSOLE_SID_FILE})
endif()
if(CONSOLE_MACHINE)
    # the ROMs and carts stay in flash (.flashdata); the kernal is copied in, the CPU reads the rest there
    set(ROMS_S ${CMAKE_CURRENT_BINARY_DIR}/console_roms.S)
    set(ROMS_DEPS "")
    set(S "    .section .flashdata.console_roms,\"a\"\n")
    foreach(R kernal basic monitor)
        string(APPEND S "    .balign 4\n    .global rom_${R}, rom_${R}_end\nrom_${R}:\n    .incbin \"${CONSOLE_EMU_BUILD}/${R}.bin\"\nrom_${R}_end:\n")
        list(APPEND ROMS_DEPS ${CONSOLE_EMU_BUILD}/${R}.bin)
    endforeach()
    string(APPEND S "    .balign 4\n    .global console_carts\nconsole_carts:\n")
    set(I 0)
    foreach(C ${CONSOLE_CARTS})
        string(APPEND S "    .word cart_name${I}, cart${I}, cart${I}_end - cart${I}\n")
        math(EXPR I "${I} + 1")
    endforeach()
    string(APPEND S "    .word 0, 0, 0\n")
    set(I 0)
    foreach(C ${CONSOLE_CARTS})
        string(APPEND S "cart_name${I}:\n    .asciz \"${C}\"\n    .balign 4\ncart${I}:\n    .incbin \"${CONSOLE_EMU_BUILD}/${C}.cart\"\ncart${I}_end:\n")
        list(APPEND ROMS_DEPS ${CONSOLE_EMU_BUILD}/${C}.cart)
        math(EXPR I "${I} + 1")
    endforeach()
    file(WRITE ${ROMS_S}.in "${S}")
    configure_file(${ROMS_S}.in ${ROMS_S} COPYONLY)    # rewritten only when it changes
    set_source_files_properties(${ROMS_S} PROPERTIES OBJECT_DEPENDS "${ROMS_DEPS}")
    # FatFs from the SDK's TinyUSB copy, built with our ffconf.h (src/fatfs): its sources are
    # copied next to it, since ff.h includes "ffconf.h" from its own folder
    set(FATFS_SRC ${PICO_SDK_PATH}/lib/tinyusb/lib/fatfs/source)
    set(FATFS_DIR ${CMAKE_CURRENT_BINARY_DIR}/fatfs)
    file(COPY ${FATFS_SRC}/ff.c ${FATFS_SRC}/ff.h ${FATFS_SRC}/ffunicode.c ${FATFS_SRC}/diskio.h
         ${CMAKE_CURRENT_LIST_DIR}/src/fatfs/ffconf.h DESTINATION ${FATFS_DIR})
    target_include_directories(console PRIVATE ${FATFS_DIR})
    target_sources(console PRIVATE ${FATFS_DIR}/ff.c ${FATFS_DIR}/ffunicode.c src/fatfs/diskio.c
                   src/sd.c src/storage.c src/datetime.c)
    target_link_libraries(console hardware_spi)
    # firmware updates (common/fwupdate.h), tried before they are kept: the boot ROM boots an image
    # so flagged only for a flash update boot, and goes back to the old one unless it keeps itself
    target_sources(console PRIVATE ../common/fwupdate.c)
    # its marker and build time (fw_ident), written again by each build
    add_custom_target(console_stamp ALL
        COMMAND ${CMAKE_COMMAND} -DOUT=${CMAKE_BINARY_DIR}/fw_stamp.c -DMARKER=RETRO-FIRMWARE:console
                -P ${CMAKE_CURRENT_LIST_DIR}/../common/fw_stamp.cmake
        BYPRODUCTS ${CMAKE_BINARY_DIR}/fw_stamp.c)
    target_sources(console PRIVATE ${CMAKE_BINARY_DIR}/fw_stamp.c)
    add_dependencies(console console_stamp)
    target_include_directories(console PRIVATE ../common)
    target_compile_definitions(console PRIVATE PICO_CRT0_IMAGE_TYPE_TBYB=1)
    target_link_libraries(console hardware_flash boot_uf2_headers boot_picoboot_headers)
    target_sources(console PRIVATE src/console.c src/link.c ${ROMS_S} ${CORE}/cpu65c02.c ${CORE}/machine.c
        ${CORE}/mxu.c ${CORE}/modem.c)
    # the machine without the VDP and APU state core 1 keeps, its RAM only up to the I/O page; the
    # queues between the cores smaller, to fit the RAM banks and the kernal's copy
    target_compile_definitions(console PRIVATE MACHINE_CHIPS_EXTERNAL MACHINE_NO_FB
        MACHINE_RAM_SIZE=0x9F00 EVENTS=256 APU_EVENTS=256 BLIT_QUEUE=64 BLIT_SPANS=16 DVI_RING=16)   # (jobs from console.c carry no spans)
    set_source_files_properties(${CORE}/mxu.c PROPERTIES COMPILE_OPTIONS -Os)   # 21 KB at -O2
    # Lua carts: the emulator's Lua 5.4 and luacart.c, in flash (ld/), the heap in lheap.c
    set(LUA ${CMAKE_CURRENT_LIST_DIR}/../emulator/third_party/lua)
    add_library(lua STATIC)
    foreach(F lapi lcode lctype ldebug ldo ldump lfunc lgc llex lmem lobject lopcodes lparser lstate
              lstring ltable ltm lundump lvm lzio lauxlib lbaselib lcorolib lmathlib lstrlib ltablib
              lutf8lib)
        target_sources(lua PRIVATE ${LUA}/${F}.c)
    endforeach()
    target_compile_options(lua PRIVATE -O2 -w)
    # string hashes from a fixed seed rather than the time: a cart allocates the same way every run
    target_compile_definitions(lua PRIVATE "luai_makeseed(L)=0")
    target_sources(console PRIVATE src/lheap.c ../emulator/src/emu/luacart.c)
    # C64 tunes (.sid files): the emulator's SID personality, in flash too
    target_sources(console PRIVATE ../emulator/src/emu/sidcart.c ../emulator/src/emu/sidplay.c)
    set_source_files_properties(../emulator/src/emu/sidcart.c PROPERTIES
        COMPILE_DEFINITIONS "font_8x8=console_font;palette_rgb565=console_palette")
    target_include_directories(console PRIVATE ${LUA} ../emulator/src/emu)
    set_source_files_properties(../emulator/src/emu/luacart.c PROPERTIES
        COMPILE_DEFINITIONS "font_8x8=console_font;palette_rgb565=console_palette")
    target_link_libraries(console lua)
endif()
# the emulator's output ring is not used here (core 1 has its own)
target_compile_definitions(console PRIVATE APU_OUT_SIZE=1)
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
# its USB serial port's name, so tools can tell it from the I/O controller's (tools/pico-port)
target_compile_definitions(console PRIVATE USBD_PRODUCT="Retro Console")
# powered from its own supply (SPEC.md, Pin map), so its USB port asks for no current: a hub that
# has given its budget to other devices still enables it
target_compile_definitions(console PRIVATE PICO_STDIO_USB_DEVICE_SELF_POWERED=1)
pico_enable_stdio_uart(console 0)
pico_set_program_name(console "Pico Retro Console")
pico_add_extra_outputs(console)
