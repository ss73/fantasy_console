// The microSD card's file system (FatFs over sd.c): mounting, and what the console reads from it.
#pragma once

#include <stdbool.h>
#include <stdint.h>

// Mounts the card if one is in and it isn't mounted; true when it is. A card that stops answering
// is mounted again on the next call.
bool storage_mount(void);
bool storage_mounted(void);
// Asks the card whether it is still there (a few microseconds); false once it has been taken out
bool storage_present(void);
// One line on the card for the status output: its size, type and how many carts /carts holds
const char *storage_status(void);

// A cart's name below is its path inside /carts: "game.cart", or "folder/game.cart" for one in a
// folder of /carts (one level deep; a folder's name is at most FOLDER_MAX characters)
#define FOLDER_MAX 31
#define CART_PATH_MAX (FOLDER_MAX + 1 + 64)

// The carts in /carts (folder "") or in one of its folders: calls fn for each .cart or .sid file with
// its file name, size and first 128 bytes (its HEAD chunk when it is a cart), and, in /carts itself,
// for each folder (is_folder, size 0, head zeros); returns how many carts, -1 without a card or folder
typedef void (*storage_cart_fn)(void *ctx, const char *name, uint32_t size, const uint8_t head[128],
                                bool is_folder);
int storage_list_carts(const char *folder, storage_cart_fn fn, void *ctx);
uint32_t storage_listed_date(void);                    // in fn: the file's FAT date (high 16 bits) and time
// Whether /carts holds NAME
bool storage_has_cart(const char *name);

// Flash's cart slot (SPEC.md, Storage): the SD cart that runs is copied there and runs from flash
// like a built-in one. Copies /carts/NAME unless the slot already holds that file (same name, size
// and date); returns the cart, or NULL with a reason in *err. buf: 4 KB of scratch RAM; progress is
// called after each 4 KB with the bytes done of the total; *copied says whether it copied.
const uint8_t *storage_load_cart(const char *name, uint32_t *size, uint8_t *buf,
                                 void (*progress)(uint32_t done, uint32_t total), bool *copied,
                                 const char **err);
// The name of the cart in the slot, "" if none
const char *storage_slot_name(void);

// Flash by its own offsets: the image runs from a partition (common/fwupdate.h), where XIP_BASE is
// the partition's start, so storage_map_flash maps the whole flash at STORAGE_FLASH, cached (QMI
// address translation window 1). Call it first thing in main().
#define STORAGE_FLASH (XIP_BASE + 0x400000u)
void storage_map_flash(void);

// Firmware updates (common/fwupdate.h; Ctrl-F, tools/fwpush console): SIZE bytes, from fill as for
// storage_put_cart, into the partition not running, then checked against CRC; NULL when it is whole
// (p then says where, for fw_restart), else what went wrong. buf: 4 KB of scratch RAM, word aligned.
#include "fwupdate.h"
const char *storage_put_firmware(uint32_t size, uint32_t crc, uint8_t *buf,
                                 bool (*fill)(uint8_t *buf, uint32_t n, void *ctx), void *ctx, fw_partition *p);
// Images on the card, /firmware/NAME.bin (SPEC.md, firmware updates): fn(ctx, index, image) for
// each (false stops), with the board it is for (FW_BOARD_*, -1 neither) and its build time ("" if it
// has none). buf: 4 KB. Returns how many it went through, -1 without a card.
typedef struct {
    char name[65];
    uint32_t size;
    int8_t board;
    char stamp[FW_STAMP_LEN + 1];
} storage_fw;
typedef bool (*storage_fw_fn)(void *ctx, int index, const storage_fw *image);
int storage_list_firmware(storage_fw_fn fn, void *ctx, uint8_t *buf);
// The console's own from the card: its CRC-32 read first, then written to the partition not running
// as storage_put_firmware does, progress after each 4 KB. NULL when it is whole (p then says where).
const char *storage_install_firmware(const char *name, uint8_t *buf, fw_partition *p,
                                     void (*progress)(uint32_t done, uint32_t total));
// One for the I/O controller: its size and CRC-32 (a first read), then the bytes again 4 KB at a time
// to chunk (false stops), checked against that CRC
const char *storage_check_firmware(const char *name, uint8_t *buf, uint32_t *size, uint32_t *crc);
const char *storage_send_firmware(const char *name, uint8_t *buf, uint32_t crc,
                                  bool (*chunk)(const uint8_t *buf, uint32_t n, void *ctx), void *ctx);
// Keeps the image being tried, if this start is a try (an update, or a flash over USB): call once it
// has run a while. NULL if there was nothing to keep or it is kept, else what went wrong.
const char *storage_keep_firmware(uint8_t *buf);

// Writes /carts/NAME (a .cart or .sid, perhaps in a folder, which is made if it isn't there) of SIZE
// bytes, replacing any file of that name once it is whole:
// fill(buf, n, ctx) supplies the next n bytes (at most 4 KB at a time) and returns false to give up.
// buf: 4 KB of scratch RAM. NULL when done, else what went wrong.
const char *storage_put_cart(const char *name, uint32_t size, uint8_t *buf,
                             bool (*fill)(uint8_t *buf, uint32_t n, void *ctx), void *ctx);

// Removes /carts/NAME (a cart, perhaps in a folder, with the Mac's ._ file beside it), or the folder
// /carts/NAME when it is empty. NULL when done, else what went wrong.
const char *storage_remove_cart(const char *name);

// A cart's save, /saves/CART.sav (CART: its file name without its folder or .cart). Reading returns
// the bytes read (0 for no save), -1 without a card; writing replaces the file once the new one is
// whole.
int storage_read_save(const char *cart, uint8_t *buf, uint32_t max);
bool storage_write_save(const char *cart, const uint8_t *buf, uint32_t len);

// BASIC's files in /basic (SPEC.md, BASIC): names without folders, matched without regard to case.
// Opening to read tries NAME, then NAME.prg, then NAME.bas; opening to write adds .prg to a name
// without an extension and replaces any file of that name once it is closed. f: storage_file_size()
// bytes of the caller's (opening it again reuses it). false if there is no such file, or no card.
typedef struct storage_file storage_file;
uint32_t storage_file_size(void);
bool storage_basic_open(storage_file *f, const char *name, bool write, uint32_t *size);
uint32_t storage_basic_read(storage_file *f, uint32_t pos, uint8_t *dst, uint32_t len);
uint32_t storage_basic_write(storage_file *f, const uint8_t *src, uint32_t len);   // appends
bool storage_basic_close(storage_file *f);
// /basic's files as text, one "NAME  SIZE" line each (CR-terminated, 33 characters), by name, then
// "N FILES": its length, at most max (the files that don't fit are left out)
uint32_t storage_basic_list(char *buf, uint32_t max);
