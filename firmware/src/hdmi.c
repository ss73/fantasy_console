// HDMI data islands for audio and InfoFrames (HDMI 1.4 section 5.2.3, CEA-861).
//
// Each line's 96-pixel sync pulse holds a data island, so the island's HSYNC bit is always the
// pulse level (0); the rest of the blanking stays plain control symbols:
//
//   front porch 16 | sync: 4 control, 8 island preamble, 2 guard, 2 x 32 packet, 2 guard,
//   16 control | back porch 48: 38 control, then on active lines 8 video preamble and 2 video
//   guard | 640 pixels
//
// Packets are 32 pixels: lane 0 carries HSYNC, VSYNC, one bit of the BCH-protected header and a
// "not the first pixel" flag; lanes 1 and 2 carry the four BCH-protected subpackets two bits per
// pixel each. Every 4-bit group is TERC4-coded into a 10-bit symbol.
//
// Per line only the audio packet changes. Each line's command list stays in its slot, and a slot is
// rewritten in full only when it held a different kind of line (VSYNC level, active or not, which
// fixed packet); otherwise just the audio packet's 32 words are. Audio packet headers come in a few
// kinds, so their lane 0 words are kept encoded too, and each sample, sent twice, is encoded once.

#include "hdmi.h"

#include <string.h>

#include "dvi_timing.h"
#include "fast.h"
#include "hardware/irq.h"
#include "hardware/structs/m33.h"
#include "pico.h"

// The per-line path runs from the XIP cache, pinned as 16 KB of SRAM on its own bus port, away from
// the main SRAM that core 1 and the video DMA keep busy
#define FAST_CODE XIP_FAST("hdmi_text")
#define FAST_DATA XIP_FAST("hdmi_data")

// ---- symbols

static const uint16_t __scratch_y("hdmi_ro") terc4[16] = {
    0x29c, 0x263, 0x2e4, 0x2e2, 0x171, 0x11e, 0x18e, 0x13c,
    0x2cc, 0x139, 0x19c, 0x2c6, 0x28e, 0x271, 0x163, 0x2c3,
};
static const uint16_t ctrl_sym[4] = { TMDS_CTRL_00, TMDS_CTRL_01, TMDS_CTRL_10, TMDS_CTRL_11 };
#define GUARD_DATA  0x133u                             // island guard band on lanes 1 and 2
#define GUARD_VIDEO_02 0x2ccu                          // video guard band, lanes 0 and 2
#define GUARD_VIDEO_1  0x133u                          // video guard band, lane 1

static inline uint32_t word3(uint32_t l0, uint32_t l1, uint32_t l2) {
    return l0 | l1 << 10 | l2 << 20;
}
// a control period word: (VSYNC, HSYNC) on lane 0, CTL bits c1 on lane 1 and c2 on lane 2
static inline uint32_t ctrl(int v, int h, int c1, int c2) {
    return word3(ctrl_sym[v << 1 | h], ctrl_sym[c1], ctrl_sym[c2]);
}

// ---- packets

// BCH ECC: the HDMI generator 1 + x^6 + x^7 + x^8 over bits sent least significant first, which
// is a reflected CRC-8 with polynomial 0x83, done a byte at a time
static uint8_t __scratch_y("hdmi_rw") bch_table[256];

static void bch_init(void) {
    for (int i = 0; i < 256; i++) {
        uint8_t e = (uint8_t)i;
        for (int k = 0; k < 8; k++)
            e = (uint8_t)((e >> 1) ^ ((e & 1) ? 0x83 : 0));
        bch_table[i] = e;
    }
}

static uint8_t bch(const uint8_t *b, int n) {
    uint8_t e = 0;
    for (int i = 0; i < n; i++)
        e = bch_table[e ^ b[i]];
    return e;
}

typedef struct {
    uint8_t hb[3];
    uint8_t sb[4][7];
} packet_t;

// spread[b]: the four pixels a subpacket byte covers, two bits each; pixel j's lane 1 bit at
// 8j and its lane 2 bit at 8j + 4, so subpacket k's contribution is spread[b] << k
static uint32_t __scratch_y("hdmi_rw") spread[256];
static uint32_t __scratch_y("hdmi_rw") terc4_l1[16];       // shifted into lanes 1 and 2
static uint32_t __scratch_y("hdmi_rw") terc4_l2[16];

static void encode_init(void) {
    for (int b = 0; b < 256; b++) {
        uint32_t t = 0;
        for (int j = 0; j < 4; j++)
            t |= (uint32_t)((b >> (2 * j)) & 1) << (8 * j) | (uint32_t)((b >> (2 * j + 1)) & 1) << (8 * j + 4);
        spread[b] = t;
    }
    for (int i = 0; i < 16; i++) {
        terc4_l1[i] = (uint32_t)terc4[i] << 10;
        terc4_l2[i] = (uint32_t)terc4[i] << 20;
    }
}

static void lanes12_init(void);

// Encodes a packet as 32 raw words, with the given VSYNC level (HSYNC is 0 inside the pulse).
// Subpackets from `used` on are all zero (so is their ECC) and are skipped. In core 0's scratch
// bank, away from the main SRAM core 1 renders from.
static void __scratch_x("hdmi") encode(const packet_t *p, int used, int vsync, uint32_t *out) {
    uint32_t hdr = p->hb[0] | p->hb[1] << 8 | p->hb[2] << 16 | (uint32_t)bch(p->hb, 3) << 24;
    uint32_t acc[8] = { 0 };                           // pixels 4m to 4m + 3
    for (int k = 0; k < used; k++) {
        const uint8_t *s = p->sb[k];
        uint8_t e = 0;
        for (int m = 0; m < 7; m++) {
            acc[m] |= spread[s[m]] << k;
            e = bch_table[e ^ s[m]];
        }
        acc[7] |= spread[e] << k;
    }
    uint32_t c0 = (uint32_t)vsync << 1;
    for (int i = 0; i < 32; i++) {
        uint32_t a = acc[i >> 2] >> (8 * (i & 3));
        out[i] = terc4[c0 | ((hdr >> i) & 1) << 2] | terc4_l1[a & 15] | terc4_l2[(a >> 4) & 15];
        c0 = (uint32_t)vsync << 1 | 8;                 // set on every pixel but the first
    }
}

// InfoFrame: header, then PB0 (checksum) to PB27 spread over the four subpackets
static void infoframe(packet_t *p, uint8_t type, uint8_t version, const uint8_t *pb, int len) {
    memset(p, 0, sizeof *p);
    p->hb[0] = type; p->hb[1] = version; p->hb[2] = (uint8_t)len;
    uint8_t body[28] = { 0 };
    memcpy(body + 1, pb, (size_t)len);
    unsigned sum = type + version + (unsigned)len;
    for (int i = 1; i <= len; i++)
        sum += body[i];
    body[0] = (uint8_t)(256 - (sum & 255));
    for (int i = 0; i < 28; i++)
        p->sb[i / 7][i % 7] = body[i];
}

// The fixed packets, encoded for VSYNC 0 and 1
enum { PK_NULL, PK_AVI, PK_AUDIO_INFO, PK_ACR, PK_COUNT };
static uint32_t fixed[PK_COUNT][2][32];

static void fixed_init(void) {
    packet_t p;
    memset(&p, 0, sizeof p);                                    // null packet
    for (int v = 0; v < 2; v++) encode(&p, 4, v, fixed[PK_NULL][v]);

    // AVI InfoFrame v2: RGB; 4:3 picture, active format as picture; full-range RGB; VIC 1
    static const uint8_t avi[13] = { 0x00, 0x18, 0x08, 1 };
    infoframe(&p, 0x82, 2, avi, 13);
    for (int v = 0; v < 2; v++) encode(&p, 4, v, fixed[PK_AVI][v]);

    // Audio InfoFrame: 2 channels, coding, rate and size from the stream, front left and right
    static const uint8_t ai[10] = { 0x01 };
    infoframe(&p, 0x84, 1, ai, 10);
    for (int v = 0; v < 2; v++) encode(&p, 4, v, fixed[PK_AUDIO_INFO][v]);

    // Audio Clock Regeneration: 128 x 44,100 = 25,200,000 x N / CTS, exactly
    const uint32_t n = 6272, cts = 28000;
    memset(&p, 0, sizeof p);
    p.hb[0] = 0x01;
    for (int k = 0; k < 4; k++) {
        uint8_t *s = p.sb[k];
        s[1] = (uint8_t)(cts >> 16); s[2] = (uint8_t)(cts >> 8); s[3] = (uint8_t)cts;
        s[4] = (uint8_t)(n >> 16);   s[5] = (uint8_t)(n >> 8);   s[6] = (uint8_t)n;
    }
    for (int v = 0; v < 2; v++) encode(&p, 4, v, fixed[PK_ACR][v]);
}

// Lane 0 of an audio packet depends only on its header and VSYNC: the common headers (one or two
// samples, no IEC block start) are kept encoded, any other is encoded when it comes
typedef struct {
    uint32_t key;                                      // header bytes and VSYNC, plus 1; 0 empty
    uint32_t w[32];
} lane0_t;
static lane0_t FAST_DATA lane0_cache[4];

static const uint32_t *FAST_CODE lane0_for(const uint8_t *hb, int vsync) {
    uint32_t key = (hb[0] | hb[1] << 8 | hb[2] << 16 | (uint32_t)vsync << 24) + 1;
    lane0_t *c = &lane0_cache[(hb[1] & 2) | vsync];    // 1 or 3 in hb[1]: one or two samples
    if (c->key != key) {
        uint32_t hdr = hb[0] | hb[1] << 8 | hb[2] << 16 | (uint32_t)bch(hb, 3) << 24;
        uint32_t c0 = (uint32_t)vsync << 1;
        for (int i = 0; i < 32; i++) {
            c->w[i] = terc4[c0 | ((hdr >> i) & 1) << 2];
            c0 = (uint32_t)vsync << 1 | 8;
        }
        c->key = key;
    }
    return c->w;
}

// ---- audio

static hdmi_sample_fn source;
static uint32_t s44;                                   // 44.1 kHz samples sent
static uint32_t iec_frame;                             // position in the 192-frame IEC 60958 block
static uint32_t rate_acc;                              // 7 samples per 5 lines

// The current sample's subpacket, spread as subpacket 0 with its ECC: each 22,050 Hz sample goes
// out twice, and is encoded once
static uint32_t FAST_DATA cur_acc[8];
// lanes12[b]: one pixel's lane 1 and 2 symbols, for a byte of an accumulator (lane 1 bits 0-3,
// lane 2 bits 4-7)
static uint32_t FAST_DATA lanes12[256];

static void lanes12_init(void) {
    for (int b = 0; b < 256; b++)
        lanes12[b] = terc4_l1[b & 15] | terc4_l2[b >> 4];
}

static inline uint8_t parity24(uint32_t x) {
    x ^= x >> 16; x ^= x >> 8; x ^= x >> 4; x ^= x >> 2; x ^= x >> 1;
    return (uint8_t)(x & 1);
}

static void FAST_CODE sample_encode(int16_t left, int16_t right) {
    uint32_t l = (uint32_t)(uint16_t)left << 8, r = (uint32_t)(uint16_t)right << 8;
    uint8_t s[7] = {
        (uint8_t)l, (uint8_t)(l >> 8), (uint8_t)(l >> 16),
        (uint8_t)r, (uint8_t)(r >> 8), (uint8_t)(r >> 16),
        // V, U and C are 0 (valid sample, no user data, channel status all zero: consumer PCM,
        // 44.1 kHz); P is even parity over the sample and those bits
        (uint8_t)(parity24(l) << 3 | parity24(r) << 7),
    };
    uint8_t e = 0;
    for (int m = 0; m < 7; m++) {
        cur_acc[m] = spread[s[m]];
        e = bch_table[e ^ s[m]];
    }
    cur_acc[7] = spread[e];
}

static void FAST_CODE audio_packet(int vsync, uint32_t *out) {
    rate_acc += 7;
    int n = 0;
    while (rate_acc >= 5 && n < 4) { rate_acc -= 5; n++; }
    uint32_t acc[8] = { 0 };                           // pixels 4m to 4m + 3
    uint8_t first = 0;
    for (int i = 0; i < n; i++) {
        if (!(s44++ & 1)) {                            // each 22,050 Hz sample twice
            int16_t l, r;
            source(&l, &r);
            sample_encode(l, r);
        }
        for (int m = 0; m < 8; m++)
            acc[m] |= cur_acc[m] << i;
        if (iec_frame == 0) first |= (uint8_t)(1 << i);
        iec_frame = iec_frame == 191 ? 0 : iec_frame + 1;
    }
    uint8_t hb[3] = {
        0x02,
        (uint8_t)((1 << n) - 1),                       // samples present, layout 0
        (uint8_t)(first << 4),                         // start of an IEC block
    };
    const uint32_t *l0 = lane0_for(hb, vsync);
    for (int m = 0; m < 8; m++) {                      // four pixels per accumulator
        uint32_t a = acc[m];
        const uint32_t *l = &l0[m * 4];
        uint32_t *o = &out[m * 4];
        o[0] = l[0] | lanes12[a & 255];
        o[1] = l[1] | lanes12[(a >> 8) & 255];
        o[2] = l[2] | lanes12[(a >> 16) & 255];
        o[3] = l[3] | lanes12[a >> 24];
    }
}

// ---- line command lists

#define LOOKAHEAD 16
#define SLOTS 32                                       // a power of two, more than LOOKAHEAD + 2
#define SLOT_WORDS 88

#define AUDIO_AT 9                                     // where the audio packet starts in a list

typedef struct {
    volatile uint32_t line;                            // which line this slot holds
    uint32_t n;
    uint32_t kind;                                     // what the rest of the list is for; 0 none
    uint32_t w[SLOT_WORDS];
} slot_t;

static slot_t slots[SLOTS];
static uint32_t next_build;                            // next line to build
static uint build_v;                                   // its line within the frame
static volatile uint32_t want;                         // the output's current line
static volatile uint32_t missed;
static uint build_irq;
static uint32_t build_cycles, build_lines;             // for hdmi_build_cycles

static void FAST_CODE build_line(uint32_t line) {
    slot_t *s = &slots[line & (SLOTS - 1)];
    s->line = ~0u;                                     // not valid while being written
    uint v = build_v;
    build_v = build_v + 1 == V_TOTAL ? 0 : build_v + 1;
    int vs = (v >= V_FRONT && v < V_FRONT + V_SYNC) ? 0 : 1;
    bool active = v >= V_START;
    int pk = v == 0 ? PK_AVI : v == 1 ? PK_AUDIO_INFO : (v & 31) == 2 ? PK_ACR : PK_NULL;
    uint32_t kind = 1 + (uint32_t)pk + 4 * (uint32_t)vs + 8 * (uint32_t)active;
    uint32_t *w = s->w;
    if (s->kind == kind) {                             // the same list as before: new audio only
        audio_packet(vs, &w[AUDIO_AT]);
        __compiler_memory_barrier();
        s->line = line;
        return;
    }
    uint n = 0;
    w[n++] = CMD_RAW_REPEAT | H_FRONT;  w[n++] = ctrl(vs, 1, 0, 0);
    w[n++] = CMD_RAW_REPEAT | 4;        w[n++] = ctrl(vs, 0, 0, 0);
    w[n++] = CMD_RAW_REPEAT | 8;        w[n++] = ctrl(vs, 0, 1, 1);      // island preamble
    w[n++] = CMD_RAW | 68;
    uint32_t guard = word3(terc4[0xc | vs << 1], GUARD_DATA, GUARD_DATA);
    w[n++] = guard; w[n++] = guard;
    audio_packet(vs, &w[n]); n += 32;                  // at AUDIO_AT
    memcpy(&w[n], fixed[pk][vs], 32 * sizeof(uint32_t)); n += 32;
    w[n++] = guard; w[n++] = guard;
    w[n++] = CMD_RAW_REPEAT | (H_SYNC - 4 - 8 - 2 - 64 - 2);
    w[n++] = ctrl(vs, 0, 0, 0);
    if (active) {
        w[n++] = CMD_RAW_REPEAT | (H_BACK - 10); w[n++] = ctrl(vs, 1, 0, 0);
        w[n++] = CMD_RAW_REPEAT | 8;             w[n++] = ctrl(vs, 1, 1, 0);   // video preamble
        w[n++] = CMD_RAW | 2;
        uint32_t vg = word3(GUARD_VIDEO_02, GUARD_VIDEO_1, GUARD_VIDEO_02);
        w[n++] = vg; w[n++] = vg;
        w[n++] = CMD_TMDS | H_ACTIVE;                  // the pixels follow in the next transfer
    } else {
        w[n++] = CMD_RAW_REPEAT | (H_BACK + H_ACTIVE); w[n++] = ctrl(vs, 1, 0, 0);
    }
    s->n = n;
    s->kind = kind;
    __compiler_memory_barrier();
    s->line = line;
}

static void FAST_CODE build_irq_handler(void) {
    uint32_t target = want + LOOKAHEAD;
    while ((int32_t)(target - next_build) >= 0) {
        uint32_t t0 = m33_hw->dwt_cyccnt;
        build_line(next_build++);
        build_cycles += m33_hw->dwt_cyccnt - t0;
        build_lines++;
    }
}

COLD void hdmi_init(hdmi_sample_fn src) {        // once, at start-up: from flash
    source = src;
    bch_init();
    encode_init();
    lanes12_init();
    fixed_init();
    for (int i = 0; i < SLOTS; i++) {
        slots[i].line = ~0u;
        slots[i].kind = 0;
    }
    next_build = 0;
    build_v = 0;
    want = 0;
    build_irq_handler();                               // the first lines, before video starts
    build_irq = (uint)user_irq_claim_unused(true);
    irq_set_exclusive_handler(build_irq, build_irq_handler);
    irq_set_priority(build_irq, 0x40);                 // below video, above USB and the rest
    irq_set_enabled(build_irq, true);
}

const uint32_t *__not_in_flash_func(hdmi_line)(uint32_t line, uint32_t *words) {
    slot_t *s = &slots[line & (SLOTS - 1)];
    if (s->line != line) {
        missed++;
        return NULL;
    }
    *words = s->n;
    return s->w;
}

void __not_in_flash_func(hdmi_kick)(uint32_t line) {
    want = line;
    irq_set_pending(build_irq);
}

uint32_t hdmi_build_cycles(void) {
    uint32_t c = build_lines ? build_cycles / build_lines : 0;
    build_cycles = build_lines = 0;
    return c;
}

uint32_t hdmi_missed_lines(void) {
    return missed;
}
