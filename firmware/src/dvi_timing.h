#pragma once
// 640x480 at 60 Hz (CEA-861 VIC 1): 25.2 MHz pixel clock, 800 x 525 total, negative syncs.
// At exactly 25.2 MHz the line rate is 31,500 Hz and the frame rate 60 Hz.

#define H_FRONT  16
#define H_SYNC   96
#define H_BACK   48
#define H_ACTIVE 640
#define H_TOTAL  (H_FRONT + H_SYNC + H_BACK + H_ACTIVE)
#define V_FRONT  10
#define V_SYNC   2
#define V_BACK   33
#define V_ACTIVE 480
#define V_TOTAL  (V_FRONT + V_SYNC + V_BACK + V_ACTIVE)
#define V_START  (V_FRONT + V_SYNC + V_BACK)            // first active line

// TMDS control symbols (q9..q0, sent bit 0 first) for the two control bits D1 D0. On lane 0 these
// are VSYNC and HSYNC; on lanes 1 and 2 they are CTL1 CTL0 and CTL3 CTL2, which mark preambles.
// With negative syncs a pulse is 0 and idle is 1.
#define TMDS_CTRL_00 0x354u
#define TMDS_CTRL_01 0x0abu
#define TMDS_CTRL_10 0x154u
#define TMDS_CTRL_11 0x2abu
#define SYNC(c) ((c) | (TMDS_CTRL_00 << 10) | (TMDS_CTRL_00 << 20))
#define SYNC_V0_H0 SYNC(TMDS_CTRL_00)
#define SYNC_V0_H1 SYNC(TMDS_CTRL_01)
#define SYNC_V1_H0 SYNC(TMDS_CTRL_10)
#define SYNC_V1_H1 SYNC(TMDS_CTRL_11)

// HSTX command expander: a raw word holds the three lanes' 10-bit symbols (lane 0 in bits 0-9)
#define CMD_RAW        (0x0u << 12)
#define CMD_RAW_REPEAT (0x1u << 12)
#define CMD_TMDS       (0x2u << 12)
#define CMD_NOP        (0xfu << 12)
