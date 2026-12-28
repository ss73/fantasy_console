// Plays a PSID tune into a WAV file the way the console does: sidplay.c on the emulator's CPU core,
// its APU writes applied to the APU synth at their sample. For listening to a tune, and to the
// player, without the board.
//
//   cc -O2 -std=c99 -I../src -I../../emulator/src/core -o sid2wav sid2wav.c ../src/sidplay.c \
//      ../../emulator/src/core/cpu65c02.c ../../emulator/src/core/apu_synth.c
//   ./sid2wav tune.sid out.wav [song] [seconds]

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "machine.h"
#include "sidplay.h"

typedef struct {
    uint32_t cycle;
    uint8_t reg, val;
} ev;

static ev evs[65536];
static int n_ev;
static apu a;
static sidplay sp;
static FILE *wav;
static uint64_t samples;

static void on_apu(void *ctx, uint32_t cycle, uint8_t reg, uint8_t val) {
    (void)ctx;
    if (n_ev < (int)(sizeof evs / sizeof evs[0]))
        evs[n_ev++] = (ev){ cycle, reg, val };
}

static void mix_to(uint64_t n) {                       // samples up to (not including) n
    while (samples < n) {
        bool half;
        int16_t s = apu_synth_sample(&a, &half);
        fwrite(&s, 2, 1, wav);
        samples++;
    }
}

static void put32(FILE *f, uint32_t v) { fwrite(&v, 4, 1, f); }
static void put16(FILE *f, uint16_t v) { fwrite(&v, 2, 1, f); }

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: sid2wav tune.sid out.wav [song] [seconds]\n");
        return 2;
    }
    FILE *f = fopen(argv[1], "rb");
    if (!f) { perror(argv[1]); return 1; }
    static uint8_t data[65536 + 0x7C];
    uint32_t len = (uint32_t)fread(data, 1, sizeof data, f);
    fclose(f);
    if (!sid_load(&sp, data, len, on_apu, NULL)) {
        fprintf(stderr, "%s: %s\n", argv[1], sp.error);
        return 1;
    }
    int song = argc > 3 ? atoi(argv[3]) : 0;
    double seconds = argc > 4 ? atof(argv[4]) : 60;
    printf("%s / %s / %s\nload $%04X init $%04X play $%04X, %d songs (start %d), %s, %s\n",
           sp.info.name, sp.info.author, sp.info.released, sp.info.load, sp.info.init, sp.info.play,
           sp.info.songs, sp.info.start_song, sp.info.ntsc ? "NTSC" : "PAL", sp.info.mos8580 ? "8580" : "6581");

    wav = fopen(argv[2], "wb");
    if (!wav) { perror(argv[2]); return 1; }
    fwrite("RIFF\0\0\0\0WAVEfmt ", 1, 16, wav);
    put32(wav, 16); put16(wav, 1); put16(wav, 1); put32(wav, APU_RATE); put32(wav, APU_RATE * 2);
    put16(wav, 2); put16(wav, 16);
    fwrite("data\0\0\0\0", 1, 8, wav);

    apu_synth_reset(&a);
    sid_start(&sp, song);
    printf("song %d: a play call every %u cycles (%.2f Hz)\n", song ? song : sp.info.start_song,
           sp.period, (double)sp.clock / sp.period);
    uint64_t base = 0;                                 // C64 cycle of the current call
    uint32_t max_call = 0, calls = 0;
    uint64_t end = (uint64_t)(seconds * sp.clock);
    for (int first = 1; base < end; first = 0) {
        for (int i = 0; i < n_ev; i++) {               // init's writes, then each call's
            mix_to((base + evs[i].cycle) * APU_RATE / sp.clock);
            apu_synth_write(&a, evs[i].reg, evs[i].val);
        }
        n_ev = 0;
        if (!first)
            base += sp.period;
        sid_play(&sp);
        if (sp.now > max_call) max_call = sp.now;
        calls++;
    }
    mix_to(end * APU_RATE / sp.clock);
    uint32_t bytes = (uint32_t)(samples * 2);
    fseek(wav, 4, SEEK_SET); put32(wav, 36 + bytes);
    fseek(wav, 40, SEEK_SET); put32(wav, bytes);
    fclose(wav);
    printf("%u play calls, the longest %u cycles; %.1f s written\n", calls, max_call,
           (double)samples / APU_RATE);
    return 0;
}
