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

// Writes /carts/NAME (a .cart or .sid, perhaps in a folder, which is made if it isn't there) of SIZE
// bytes, replacing any file of that name once it is whole:
// fill(buf, n, ctx) supplies the next n bytes (at most 4 KB at a time) and returns false to give up.
// buf: 4 KB of scratch RAM. NULL when done, else what went wrong.
const char *storage_put_cart(const char *name, uint32_t size, uint8_t *buf,
                             bool (*fill)(uint8_t *buf, uint32_t n, void *ctx), void *ctx);

// A cart's save, /saves/CART.sav (CART: its file name without its folder or .cart). Reading returns
// the bytes read (0 for no save), -1 without a card; writing replaces the file once the new one is
// whole.
int storage_read_save(const char *cart, uint8_t *buf, uint32_t max);
bool storage_write_save(const char *cart, const uint8_t *buf, uint32_t len);
