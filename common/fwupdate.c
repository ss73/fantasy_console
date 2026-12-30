// Firmware updates (fwupdate.h), the same on both Picos

#include "fwupdate.h"

#include <string.h>

#include "boot/picobin.h"
#include "boot/picoboot_constants.h"
#include "boot/uf2.h"
#include "hardware/flash.h"
#include "hardware/structs/watchdog.h"
#include "hardware/sync.h"
#include "pico/bootrom.h"

#define FLASH_RAW XIP_NOCACHE_NOALLOC_NOTRANSLATE_BASE   // flash by its own offsets, not cached

static bool boot_info(boot_info_t *bi) {
    memset(bi, 0, sizeof *bi);
    return rom_get_boot_info(bi) != 0;
}

int fw_boot_partition(void) {
    boot_info_t bi;
    return boot_info(&bi) ? bi.partition : -1;
}

bool fw_buy_pending(void) {
    boot_info_t bi;
    return boot_info(&bi) && (bi.tbyb_and_update_info & BOOT_TBYB_AND_UPDATE_FLAG_BUY_PENDING);
}

const char *fw_target(fw_partition *p, uint8_t *work, uint32_t work_size) {
    int boot = fw_boot_partition();
    if (boot < 0)
        return "no A/B partitions on this board yet (tools/partition, over USB)";
    if (fw_buy_pending())                              // (picking now would lose the buy's erase)
        return "the last update is still being tried";
    resident_partition_t part;
    int n = rom_get_uf2_target_partition(work, work_size, RP2350_ARM_S_FAMILY_ID, &part);
    if (n < 0 || n == boot)
        return "no partition to update";
    uint32_t first = (part.permissions_and_location & PICOBIN_PARTITION_LOCATION_FIRST_SECTOR_BITS) >>
                     PICOBIN_PARTITION_LOCATION_FIRST_SECTOR_LSB;
    uint32_t last = (part.permissions_and_location & PICOBIN_PARTITION_LOCATION_LAST_SECTOR_BITS) >>
                    PICOBIN_PARTITION_LOCATION_LAST_SECTOR_LSB;
    p->start = first * FLASH_SECTOR_SIZE;
    p->size = (last + 1 - first) * FLASH_SECTOR_SIZE;
    return NULL;
}

const char *fw_stamp(void) {
    const char *s = strchr(fw_ident, ' ');
    return s ? s + 1 : "";
}

int fw_identify(const uint8_t *data, uint32_t n, int board, char *stamp) {
    static const char prefix[] = "RETRO-FIRMWARE:";    // (the full markers never appear as one string)
    static const char *const names[2] = { "console", "iocontroller" };
    const uint32_t pl = sizeof prefix - 1;
    for (uint32_t i = 0; i + pl < n; i++) {
        if (data[i] != 'R' || memcmp(data + i, prefix, pl))
            continue;
        for (int b = 0; b < 2; b++) {
            uint32_t nl = (uint32_t)strlen(names[b]), at = i + pl;
            if (at + nl > n || memcmp(data + at, names[b], nl))
                continue;
            at += nl;
            if (at < n && data[at] != 0 && data[at] != ' ')
                continue;                              // (a longer name)
            if (board < 0 || !stamp[0])
                board = b;
            if (at + 1 + FW_STAMP_LEN <= n && data[at] == ' ' && data[at + 1] == '2') {
                memcpy(stamp, data + at + 1, FW_STAMP_LEN);
                stamp[FW_STAMP_LEN] = 0;
                board = b;
            }
        }
    }
    return board;
}

uint32_t fw_crc32(uint32_t crc, const uint8_t *data, uint32_t n) {
    static const uint32_t nibble[16] = {
        0x00000000, 0x1DB71064, 0x3B6E20C8, 0x26D930AC, 0x76DC4190, 0x6B6B51F4, 0x4DB26158, 0x5005713C,
        0xEDB88320, 0xF00F9344, 0xD6D6A3E8, 0xCB61B38C, 0x9B64C2B0, 0x86D3D2D4, 0xA00AE278, 0xBDBDF21C,
    };
    crc = ~crc;
    for (uint32_t i = 0; i < n; i++) {
        crc ^= data[i];
        crc = (crc >> 4) ^ nibble[crc & 15];
        crc = (crc >> 4) ^ nibble[crc & 15];
    }
    return ~crc;
}

const char *fw_check(const fw_partition *p, uint32_t size, uint32_t crc, const char *marker, uint8_t *work,
                     uint32_t work_size) {
    if (size > p->size)
        return "larger than the partition";
    // read in pieces into work, the end of each piece kept before the next so a marker across the
    // seam is still found
    uint32_t keep = (uint32_t)strlen(marker) - 1, piece = work_size - keep, sum = 0;
    bool found = false;
    for (uint32_t pos = 0; pos < size; pos += piece) {
        uint32_t n = size - pos < piece ? size - pos : piece;
        memcpy(work + keep, (const void *)(FLASH_RAW + p->start + pos), n);
        sum = fw_crc32(sum, work + keep, n);
        uint32_t from = pos ? 0 : keep, end = keep + n;   // (the first piece has nothing kept)
        for (uint32_t i = from; !found && i + keep < end; i++)
            found = work[i] == (uint8_t)marker[0] && !memcmp(work + i, marker, keep + 1);
        memmove(work, work + n, keep);                 // the last keep bytes, for the next piece
    }
    if (sum != crc)
        return "it arrived damaged (CRC)";
    if (!found)
        return "not firmware for this board";
    return NULL;
}

void fw_restart(const fw_partition *p) {
    rom_reboot(REBOOT2_FLAG_REBOOT_TYPE_FLASH_UPDATE, 100, XIP_BASE + p->start, 0);
    for (;;)
        __wfi();
}

int __no_inline_not_in_flash_func(fw_buy)(uint8_t *work, uint32_t work_size) {
    rom_explicit_buy_fn buy = (rom_explicit_buy_fn)rom_func_lookup_inline(ROM_FUNC_EXPLICIT_BUY);
    int rc = buy(work, work_size);
    flash_start_xip();                                 // the SDK's fast reads again, not the boot ROM's
    hw_clear_bits(&watchdog_hw->ctrl, WATCHDOG_CTRL_ENABLE_BITS);
    return rc;
}
