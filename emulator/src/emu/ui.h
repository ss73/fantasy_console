/* Drawing helpers for the firmware screens (launcher, system menu): they draw
 * straight into a 320x240 RGB565 frame buffer with the console's 8x8 font. */
#ifndef EMU_UI_H
#define EMU_UI_H

#include "../core/machine.h"

typedef uint16_t ui_fb[SCREEN_H][SCREEN_W];

#define UI_RGB(r, g, b) (uint16_t)((((r) >> 3) << 11) | (((g) >> 2) << 5) | ((b) >> 3))
#define UI_BACK     UI_RGB(16, 20, 44)
#define UI_BAR      UI_RGB(56, 64, 192)
#define UI_SEL      UI_RGB(224, 136, 48)
#define UI_TEXT     UI_RGB(240, 240, 240)
#define UI_DIM      UI_RGB(140, 150, 190)
#define UI_SELTEXT  UI_RGB(16, 20, 44)

void ui_fill(ui_fb fb, int x, int y, int w, int h, uint16_t c);
void ui_frame(ui_fb fb, int x, int y, int w, int h, uint16_t c);
/* Text at a character cell (40 x 30), drawn in capitals. */
void ui_text(ui_fb fb, int col, int row, const char *s, uint16_t c);
/* Text with its top-left corner at pixel (x, y), drawn in capitals. */
void ui_text_at(ui_fb fb, int x, int y, const char *s, uint16_t c);
/* Darkens the buffer to a quarter brightness (behind a menu). */
void ui_dim(ui_fb fb);
/* A 320-wide screen as a 640-wide frame (each pixel twice), and a frame as 320 wide (each pair
 * of pixels averaged). */
void ui_to_frame(const ui_fb in, uint16_t out[SCREEN_H][FB_W]);
void ui_from_frame(const uint16_t in[SCREEN_H][FB_W], ui_fb out);
/* Colour i of the console's default palette. */
uint16_t ui_palette(uint8_t i);

/* Pad input with auto-repeat for held directions. */
typedef struct ui_pad {
    uint16_t prev;
    int hold;
} ui_pad;

/* Returns the buttons newly pressed this frame, plus repeats of held
 * directions. ui_pad_reset makes buttons already held count as old. */
uint16_t ui_pad_pressed(ui_pad *p, uint16_t pad);
void ui_pad_reset(ui_pad *p);

#endif
