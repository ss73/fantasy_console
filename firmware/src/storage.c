// The microSD card's file system (storage.h)

#include "storage.h"

#include <stdio.h>
#include <string.h>

#include "fast.h"
#include "ff.h"
#include "sd.h"

static FATFS fs;
static bool mounted;
static char status[80] = "sd: not looked for yet";

static COLD int count_carts(void) {
    DIR d;
    FILINFO fi;
    int n = 0;
    if (f_opendir(&d, "/carts") != FR_OK)
        return -1;
    while (f_readdir(&d, &fi) == FR_OK && fi.fname[0]) {
        size_t len = strlen(fi.fname);
        if (!(fi.fattrib & AM_DIR) && len > 5 && !strcasecmp(fi.fname + len - 5, ".cart"))
            n++;
    }
    f_closedir(&d);
    return n;
}

COLD bool storage_mount(void) {
    if (mounted && sd_ready())
        return true;
    mounted = false;
    if (!sd_init()) {
        uint8_t r1;
        const char *at = sd_fail(&r1);
        snprintf(status, sizeof status, "sd: no card (%s answered %02X)", at, r1);
        return false;
    }
    FRESULT r = f_mount(&fs, "", 1);
    if (r != FR_OK) {
        snprintf(status, sizeof status, "sd: card of %lu MB, no FAT file system (error %d)",
                 (unsigned long)(sd_blocks() / 2048), (int)r);
        return false;
    }
    mounted = true;
    static const char *const folders[] = { "/carts", "/saves", "/basic" };   // SPEC.md, Storage
    for (int i = 0; i < 3; i++)
        f_mkdir(folders[i]);                           // FR_EXIST when it is already there
    int carts = count_carts();
    const char *type = fs.fs_type == FS_FAT32 ? "FAT32" : fs.fs_type == FS_FAT16 ? "FAT16" : "FAT12";
    if (carts < 0)
        snprintf(status, sizeof status, "sd: %lu MB %s, no /carts folder",
                 (unsigned long)(sd_blocks() / 2048), type);
    else
        snprintf(status, sizeof status, "sd: %lu MB %s, %d carts in /carts",
                 (unsigned long)(sd_blocks() / 2048), type, carts);
    return true;
}

bool storage_mounted(void) {
    return mounted && sd_ready();
}

const char *storage_status(void) {
    return status;
}
