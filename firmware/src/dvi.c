// DVI output with the RP2350's HSTX: its command expander and TMDS encoder do the encoding, two
// chained DMA channels feed it one scanline at a time. Based on the pico-examples HSTX demo
// (hstx/dvi_out_hstx_encoder), with RGB565 pixels doubled to 640x480 and a line renderer on core 1.

#include "dvi.h"

#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/irq.h"
#include "hardware/structs/bus_ctrl.h"
#include "hardware/structs/hstx_ctrl.h"
#include "hardware/structs/hstx_fifo.h"
#include "pico/stdlib.h"

// ---- 640x480 at 60 Hz (CEA-861 VIC 1), 25.2 MHz pixel clock, negative syncs

#define H_FRONT  16
#define H_SYNC   96
#define H_BACK   48
#define H_ACTIVE 640
#define V_FRONT  10
#define V_SYNC   2
#define V_BACK   33
#define V_ACTIVE 480
#define V_TOTAL  (V_FRONT + V_SYNC + V_BACK + V_ACTIVE)
#define V_START  (V_FRONT + V_SYNC + V_BACK)            // first active line

// TMDS control symbols: the two bits are (VSYNC, HSYNC) on lane 0; lanes 1 and 2 carry 00.
// With negative syncs, a pulse is 0 and idle is 1.
#define TMDS_CTRL_00 0x354u
#define TMDS_CTRL_01 0x0abu
#define TMDS_CTRL_10 0x154u
#define TMDS_CTRL_11 0x2abu
#define SYNC(c) ((c) | (TMDS_CTRL_00 << 10) | (TMDS_CTRL_00 << 20))
#define SYNC_V0_H0 SYNC(TMDS_CTRL_00)
#define SYNC_V0_H1 SYNC(TMDS_CTRL_01)
#define SYNC_V1_H0 SYNC(TMDS_CTRL_10)
#define SYNC_V1_H1 SYNC(TMDS_CTRL_11)

#define CMD_RAW_REPEAT (0x1u << 12)
#define CMD_TMDS       (0x2u << 12)
#define CMD_NOP        (0xfu << 12)

// Command lists, padded with NOPs to at least the HSTX FIFO's depth so the DMA interrupts don't
// come too close together
static uint32_t line_vsync_off[] = {
    CMD_RAW_REPEAT | H_FRONT, SYNC_V1_H1,
    CMD_RAW_REPEAT | H_SYNC, SYNC_V1_H0,
    CMD_RAW_REPEAT | (H_BACK + H_ACTIVE), SYNC_V1_H1,
    CMD_NOP,
};
static uint32_t line_vsync_on[] = {
    CMD_RAW_REPEAT | H_FRONT, SYNC_V0_H1,
    CMD_RAW_REPEAT | H_SYNC, SYNC_V0_H0,
    CMD_RAW_REPEAT | (H_BACK + H_ACTIVE), SYNC_V0_H1,
    CMD_NOP,
};
static uint32_t line_active[] = {
    CMD_RAW_REPEAT | H_FRONT, SYNC_V1_H1, CMD_NOP,
    CMD_RAW_REPEAT | H_SYNC, SYNC_V1_H0, CMD_NOP,
    CMD_RAW_REPEAT | H_BACK, SYNC_V1_H1,
    CMD_TMDS | H_ACTIVE,
};

// ---- line buffers, shared with the renderer on core 1

#define RING 8                                         // logical lines; a power of two
static uint32_t linebuf[RING][DVI_WIDTH];

static volatile int32_t line_out = -1;                 // logical line being sent, -1 in vblank
static volatile uint32_t frames;
static volatile uint32_t late;                         // lines not ready before the output reached them

// ---- DMA: two channels chained to each other; each interrupt reloads the one that just finished

static uint dma_ping, dma_pong;
static bool pong;
static uint v_line = 2;                                // a ping and a pong are queued at the start
static bool cmdlist_posted;                            // active lines take a command list, then pixels

static void __scratch_x("dvi") dma_irq(void) {
    uint ch_num = pong ? dma_pong : dma_ping;
    dma_channel_hw_t *ch = &dma_hw->ch[ch_num];
    dma_hw->intr = 1u << ch_num;
    pong = !pong;

    if (v_line >= V_FRONT && v_line < V_FRONT + V_SYNC) {
        ch->read_addr = (uintptr_t)line_vsync_on;
        ch->transfer_count = count_of(line_vsync_on);
    } else if (v_line < V_START) {
        ch->read_addr = (uintptr_t)line_vsync_off;
        ch->transfer_count = count_of(line_vsync_off);
    } else if (!cmdlist_posted) {
        ch->read_addr = (uintptr_t)line_active;
        ch->transfer_count = count_of(line_active);
        cmdlist_posted = true;
    } else {
        int y = (int)(v_line - V_START) >> 1;          // each logical line is sent twice
        ch->read_addr = (uintptr_t)linebuf[y & (RING - 1)];
        ch->transfer_count = DVI_WIDTH;                // one word per doubled pixel
        line_out = y;
        cmdlist_posted = false;
    }
    if (!cmdlist_posted) {
        v_line++;
        if (v_line == V_TOTAL) {
            v_line = 0;
            line_out = -1;
            frames++;
        }
    }
}

static void dma_setup(uint ch, uint chain_to) {
    dma_channel_config c = dma_channel_get_default_config(ch);
    channel_config_set_chain_to(&c, chain_to);
    channel_config_set_dreq(&c, DREQ_HSTX);
    dma_channel_configure(ch, &c, &hstx_fifo_hw->fifo, line_vsync_off, count_of(line_vsync_off), false);
}

void dvi_start(dvi_pins_t pins) {
    // TMDS encoder: RGB565 from the low half of the shift register. Each lane takes the top
    // NBITS+1 bits of the byte the data is rotated into: red 15:11 -> 7:3, green 10:5 -> 7:2,
    // blue 4:0 -> 7:3.
    hstx_ctrl_hw->expand_tmds =
        4  << HSTX_CTRL_EXPAND_TMDS_L2_NBITS_LSB | 8  << HSTX_CTRL_EXPAND_TMDS_L2_ROT_LSB |
        5  << HSTX_CTRL_EXPAND_TMDS_L1_NBITS_LSB | 3  << HSTX_CTRL_EXPAND_TMDS_L1_ROT_LSB |
        4  << HSTX_CTRL_EXPAND_TMDS_L0_NBITS_LSB | 29 << HSTX_CTRL_EXPAND_TMDS_L0_ROT_LSB;
    // Two pixels per word (low half, then high half), so a word holding the same colour twice is
    // a doubled pixel. Control symbols are a whole word.
    hstx_ctrl_hw->expand_shift =
        2  << HSTX_CTRL_EXPAND_SHIFT_ENC_N_SHIFTS_LSB | 16 << HSTX_CTRL_EXPAND_SHIFT_ENC_SHIFT_LSB |
        1  << HSTX_CTRL_EXPAND_SHIFT_RAW_N_SHIFTS_LSB | 0  << HSTX_CTRL_EXPAND_SHIFT_RAW_SHIFT_LSB;
    // 10 bits per pixel, 2 per HSTX clock: a new symbol every 5 cycles, which is also the period
    // of the TMDS clock
    hstx_ctrl_hw->csr = 0;
    hstx_ctrl_hw->csr =
        HSTX_CTRL_CSR_EXPAND_EN_BITS |
        5u << HSTX_CTRL_CSR_CLKDIV_LSB | 5u << HSTX_CTRL_CSR_N_SHIFTS_LSB | 2u << HSTX_CTRL_CSR_SHIFT_LSB |
        HSTX_CTRL_CSR_EN_BITS;

    // HSTX output bits 0-7 are GPIO 12-19
    uint clk = pins.clk - 12;
    hstx_ctrl_hw->bit[clk] = HSTX_CTRL_BIT0_CLK_BITS;
    hstx_ctrl_hw->bit[clk + 1] = HSTX_CTRL_BIT0_CLK_BITS | HSTX_CTRL_BIT0_INV_BITS;
    const uint8_t lane_gpio[3] = { pins.d0, pins.d1, pins.d2 };
    for (uint lane = 0; lane < 3; lane++) {
        uint bit = lane_gpio[lane] - 12;
        // even bits of the symbol in the first half of each HSTX cycle, odd bits in the second
        uint32_t sel = (lane * 10) << HSTX_CTRL_BIT0_SEL_P_LSB | (lane * 10 + 1) << HSTX_CTRL_BIT0_SEL_N_LSB;
        hstx_ctrl_hw->bit[bit] = sel;
        hstx_ctrl_hw->bit[bit + 1] = sel | HSTX_CTRL_BIT0_INV_BITS;
    }
    for (uint i = 12; i <= 19; i++)
        gpio_set_function(i, GPIO_FUNC_HSTX);

    dma_ping = dma_claim_unused_channel(true);
    dma_pong = dma_claim_unused_channel(true);
    dma_setup(dma_ping, dma_pong);
    dma_setup(dma_pong, dma_ping);
    dma_hw->ints0 = (1u << dma_ping) | (1u << dma_pong);
    dma_hw->inte0 = (1u << dma_ping) | (1u << dma_pong);
    irq_set_exclusive_handler(DMA_IRQ_0, dma_irq);
    irq_set_priority(DMA_IRQ_0, 0);                    // highest: a late reload shows as a glitch
    irq_set_enabled(DMA_IRQ_0, true);
    bus_ctrl_hw->priority = BUSCTRL_BUS_PRIORITY_DMA_W_BITS | BUSCTRL_BUS_PRIORITY_DMA_R_BITS;
    dma_channel_start(dma_ping);
}

uint32_t dvi_frame_count(void) {
    return frames;
}

uint32_t dvi_late_lines(void) {
    return late;
}

void dvi_render_loop(dvi_frame_fn frame_fn, dvi_line_fn line_fn) {
    uint32_t seen = frames;
    for (;;) {
        while (frames == seen)                         // wait for the next vertical blank
            tight_loop_contents();
        seen = frames;
        frame_fn(seen);
        for (int y = 0; y < DVI_HEIGHT; y++) {
            // the buffer two lines back may still be in flight (each line is sent twice and the
            // DMA reloads one transfer ahead), so stay at most two lines ahead of the output
            while (y > line_out + RING - 2)
                tight_loop_contents();
            line_fn(y, linebuf[y & (RING - 1)]);
            if (line_out >= y && frames == seen)        // the output already started sending it
                late++;
        }
    }
}
