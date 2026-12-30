// Firmware updates for both Picos (fwupdate.c; SPEC.md, System menu and firmware updates): the RP2350
// boot ROM's A/B partitions and "try before you buy". A new image is written to the partition not
// running, checked, and booted to be tried (fw_restart); the boot ROM gives it 16.7 s to keep itself
// (fw_buy), else the board goes back to the old one. A board flashed over USB (BOOTSEL) is tried the
// same way. Each board's flash is partitioned once, over USB (tools/partition).
//
// While an image runs from a partition, flash is reached through address translation: XIP_BASE is
// the partition's start, so flash beyond the image is read at its untranslated address
// (XIP_NOCACHE_NOALLOC_NOTRANSLATE_BASE), or through another window a board maps for itself.
#pragma once

#include <stdbool.h>
#include <stdint.h>

// In each board's image (the board checks a new image has its own, and so does tools/fwpush)
#define FW_MARKER_CONSOLE "RETRO-FIRMWARE:console"
#define FW_MARKER_IO "RETRO-FIRMWARE:iocontroller"

typedef struct {
    uint32_t start, size;                              // flash offsets
} fw_partition;

int fw_boot_partition(void);                           // what is running: 0 (A), 1 (B), or -1 (no partitions)
bool fw_buy_pending(void);                             // being tried: it has to keep itself (fw_buy)
// The partition an update goes to, or why there is none; work is 4 KB, word aligned
const char *fw_target(fw_partition *p, uint8_t *work, uint32_t work_size);
uint32_t fw_crc32(uint32_t crc, const uint8_t *data, uint32_t n);   // zlib's (crc 0 to start)
// Whether the size bytes written at p's start are what was sent: their CRC-32 and the marker; work
// as for fw_target
const char *fw_check(const fw_partition *p, uint32_t size, uint32_t crc, const char *marker, uint8_t *work,
                     uint32_t work_size);
void fw_restart(const fw_partition *p);               // boots the image in p to be tried (after 100 ms)
// Keeps the image being tried (the other partition's first sector is erased, so it boots from now
// on) and stops the boot ROM's watchdog. It writes flash: the caller makes sure nothing runs from
// flash meanwhile (flash_safe_execute, or interrupts whose handlers are in flash held). Returns the
// boot ROM's answer, 0 for done.
int fw_buy(uint8_t *work, uint32_t work_size);
