// The console's palette and font, straight from the emulator's ROM folder (found through the
// assembler include path set in CMakeLists.txt)
    .section .rodata.console_assets, "a"
    .balign 4
    .global console_palette
console_palette:
    .incbin "palette.bin"           // 256 x RGB565, little-endian
    .global console_palette_end
console_palette_end:
    .balign 4
    .global console_font
console_font:
    .incbin "font.bin"              // 128 characters x 8 bytes, 1 bpp
    .global console_font_end
console_font_end:
