/* The mic's PDM decimator: 1-bit PDM at 64 x 44117.647 Hz (2.8235 MHz) in, 16-bit mono at 44117.647 Hz out. Hardware
 * free (mic.c feeds it the DMA's ring; tests/mic runs it on the host). Core 0 only.
 *
 * Two FIR stages, then a DC block:
 *   1. sinc^4 over 64 bits, one output every 16 bits (2.8235 MHz -> 176.47 kHz), by byte tables: each of the window's
 *      8 bytes indexes a 256-entry table of its 8 taps' sum (the byte-table trick, as in ST's OpenPDM2PCM, which
 *      Arm's microphone-library-for-pico uses; ours is written from scratch);
 *   2. a 96-tap Kaiser-windowed low-pass, every 4th output (176.47 -> 44.12 kHz): -6 dB at 20 kHz, flat (0.1 dB)
 *      to about 16 kHz, 70 dB down from 24 kHz (what would fold back under 20 kHz). 16-bit taps, two a cycle (SMLAD);
 *   3. a one-pole DC block, about 7 Hz (2^-10 of the rate), faster (2^-6) while the start-up is being discarded.
 * Full scale (all ones) is +2^23, as the ICS-43432's 24-bit word was, so the gain shift means what it did.
 * sinc^4 droops 0.5 dB at 16 kHz and 0.8 dB at 20 kHz (not corrected). */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define PDM_FIR_TAPS 96u
#define PDM_PCM_SAMPLES 4096u                     /* the decoded ring: ~93 ms */
/* The mic's power-up time is 6-20 ms, its wake-up from sleep (CLK starting) 20 ms at most, a mode change 10 ms at most
 * (datasheet): 30 ms of samples thrown away at each start, 10 ms more than the worst case */
#define PDM_DISCARD 1324u                         /* 30 ms at 44117.647 Hz (1323.5) */

typedef struct {
    uint32_t hist_lo, hist_hi;                    /* stage 1's window: the last 64 bits, the newest in bit 0 */
    uint32_t x2[PDM_FIR_TAPS];                    /* stage 2's input, two 16-bit values a word (the lower the older),
                                                   * twice over (so the window is never split) */
    unsigned x2_at;                               /* the word the next pair goes in (even) */
    int64_t dc;                                   /* the DC estimate, x 2^shift */
    unsigned dc_shift;
    uint32_t discard;                             /* samples still to throw away (the mic's start-up) */
    unsigned gain;                                /* 0..8: left shift before the 24 -> 16 bit cut */
    uint64_t r_words;                             /* PDM words consumed from the ring (always even: frame aligned) */
    int16_t pcm[PDM_PCM_SAMPLES];
    uint32_t pcm_w, pcm_r;                        /* running sample indices: written, and handed out (seq) */
    uint32_t dropped;
    bool overrun;
} pdm_t;

void pdm_tables(void);                            /* the filters' tables (once, before pdm_start) */
void pdm_start(pdm_t *p, unsigned gain_shift);
/* One output sample from 64 PDM bits (w0 the older word, its bit 31 the oldest bit): 24-bit scale, DC removed */
int32_t pdm_frame(pdm_t *p, uint32_t w0, uint32_t w1);
/* Decode up to max samples from the DMA's ring (ring_words a power of 2; w_words: the words written since the start, a
 * running count). Skips ahead if the ring has lapped, or nearly. Returns the samples decoded (discarded ones too). */
unsigned pdm_decode(pdm_t *p, const uint32_t *ring, uint32_t ring_words, uint64_t w_words, unsigned max);
/* The words the DMA wrote since the last poll: its write index now and then (ring_words a power of 2), and the time
 * between. The index alone can't show a whole lap: past half the ring's time, the laps it hid are counted from the
 * clock (at rate_millihz samples a second, two words each), so pdm_decode sees how far behind it really is. */
uint64_t pdm_ring_advance(uint32_t idx, uint32_t last_idx, uint32_t ring_words, uint64_t elapsed_us,
                          uint32_t rate_millihz);
uint32_t pdm_level(const pdm_t *p);               /* decoded samples waiting */
/* Up to max samples into dst, oldest first; *seq the index of dst[0] since the start, *over: samples lost since the
 * last call */
unsigned pdm_take(pdm_t *p, int16_t *dst, unsigned max, uint32_t *seq, bool *over);
