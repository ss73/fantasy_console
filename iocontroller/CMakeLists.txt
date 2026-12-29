cmake_minimum_required(VERSION 3.13)

set(PICO_BOARD pico2_w CACHE STRING "Board")          # must come before the SDK is imported

# Pico SDK: set PICO_SDK_PATH (". ~/pico/env.sh" does it), see ../firmware/README.md
include(pico_sdk_import.cmake)

project(iocontroller C CXX ASM)
set(CMAKE_C_STANDARD 11)

pico_sdk_init()

add_executable(iocontroller src/main.c)
pico_generate_pio_header(iocontroller ${CMAKE_CURRENT_LIST_DIR}/src/snes.pio)
target_include_directories(iocontroller PRIVATE ${CMAKE_CURRENT_LIST_DIR}/../common)
target_compile_options(iocontroller PRIVATE -Wall -Wextra -Wno-unused-parameter)
# its USB serial port, named so it can be told from the console's
target_compile_definitions(iocontroller PRIVATE USBD_PRODUCT="Retro IO")
# powered from the console's supply, so its USB port asks for no current: a hub that has given
# its budget to other devices still enables it
target_compile_definitions(iocontroller PRIVATE PICO_STDIO_USB_DEVICE_SELF_POWERED=1)
target_link_libraries(iocontroller pico_stdlib hardware_pio hardware_uart)
pico_enable_stdio_usb(iocontroller 1)
pico_enable_stdio_uart(iocontroller 0)
pico_set_program_name(iocontroller "Pico Retro Console I/O controller")
pico_add_extra_outputs(iocontroller)
