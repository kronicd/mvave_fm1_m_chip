/* The mic's PDM decimator (pdm.h): byte tables for stage 1, SMLAD for stage 2, a DC block, the decoded ring. */
#include "pdm.h"

#include <assert.h>
#include <math.h>
#include <string.h>

#if defined(__ARM_FEATURE_DSP)
#include <arm_acle.h>
#define SMLAD(x, y, acc) __smlad((x), (y), (acc))
#else                                          /* (the host's tests: the same sum, two 16-bit products a word) */
static inline int32_t SMLAD(uint32_t x, uint32_t y, int32_t acc)
{
    return acc + (int16_t)(x & 0xFFFFu) * (int16_t)(y & 0xFFFFu) + (int16_t)(x >> 16) * (int16_t)(y >> 16);
}
#endif

#define PI 3.14159265358979323846
#define S1_TAPS 64u                            /* sinc^4 of 16: 61 taps (padded to 64, 8 bytes), sum 16^4 = 65536 */
#define S1_DEC 16u
#define S2_DEC 4u
#define S2_CUT 20000.0                         /* Hz, the -6 dB point */
#define S2_BETA 7.0                            /* Kaiser: about 70 dB down */
#define S2_RATE (24e6 / 544.0 * S2_DEC)        /* stage 2's input: 176470.6 Hz */
#define S2_WORDS (PDM_FIR_TAPS / 2u)           /* (two 16-bit values a word) */
#define DC_SLOW 10u                            /* the DC block's pole at 1 - 2^-10: about 7 Hz */
#define DC_FAST 6u                             /* while discarding: 1 - 2^-6, settles in a few ms */
static_assert(PDM_FIR_TAPS % (2u * S2_DEC) == 0, "stage 2's window stays word aligned");
static_assert((PDM_PCM_SAMPLES & (PDM_PCM_SAMPLES - 1u)) == 0, "the decoded ring is a power of 2");

static uint32_t t1[8][256];                    /* byte j of the window (j = 0 the newest): its 8 taps' sum, per pattern */
static uint32_t h2[S2_WORDS];                  /* stage 2's taps, Q15, two a word (the lower half the older) */
static int16_t h2_taps[PDM_FIR_TAPS];

static double bessel_i0(double x)
{
    double s = 1.0, t = 1.0;
    for (int k = 1; k < 40; k++) {
        t *= (x / (2.0 * k)) * (x / (2.0 * k));
        s += t;
    }
    return s;
}

void pdm_tables(void)
{
    /* stage 1: sinc^4, four 16-wide boxes convolved, by age (0 the newest bit) */
    uint32_t h1[S1_TAPS] = {0}, tmp[S1_TAPS];
    h1[0] = 1;
    for (unsigned b = 0; b < 4; b++) {
        memset(tmp, 0, sizeof tmp);
        for (unsigned i = 0; i < S1_TAPS; i++)
            for (unsigned k = 0; k < S1_DEC && i + k < S1_TAPS; k++)
                tmp[i + k] += h1[i];
        memcpy(h1, tmp, sizeof h1);
    }
    for (unsigned j = 0; j < 8; j++)
        for (unsigned v = 0; v < 256; v++) {
            uint32_t s = 0;
            for (unsigned i = 0; i < 8; i++)
                if (v >> i & 1u)
                    s += h1[8 * j + i];
            t1[j][v] = s;
        }
    /* stage 2: a Kaiser-windowed sinc, rounded to Q15 with the sum exactly 32768 (unity at DC) */
    double h[PDM_FIR_TAPS], sum = 0;
    const double fc = S2_CUT / S2_RATE, mid = (PDM_FIR_TAPS - 1) / 2.0;
    for (unsigned n = 0; n < PDM_FIR_TAPS; n++) {
        double t = n - mid, r = t / mid;
        double s = t == 0 ? 2.0 * fc : sin(2.0 * PI * fc * t) / (PI * t);
        h[n] = s * bessel_i0(S2_BETA * sqrt(1.0 - r * r)) / bessel_i0(S2_BETA);
        sum += h[n];
    }
    int32_t total = 0;
    for (unsigned n = 0; n < PDM_FIR_TAPS; n++) {
        h2_taps[n] = (int16_t)lround(h[n] * 32768.0 / sum);
        total += h2_taps[n];
    }
    h2_taps[PDM_FIR_TAPS / 2u - 1u] = (int16_t)(h2_taps[PDM_FIR_TAPS / 2u - 1u] + (32768 - total) / 2);
    h2_taps[PDM_FIR_TAPS / 2u] = (int16_t)(h2_taps[PDM_FIR_TAPS / 2u] + (32768 - total) - (32768 - total) / 2);
    for (unsigned k = 0; k < S2_WORDS; k++)
        h2[k] = (uint16_t)h2_taps[2 * k] | (uint32_t)(uint16_t)h2_taps[2 * k + 1] << 16;
}

void pdm_start(pdm_t *p, unsigned gain_shift)
{
    memset(p, 0, sizeof *p);
    p->hist_lo = p->hist_hi = 0xAAAAAAAAu;     /* (half ones: silence) */
    p->dc_shift = DC_FAST;
    p->discard = PDM_DISCARD;
    p->gain = gain_shift > 8u ? 8u : gain_shift;
}

/* stage 1 on the window as it stands: the taps' sum over the ones, less half of all of them (+-1 bits), halved */
static inline int32_t s1(uint32_t lo, uint32_t hi)
{
    uint32_t s = t1[0][lo & 0xFFu] + t1[1][(lo >> 8) & 0xFFu] + t1[2][(lo >> 16) & 0xFFu] + t1[3][lo >> 24] +
                 t1[4][hi & 0xFFu] + t1[5][(hi >> 8) & 0xFFu] + t1[6][(hi >> 16) & 0xFFu] + t1[7][hi >> 24];
    int32_t v = (int32_t)s - 32768;            /* -32768..32768: the top one only with all 64 bits set */
    return v > 32767 ? 32767 : v;
}

/* 16 new bits (the oldest in bit 15) into the window; stage 1's output for it */
static inline uint32_t push16(pdm_t *p, uint32_t bits)
{
    p->hist_hi = p->hist_hi << 16 | p->hist_lo >> 16;
    p->hist_lo = p->hist_lo << 16 | bits;
    return (uint16_t)s1(p->hist_lo, p->hist_hi);
}

int32_t pdm_frame(pdm_t *p, uint32_t w0, uint32_t w1)
{
    /* stage 1's four outputs, two to a word (the older in the lower half), into stage 2's doubled history */
    uint32_t a = push16(p, w0 >> 16), b = push16(p, w0 & 0xFFFFu);
    uint32_t c = push16(p, w1 >> 16), d = push16(p, w1 & 0xFFFFu);
    uint32_t *x = p->x2;
    unsigned at = p->x2_at;
    x[at] = x[at + S2_WORDS] = a | b << 16;
    x[at + 1] = x[at + 1 + S2_WORDS] = c | d << 16;
    at += 2u;
    if (at == S2_WORDS)
        at = 0;
    p->x2_at = at;
    /* stage 2 at a quarter of the rate: the last 96, the oldest first (x[at] on) */
    const uint32_t *w = x + at;
    int32_t acc = 0;
#pragma GCC unroll 8
    for (unsigned k = 0; k < S2_WORDS; k++)
        acc = SMLAD(w[k], h2[k], acc);
    int32_t y = (acc + 64) >> 7;               /* Q15 x Q15 halves -> 24-bit scale: full scale 2^23 */
    int32_t out = y - (int32_t)(p->dc >> p->dc_shift);
    p->dc += out;
    return out;
}

unsigned pdm_decode(pdm_t *p, const uint32_t *ring, uint32_t ring_words, uint64_t w_words, unsigned max)
{
    if (w_words - p->r_words > ring_words - 512u) {   /* the DMA is about to lap us (or has): skip ahead */
        uint64_t keep = ring_words / 2u;
        uint32_t skip = (uint32_t)((w_words - p->r_words - keep) & ~1ull);
        p->r_words += skip;
        uint32_t lost = skip / 2u;
        uint32_t d = lost < p->discard ? lost : p->discard;   /* (lost while still discarding: not samples yet) */
        p->discard -= d;
        lost -= d;
        p->dropped += (p->pcm_w - p->pcm_r) + lost;   /* what was waiting goes too: the indices stay contiguous */
        p->pcm_w += lost;
        p->pcm_r = p->pcm_w;
        p->overrun = true;
    }
    uint64_t avail = (w_words - p->r_words) / 2u;
    unsigned n = avail < max ? (unsigned)avail : max;
    for (unsigned i = 0; i < n; i++) {
        uint32_t k = (uint32_t)(p->r_words & (ring_words - 1u));
        int32_t v = pdm_frame(p, ring[k], ring[k + 1u]);
        p->r_words += 2u;
        if (p->discard) {
            if (--p->discard == 0) {
                p->dc *= 1 << (DC_SLOW - DC_FAST);   /* (the estimate kept, at the slow pole's scale) */
                p->dc_shift = DC_SLOW;
            }
            continue;
        }
        if (p->pcm_w - p->pcm_r >= PDM_PCM_SAMPLES) {   /* the reader fell behind: keep the newest half */
            uint32_t skip = PDM_PCM_SAMPLES / 2u;
            p->pcm_r += skip;
            p->dropped += skip;
            p->overrun = true;
        }
        v >>= 8 - (int)p->gain;                         /* 24-bit, then down to 16 with the gain */
        p->pcm[p->pcm_w++ & (PDM_PCM_SAMPLES - 1u)] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
    }
    return n;
}

uint64_t pdm_ring_advance(uint32_t idx, uint32_t last_idx, uint32_t ring_words, uint64_t elapsed_us,
                          uint32_t rate_millihz)
{
    uint64_t delta = (idx - last_idx) & (ring_words - 1u);
    uint64_t ring_us = (uint64_t)ring_words * 1000000000u / (2u * (uint64_t)rate_millihz);
    if (elapsed_us > ring_us / 2u) {           /* (sooner, the index is the whole story) */
        uint64_t expect = elapsed_us * 2u * rate_millihz / 1000000000u;
        if (expect > delta)
            delta += (expect - delta + ring_words / 2u) / ring_words * ring_words;   /* whole laps, the nearest */
    }
    return delta;
}

uint32_t pdm_level(const pdm_t *p) { return p->pcm_w - p->pcm_r; }

unsigned pdm_take(pdm_t *p, int16_t *dst, unsigned max, uint32_t *seq, bool *over)
{
    uint32_t avail = pdm_level(p);
    unsigned n = avail < max ? (unsigned)avail : max;
    *seq = p->pcm_r;
    *over = p->overrun;
    p->overrun = false;
    for (unsigned i = 0; i < n; i++)
        dst[i] = p->pcm[(p->pcm_r + i) & (PDM_PCM_SAMPLES - 1u)];
    p->pcm_r += n;
    return n;
}
