/* The mic's I2S receiver, i2s_rx.pio as assembled (pioasm's words, mic/i2s_rx.pio.h), run cycle by cycle against a
 * model of the ICS-43432, and mic.c's conversion applied to what it captures. epio can't do this one: it doesn't
 * emulate side-set, and this program makes BCLK and WS by side-set. So a small interpreter here runs exactly the
 * instructions the program uses (SET, IN PINS, JMP X--, each with side-set), decoded from the real words: a change
 * to i2s_rx.pio is tested as written, and an instruction the interpreter doesn't know fails the test.
 *
 * The ICS-43432, from its datasheet (I2S, 24-bit, 64 BCLK per frame; the ICS-43434, the board's first choice, is the
 * same on all of these):
 *   - the host makes BCLK and WS; the mic changes SD on BCLK's falling edge, the host samples on the rising edge;
 *   - a slot begins when WS changes (on a falling BCLK edge); the MSB comes one BCLK later (the I2S delay);
 *   - 24 bits, MSB first, then the line is tri-state for the rest of the 32-bit slot (the board's pull-down: 0);
 *   - L/R tied low: the mic drives the left slot (WS low) only.
 *
 *   make -C firmware/addon/tests mic
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PICO_NO_HARDWARE 1
typedef unsigned int uint;
#include "i2s_rx.pio.h"

static int fails, checks;
#define CHECK(c, ...)                                                                                                  \
    do {                                                                                                               \
        checks++;                                                                                                      \
        if (!(c)) {                                                                                                    \
            fails++;                                                                                                   \
            printf("FAIL %d: ", __LINE__);                                                                             \
            printf(__VA_ARGS__);                                                                                       \
            printf("\n");                                                                                              \
        }                                                                                                              \
    } while (0)

/* --- the PIO: one state machine, this program ------------------------------------------------------------------ */

#define SIDESET_BITS 2      /* i2s_rx.pio: .side_set 2 (no opt, no pindirs): the top 2 of the 5 delay/side bits */
#define PIN_SD 0            /* in_base: the mic's data */
static struct {
    uint8_t pc;
    uint32_t x, isr;
    unsigned isr_count;
    uint32_t fifo[8];       /* RX FIFO, joined (mic.c: PIO_FIFO_JOIN_RX) */
    unsigned nfifo;
    unsigned delay;
    uint8_t bclk, ws;       /* the side-set pins: bit 0 = BCLK, bit 1 = WS */
    int bad;                /* an instruction the interpreter doesn't know */
} sm;

/* One PIO clock: the instruction at pc, with its side-set. Returns the SD level it sampled (-1: none). sd is the
 * line's level during this cycle, as the mic drives it. */
static int pio_cycle(uint8_t sd)
{
    if (sm.delay) {
        sm.delay--;
        return -1;
    }
    uint16_t in = i2s_rx_program_instructions[sm.pc];
    unsigned op = in >> 13, ds = (in >> 8) & 0x1F;
    unsigned side = ds >> (5 - SIDESET_BITS), delay = ds & ((1u << (5 - SIDESET_BITS)) - 1u);
    sm.bclk = side & 1u;                     /* side-set takes effect with the instruction */
    sm.ws = (side >> 1) & 1u;
    int sampled = -1;
    uint8_t next = (uint8_t)(sm.pc == i2s_rx_wrap ? i2s_rx_wrap_target : sm.pc + 1);
    switch (op) {
    case 7: {                                /* SET: destination (bits 7:5), data (4:0) */
        unsigned dst = (in >> 5) & 7u, data = in & 0x1Fu;
        if (dst == 1)
            sm.x = data;
        else
            sm.bad = 1;
        break;
    }
    case 2: {                                /* IN: source (7:5), bit count (4:0) */
        unsigned src = (in >> 5) & 7u, n = in & 0x1Fu;
        if (src != 0 || n != 1) {            /* (only IN PINS, 1 here) */
            sm.bad = 1;
            break;
        }
        sm.isr = (sm.isr << 1) | sd;         /* shift left (mic.c: sm_config_set_in_shift(false, true, 32)) */
        sampled = sd;
        if (++sm.isr_count == 32) {          /* autopush at 32 */
            if (sm.nfifo < 8)
                sm.fifo[sm.nfifo++] = sm.isr;
            sm.isr = 0;
            sm.isr_count = 0;
        }
        break;
    }
    case 0: {                                /* JMP: condition (7:5), address (4:0) */
        unsigned cond = (in >> 5) & 7u, addr = in & 0x1Fu;
        if (cond != 2) {                     /* (only X-- here: jump if X != 0, then decrement) */
            sm.bad = 1;
            break;
        }
        if (sm.x != 0)
            next = (uint8_t)addr;
        sm.x--;
        break;
    }
    default:
        sm.bad = 1;
        break;
    }
    sm.pc = next;
    sm.delay = delay;
    return sampled;
}

/* --- the ICS-43432 ------------------------------------------------------------------------------------------------ */

static struct {
    uint8_t bclk_prev, ws_prev;
    int bit;                 /* the bit the mic drives: -1 before the slot's MSB is due, 0..23 the sample's bits */
    uint8_t sd;              /* the SD line now */
    int32_t sample;          /* the 24-bit sample this slot carries */
    unsigned slot_bclk;      /* BCLK falling edges since the slot began */
    unsigned frames;
    int32_t (*next)(unsigned frame);
} mic;

/* Called after every PIO cycle with the clocks the PIO now drives. The mic acts on BCLK's falling edge. */
static void mic_edge(void)
{
    if (mic.bclk_prev && !sm.bclk) {         /* falling BCLK */
        if (sm.ws != mic.ws_prev) {          /* WS changed on this edge: a new slot */
            mic.ws_prev = sm.ws;
            mic.slot_bclk = 0;
            if (!sm.ws) {                    /* the left slot: the mic's; the next sample */
                mic.sample = mic.next(mic.frames++);
                mic.bit = -1;                /* MSB one BCLK later */
            } else {
                mic.bit = 99;                /* the right slot: tri-state */
            }
            mic.sd = 0;
        } else {
            mic.slot_bclk++;
            if (mic.bit != 99) {
                mic.bit++;
                if (mic.bit < 24)
                    mic.sd = (uint8_t)((mic.sample >> (23 - mic.bit)) & 1);
                else
                    mic.sd = 0;              /* after the LSB: tri-state, pulled down */
            } else {
                mic.sd = 0;
            }
        }
    }
    mic.bclk_prev = sm.bclk;
}

/* --- mic.c's conversion ------------------------------------------------------------------------------------------ */

/* The same expression as mic_take() in ../../src/mic.c (checked against the source below): the left slot's word,
 * to a 16-bit sample, with gain shift g (0..8), clamped. */
static int16_t mic_convert(uint32_t w, unsigned g)
{
    int32_t v = (int32_t)(w << 1) >> (16 - (int)g);
    return (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
}

static int src_has(const char *path, const char *needle)
{
    FILE *f = fopen(path, "r");
    if (!f)
        return -1;
    static char buf[1 << 16];
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = 0;
    return strstr(buf, needle) != 0;
}

/* --- the run --------------------------------------------------------------------------------------------------- */

static int32_t ramp(unsigned f) { return (int32_t)((f * 104729u) & 0xFFFFFFu) - 0x800000; }   /* 24-bit, signed */
static int32_t edges(unsigned f)                                                               /* the extremes */
{
    static const int32_t v[] = {0, 1, -1, 0x7FFFFF, -0x800000, 0x400000, -0x400000, 0x000100, -0x000100, 0x5A5A5A};
    return v[f % (sizeof v / sizeof v[0])];
}

static void reset(int32_t (*gen)(unsigned))
{
    memset(&sm, 0, sizeof sm);
    memset(&mic, 0, sizeof mic);
    mic.next = gen;
    mic.ws_prev = 1;         /* (so the first WS low is a new slot) */
    mic.bit = 99;
}

/* Run until n words have been pushed; out[] gets them (left, right, left, ...). Returns the words captured. */
static unsigned run(uint32_t *out, unsigned n)
{
    unsigned got = 0;
    for (long cyc = 0; got < n && cyc < 200000L * 64 && !sm.bad; cyc++) {
        pio_cycle(mic.sd);
        mic_edge();
        while (sm.nfifo && got < n) {
            out[got++] = sm.fifo[0];
            memmove(sm.fifo, sm.fifo + 1, --sm.nfifo * sizeof sm.fifo[0]);
        }
    }
    return got;
}

int main(void)
{
    CHECK(src_has("../src/mic.c", "int32_t v = (int32_t)(w << 1) >> (16 - (int)gain);") == 1,
          "mic.c's conversion is the one tested here (update mic_convert() if it changed)");
    CHECK(src_has("../src/mic.c", "uint32_t w = ring[(uint32_t)(r_words % RING_WORDS)];   /* the left slot") == 1,
          "mic.c reads the left slot (the even words)");

    /* the clocks: BCLK = clk / 2, 64 BCLK a frame, WS low for 32 of them, changing on falling BCLK */
    reset(ramp);
    unsigned bclk_rises = 0, ws_changes_at_rise = 0, frame_bclk = 0, ws_low = 0;
    uint8_t pb = 0, pw = 0;
    long first_ws_low = -1, second_ws_low = -1;
    for (long cyc = 0; cyc < 128 * 4; cyc++) {
        pio_cycle(0);
        if (sm.bclk && !pb) {
            bclk_rises++;
            if (sm.ws != pw)
                ws_changes_at_rise++;
            if (!sm.ws)
                ws_low++;
        }
        if (!sm.ws && pw) {
            if (first_ws_low < 0)
                first_ws_low = cyc;
            else if (second_ws_low < 0)
                second_ws_low = cyc;
        }
        pb = sm.bclk;
        pw = sm.ws;
    }
    (void)frame_bclk;
    CHECK(!sm.bad, "the interpreter knows every instruction in i2s_rx.pio");
    CHECK(bclk_rises == 4 * 64, "BCLK = clk / 2: 64 rising edges a frame (%u in 4 frames)", bclk_rises);
    CHECK(ws_changes_at_rise == 0, "WS never changes on a rising BCLK edge (%u times)", ws_changes_at_rise);
    CHECK(ws_low == 4 * 32, "WS low for 32 BCLKs a frame (%u in 4 frames)", ws_low);
    CHECK(second_ws_low - first_ws_low == 128, "a frame is 128 PIO cycles (clk / 128 = the frame rate: %ld)",
          second_ws_low - first_ws_low);

    /* samples: every 24-bit value comes back, bit for bit, through the word and mic.c's conversion */
    for (int set = 0; set < 2; set++) {
        int32_t (*gen)(unsigned) = set ? edges : ramp;
        const char *name = set ? "extremes" : "ramp";
        reset(gen);
        enum { FRAMES = 400 };
        static uint32_t w[2 * FRAMES + 8];
        unsigned got = run(w, 2 * FRAMES);
        CHECK(got == 2 * FRAMES, "%s: %u words captured", name, got);
        /* The first left slot the PIO captures may begin before the mic has seen its first WS edge (start-up): find
         * the frame offset from the first slot whose MSB-side bits match, then require every later frame to match. */
        int off = -1;
        for (int o = 0; o < 4 && off < 0; o++) {
            int32_t s = gen((unsigned)o);
            if (((w[2] >> 7) & 0xFFFFFFu) == ((uint32_t)s & 0xFFFFFFu))
                off = o - 1;
        }
        CHECK(off >= -1, "%s: the samples line up with the words at all", name);
        unsigned bad24 = 0, bad16 = 0, badr = 0, bad_lsb = 0, bad_dc = 0;
        for (unsigned f = 2; f < FRAMES; f++) {
            uint32_t L = w[2 * f], R = w[2 * f + 1];
            int32_t s = gen((unsigned)((int)f + off));
            if (((L >> 7) & 0xFFFFFFu) != ((uint32_t)s & 0xFFFFFFu))
                bad24++;                         /* bits 30..7: the 24-bit sample, as i2s_rx.pio's header says */
            if (L & 0x7Fu)
                bad_lsb++;                       /* bits 6..0: tri-state, pulled down */
            if (L >> 31)
                bad_dc++;                        /* bit 31: the delay bit (the line before the MSB: low here) */
            if (R != 0)
                badr++;                          /* the right slot: the mic is tri-state */
            if (mic_convert(L, 0) != (int16_t)(s >> 8))
                bad16++;                         /* gain 0: the top 16 of the 24 bits */
        }
        CHECK(bad24 == 0, "%s: the 24-bit sample is in bits 30..7 (%u frames wrong)", name, bad24);
        CHECK(bad_lsb == 0, "%s: bits 6..0 are 0 (%u frames)", name, bad_lsb);
        CHECK(bad_dc == 0, "%s: bit 31 is the delay bit, 0 (%u frames)", name, bad_dc);
        CHECK(badr == 0, "%s: the right slot is empty (%u frames)", name, badr);
        CHECK(bad16 == 0, "%s: mic.c at gain 0 gives the sample's top 16 bits (%u frames wrong)", name, bad16);

        /* the gain: shift g scales by 2^g and clamps */
        unsigned badg = 0;
        for (unsigned g = 0; g <= 8; g++)
            for (unsigned f = 2; f < FRAMES; f++) {
                int32_t s = gen((unsigned)((int)f + off));
                int64_t want = ((int64_t)s * (1 << g)) >> 8;
                int16_t wc = (int16_t)(want > 32767 ? 32767 : want < -32768 ? -32768 : want);
                if (mic_convert(w[2 * f], g) != wc)
                    badg++;
            }
        CHECK(badg == 0, "%s: gain shift 0..8 scales by 2^g and clamps (%u wrong)", name, badg);
    }

    printf("i2s_rx.pio + mic.c against an ICS-43432 model: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
