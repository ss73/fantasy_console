// A microSD card in SPI mode on SPI1 (SPEC.md, Pin map): MISO GPIO 8, CS GPIO 9, SCK GPIO 10,
// MOSI GPIO 11. 512-byte blocks, SDSC and SDHC/SDXC cards.
#pragma once

#include <stdbool.h>
#include <stdint.h>

bool sd_init(void);                                    // finds and starts a card; false if none answers
bool sd_ready(void);                                   // a card was started and hasn't failed since
bool sd_read(uint32_t block, uint8_t *buf, uint32_t count);
bool sd_write(uint32_t block, const uint8_t *buf, uint32_t count);
bool sd_alive(void);                                   // asks the card; false (and not ready) if it's gone
bool sd_sync(void);                                    // waits until the card has finished writing
uint32_t sd_blocks(void);
// Called while waiting on the card and before each transfer, if set: slow work's housekeeping
extern void (*sd_idle)(void);
// The command the last failed sd_init stopped at (CMD0: nothing answered) and its response
const char *sd_fail(uint8_t *r1);
// The link's clock and error counts since power-up, for the status output
void sd_describe(char *buf, uint32_t size);
