// A microSD card in SPI mode (sd.h). Start-up at 400 kHz as the card requires, then 25 MHz, the
// fastest SPI mode clock every card supports. Commands follow the SD Physical Layer Simplified
// Specification: CMD0 to SPI mode, CMD8 for the voltage check, ACMD41 until the card is ready,
// CMD58 for block or byte addressing; single blocks with CMD17 and CMD24, runs with CMD18 and CMD25.

#include "sd.h"

#include "fast.h"
#include "hardware/gpio.h"
#include "hardware/spi.h"
#include "pico/time.h"

#define SD_SPI spi1
#define SD_MISO 8
#define SD_CS 9
#define SD_SCK 10
#define SD_MOSI 11
#define SLOW_HZ 400000
#define FAST_HZ 25000000

static bool ready, block_addr;                         // block_addr: SDHC/SDXC (else byte addresses)
static uint32_t blocks;
void (*sd_idle)(void);

static inline void idle(void) {
    if (sd_idle)
        sd_idle();
}
static uint8_t fail_step, fail_r1;                   // where the last sd_init stopped (sd_fail)

#define FAIL(step, r) do { fail_step = (step); fail_r1 = (r); deselect(); return false; } while (0)

static COLD uint8_t xfer(uint8_t b) {
    uint8_t r;
    spi_write_read_blocking(SD_SPI, &b, &r, 1);
    return r;
}

static COLD void deselect(void) {
    gpio_put(SD_CS, 1);
    xfer(0xFF);                                        // the card lets go of MISO after a clock
}

static COLD bool wait_idle(uint32_t ms) {              // the card holds MISO low while busy
    absolute_time_t until = make_timeout_time_ms(ms);
    do {
        if (xfer(0xFF) == 0xFF)
            return true;
        idle();
    } while (absolute_time_diff_us(get_absolute_time(), until) > 0);
    return false;
}

static COLD bool select_card(void) {
    gpio_put(SD_CS, 0);
    xfer(0xFF);
    if (wait_idle(500))
        return true;
    deselect();
    return false;
}

// Sends a command (CS stays low); returns its R1 response, 0xFF if none came
static COLD uint8_t cmd(uint8_t c, uint32_t arg) {
    if (c & 0x80) {                                    // ACMD: CMD55 first
        c &= 0x7F;
        uint8_t r = cmd(55, 0);
        if (r > 1)
            return r;
    }
    deselect();
    if (!select_card())
        return 0xFF;
    uint8_t crc = c == 0 ? 0x95 : c == 8 ? 0x87 : 0x01;   // only CMD0 and CMD8 are checked
    uint8_t f[6] = { (uint8_t)(0x40 | c), (uint8_t)(arg >> 24), (uint8_t)(arg >> 16),
                     (uint8_t)(arg >> 8), (uint8_t)arg, crc };
    spi_write_blocking(SD_SPI, f, 6);
    if (c == 12)
        xfer(0xFF);                                    // CMD12: skip a stuff byte
    uint8_t r;
    for (int i = 0; i < 10; i++)
        if (!((r = xfer(0xFF)) & 0x80))
            return r;
    return 0xFF;
}

static COLD bool read_data(uint8_t *buf, uint32_t len) {   // a data block after its start token
    absolute_time_t until = make_timeout_time_ms(200);
    uint8_t t;
    while ((t = xfer(0xFF)) == 0xFF) {
        if (absolute_time_diff_us(get_absolute_time(), until) <= 0)
            return false;
        idle();
    }
    if (t != 0xFE)
        return false;
    spi_read_blocking(SD_SPI, 0xFF, buf, len);
    xfer(0xFF);                                        // the CRC, unchecked
    xfer(0xFF);
    return true;
}

static COLD bool write_data(const uint8_t *buf, uint8_t token) {
    if (!wait_idle(500))
        return false;
    xfer(token);
    if (token == 0xFD)                                 // stop a multiple-block write
        return true;
    spi_write_blocking(SD_SPI, buf, 512);
    xfer(0xFF);                                        // a dummy CRC
    xfer(0xFF);
    return (xfer(0xFF) & 0x1F) == 0x05;                // data accepted
}

COLD bool sd_init(void) {
    ready = false;
    spi_init(SD_SPI, SLOW_HZ);
    gpio_set_function(SD_MISO, GPIO_FUNC_SPI);
    gpio_set_function(SD_SCK, GPIO_FUNC_SPI);
    gpio_set_function(SD_MOSI, GPIO_FUNC_SPI);
    gpio_pull_up(SD_MISO);                             // a card's DO floats until it is selected
    gpio_init(SD_CS);
    gpio_set_dir(SD_CS, GPIO_OUT);
    gpio_put(SD_CS, 1);
    for (int i = 0; i < 10; i++)                       // 80 clocks with CS high: the card wakes up
        xfer(0xFF);

    uint8_t r = 0xFF;
    for (int i = 0; i < 10 && r != 1; i++)
        r = cmd(0, 0);                                 // to SPI mode, idle
    if (r != 1)
        FAIL(1, r);
    bool v2 = false;
    if ((r = cmd(8, 0x1AA)) == 1) {                          // version 2: echoes the check pattern
        uint8_t ocr[4];
        spi_read_blocking(SD_SPI, 0xFF, ocr, 4);
        if (ocr[2] != 0x01 || ocr[3] != 0xAA)
            FAIL(2, ocr[3]);
        v2 = true;
    }
    absolute_time_t until = make_timeout_time_ms(1000);
    while ((r = cmd(0x80 | 41, v2 ? 1u << 30 : 0)) != 0) {  // ACMD41 (HCS for version 2) until ready
        if (r > 1 || absolute_time_diff_us(get_absolute_time(), until) <= 0)
            FAIL(3, r);
        idle();
    }
    block_addr = false;
    if (v2 && cmd(58, 0) == 0) {                       // the OCR's CCS bit: block addresses
        uint8_t ocr[4];
        spi_read_blocking(SD_SPI, 0xFF, ocr, 4);
        block_addr = ocr[0] & 0x40;
    }
    if (!block_addr && (r = cmd(16, 512)) != 0)        // byte-addressed cards: 512-byte blocks
        FAIL(4, r);
    spi_set_baudrate(SD_SPI, FAST_HZ);

    blocks = 0;                                        // the size, from the CSD
    uint8_t csd[16];
    if (cmd(9, 0) == 0 && read_data(csd, 16)) {
        if ((csd[0] >> 6) == 1) {                      // CSD version 2: (C_SIZE + 1) x 512 KB
            uint32_t c_size = ((uint32_t)(csd[7] & 0x3F) << 16) | (uint32_t)csd[8] << 8 | csd[9];
            blocks = (c_size + 1) * 1024;
        } else {                                       // version 1
            uint32_t c_size = ((uint32_t)(csd[6] & 3) << 10) | (uint32_t)csd[7] << 2 | csd[8] >> 6;
            uint32_t mult = ((csd[9] & 3) << 1) | csd[10] >> 7, bl_len = csd[5] & 15;
            blocks = (c_size + 1) << (mult + 2 + bl_len - 9);
        }
    }
    deselect();
    fail_step = 0;
    ready = true;
    return true;
}

const char *sd_fail(uint8_t *r1) {
    static const char *const step[] = { "none", "CMD0", "CMD8", "ACMD41", "CMD16" };
    *r1 = fail_r1;
    return step[fail_step];
}

bool sd_ready(void) {
    return ready;
}

uint32_t sd_blocks(void) {
    return blocks;
}

COLD bool sd_read(uint32_t block, uint8_t *buf, uint32_t count) {
    if (!ready || !count)
        return false;
    idle();
    uint32_t a = block_addr ? block : block * 512;
    bool ok;
    if (count == 1) {
        ok = cmd(17, a) == 0 && read_data(buf, 512);
    } else {
        ok = cmd(18, a) == 0;
        for (uint32_t i = 0; ok && i < count; i++, buf += 512)
            ok = read_data(buf, 512);
        cmd(12, 0);                                    // stop the run
    }
    deselect();
    if (!ok)
        ready = false;                                 // pulled out, or failing: start it again
    return ok;
}

COLD bool sd_write(uint32_t block, const uint8_t *buf, uint32_t count) {
    if (!ready || !count)
        return false;
    idle();
    uint32_t a = block_addr ? block : block * 512;
    bool ok;
    if (count == 1) {
        ok = cmd(24, a) == 0 && write_data(buf, 0xFE);
    } else {
        ok = cmd(25, a) == 0;
        for (uint32_t i = 0; ok && i < count; i++, buf += 512)
            ok = write_data(buf, 0xFC);
        ok = write_data(NULL, 0xFD) && ok;
    }
    ok = wait_idle(500) && ok;                         // programming finishes before we go on
    deselect();
    if (!ok)
        ready = false;
    return ok;
}

COLD bool sd_alive(void) {
    if (!ready)
        return false;
    uint8_t r = cmd(13, 0);                            // SEND_STATUS: R2, two bytes
    xfer(0xFF);
    deselect();
    if (r & 0x80)                                      // no answer: the card is gone
        ready = false;
    return ready;
}

COLD bool sd_sync(void) {
    if (!ready)
        return false;
    bool ok = select_card();
    deselect();
    return ok;
}
