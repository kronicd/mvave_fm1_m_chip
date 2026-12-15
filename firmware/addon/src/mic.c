/* The MSM261DDB019: PIO2 makes its 2.8235 MHz CLK and shifts the PDM bits in; one DMA channel copies them, endlessly,
 * into a 32 KiB ring (8192 words, ~93 ms). mic_poll() turns the DMA's write pointer into a running count and decodes
 * a few samples of what has come in (pdm.c) into 16-bit samples at 44117.647 Hz; mic_take() only hands them out.
 *
 * The decoding runs on core 0, in the main loop's mic_poll(). Its cost, from the compiled code (arm-none-eabi-gcc
 * -O2, Cortex-M33; estimated from the instructions, not measured): pdm_frame() is about 235 instructions, stage 1's
 * 32 table loads and adds about 200 of them (4 x 16 bits), stage 2's 48 SMLADs and 96 loads, unrolled, about 170;
 * with the DC block, the gain and the ring, about 500 cycles a sample: 22 M a second, some 15% of core 0 at 150 MHz
 * while the mic runs (none while it's off). Not on core 1: its card waits (an SD write's busy, a USB host's long write)
 * can outlast the ring. A call decodes MIC_CHUNK samples (about 13 us), MIC_CHUNK_BEHIND (26 us) when more than 512
 * are waiting, so the bus loop still answers inside the FM-1's 50 us read delay (FMX_READ_DELAY_US); the loop has
 * to come round 11k times a second on average to keep up. */
#include "mic.h"

#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/pio.h"
#include "pico/time.h"
#include "pdm.h"
#include "pdm_rx.pio.h"
#include "pins.h"

#define MIC_PIO pio2
#define MIC_SM 0u
#define MIC_CHUNK 4u                       /* samples one mic_poll() decodes */
#define MIC_CHUNK_BEHIND 8u                /* ... when it has fallen behind */
#define RING_BITS 15u                      /* the DMA write ring is 2^15 bytes = 32 KiB (RING_SIZE is 4 bits: 15 at most) */
#define RING_WORDS (1u << (RING_BITS - 2u))   /* 8192 words, 4096 samples' worth of PDM */
static_assert(RING_BITS > 0 && RING_BITS <= 15, "RING_SIZE is 4 bits: 1..15 (0 is off)");

static uint32_t ring[RING_WORDS] __attribute__((aligned(RING_WORDS * 4u)));
static pdm_t pdm;
static int dma_ch = -1;
static uint offset;
static bool running;
static uint32_t last_idx;                  /* the DMA's write index at the last poll, in words */
static uint64_t w_words;                   /* words written since start */
static uint64_t last_us;                   /* the time of the last poll: a lap the write index can't show (a poll
                                            * more than a ring, ~93 ms, late) is counted from the clock */
#define RING_HALF_US 46000u                /* half the ring's time: checked past this, a lap rounds out clearly */

void mic_init(void)
{
    pdm_tables();                          /* (a few ms, once: stage 2's taps in double precision) */
    offset = pio_add_program(MIC_PIO, &pdm_rx_program);
    pio_gpio_init(MIC_PIO, PIN_MIC_CLK);
    pio_gpio_init(MIC_PIO, PIN_MIC_DATA);
    gpio_disable_pulls(PIN_MIC_DATA);      /* R40 on the board is its 100k pull-down */
    pio_sm_set_consecutive_pindirs(MIC_PIO, MIC_SM, PIN_MIC_CLK, 1, true);
    pio_sm_set_consecutive_pindirs(MIC_PIO, MIC_SM, PIN_MIC_DATA, 1, false);
    pio_sm_set_pins_with_mask(MIC_PIO, MIC_SM, 0, 1u << PIN_MIC_CLK);   /* CLK low: the mic asleep */
    dma_ch = dma_claim_unused_channel(true);
}

void mic_start(unsigned gain_shift)
{
    if (running)
        mic_stop();
    pdm_start(&pdm, gain_shift);           /* (the first 30 ms are thrown away: the mic's wake-up and power-up, 20 at most) */

    pio_sm_config c = pdm_rx_program_get_default_config(offset);
    sm_config_set_sideset_pins(&c, PIN_MIC_CLK);
    sm_config_set_in_pins(&c, PIN_MIC_DATA);
    sm_config_set_in_shift(&c, false, true, 32);              /* left, autopush 32 */
    sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_RX);
    /* clk / 128 = the sample rate (CLK = clk / 2, 64 bits a sample). 150 MHz / (128 x 26.5625) = 44117.647 Hz =
     * 24 MHz / 544, the FM-1's rate. (The fractional divider makes CLK's half periods 26 or 27 system clocks: 3.7%
     * jitter, a few ns, well inside the mic's 1.1-4.8 MHz) */
    float div = (float)clock_get_hz(clk_sys) / (128.0f * (MIC_RATE_MILLIHZ / 1000.0f));
    sm_config_set_clkdiv(&c, div);
    pio_sm_init(MIC_PIO, MIC_SM, offset, &c);

    dma_channel_config d = dma_channel_get_default_config((uint)dma_ch);
    channel_config_set_transfer_data_size(&d, DMA_SIZE_32);
    channel_config_set_read_increment(&d, false);
    channel_config_set_write_increment(&d, true);
    channel_config_set_ring(&d, true, RING_BITS);             /* wrap the write address at the ring's size */
    channel_config_set_dreq(&d, pio_get_dreq(MIC_PIO, MIC_SM, false));
    /* TRANS_COUNT MODE 0xF: endless (RP2350), the count never runs out */
    dma_channel_configure((uint)dma_ch, &d, ring, &MIC_PIO->rxf[MIC_SM], 0xF0000001u, true);

    last_idx = 0;
    w_words = 0;
    last_us = time_us_64();
    running = true;
    pio_sm_set_enabled(MIC_PIO, MIC_SM, true);
}

void mic_stop(void)
{
    if (!running)
        return;
    pio_sm_set_enabled(MIC_PIO, MIC_SM, false);
    dma_channel_abort((uint)dma_ch);
    pio_sm_clear_fifos(MIC_PIO, MIC_SM);
    pio_sm_set_pins_with_mask(MIC_PIO, MIC_SM, 0, 1u << PIN_MIC_CLK);   /* CLK stopped, low: the mic sleeps (< 50 kHz) */
    running = false;
}

bool mic_running(void) { return running; }

void mic_poll(void)
{
    if (!running)
        return;
    uint32_t idx = (uint32_t)((dma_hw->ch[dma_ch].write_addr - (uintptr_t)ring) / 4u) % RING_WORDS;
    uint32_t delta = (idx - last_idx) % RING_WORDS;
    uint64_t now = time_us_64();
    if (now - last_us > RING_HALF_US) {    /* away long enough that the DMA may have lapped: whole laps from the clock */
        uint64_t expect = (now - last_us) * (2u * (uint64_t)MIC_RATE_MILLIHZ) / 1000000000u;
        if (expect > delta)
            delta += (uint32_t)((expect - delta + RING_WORDS / 2u) / RING_WORDS) * RING_WORDS;
    }
    w_words += delta;
    last_idx = idx;
    last_us = now;
    pdm_decode(&pdm, ring, RING_WORDS, w_words, w_words - pdm.r_words > 2u * 512u ? MIC_CHUNK_BEHIND : MIC_CHUNK);
}

uint32_t mic_level(void) { return running ? pdm_level(&pdm) : 0u; }
uint32_t mic_dropped(void) { return pdm.dropped; }

unsigned mic_take(int16_t *dst, unsigned max, uint32_t *seq_out, bool *over)
{
    /* (no decoding here: MIC_READ's reply is made inside the FM-1's read delay. Stopped: none, as the level says) */
    return pdm_take(&pdm, dst, running ? max : 0u, seq_out, over);
}
