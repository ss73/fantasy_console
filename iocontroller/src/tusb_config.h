// TinyUSB for the I/O controller: the RP2350's own USB port is a device (the USB serial console,
// pico_stdio_usb), and the USB-A port is a host on PIO-USB (roothub port 1) for keyboards, mice,
// pads and hubs.
#pragma once

#define CFG_TUSB_MCU OPT_MCU_RP2040                    // (TinyUSB's name for the RP2040 and RP2350)
#ifndef CFG_TUSB_OS
#define CFG_TUSB_OS OPT_OS_PICO
#endif
#define CFG_TUSB_RHPORT0_MODE OPT_MODE_DEVICE
#define CFG_TUH_RPI_PIO_USB 1
#define BOARD_TUH_RHPORT 1

// the device side: what pico_stdio_usb's own tusb_config.h would give it
#define CFG_TUD_ENABLED 1
#define CFG_TUD_CDC 1
#define CFG_TUD_CDC_RX_BUFSIZE 64
#define CFG_TUD_CDC_TX_BUFSIZE 1024                     // (the status lines come in bursts)
#define CFG_TUD_CDC_EP_BUFSIZE 64
#define CFG_TUD_VENDOR 0

// the host side
#define CFG_TUH_ENABLED 1
#define CFG_TUH_ENUMERATION_BUFSIZE 512                // big enough for most configuration descriptors
#define CFG_TUH_HUB 1
#define CFG_TUH_DEVICE_MAX (CFG_TUH_HUB ? 4 : 1)
#define CFG_TUH_HID 8                                  // interfaces: a combo keyboard has two or three
#define CFG_TUH_HID_EPIN_BUFSIZE 64
#define CFG_TUH_HID_EPOUT_BUFSIZE 64

// TinyUSB's own log of the host side, through usbhost.c to core 0: 1 errors (a device that fails to
// come up says where), 2 every enumeration step
#undef CFG_TUSB_DEBUG                                  // (the SDK sets 0 on the command line)
#define CFG_TUSB_DEBUG 1
#define CFG_TUSB_DEBUG_PRINTF usbhost_log
#define CFG_TUD_LOG_LEVEL 3                            // (the device side: quiet)
#define CFG_TUH_LOG_LEVEL 2
