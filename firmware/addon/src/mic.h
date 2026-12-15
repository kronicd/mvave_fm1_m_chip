/* The MSM261DDB019 on PDM (PIO + DMA into a ring, decoded by pdm.c in mic_poll). Core 0 only. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

/* 24 MHz / 544: the FM-1's own audio rate. The RP2354's PIO makes it exactly from 150 MHz (divider 26 + 144/256). */
#define MIC_RATE_MILLIHZ 44117647u

void mic_init(void);
void mic_start(unsigned gain_shift);   /* gain_shift 0..8: left shift before the 24 -> 16 bit cut. The first samples
                                        * come 30 ms later (the mic's wake-up) */
void mic_stop(void);
bool mic_running(void);
void mic_poll(void);                   /* decode some of what has come in (4 or 8 samples a call): call often, 11k
                                        * times a second or more (the ring holds ~93 ms) */
/* Up to max samples into dst, oldest first, from what mic_poll() has decoded (it decodes none itself). seq: the index of dst[0] since mic_start. overrun: samples were lost
 * since the last call. Returns the count. */
unsigned mic_take(int16_t *dst, unsigned max, uint32_t *seq, bool *overrun);
uint32_t mic_level(void);              /* samples waiting */
uint32_t mic_dropped(void);            /* samples lost since mic_start */
