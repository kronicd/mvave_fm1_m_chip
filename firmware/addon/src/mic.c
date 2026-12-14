/* The ICS-43432: PIO2 makes the I2S clocks and shifts the samples in; one DMA channel copies them, endlessly, into a
 * 32 KiB ring (4096 stereo frames, ~93 ms). mic_poll() turns the DMA's write pointer into a running count. */
#include "mic.h"

#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/pio.h"
#include "i2s_rx.pio.h"
#include "pins.h"

#define MIC_PIO pio2
#define MIC_SM 0u
#define RING_BITS 15u                      /* the DMA write ring is 2^15 bytes = 32 KiB (RING_SIZE is 4 bits: 15 at most) */
#define RING_WORDS (1u << (RING_BITS - 2u))   /* 8192 words, 4096 frames */
#define RING_FRAMES (RING_WORDS / 2u)
static_assert(RING_BITS > 0 && RING_BITS <= 15, "RING_SIZE is 4 bits: 1..15 (0 is off)");

static uint32_t ring[RING_WORDS] __attribute__((aligned(RING_WORDS * 4u)));
static int dma_ch = -1;
static uint offset;
static bool running;
static unsigned gain;
static uint32_t last_idx;                  /* the DMA's write index at the last poll, in words */
static uint64_t w_words;                   /* words written since start */
static uint64_t r_words;                   /* words consumed (always even: left of the next frame) */
static uint32_t seq;                       /* samples handed out since start */
static uint32_t dropped;
static bool overrun;

static_assert(PIN_MIC_WS == PIN_MIC_BCLK + 1, "WS must follow BCLK (side-set)");

void mic_init(void)
{
    offset = pio_add_program(MIC_PIO, &i2s_rx_program);
    pio_gpio_init(MIC_PIO, PIN_MIC_BCLK);
    pio_gpio_init(MIC_PIO, PIN_MIC_WS);
    pio_gpio_init(MIC_PIO, PIN_MIC_SD);
    gpio_disable_pulls(PIN_MIC_SD);        /* R40 on the board is the datasheet's 100k pull-down */
    pio_sm_set_consecutive_pindirs(MIC_PIO, MIC_SM, PIN_MIC_BCLK, 2, true);
    pio_sm_set_consecutive_pindirs(MIC_PIO, MIC_SM, PIN_MIC_SD, 1, false);
    pio_sm_set_pins_with_mask(MIC_PIO, MIC_SM, 0, 3u << PIN_MIC_BCLK);   /* clocks low: the mic's standby */
    dma_ch = dma_claim_unused_channel(true);
}

void mic_start(unsigned gain_shift)
{
    if (running)
        mic_stop();
    gain = gain_shift > 8u ? 8u : gain_shift;

    pio_sm_config c = i2s_rx_program_get_default_config(offset);
    sm_config_set_sideset_pins(&c, PIN_MIC_BCLK);
    sm_config_set_in_pins(&c, PIN_MIC_SD);
    sm_config_set_in_shift(&c, false, true, 32);              /* left, autopush 32 */
    sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_RX);
    /* clk / 128 = the frame rate. 150 MHz / (128 x 26.5625) = 44117.647 Hz = 24 MHz / 544, the FM-1's rate */
    float div = (float)clock_get_hz(clk_sys) / (128.0f * (MIC_RATE_MHZ / 1000.0f));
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
    w_words = r_words = 0;
    seq = dropped = 0;
    overrun = false;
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
    pio_sm_set_pins_with_mask(MIC_PIO, MIC_SM, 0, 3u << PIN_MIC_BCLK);   /* standby: both clocks low */
    running = false;
}

bool mic_running(void) { return running; }

void mic_poll(void)
{
    if (!running)
        return;
    uint32_t idx = (uint32_t)((dma_hw->ch[dma_ch].write_addr - (uintptr_t)ring) / 4u) % RING_WORDS;
    w_words += (idx - last_idx) % RING_WORDS;
    last_idx = idx;
    if (w_words - r_words > (RING_WORDS - 512u)) {            /* the reader fell too far behind: skip ahead */
        uint64_t keep = (RING_WORDS / 2u) & ~1ull;
        uint64_t skip = (w_words - r_words - keep) & ~1ull;
        r_words += skip;
        dropped += (uint32_t)(skip / 2u);
        seq += (uint32_t)(skip / 2u);
        overrun = true;
    }
}

uint32_t mic_level(void) { return running ? (uint32_t)((w_words - r_words) / 2u) : 0u; }
uint32_t mic_dropped(void) { return dropped; }

unsigned mic_take(int16_t *dst, unsigned max, uint32_t *seq_out, bool *over)
{
    mic_poll();
    uint32_t avail = mic_level();
    unsigned n = avail < max ? (unsigned)avail : max;
    *seq_out = seq;
    *over = overrun;
    overrun = false;
    for (unsigned i = 0; i < n; i++) {
        uint32_t w = ring[(uint32_t)(r_words % RING_WORDS)];   /* the left slot: the mic (L/R tied low) */
        r_words += 2u;
        int32_t v = (int32_t)(w << 1) >> (16 - (int)gain);    /* 24-bit sample, then down to 16 with the gain */
        dst[i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
    }
    seq += n;
    return n;
}
