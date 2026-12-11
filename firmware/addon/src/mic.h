/* The ICS-43432 on I2S (PIO + DMA into a ring). Core 0 only. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

/* 24 MHz / 544: the FM-1's own audio rate. The RP2354's PIO makes it exactly from 150 MHz (divider 26 + 144/256). */
#define MIC_RATE_MHZ 44117647u

void mic_init(void);
void mic_start(unsigned gain_shift);   /* gain_shift 0..8: left shift before the 24 -> 16 bit cut */
void mic_stop(void);
bool mic_running(void);
void mic_poll(void);                   /* keep the sample count current: call often (the ring holds ~186 ms) */
/* Up to max samples into dst, oldest first. seq: the index of dst[0] since mic_start. overrun: samples were lost
 * since the last call. Returns the count. */
unsigned mic_take(int16_t *dst, unsigned max, uint32_t *seq, bool *overrun);
uint32_t mic_level(void);              /* samples waiting */
uint32_t mic_dropped(void);            /* samples lost since mic_start */
