// The microSD card's file system (storage.h)

#include "storage.h"

#include <stdio.h>
#include <string.h>

#include "datetime.h"
#include "fast.h"
#include "ff.h"
#include "hardware/flash.h"
#include "hardware/irq.h"
#include "hardware/structs/nvic.h"
#include "hardware/structs/scb.h"
#include "hardware/sync.h"
#include "hardware/xip_cache.h"
#include "clocks.h"
#include "hardware/structs/qmi.h"
#include "sd.h"

static const char fw_marker[] = FW_MARKER_CONSOLE;

static FATFS fs;
static bool mounted;
static char status[80] = "sd: not looked for yet";

static COLD bool is_cart_name(const char *n) {     // a cart, or a C64 tune the SID personality plays
    size_t len = strlen(n);                            // (not the Mac's ._ files beside each one)
    return n[0] != '.' && ((len > 5 && !strcasecmp(n + len - 5, ".cart")) || (len > 4 && !strcasecmp(n + len - 4, ".sid")));
}

static COLD bool is_folder_name(const FILINFO *fi) { // a folder of carts, not the Mac's own
    return (fi->fattrib & AM_DIR) && !(fi->fattrib & (AM_HID | AM_SYS)) && fi->fname[0] != '.' &&
           strlen(fi->fname) <= FOLDER_MAX;
}

// The carts in /carts and its folders (a folder's own: in_folder), -1 without /carts
static COLD int count_carts(const char *in_folder) {
    DIR d;
    FILINFO fi;
    char path[8 + FOLDER_MAX + 1];
    int n = 0;
    snprintf(path, sizeof path, in_folder ? "/carts/%s" : "/carts", in_folder);
    if (f_opendir(&d, path) != FR_OK)
        return -1;
    while (f_readdir(&d, &fi) == FR_OK && fi.fname[0]) {
        if (!(fi.fattrib & (AM_DIR | AM_HID | AM_SYS)) && is_cart_name(fi.fname))
            n++;
        else if (!in_folder && is_folder_name(&fi)) {
            char name[FOLDER_MAX + 1];
            snprintf(name, sizeof name, "%.*s", FOLDER_MAX, fi.fname);   // (no longer: is_folder_name)
            int k = count_carts(name);
            n += k > 0 ? k : 0;
        }
    }
    f_closedir(&d);
    return n;
}

// "/carts/NAME", if NAME is a cart's path inside /carts (perhaps in a folder, one level deep)
static COLD bool is_firmware_name(const char *n) {   // NAME.bin, for /firmware
    size_t len = strlen(n);
    return n[0] != '.' && len > 4 && len <= 64 && !strcasecmp(n + len - 4, ".bin") && !strchr(n, '/') &&
           !strchr(n, '\\');
}

#define FW_FOLDER "/firmware/"
#define BASIC_FOLDER "/basic/"

static COLD bool basic_name(const char *name);

static COLD bool is_basic_upload(const char *n) {    // NAME.bas or NAME.prg, for /basic
    size_t len = strlen(n);
    return len > 4 && len <= 64 && (!strcasecmp(n + len - 4, ".bas") || !strcasecmp(n + len - 4, ".prg")) &&
           basic_name(n);
}

static COLD bool cart_path(char *path, size_t size, const char *name) {
    if (!strncmp(name, BASIC_FOLDER, sizeof BASIC_FOLDER - 1)) {   // a program for BASIC: /basic/NAME.bas
        if (!is_basic_upload(name + sizeof BASIC_FOLDER - 1))
            return false;
        snprintf(path, size, "%s", name);
        return true;
    }
    if (!strncmp(name, FW_FOLDER, sizeof FW_FOLDER - 1)) {   // a firmware image: /firmware/NAME.bin
        if (!is_firmware_name(name + sizeof FW_FOLDER - 1))
            return false;
        snprintf(path, size, "%s", name);
        return true;
    }
    const char *slash = strchr(name, '/');
    if (!is_cart_name(slash ? slash + 1 : name) || strchr(name, '\\') || strstr(name, "..") ||
        (slash && (slash == name || slash - name > FOLDER_MAX || strchr(slash + 1, '/'))) ||
        strlen(name) > CART_PATH_MAX)
        return false;
    snprintf(path, size, "/carts/%s", name);
    return true;
}

static COLD void set_status(int carts) {
    const char *type = fs.fs_type == FS_FAT32 ? "FAT32" : fs.fs_type == FS_FAT16 ? "FAT16" : "FAT12";
    if (carts < 0)
        snprintf(status, sizeof status, "sd: %lu MB %s, no /carts folder",
                 (unsigned long)(sd_blocks() / 2048), type);
    else
        snprintf(status, sizeof status, "sd: %lu MB %s, %d carts in /carts",
                 (unsigned long)(sd_blocks() / 2048), type, carts);
}

COLD bool storage_mount(void) {
    if (mounted && sd_alive())                         // still there: not one put in since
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
    static const char *const folders[] = { "/carts", "/saves", "/basic", "/firmware" };   // SPEC.md, Storage
    for (int i = 0; i < 4; i++)
        f_mkdir(folders[i]);                           // FR_EXIST when it is already there
    set_status(count_carts(NULL));
    return true;
}

COLD bool storage_present(void) {
    if (!mounted || !sd_alive()) {
        if (mounted)
            snprintf(status, sizeof status, "sd: no card (taken out)");
        mounted = false;
    }
    return mounted;
}

bool storage_mounted(void) {
    return mounted && sd_ready();
}

const char *storage_status(void) {
    return status;
}

static uint32_t listed_date;

COLD uint32_t storage_listed_date(void) {
    return listed_date;
}

COLD int storage_list_carts(const char *folder, storage_cart_fn fn, void *ctx) {
    if (!storage_mounted() || strchr(folder, '/') || strlen(folder) > FOLDER_MAX)
        return -1;
    DIR d;
    FILINFO fi;
    char path[8 + CART_PATH_MAX + 2];
    snprintf(path, sizeof path, folder[0] ? "/carts/%s" : "/carts", folder);
    if (f_opendir(&d, path) != FR_OK)
        return -1;
    int n = 0;
    while (f_readdir(&d, &fi) == FR_OK && fi.fname[0]) {
        uint8_t head[128];
        memset(head, 0, sizeof head);
        if (!folder[0] && is_folder_name(&fi)) {
            fn(ctx, fi.fname, 0, head, true);
            continue;
        }
        if ((fi.fattrib & (AM_DIR | AM_HID | AM_SYS)) || !is_cart_name(fi.fname))
            continue;                                  // the Mac's ._ files are hidden
        snprintf(path, sizeof path, folder[0] ? "/carts/%s/%s" : "/carts/%s%s", folder, fi.fname);
        FIL f;
        UINT got;
        if (f_open(&f, path, FA_READ) == FR_OK) {
            f_read(&f, head, sizeof head, &got);
            f_close(&f);
        }
        listed_date = (uint32_t)fi.fdate << 16 | fi.ftime;
        fn(ctx, fi.fname, (uint32_t)fi.fsize, head, false);
        n++;
    }
    f_closedir(&d);
    set_status(count_carts(NULL));
    return n;
}

COLD bool storage_has_cart(const char *name) {
    char path[8 + CART_PATH_MAX + 1];
    FILINFO fi;
    return cart_path(path, sizeof path, name) && storage_mounted() && f_stat(path, &fi) == FR_OK &&
           !(fi.fattrib & AM_DIR);
}

// ---- the cart slot in flash

// After firmware A and B (512 KB each), as in SPEC.md's flash layout: a 4 KB header sector, then
// the cart file as it is on the card
#define SLOT_OFS (1024u * 1024u)
#define SLOT_SIZE (2048u * 1024u)
#define SLOT_MAX (SLOT_SIZE - FLASH_SECTOR_SIZE)
#define SLOT_MAGIC 0x544F4C53u                         // "SLOT"

typedef struct {
    uint32_t magic, size;
    uint16_t fdate, ftime;
    char name[CART_PATH_MAX + 1];                      // its path inside /carts
} slot_header;

static const slot_header *slot_head(void) {
    return (const slot_header *)(STORAGE_FLASH + SLOT_OFS);
}

void storage_map_flash(void) {                         // window 1 (runtime 4-8 MB): flash 0-4 MB
    qmi_hw->atrans[1] = (0x400u << QMI_ATRANS1_SIZE_LSB) | (0u << QMI_ATRANS1_BASE_LSB);   // (4 KB units)
    xip_cache_invalidate_all();
}

extern char __flash_binary_end;

// Erases (data NULL) or programs one 4 KB sector. Flash can't be read meanwhile, so interrupts whose
// handlers run from flash wait; the video's (DMA IRQ 0 and the HDMI line builder, a user IRQ) run
// from RAM and go on, and core 1 never reads flash
static void __not_in_flash_func(flash_sector)(uint32_t ofs, const uint8_t *data, uint32_t keep0,
                                              uint32_t keep1) {
    uint32_t on0 = nvic_hw->iser[0], on1 = nvic_hw->iser[1];
    nvic_hw->icer[0] = on0 & ~keep0;
    nvic_hw->icer[1] = on1 & ~keep1;
    __dsb();
    __isb();
    if (data)
        flash_range_program(ofs, data, FLASH_SECTOR_SIZE);
    else
        flash_range_erase(ofs, FLASH_SECTOR_SIZE);
    nvic_hw->iser[0] = on0;
    nvic_hw->iser[1] = on1;
}

static COLD void ram_irqs(uint32_t keep[2]) {         // DMA IRQ 0 and user IRQs handled from RAM
    const uint32_t *vt = (const uint32_t *)scb_hw->vtor;
    keep[0] = keep[1] = 0;
    for (uint irq = DMA_IRQ_0; irq < 64; irq = irq == DMA_IRQ_0 ? FIRST_USER_IRQ : irq + 1) {
        if (irq >= FIRST_USER_IRQ + NUM_USER_IRQS)
            break;
        uint32_t h = vt[16 + irq] & ~1u;
        if (h >= SRAM_BASE && h < SRAM_END)
            keep[irq / 32] |= 1u << (irq % 32);
    }
}

COLD const char *storage_slot_name(void) {
    return slot_head()->magic == SLOT_MAGIC ? slot_head()->name : "";
}

COLD const uint8_t *storage_load_cart(const char *name, uint32_t *size, uint8_t *buf,
                                      void (*progress)(uint32_t done, uint32_t total), bool *copied,
                                      const char **err) {
    *copied = false;
    char path[8 + CART_PATH_MAX + 1];
    FILINFO fi;
    if (!cart_path(path, sizeof path, name) || !storage_mount() || f_stat(path, &fi) != FR_OK) {
        *err = "not on the card";
        return NULL;
    }
    if (fi.fsize > SLOT_MAX) {
        *err = "larger than flash's 2 MB cart slot";
        return NULL;
    }
    if ((uintptr_t)&__flash_binary_end > XIP_BASE + SLOT_OFS || PICO_FLASH_SIZE_BYTES < SLOT_OFS + SLOT_SIZE) {
        *err = "no cart slot in this flash";
        return NULL;
    }
    const slot_header *h = slot_head();
    const uint8_t *data = (const uint8_t *)(STORAGE_FLASH + SLOT_OFS + FLASH_SECTOR_SIZE);
    *size = (uint32_t)fi.fsize;
    if (h->magic == SLOT_MAGIC && h->size == fi.fsize && h->fdate == fi.fdate && h->ftime == fi.ftime &&
        !strcmp(h->name, name))
        return data;

    FIL f;
    if (f_open(&f, path, FA_READ) != FR_OK) {
        *err = "can't be opened";
        return NULL;
    }
    uint32_t keep[2], stale = 0;
    ram_irqs(keep);
    *copied = true;
    flash_sector(SLOT_OFS, NULL, keep[0], keep[1]);    // no header: the slot holds nothing meanwhile
    for (uint32_t pos = 0; pos < *size; pos += FLASH_SECTOR_SIZE) {
        UINT got = 0;
        uint32_t want = *size - pos < FLASH_SECTOR_SIZE ? *size - pos : FLASH_SECTOR_SIZE;
        if (f_read(&f, buf, want, &got) != FR_OK || got != want) {
            f_close(&f);
            *err = "read error";
            return NULL;
        }
        memset(buf + got, 0xFF, FLASH_SECTOR_SIZE - got);
        uint32_t ofs = SLOT_OFS + FLASH_SECTOR_SIZE + pos;
        flash_sector(ofs, NULL, keep[0], keep[1]);
        flash_sector(ofs, buf, keep[0], keep[1]);
        if (memcmp((const void *)(STORAGE_FLASH + ofs), buf, FLASH_SECTOR_SIZE)) {
            stale++;
            xip_cache_invalidate_all();
            if (memcmp((const void *)(STORAGE_FLASH + ofs), buf, FLASH_SECTOR_SIZE)) {
                f_close(&f);
                *err = "flash write failed";
                return NULL;
            }
        }
        if (progress)
            progress(pos + want, *size);
    }
    f_close(&f);
    memset(buf, 0xFF, FLASH_SECTOR_SIZE);              // the header last: the slot is whole
    slot_header *nh = (slot_header *)buf;
    nh->magic = SLOT_MAGIC;
    nh->size = *size;
    nh->fdate = fi.fdate;
    nh->ftime = fi.ftime;
    snprintf(nh->name, sizeof nh->name, "%s", name);
    flash_sector(SLOT_OFS, buf, keep[0], keep[1]);
    if (stale)
        printf("cart slot: %lu sectors read stale until the cache was invalidated\n", (unsigned long)stale);
    return data;
}

static COLD void forget_slot(const char *name) {     // flash's copy of /carts/NAME goes, if it has one
    if (slot_head()->magic == SLOT_MAGIC && !strcasecmp(slot_head()->name, name)) {
        uint32_t keep[2];
        ram_irqs(keep);
        flash_sector(SLOT_OFS, NULL, keep[0], keep[1]);
    }
}

COLD const char *storage_put_cart(const char *name, uint32_t size, uint8_t *buf,
                                  bool (*fill)(uint8_t *buf, uint32_t n, void *ctx), void *ctx) {
    char path[8 + CART_PATH_MAX + 1], tmp[8 + CART_PATH_MAX + 1];
    if (!cart_path(path, sizeof path, name))
        return "not a cart's name (NAME.cart, NAME.sid or FOLDER/NAME.cart; /firmware/NAME.bin; /basic/NAME.bas)";
    if (!storage_mount())
        return "no card";
    f_mkdir("/carts");
    f_mkdir("/firmware");
    const char *slash = strchr(name, '/');
    if (slash && name[0] != '/') {                     // its folder, if new
        snprintf(tmp, sizeof tmp, "/carts/%.*s", (int)(slash - name), name);
        f_mkdir(tmp);
    }
    snprintf(tmp, sizeof tmp, "%.*s.tmp", (int)(strrchr(path, '.') - path), path);
    FIL f;
    if (f_open(&f, tmp, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK)
        return "can't create the file";
    const char *err = NULL;
    for (uint32_t pos = 0; pos < size && !err; pos += FLASH_SECTOR_SIZE) {
        uint32_t n = size - pos < FLASH_SECTOR_SIZE ? size - pos : FLASH_SECTOR_SIZE;
        UINT put;
        if (!fill(buf, n, ctx))
            err = "transfer stopped";
        else if (f_write(&f, buf, n, &put) != FR_OK || put != n)
            err = "write error (card full?)";
    }
    if (f_close(&f) != FR_OK && !err)
        err = "write error";
    if (err) {
        f_unlink(tmp);
        return err;
    }
    f_unlink(path);                                    // the old one goes once the new one is whole
    if (f_rename(tmp, path) != FR_OK)
        return "can't rename the file";
    // without a clock every file the console writes has the same date, so a new upload could pass
    // for the copy of the old one in flash: that copy goes
    forget_slot(name);
    return NULL;
}

// ---- firmware updates

COLD const char *storage_put_firmware(uint32_t size, uint32_t crc, uint8_t *buf,
                                      bool (*fill)(uint8_t *buf, uint32_t n, void *ctx), void *ctx,
                                      fw_partition *p) {
    const char *err = fw_target(p, buf, FLASH_SECTOR_SIZE);
    if (err)
        return err;
    if (!size || size > p->size)
        return "too large for the partition";
    uint32_t keep[2];
    ram_irqs(keep);
    for (uint32_t pos = 0; pos < size; pos += FLASH_SECTOR_SIZE) {
        uint32_t n = size - pos < FLASH_SECTOR_SIZE ? size - pos : FLASH_SECTOR_SIZE;
        if (!fill(buf, n, ctx))
            return "transfer stopped";
        memset(buf + n, 0xFF, FLASH_SECTOR_SIZE - n);
        flash_sector(p->start + pos, NULL, keep[0], keep[1]);
        flash_sector(p->start + pos, buf, keep[0], keep[1]);
    }
    return fw_check(p, size, crc, fw_marker, buf, FLASH_SECTOR_SIZE);
}

// fw_buy with only the interrupts whose handlers are in SRAM left on (as flash_sector), and the
// flash interface's divider set again after the boot ROM's flash work
static int __no_inline_not_in_flash_func(buy_held)(uint8_t *buf, uint32_t keep0, uint32_t keep1) {
    uint32_t on0 = nvic_hw->iser[0], on1 = nvic_hw->iser[1];
    nvic_hw->icer[0] = on0 & ~keep0;
    nvic_hw->icer[1] = on1 & ~keep1;
    __dsb();
    __isb();
    int rc = fw_buy(buf, FLASH_SECTOR_SIZE);
    console_flash_divider();
    nvic_hw->iser[0] = on0;
    nvic_hw->iser[1] = on1;
    return rc;
}

// /firmware's images: each NAME.bin is read through for a board's marker and build time
COLD int storage_list_firmware(storage_fw_fn fn, void *ctx, uint8_t *buf) {
    if (!storage_mount())
        return -1;
    DIR d;
    FILINFO fi;
    int n = 0;
    if (f_opendir(&d, "/firmware") != FR_OK)
        return 0;
    while (f_readdir(&d, &fi) == FR_OK && fi.fname[0]) {
        if ((fi.fattrib & (AM_DIR | AM_HID | AM_SYS)) || !is_firmware_name(fi.fname))
            continue;
        storage_fw e;
        snprintf(e.name, sizeof e.name, "%s", fi.fname);
        e.size = (uint32_t)fi.fsize;
        e.stamp[0] = 0;
        e.board = -1;
        char path[sizeof FW_FOLDER + 64];
        snprintf(path, sizeof path, FW_FOLDER "%s", fi.fname);
        FIL f;
        if (fi.fsize <= 2u << 20 && f_open(&f, path, FA_READ) == FR_OK) {
            // in pieces, each starting with the last one's end, so a marker across the seam is found
            UINT got;
            uint32_t keep = 0;
            while (f_read(&f, buf + keep, FLASH_SECTOR_SIZE - keep, &got) == FR_OK && got) {
                e.board = (int8_t)fw_identify(buf, keep + got, e.board, e.stamp);
                if (e.stamp[0])
                    break;                             // (the marker and time sit together)
                uint32_t had = keep + got;             // the last bytes, for the next piece
                keep = had < FW_IDENT_OVERLAP ? had : FW_IDENT_OVERLAP;
                memmove(buf, buf + had - keep, keep);
                if (sd_idle)
                    sd_idle();
            }
            f_close(&f);
        }
        if (!fn(ctx, n, &e))
            break;
        n++;
    }
    f_closedir(&d);
    return n;
}

// Reads /firmware/NAME through, 4 KB at a time into buf: chunk(buf, n, ctx) for each piece (false
// stops), the size and CRC-32 at the end. NULL when done, else what went wrong
static COLD const char *read_firmware(const char *name, uint8_t *buf, uint32_t *size, uint32_t *crc,
                                      bool (*chunk)(const uint8_t *buf, uint32_t n, void *ctx), void *ctx) {
    char path[sizeof FW_FOLDER + 64];
    if (!is_firmware_name(name))
        return "not a firmware image's name";
    if (!storage_mount())
        return "no card";
    snprintf(path, sizeof path, FW_FOLDER "%s", name);
    FIL f;
    if (f_open(&f, path, FA_READ) != FR_OK)
        return "it isn't on the card";
    *size = (uint32_t)f_size(&f);
    *crc = 0;
    const char *err = NULL;
    for (uint32_t pos = 0; pos < *size && !err;) {
        UINT got;
        if (f_read(&f, buf, FLASH_SECTOR_SIZE, &got) != FR_OK || !got) {
            err = "read error";
            break;
        }
        *crc = fw_crc32(*crc, buf, got);
        pos += got;
        if (chunk && !chunk(buf, got, ctx))
            err = "stopped";
    }
    f_close(&f);
    return err;
}

COLD const char *storage_check_firmware(const char *name, uint8_t *buf, uint32_t *size, uint32_t *crc) {
    return read_firmware(name, buf, size, crc, NULL, NULL);
}

COLD const char *storage_send_firmware(const char *name, uint8_t *buf, uint32_t crc,
                                       bool (*chunk)(const uint8_t *buf, uint32_t n, void *ctx), void *ctx) {
    uint32_t size, again;
    const char *err = read_firmware(name, buf, &size, &again, chunk, ctx);
    if (!err && again != crc)
        err = "the card read differently twice (CRC)";
    return err;
}

typedef struct {
    FIL *f;
    void (*progress)(uint32_t done, uint32_t total);
    uint32_t done, total;
} fill_ctx;

static COLD bool fill_from_file(uint8_t *buf, uint32_t n, void *ctx) {
    fill_ctx *c = ctx;
    UINT got;
    if (f_read(c->f, buf, n, &got) != FR_OK || got != n)
        return false;
    c->done += n;
    if (c->progress)
        c->progress(c->done, c->total);
    return true;
}

COLD const char *storage_install_firmware(const char *name, uint8_t *buf, fw_partition *p,
                                          void (*progress)(uint32_t done, uint32_t total)) {
    uint32_t size, crc;
    const char *err = read_firmware(name, buf, &size, &crc, NULL, NULL);   // its CRC first
    if (err)
        return err;
    char path[sizeof FW_FOLDER + 64];
    snprintf(path, sizeof path, FW_FOLDER "%s", name);
    FIL f;
    if (f_open(&f, path, FA_READ) != FR_OK)
        return "it isn't on the card";
    fill_ctx c = { &f, progress, 0, size };
    err = storage_put_firmware(size, crc, buf, fill_from_file, &c, p);   // then flash, checked against it
    f_close(&f);
    return err;
}

COLD const char *storage_keep_firmware(uint8_t *buf) {
    if (!fw_buy_pending())
        return NULL;
    uint32_t keep[2];
    ram_irqs(keep);
    return buy_held(buf, keep[0], keep[1]) ? "the boot ROM refused" : NULL;
}

COLD const char *storage_remove_cart(const char *name) {
    char path[8 + CART_PATH_MAX + 3];
    if (!storage_mount())
        return "no card";
    if (!strchr(name, '/') && !strchr(name, '\\') && !strstr(name, "..") && name[0] && name[0] != '.' &&
        strlen(name) <= FOLDER_MAX && !is_cart_name(name)) {          // a folder
        snprintf(path, sizeof path, "/carts/%s", name);
        FILINFO fi;
        if (f_stat(path, &fi) != FR_OK || !(fi.fattrib & AM_DIR))
            return "no such folder";
        DIR d;                                         // the Mac's ._ files don't keep it
        if (f_opendir(&d, path) == FR_OK) {
            char inner[8 + FOLDER_MAX + 1 + FF_LFN_BUF + 1];
            while (f_readdir(&d, &fi) == FR_OK && fi.fname[0]) {
                if (strncmp(fi.fname, "._", 2) && strcmp(fi.fname, ".DS_Store")) {
                    f_closedir(&d);
                    return "the folder isn't empty";
                }
                snprintf(inner, sizeof inner, "/carts/%s/%s", name, fi.fname);
                f_unlink(inner);
            }
            f_closedir(&d);
        }
        if (f_unlink(path) != FR_OK)
            return "can't remove the folder";
    } else {
        if (!cart_path(path, sizeof path, name))
            return "not a cart's name (NAME.cart, NAME.sid, FOLDER/NAME.cart or FOLDER)";
        FRESULT r = f_unlink(path);
        if (r == FR_NO_FILE)
            return "no such cart";
        if (r != FR_OK)
            return "can't remove the file";
        char *base = strrchr(path, '/') + 1;           // its ._ file, if a Mac put one there
        memmove(base + 2, base, strlen(base) + 1);
        base[0] = '.', base[1] = '_';
        f_unlink(path);
        forget_slot(name);
    }
    set_status(count_carts(NULL));
    return NULL;
}

static COLD void save_path(char *path, size_t size, const char *cart, const char *ext) {
    const char *slash = strrchr(cart, '/');            // /saves has no folders
    if (slash)
        cart = slash + 1;
    size_t n = strlen(cart);
    if (n > 5 && !strcasecmp(cart + n - 5, ".cart"))
        n -= 5;
    snprintf(path, size, "/saves/%.*s%s", (int)n, cart, ext);
}

COLD int storage_read_save(const char *cart, uint8_t *buf, uint32_t max) {
    if (!storage_mount())
        return -1;
    char path[8 + FF_LFN_BUF + 1];
    save_path(path, sizeof path, cart, ".sav");
    FIL f;
    UINT got = 0;
    if (f_open(&f, path, FA_READ) != FR_OK)
        return 0;
    if (f_read(&f, buf, max, &got) != FR_OK)
        got = 0;
    f_close(&f);
    return (int)got;
}

COLD bool storage_write_save(const char *cart, const uint8_t *buf, uint32_t len) {
    if (!storage_mount())
        return false;
    char path[8 + FF_LFN_BUF + 1], tmp[8 + FF_LFN_BUF + 1];
    save_path(path, sizeof path, cart, ".sav");
    save_path(tmp, sizeof tmp, cart, ".tmp");
    f_mkdir("/saves");
    FIL f;
    UINT put = 0;
    if (f_open(&f, tmp, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK)
        return false;
    bool ok = f_write(&f, buf, len, &put) == FR_OK && put == len;
    ok = f_close(&f) == FR_OK && ok;
    if (!ok) {
        f_unlink(tmp);
        return false;
    }
    f_unlink(path);
    ok = f_rename(tmp, path) == FR_OK;
    printf("save: %s, %u bytes%s\n", path, (unsigned)len, ok ? "" : ", not written");
    return ok;
}

// ---- BASIC's files in /basic

struct storage_file {
    FIL f;
    bool open, write;
    char path[8 + FF_LFN_BUF + 1], tmp[8 + FF_LFN_BUF + 1];   // a file being written, and its name meanwhile
};

uint32_t storage_file_size(void) {
    return sizeof(storage_file);
}

static COLD bool basic_name(const char *name) {
    if (!name[0] || name[0] == '.' || strlen(name) > FF_LFN_BUF - 5)
        return false;
    for (const char *p = name; *p; p++)
        if (*p == '/' || *p == '\\' || *p == ':' || (unsigned char)*p < 32)
            return false;
    return true;
}

COLD bool storage_basic_open(storage_file *f, const char *name, bool write, uint32_t *size) {
    if (f->open)
        storage_basic_close(f);
    if (!basic_name(name) || !storage_mount())
        return false;
    memset(f, 0, sizeof *f);
    f_mkdir("/basic");
    if (write) {                                       // into NAME.tmp, renamed when it is closed
        const char *dot = strrchr(name, '.');
        snprintf(f->path, sizeof f->path, dot ? "/basic/%s" : "/basic/%s.prg", name);
        snprintf(f->tmp, sizeof f->tmp, "/basic/%.*s.tmp", (int)(dot ? dot - name : (int)strlen(name)), name);
        if (f_open(&f->f, f->tmp, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK)
            return false;
        *size = 0;
    } else {
        static const char *const ext[3] = { "", ".prg", ".bas" };
        int i;
        for (i = 0; i < 3; i++) {                      // (FAT matches names without regard to case)
            snprintf(f->path, sizeof f->path, "/basic/%s%s", name, ext[i]);
            if (f_open(&f->f, f->path, FA_READ) == FR_OK)
                break;
        }
        if (i == 3)
            return false;
        *size = (uint32_t)f_size(&f->f);
    }
    f->open = true;
    f->write = write;
    return true;
}

COLD uint32_t storage_basic_read(storage_file *f, uint32_t pos, uint8_t *dst, uint32_t len) {
    UINT got = 0;
    if (!f->open || f->write || f_lseek(&f->f, pos) != FR_OK || f_read(&f->f, dst, len, &got) != FR_OK)
        return 0;
    return got;
}

COLD uint32_t storage_basic_write(storage_file *f, const uint8_t *src, uint32_t len) {
    UINT put = 0;
    if (!f->open || !f->write || f_write(&f->f, src, len, &put) != FR_OK)
        return 0;
    return put;
}

COLD bool storage_basic_close(storage_file *f) {
    if (!f->open)
        return false;
    f->open = false;
    bool ok = f_close(&f->f) == FR_OK;
    if (f->write) {                                    // the old file goes once the new one is whole
        if (ok) {
            f_unlink(f->path);
            ok = f_rename(f->tmp, f->path) == FR_OK;
        } else {
            f_unlink(f->tmp);
        }
    }
    return ok;
}

#define LIST_LINE 33                                   // 24 for the name, a space, 7 for the size, CR

COLD uint32_t storage_basic_list(char *buf, uint32_t max) {
    uint32_t n = 0, lines = 0, room = max > 16 ? (max - 16) / LIST_LINE : 0;
    DIR d;
    FILINFO fi;
    if (storage_mount() && f_opendir(&d, "/basic") == FR_OK) {
        while (lines < room && f_readdir(&d, &fi) == FR_OK && fi.fname[0]) {
            if (fi.fattrib & (AM_DIR | AM_HID | AM_SYS) || fi.fname[0] == '.')
                continue;
            char line[LIST_LINE + 1];
            snprintf(line, sizeof line, "%-24.24s %7lu\r", fi.fname, (unsigned long)fi.fsize);
            uint32_t at = lines++;                     // in order of name: the lines are all one length
            for (; at > 0 && strncasecmp(buf + (at - 1) * LIST_LINE, line, 24) > 0; at--)
                memcpy(buf + at * LIST_LINE, buf + (at - 1) * LIST_LINE, LIST_LINE);
            memcpy(buf + at * LIST_LINE, line, LIST_LINE);
        }
        f_closedir(&d);
    }
    n = lines * LIST_LINE;
    n += (uint32_t)snprintf(buf + n, max - n, "%lu FILE%s\r", (unsigned long)lines, lines == 1 ? "" : "S");
    return n;
}

// FatFs's file dates: the network's time where there is one (datetime.h), else the fixed date it
// used before (ffconf.h)
DWORD get_fattime(void) {
    datetime t;
    if (!datetime_now(&t) || t.year < 1980 || t.year > 2107)
        return (DWORD)(FF_NORTC_YEAR - 1980) << 25 | (DWORD)FF_NORTC_MON << 21 | (DWORD)FF_NORTC_MDAY << 16;
    return (DWORD)(t.year - 1980) << 25 | (DWORD)t.month << 21 | (DWORD)t.day << 16 | (DWORD)t.hour << 11 |
           (DWORD)t.min << 5 | (DWORD)(t.sec / 2);
}
