/* FatFs's disk functions on the microSD card (sd.c): one drive, 512-byte sectors. */

#include "ff.h"
#include "diskio.h"

#include "../sd.h"

DSTATUS disk_status(BYTE pdrv) {
    return pdrv == 0 && sd_ready() ? 0 : STA_NOINIT;
}

DSTATUS disk_initialize(BYTE pdrv) {
    if (pdrv != 0)
        return STA_NOINIT;
    return sd_ready() || sd_init() ? 0 : STA_NOINIT;
}

DRESULT disk_read(BYTE pdrv, BYTE *buff, LBA_t sector, UINT count) {
    if (pdrv != 0 || !sd_ready())
        return RES_NOTRDY;
    return sd_read((uint32_t)sector, buff, count) ? RES_OK : RES_ERROR;
}

DRESULT disk_write(BYTE pdrv, const BYTE *buff, LBA_t sector, UINT count) {
    if (pdrv != 0 || !sd_ready())
        return RES_NOTRDY;
    return sd_write((uint32_t)sector, buff, count) ? RES_OK : RES_ERROR;
}

DRESULT disk_ioctl(BYTE pdrv, BYTE cmd, void *buff) {
    if (pdrv != 0 || !sd_ready())
        return RES_NOTRDY;
    switch (cmd) {
    case CTRL_SYNC:
        return sd_sync() ? RES_OK : RES_ERROR;
    case GET_SECTOR_COUNT:
        *(LBA_t *)buff = sd_blocks();
        return RES_OK;
    case GET_SECTOR_SIZE:
        *(WORD *)buff = 512;
        return RES_OK;
    case GET_BLOCK_SIZE:
        *(DWORD *)buff = 1;
        return RES_OK;
    default:
        return RES_PARERR;
    }
}
