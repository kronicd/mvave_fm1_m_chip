/* The mic's PDM receiver, pdm_rx.pio as assembled (pioasm's words, mic/pdm_rx.pio.h), run cycle by cycle against a
 * model of the MSM261DDB019, its words through a model of the DMA's ring into pdm.c (the decimator mic.c runs, the
 * real source, included). epio can't do this one: it doesn't emulate side-set, and this program makes CLK by
 * side-set. So a small interpreter here runs exactly the instructions the program uses (NOP, IN PINS, each with
 * side-set), decoded from the real words: a change to pdm_rx.pio is tested as written, and an instruction the
 * interpreter doesn't know fails the test.
 *
 * The MSM261DDB019, from its datasheet (docs/parts/MSM261DDB019_datasheet.pdf, page 9), L/R tied low:
 *   - the host makes CLK; the mic drives DATA after CLK's falling edge (within 50 ns), lets go of it (high
 *     impedance) after the rising edge, and the host latches it on the rising edge;
 *   - so while CLK is high the line is anyone's: here, random bits (the worst case for a sampling edge in the wrong
 *     place). The interpreter's IN reads the line as it was before its own cycle's side-set, as the real input
 *     synchroniser (2 system clocks behind) does: at 26.56 system clocks a PIO cycle, that's the end of CLK's low half.
 * The mic's modulator is a 2nd-order sigma-delta, noisier than the real one (higher order): its own quantization noise,
 * about 2 LSB rms at 16 bits (-81 dB from a full-scale sine, the textbook figure for 2nd order at 64x), is the floor
 * the SNR checks see, and at -6 dBFS its distortion near overload takes the SNR to 69 dB. So these check the decimator
 * adds nothing above that floor; they can't see below it.
 *
 *   make -C firmware/addon/tests mic
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PICO_NO_HARDWARE 1
typedef unsigned int uint;
#include "pdm_rx.pio.h"

#include "../../src/pdm.c"                 /* (the real decimator, its tables too) */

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

#define RATE (24e6 / 544.0)                /* the FM-1's rate, 44117.647 Hz */
#define CLK_HZ (RATE * 64.0)               /* the mic's CLK: 2.8235 MHz */
#define RING 8192u                         /* mic.c's ring: RING_WORDS */
#define FS_16 32768.0                      /* full scale at gain 0, 16-bit */

/* --- the PIO: one state machine, this program ------------------------------------------------------------------ */

#define SIDESET_BITS 1      /* pdm_rx.pio: .side_set 1 (no opt, no pindirs): the top bit of the 5 delay/side bits */
static struct {
    uint8_t pc;
    uint32_t isr;
    unsigned isr_count;
    uint32_t fifo[8];       /* RX FIFO, joined (mic.c: PIO_FIFO_JOIN_RX) */
    unsigned nfifo;
    unsigned delay;
    uint8_t clk;            /* the side-set pin */
    int bad;                /* an instruction the interpreter doesn't know */
    unsigned ins, ins_at_rise;
} sm;

/* One PIO clock: the instruction at pc, with its side-set. data: the line's level, as it stood before this cycle. */
static void pio_cycle(uint8_t data)
{
    if (sm.delay) {
        sm.delay--;
        return;
    }
    uint16_t in = pdm_rx_program_instructions[sm.pc];
    unsigned op = in >> 13, ds = (in >> 8) & 0x1F;
    unsigned side = ds >> (5 - SIDESET_BITS), delay = ds & ((1u << (5 - SIDESET_BITS)) - 1u);
    uint8_t clk_before = sm.clk;
    sm.clk = side & 1u;                      /* side-set takes effect with the instruction */
    uint8_t next = (uint8_t)(sm.pc == pdm_rx_wrap ? pdm_rx_wrap_target : sm.pc + 1);
    switch (op) {
    case 5:                                  /* MOV: only MOV Y, Y (NOP) here */
        if (in != 0xA042 && (in & 0xE0FF) != 0xA042)
            sm.bad = 1;
        break;
    case 2: {                                /* IN: source (7:5), bit count (4:0): only IN PINS, 1 */
        unsigned src = (in >> 5) & 7u, n = in & 0x1Fu;
        if (src != 0 || n != 1) {
            sm.bad = 1;
            break;
        }
        sm.ins++;
        if (!clk_before && sm.clk)
            sm.ins_at_rise++;
        sm.isr = (sm.isr << 1) | data;       /* shift left (mic.c: sm_config_set_in_shift(false, true, 32)) */
        if (++sm.isr_count == 32) {          /* autopush at 32 */
            if (sm.nfifo < 8)
                sm.fifo[sm.nfifo++] = sm.isr;
            sm.isr = 0;
            sm.isr_count = 0;
        }
        break;
    }
    default:
        sm.bad = 1;
        break;
    }
    sm.pc = next;
    sm.delay = delay;
}

/* --- the MSM261DDB019, L/R low ---------------------------------------------------------------------------------- */

static struct {
    uint8_t clk_prev;
    uint8_t data;            /* the line now */
    double i1, i2, y;        /* the modulator */
    uint64_t bits;           /* bits put out */
    double amp, freq, dc;    /* what it hears, as a fraction of full scale */
    uint32_t lcg;
    uint8_t *log;            /* the bits it drove (the first log_n), for the bit-for-bit check */
    unsigned log_n;
} mic;

static unsigned rnd_bit(void)
{
    mic.lcg = mic.lcg * 1664525u + 1013904223u;
    return mic.lcg >> 31;
}

/* After every PIO cycle, with the CLK the PIO now drives */
static void mic_edge(void)
{
    if (mic.clk_prev && !sm.clk) {           /* falling: the next bit out */
        double t = (double)mic.bits / CLK_HZ;
        double x = mic.dc + mic.amp * sin(2.0 * PI * mic.freq * t);
        mic.i1 += x - mic.y;
        mic.i2 += mic.i1 - mic.y;
        mic.y = mic.i2 >= 0 ? 1.0 : -1.0;
        mic.data = mic.y > 0;
        if (mic.bits < mic.log_n)
            mic.log[mic.bits] = mic.data;
        mic.bits++;
    } else if (!mic.clk_prev && sm.clk) {    /* rising: the mic lets go of the line */
        mic.data = (uint8_t)rnd_bit();
    }
    mic.clk_prev = sm.clk;
}

/* --- the run: the PIO, the DMA's ring, mic.c's poll and take ---------------------------------------------------- */

static uint32_t ring[RING];
static uint64_t w_words;
static pdm_t P;
static int16_t *out;                         /* what was taken, by sequence number */
static unsigned out_cap;
static uint32_t seq_next, seq_gaps, seq_bad, lost_total, overruns;
static uint32_t decoded;

static void reset(double amp, double freq, double dc, unsigned gain)
{
    memset(&sm, 0, sizeof sm);
    uint8_t *log = mic.log;
    unsigned log_n = mic.log_n;
    memset(&mic, 0, sizeof mic);
    mic.log = log;
    mic.log_n = log_n;
    mic.amp = amp;
    mic.freq = freq;
    mic.dc = dc;
    mic.lcg = 12345;
    mic.y = -1.0;
    w_words = 0;
    pdm_start(&P, gain);
    memset(out, 0, out_cap * sizeof out[0]);
    seq_next = seq_gaps = seq_bad = lost_total = overruns = decoded = 0;
}

static void take(void)
{
    int16_t buf[248];                        /* (FMX_AUDIO_MAX a read) */
    for (;;) {
        uint32_t seq;
        bool over;
        unsigned n = pdm_take(&P, buf, 248, &seq, &over);
        if (over)
            overruns++;
        if (seq != seq_next) {
            seq_gaps++;
            if (seq < seq_next)
                seq_bad++;                   /* (never backwards) */
            lost_total += seq - seq_next;
        }
        for (unsigned i = 0; i < n; i++)
            if (seq + i < out_cap)
                out[seq + i] = buf[i];
        seq_next = seq + n;
        if (n < 248)
            break;
    }
}

/* Run for the given number of samples' worth of PIO time. Decoding pauses from pause_at for pause_n samples' time
 * (no mic_poll: the DMA keeps going), taking from hold_at for hold_n (mic_poll, no mic_take). */
static void run(unsigned samples, unsigned pause_at, unsigned pause_n, unsigned hold_at, unsigned hold_n)
{
    for (unsigned long cyc = 0; cyc < 128ul * samples && !sm.bad; cyc++) {
        pio_cycle(mic.data);
        mic_edge();
        while (sm.nfifo) {
            ring[w_words++ % RING] = sm.fifo[0];
            memmove(sm.fifo, sm.fifo + 1, --sm.nfifo * sizeof sm.fifo[0]);
            unsigned now = (unsigned)(w_words / 2);
            bool paused = now >= pause_at && now < pause_at + pause_n;
            bool held = now >= hold_at && now < hold_at + hold_n;
            if (w_words % 4 == 0 && !paused)          /* mic_poll, every 2 samples, as mic.c chunks it */
                decoded += pdm_decode(&P, ring, RING, w_words, w_words - P.r_words > 2u * 512u ? 8u : 4u);
            if (w_words % 256 == 0 && !paused && !held)
                take();                               /* a read every ~1.5 ms */
        }
    }
    take();
}

/* least squares: y ~ a sin + b cos + c at the known frequency, over out[from..to): amplitude, and the RMS of the rest */
static void fit(unsigned from, unsigned to, double f, double *amp, double *resid, double *mean)
{
    double s[3][3] = {{0}}, r[3] = {0};
    for (unsigned n = from; n < to; n++) {
        double w = 2.0 * PI * f * n / RATE, v[3] = {sin(w), cos(w), 1.0};
        for (int i = 0; i < 3; i++) {
            r[i] += v[i] * out[n];
            for (int j = 0; j < 3; j++)
                s[i][j] += v[i] * v[j];
        }
    }
    for (int i = 0; i < 3; i++) {            /* Gauss-Jordan, 3 x 3 */
        for (int k = 0; k < 3; k++)
            if (k != i) {
                double m = s[k][i] / s[i][i];
                for (int j = 0; j < 3; j++)
                    s[k][j] -= m * s[i][j];
                r[k] -= m * r[i];
            }
    }
    double a = r[0] / s[0][0], b = r[1] / s[1][1], c = r[2] / s[2][2], e = 0, m = 0;
    for (unsigned n = from; n < to; n++) {
        double w = 2.0 * PI * f * n / RATE, d = out[n] - (a * sin(w) + b * cos(w) + c);
        e += d * d;
        m += out[n];
    }
    *amp = sqrt(a * a + b * b);
    *resid = sqrt(e / (to - from));
    *mean = m / (to - from);
}

static double rms(unsigned from, unsigned to)
{
    double e = 0;
    for (unsigned n = from; n < to; n++)
        e += (double)out[n] * out[n];
    return sqrt(e / (to - from));
}

/* the frequency from the rising zero crossings (interpolated) */
static double freq_of(unsigned from, unsigned to)
{
    double first = -1, last = -1;
    unsigned k = 0;
    for (unsigned n = from + 1; n < to; n++)
        if (out[n - 1] < 0 && out[n] >= 0) {
            double t = n - 1 + (double)-out[n - 1] / (out[n] - out[n - 1]);
            if (first < 0)
                first = t;
            last = t;
            k++;
        }
    return k > 1 ? (k - 1) * RATE / (last - first) : 0;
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

static double db(double x) { return 20.0 * log10(x); }

int main(void)
{
    out_cap = 1u << 16;
    out = calloc(out_cap, sizeof out[0]);
    mic.log_n = 20000;
    mic.log = calloc(mic.log_n, 1);
    pdm_tables();

    /* what mic.c sets up, which the interpreter assumes */
    CHECK(src_has("../src/mic.c", "sm_config_set_in_shift(&c, false, true, 32);") == 1, "mic.c: ISR left, autopush 32");
    CHECK(src_has("../src/mic.c", "(128.0f * (MIC_RATE_MILLIHZ / 1000.0f))") == 1, "mic.c: the PIO at 128 x the rate");
    CHECK(src_has("../src/mic.c", "#define RING_WORDS (1u << (RING_BITS - 2u))") == 1 &&
          src_has("../src/mic.c", "#define RING_BITS 15u") == 1, "mic.c: the ring is 8192 words (RING here)");
    CHECK(src_has("../src/mic.c", "pdm_decode(&pdm, ring, RING_WORDS, w_words, w_words - pdm.r_words > 2u * 512u ? "
                                  "MIC_CHUNK_BEHIND : MIC_CHUNK);") == 1 &&
          src_has("../src/mic.c", "#define MIC_CHUNK 4u") == 1 && src_has("../src/mic.c", "#define MIC_CHUNK_BEHIND 8u") == 1,
          "mic.c decodes 4 a poll, 8 when behind (as run() does)");

    /* the filters: unity at DC, and no overflow in stage 2's 32-bit sum */
    int32_t hsum = 0, habs = 0;
    for (unsigned n = 0; n < PDM_FIR_TAPS; n++) {
        hsum += h2_taps[n];
        habs += abs(h2_taps[n]);
    }
    CHECK(hsum == 32768, "stage 2's taps sum to 32768 (%d)", (int)hsum);
    CHECK(habs < 65536, "stage 2 can't overflow: sum |h| %d < 65536 (x 32767 < 2^31)", (int)habs);
    CHECK(t1[0][255] + t1[1][255] + t1[2][255] + t1[3][255] + t1[4][255] + t1[5][255] + t1[6][255] + t1[7][255] == 65536,
          "stage 1's taps sum to 16^4");

    /* the clock and the latch edge, and the bits, one for one */
    reset(0.5, 1000.0, 0, 0);
    run(200, ~0u, 0, ~0u, 0);
    CHECK(!sm.bad, "the interpreter knows every instruction in pdm_rx.pio");
    CHECK(sm.ins == 200u * 64u, "CLK = clk / 2: 64 bits a sample (%u in 200)", sm.ins);
    CHECK(sm.ins_at_rise == sm.ins, "every bit is taken as CLK rises: the latch edge for L/R low (%u of %u)",
          sm.ins_at_rise, sm.ins);
    CHECK(w_words == 400, "two words a sample: the rate is clk / 128 (%llu words)", (unsigned long long)w_words);
    unsigned bad_bits = 0;
    for (unsigned k = 0; k + 1 < 400u * 32u && k < mic.log_n; k++) {
        unsigned b = (ring[(k + 1) / 32] >> (31 - (k + 1) % 32)) & 1u;   /* (the first bit taken is before any) */
        if (b != mic.log[k])
            bad_bits++;
    }
    CHECK(bad_bits == 0, "the words hold the mic's bits in order, the oldest in bit 31 (%u wrong)", bad_bits);

    /* 1 kHz at -6 dBFS, gain 0: 0.35 s, so the DMA's ring wraps 3 times */
    enum { N = 15441 };                              /* 0.35 s */
    reset(0.5, 1000.0, 0, 0);
    run(N, ~0u, 0, ~0u, 0);
    unsigned got = seq_next;
    CHECK(decoded >= N - 8 && decoded <= N, "decoded as it came (%u of %u)", decoded, N);
    CHECK(got == decoded - PDM_DISCARD, "the first %u (30 ms) thrown away: %u handed out of %u", PDM_DISCARD, got,
          decoded);
    CHECK(P.dc_shift == DC_SLOW, "the DC block back to its slow pole after the start-up");
    CHECK(seq_gaps == 0 && overruns == 0 && P.dropped == 0, "no gaps, no overruns (%u, %u, %u)", seq_gaps, overruns,
          P.dropped);
    CHECK(w_words > 3u * RING, "the ring wrapped (%llu words)", (unsigned long long)w_words);
    double amp, res, mean;
    unsigned a0 = 2205, a1 = got;                    /* (from 50 ms in) */
    fit(a0, a1, 1000.0, &amp, &res, &mean);
    double want = 0.5 * FS_16;
    double snr = db(amp / sqrt(2.0) / res);
    CHECK(fabs(db(amp / want)) < 0.2, "1 kHz: %.1f, want %.1f (%.2f dB)", amp, want, db(amp / want));
    double f = freq_of(a0, a1);
    CHECK(fabs(f / 1000.0 - 1.0) < 2e-4, "1 kHz comes out at %.3f Hz", f);
    CHECK(snr > 65.0, "1 kHz: SNR %.1f dB (> 65: the model's own limit is 69)", snr);
    printf("1 kHz at -6 dBFS: %.1f (%.2f dB), %.3f Hz, SNR %.1f dB\n", amp, db(amp / want), f, snr);

    /* the floor at -24 dBFS: the model's quantization noise (2 LSB), nothing of the decimator's on top */
    reset(0.0625, 1000.0, 0, 0);
    run(N, ~0u, 0, ~0u, 0);
    fit(2205, seq_next, 1000.0, &amp, &res, &mean);
    CHECK(res < 2.5, "-24 dBFS: the noise is %.2f LSB rms (< 2.5; SNR %.1f dB)", res, db(amp / sqrt(2.0) / res));
    printf("1 kHz at -24 dBFS: noise %.2f LSB rms, SNR %.1f dB\n", res, db(amp / sqrt(2.0) / res));

    /* the gain shift: x 2^g, and the clamp */
    reset(0.5, 1000.0, 0, 1);
    run(6000, ~0u, 0, ~0u, 0);
    fit(2205, seq_next, 1000.0, &amp, &res, &mean);
    CHECK(fabs(db(amp / (2 * want))) < 0.2, "gain 1: %.1f, want %.1f", amp, 2 * want);
    reset(0.5, 1000.0, 0, 8);
    run(4000, ~0u, 0, ~0u, 0);
    int16_t lo = 0, hi = 0;
    for (unsigned n = 2205; n < seq_next; n++) {
        lo = out[n] < lo ? out[n] : lo;
        hi = out[n] > hi ? out[n] : hi;
    }
    CHECK(lo == -32768 && hi == 32767, "gain 8 clamps at 16 bits (%d..%d)", lo, hi);

    /* DC removal: a quarter of full scale of DC under the sine */
    reset(0.25, 1000.0, 0.25, 0);
    run(N, ~0u, 0, ~0u, 0);
    fit(8820, seq_next, 1000.0, &amp, &res, &mean);   /* (from 200 ms in) */
    CHECK(fabs(mean) < 16.0, "DC 0.25 of full scale (8192) is gone: mean %.1f", mean);
    CHECK(fabs(db(amp / (0.25 * FS_16))) < 0.2, "and the sine is untouched: %.1f", amp);
    printf("DC removal: 8192 in, %.2f out\n", mean);

    /* the band: 16 kHz passes, 20 kHz at about -6 (and sinc^4's droop), 25 kHz (it would fold to 19.1 kHz) is gone */
    static const struct { double f, lo, hi; } band[] = {{16000, -1.5, 0.3}, {20000, -8.0, -5.0}, {25000, -200, -60},
                                                       {30000, -200, -60}, {60000, -200, -60}};
    for (unsigned i = 0; i < sizeof band / sizeof band[0]; i++) {
        reset(0.5, band[i].f, 0, 0);
        run(8000, ~0u, 0, ~0u, 0);
        double g = db(rms(2205, seq_next) * sqrt(2.0) / want);
        CHECK(g >= band[i].lo && g <= band[i].hi, "%.0f Hz: %.1f dB (want %.0f..%.1f)", band[i].f, g, band[i].lo,
              band[i].hi);
        printf("%5.0f Hz: %6.1f dB\n", band[i].f, g);
    }

    /* the DMA laps the decoder (no mic_poll for 120 ms: more than the ring's 93): skipped ahead, counted, the
     * sequence jumps by what was lost, and the sound carries on */
    reset(0.5, 1000.0, 0, 0);
    run(N, 4000, 5300, ~0u, 0);
    CHECK(overruns == 1, "one overrun reported (%u)", overruns);
    CHECK(seq_gaps == 1 && seq_bad == 0, "one jump in the sequence, forwards (%u, %u)", seq_gaps, seq_bad);
    CHECK(lost_total == P.dropped && P.dropped > 0, "the jump is what was dropped (%u, %u)", lost_total, P.dropped);
    CHECK(seq_next == P.r_words / 2u - PDM_DISCARD, "the sequence keeps time: %u, after %u samples' PDM",
          seq_next, (unsigned)(P.r_words / 2u - PDM_DISCARD));
    fit(seq_next - 2205, seq_next, 1000.0, &amp, &res, &mean);
    CHECK(fabs(db(amp / want)) < 0.2 && db(amp / sqrt(2.0) / res) > 70.0, "after it: the sine again (%.1f, SNR %.1f)",
          amp, db(amp / sqrt(2.0) / res));

    /* the reader falls behind (decoded, not taken, for 150 ms: more than the decoded ring's 93): the newest half
     * kept, counted the same way */
    reset(0.5, 1000.0, 0, 0);
    run(N, ~0u, 0, 3000, 6600);
    CHECK(overruns == 1 && seq_gaps == 1 && seq_bad == 0, "one overrun, one jump (%u, %u, %u)", overruns, seq_gaps,
          seq_bad);
    CHECK(lost_total == P.dropped && P.dropped % (PDM_PCM_SAMPLES / 2u) == 0 && P.dropped > 0,
          "the decoded ring's newest half kept: %u dropped", P.dropped);
    CHECK(seq_next == P.r_words / 2u - PDM_DISCARD, "the sequence keeps time: %u, after %u samples' PDM", seq_next,
          (unsigned)(P.r_words / 2u - PDM_DISCARD));

    /* the start-up discard covers the datasheet's worst case (wake-up 20 ms, power-up 20 ms) with room to spare */
    CHECK(PDM_DISCARD * 1000.0 / 44117.647 >= 29.9, "the discard: %.1f ms (the mic's wake-up is 20 ms at most)",
          PDM_DISCARD * 1000.0 / 44117.647);

    /* mic_poll's count of the DMA's words: the write index alone, and a lap it can't show (pdm_ring_advance) */
    {
        const uint32_t RW = RING, MHZ = 44117647u;  /* mic.c's ring, and the rate (in mHz) */
        const double us_per_word = 1e6 / (2.0 * 44117.647);
        /* a normal poll: the index's distance, wrapped */
        CHECK(pdm_ring_advance(100, 50, RW, 1, MHZ) == 50, "a poll soon after: 50 words");
        CHECK(pdm_ring_advance(10, RW - 10, RW, 1, MHZ) == 20, "across the wrap: 20 words");
        /* up to half the ring's time: the clock isn't asked (a slow tick can't add a lap) */
        CHECK(pdm_ring_advance(4000, 0, RW, (uint64_t)(4000 * us_per_word), MHZ) == 4000, "40 ms away: the index");
        /* away a lap and a bit (the index shows only the bit): the lap counted */
        uint64_t real = RW + 300u;
        uint64_t got = pdm_ring_advance(300, 0, RW, (uint64_t)(real * us_per_word), MHZ);
        CHECK(got == real, "a lap the index hid: %llu words (want %llu)", (unsigned long long)got,
              (unsigned long long)real);
        real = 3u * RW + 7000u;                         /* three laps and most of another, ~350 ms */
        got = pdm_ring_advance(7000, 0, RW, (uint64_t)(real * us_per_word), MHZ);
        CHECK(got == real, "three hidden laps: %llu (want %llu)", (unsigned long long)got, (unsigned long long)real);
        /* the clock a little off either way (the poll's own jitter): still the right whole laps */
        got = pdm_ring_advance(300, 0, RW, (uint64_t)((RW + 300u) * us_per_word) + 2000u, MHZ);
        CHECK(got == RW + 300u, "the clock 2 ms late: %llu", (unsigned long long)got);
        got = pdm_ring_advance(300, 0, RW, (uint64_t)((RW + 300u) * us_per_word) - 2000u, MHZ);
        CHECK(got == RW + 300u, "the clock 2 ms early: %llu", (unsigned long long)got);
        got = pdm_ring_advance(RW - 100u, 0, RW, (uint64_t)((RW - 100u) * us_per_word), MHZ);
        CHECK(got == RW - 100u, "nearly a lap, no lap: %llu", (unsigned long long)got);

        /* end to end: the decoder fed what mic_poll would count (the index and the clock), across a 150 ms stall */
        reset(0.5, 1000.0, 0, 0);
        uint64_t counted = 0, last_w = 0;
        unsigned stalls = 0;
        for (unsigned long cyc = 0; cyc < 128ul * N && !sm.bad; cyc++) {
            pio_cycle(mic.data);
            mic_edge();
            while (sm.nfifo) {
                ring[w_words++ % RING] = sm.fifo[0];
                memmove(sm.fifo, sm.fifo + 1, --sm.nfifo * sizeof sm.fifo[0]);
                unsigned now = (unsigned)(w_words / 2);
                if (now >= 4000 && now < 4000 + 6615) /* 150 ms with no mic_poll */
                    continue;
                if (w_words % 4 == 0) {
                    uint64_t el = (uint64_t)((w_words - last_w) * us_per_word);
                    if (el > 50000u)
                        stalls++;
                    counted += pdm_ring_advance((uint32_t)(w_words % RING), (uint32_t)(last_w % RING), RING, el, MHZ);
                    last_w = w_words;
                    decoded += pdm_decode(&P, ring, RING, counted, counted - P.r_words > 2u * 512u ? 8u : 4u);
                }
                if (w_words % 256 == 0)
                    take();
            }
        }
        take();
        CHECK(stalls == 1 && counted == last_w, "the stall's laps counted: %llu of %llu words",
              (unsigned long long)counted, (unsigned long long)last_w);
        CHECK(overruns == 1 && seq_gaps == 1 && seq_bad == 0, "one overrun, one jump forwards (%u, %u, %u)", overruns,
              seq_gaps, seq_bad);
        fit(seq_next - 2205, seq_next, 1000.0, &amp, &res, &mean);
        CHECK(fabs(db(amp / want)) < 0.2 && db(amp / sqrt(2.0) / res) > 70.0,
              "after the stall: the sine, not stale words (%.1f dB, SNR %.1f)", db(amp / want),
              db(amp / sqrt(2.0) / res));
    }
    CHECK(src_has("../src/mic.c", "pdm_ring_advance(idx, last_idx, RING_WORDS, now - last_us, MIC_RATE_MILLIHZ)") == 1,
          "mic.c counts the DMA's words with pdm_ring_advance");

    printf("pdm_rx.pio + pdm.c against an MSM261DDB019 model: %d checks, %d failed\n", checks, fails);
    free(out);
    free(mic.log);
    return fails != 0;
}
