cmake_minimum_required(VERSION 3.13)

set(PICO_BOARD pico2_w CACHE STRING "Board")          # must come before the SDK is imported

# Pico SDK: set PICO_SDK_PATH (". ~/pico/env.sh" does it), see ../firmware/README.md
include(pico_sdk_import.cmake)

project(iocontroller C CXX ASM)
set(CMAKE_C_STANDARD 11)

# Pico-PIO-USB, the USB host on PIO behind the USB-A port: release 0.7.3, cloned beside the SDK (see
# ../firmware/README.md, Toolchain). Not the older commit the SDK's TinyUSB names: low-speed pads
# need 0.7's keep-alive in place of SOF, and it works around RP2350-E9 for unplugging.
if(NOT DEFINED PICO_PIO_USB_PATH)
    set(PICO_PIO_USB_PATH "$ENV{HOME}/pico/Pico-PIO-USB")
endif()
# built from a copy with patches/ applied (the clone stays as released): pio-usb-disconnect.patch
# takes a device for gone only after 8 frames of SE0, not 2 readings a microsecond apart
set(PIO_USB_COPY ${CMAKE_BINARY_DIR}/Pico-PIO-USB)
file(REMOVE_RECURSE ${PIO_USB_COPY})
file(COPY ${PICO_PIO_USB_PATH}/src DESTINATION ${PIO_USB_COPY})
foreach(p pio-usb-disconnect.patch)
    execute_process(COMMAND patch -p1 -s -d ${PIO_USB_COPY} -i ${CMAKE_CURRENT_LIST_DIR}/patches/${p}
                    RESULT_VARIABLE rc)
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "patches/${p} doesn't apply to ${PICO_PIO_USB_PATH} (release 0.7.3?)")
    endif()
endforeach()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_CURRENT_LIST_DIR}/patches/pio-usb-disconnect.patch)
set(PICO_PIO_USB_PATH ${PIO_USB_COPY})

pico_sdk_init()

add_executable(iocontroller src/main.c src/usbhost.c src/bt.c src/wifi.c src/ntp.c src/dial.c src/push.c src/update.c
               ../common/fwupdate.c)
# its marker and build time (fw_ident, common/fwupdate.h), written again by each build
add_custom_target(io_stamp ALL
    COMMAND ${CMAKE_COMMAND} -DOUT=${CMAKE_BINARY_DIR}/fw_stamp.c -DMARKER=RETRO-FIRMWARE:iocontroller
            -P ${CMAKE_CURRENT_LIST_DIR}/../common/fw_stamp.cmake
    BYPRODUCTS ${CMAKE_BINARY_DIR}/fw_stamp.c)
target_sources(iocontroller PRIVATE ${CMAKE_BINARY_DIR}/fw_stamp.c)
add_dependencies(iocontroller io_stamp)
# updates are tried before they are kept (common/fwupdate.h): the boot ROM boots an image so flagged
# only for a flash update boot, and goes back to the old one unless it keeps itself
target_compile_definitions(iocontroller PRIVATE PICO_CRT0_IMAGE_TYPE_TBYB=1)
pico_generate_pio_header(iocontroller ${CMAKE_CURRENT_LIST_DIR}/src/snes.pio)
target_include_directories(iocontroller PRIVATE ${CMAKE_CURRENT_LIST_DIR}/src ${CMAKE_CURRENT_LIST_DIR}/../common)
target_compile_options(iocontroller PRIVATE -Wall -Wextra -Wno-unused-parameter)
# its USB serial port, named so it can be told from the console's
target_compile_definitions(iocontroller PRIVATE USBD_PRODUCT="Retro IO")
# its name on the network (DHCP)
target_compile_definitions(iocontroller PRIVATE CYW43_HOST_NAME="retro-console")
# powered from the console's supply, so its USB port asks for no current: a hub that has given
# its budget to other devices still enables it
target_compile_definitions(iocontroller PRIVATE PICO_STDIO_USB_DEVICE_SELF_POWERED=1)
# the USB host (TinyUSB, linked in directly) makes pico_stdio_usb leave the device side to the
# program; it should still run it: its descriptors, its start-up, its background task and the
# reboot into BOOTSEL
target_compile_definitions(iocontroller PRIVATE PICO_STDIO_USB_USE_DEFAULT_DESCRIPTORS=1
                           PICO_STDIO_USB_ENABLE_TINYUSB_INIT=1 PICO_STDIO_USB_ENABLE_IRQ_BACKGROUND_TASK=1
                           PICO_ENABLE_USB_RESET_VIA_BAUD_RATE=1)   # (flash.sh's 1200-baud reboot)
target_link_libraries(iocontroller pico_stdlib pico_multicore hardware_pio hardware_uart hardware_flash boot_uf2_headers boot_picoboot_headers
                      tinyusb_host tinyusb_pico_pio_usb
                      pico_cyw43_arch_lwip_poll pico_lwip_mdns pico_lwip_sntp pico_btstack_classic pico_btstack_ble pico_btstack_cyw43 bluepad32)

# Bluepad32 (Bluetooth pads, keyboards and mice on BTstack): release 5.0.0-beta1 (the first written for the newer BTstack in the SDK), cloned beside the SDK
# (see ../firmware/README.md, Toolchain); it runs on the SDK's own BTstack. src/bt holds its
# configuration (btstack_config.h, sdkconfig.h), from its Pico W example, and lwIP's (lwipopts.h).
if(NOT DEFINED BLUEPAD32_ROOT)
    set(BLUEPAD32_ROOT "$ENV{HOME}/pico/bluepad32")
endif()
target_include_directories(iocontroller PRIVATE ${CMAKE_CURRENT_LIST_DIR}/src/bt
                           ${BLUEPAD32_ROOT}/src/components/bluepad32/include)
include_directories(${CMAKE_CURRENT_LIST_DIR}/src/bt)        # (Bluepad32's own sources need them too)
add_subdirectory(${BLUEPAD32_ROOT}/src/components/bluepad32 libbluepad32)
# Bluepad32 links the radio without networking (pico_cyw43_arch_none); Wi-Fi needs lwIP polled from
# core 0's loop, and the two can't both be in one program
foreach(prop LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
    get_target_property(libs bluepad32 ${prop})
    if(libs)
        list(TRANSFORM libs REPLACE "^pico_cyw43_arch_none$" "pico_cyw43_arch_lwip_poll")
        set_target_properties(bluepad32 PROPERTIES ${prop} "${libs}")
    endif()
endforeach()
pico_enable_stdio_usb(iocontroller 1)
pico_enable_stdio_uart(iocontroller 0)
pico_set_program_name(iocontroller "Pico Retro Console I/O controller")
pico_add_extra_outputs(iocontroller)
