/* The FM-1's LCD bus: lcd_rx (PIO0 SM0) into a DMA ring, decoded by lcdproto.c; replies sent by lcd_tx (PIO0 SM1)
 * from a DMA channel; the two switches' selects. */
#include "lcd_bus.h"

#include <string.h>

#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/pio.h"
#include "lcd_bus.pio.h"
#include "pins.h"

static_assert(PIN_FM_CS == CS_GPIO && PIN_FM_SCK == SCK_GPIO, "lcd_bus.pio's pin numbers");
static_assert(PIN_FM_DC == PIN_FM_MOSI + 1, "D/C must follow MOSI (in pins, 2)");

#define BUS_PIO pio0
#define SM_RX 0u
#define SM_TX 1u
#define RING_WORDS 4096u                   /* 16 KiB: the DMA write ring is 2^14 bytes */

static uint32_t ring[RING_WORDS] __attribute__((aligned(RING_WORDS * 4u)));
static int rx_ch = -1, tx_ch = -1;
static uint tx_offset;
static uint32_t rd;                        /* the next word to read, as a running count */
static uint64_t written;                   /* words the DMA has written, a running count */
static uint32_t last_idx;
static uint32_t overruns;
static lp_t proto;
static bool tx_armed;
static unsigned sel_bytes;                 /* bytes heard in this selection */
static uint8_t tx_buf[1 + sizeof(fmx_audio_t) + 4];

void sw_set_display(bool rp)
{
    if (rp) {
        gpio_put(PIN_LCD_CS, 1);           /* the panel deselected before it changes hands */
    }
    gpio_put(PIN_SEL_LCD, rp);
}

void sw_set_card(bool rp) { gpio_put(PIN_SEL_SD, rp); }

static void rx_start(void)
{
    uint off = pio_add_program(BUS_PIO, &lcd_rx_program);
    pio_sm_config c = lcd_rx_program_get_default_config(off);
    sm_config_set_in_pins(&c, PIN_FM_MOSI);
    sm_config_set_jmp_pin(&c, PIN_FM_CS);
    sm_config_set_in_shift(&c, false, false, 32);   /* left, push by hand */
    sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_RX);
    pio_sm_init(BUS_PIO, SM_RX, off + lcd_rx_offset_start, &c);
    /* the inputs with their synchronisers bypassed: an edge seen within a cycle */
    BUS_PIO->input_sync_bypass |= 1u << PIN_FM_CS | 1u << PIN_FM_SCK | 1u << PIN_FM_MOSI | 1u << PIN_FM_DC;

    rx_ch = dma_claim_unused_channel(true);
    dma_channel_config d = dma_channel_get_default_config((uint)rx_ch);
    channel_config_set_transfer_data_size(&d, DMA_SIZE_32);
    channel_config_set_read_increment(&d, false);
    channel_config_set_write_increment(&d, true);
    channel_config_set_ring(&d, true, 14);          /* wrap the writes at 16 KiB */
    channel_config_set_dreq(&d, pio_get_dreq(BUS_PIO, SM_RX, false));
    /* endless: RP2350's transfer count mode 0xF (self-triggering) */
    dma_channel_configure((uint)rx_ch, &d, ring, &BUS_PIO->rxf[SM_RX], 0xF0000001u, true);   /* (as mic.c) */
    pio_sm_set_enabled(BUS_PIO, SM_RX, true);
}

static void tx_init(void)
{
    tx_offset = pio_add_program(BUS_PIO, &lcd_tx_program);
    pio_gpio_init(BUS_PIO, PIN_FM_DC);
    pio_sm_set_consecutive_pindirs(BUS_PIO, SM_TX, PIN_FM_DC, 1, false);   /* floating until a read */
    tx_ch = dma_claim_unused_channel(true);
}

static void tx_stop(void)
{
    pio_sm_set_enabled(BUS_PIO, SM_TX, false);
    dma_channel_abort((uint)tx_ch);
    pio_sm_set_consecutive_pindirs(BUS_PIO, SM_TX, PIN_FM_DC, 1, false);
    pio_sm_clear_fifos(BUS_PIO, SM_TX);
    pio_interrupt_clear(BUS_PIO, 0);
    tx_armed = false;
}

static void tx_arm(const uint8_t *p, unsigned n)
{
    memcpy(tx_buf, p, n);
    memset(tx_buf + n, 0xFF, 4);            /* a few more, for fm1_sd_close's byte: lcd_tx never starves */
    n += 4;
    pio_sm_config c = lcd_tx_program_get_default_config(tx_offset);
    sm_config_set_out_pins(&c, PIN_FM_DC, 1);
    sm_config_set_set_pins(&c, PIN_FM_DC, 1);
    sm_config_set_jmp_pin(&c, PIN_FM_CS);
    sm_config_set_out_shift(&c, false, true, 8);    /* left, autopull 8: the byte replicated into bits 31..24 */
    sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_TX);
    pio_sm_init(BUS_PIO, SM_TX, tx_offset + lcd_tx_offset_start, &c);
    dma_channel_config d = dma_channel_get_default_config((uint)tx_ch);
    channel_config_set_transfer_data_size(&d, DMA_SIZE_8);
    channel_config_set_read_increment(&d, true);
    channel_config_set_write_increment(&d, false);
    channel_config_set_dreq(&d, pio_get_dreq(BUS_PIO, SM_TX, true));
    dma_channel_configure((uint)tx_ch, &d, &BUS_PIO->txf[SM_TX], tx_buf, n, true);
    pio_sm_set_enabled(BUS_PIO, SM_TX, true);
    tx_armed = true;
    sel_bytes = 0;                          /* (the op's own selection may go on a little: not the read) */
}

void lcd_bus_init(const lp_hw_t *hw)
{
    gpio_init(PIN_SEL_LCD);
    gpio_init(PIN_SEL_SD);
    gpio_set_dir(PIN_SEL_LCD, true);
    gpio_set_dir(PIN_SEL_SD, true);
    gpio_put(PIN_SEL_LCD, 0);              /* m-card mode: both switches on the FM-1's side */
    gpio_put(PIN_SEL_SD, 0);
    lp_init(&proto, hw);
    tx_init();
    rx_start();
}

lp_t *lcd_bus_proto(void) { return &proto; }
uint32_t lcd_bus_ring_overruns(void) { return overruns; }

void lcd_bus_poll(void)
{
    uint32_t idx = ((uint32_t)dma_hw->ch[rx_ch].write_addr - (uint32_t)ring) / 4u;
    written += (idx - last_idx) & (RING_WORDS - 1u);
    last_idx = idx;
    if (written - rd > RING_WORDS) {        /* the DMA lapped us: drop to the newest data */
        overruns++;
        rd = (uint32_t)(written - RING_WORDS / 2u);
    }
    while (rd != (uint32_t)written) {
        uint32_t w = ring[rd & (RING_WORDS - 1u)];
        rd++;
        if (w == LP_MARKER) {
            if (tx_armed && sel_bytes >= 2u) {          /* the read selection is over (or ran past the reply) */
                tx_stop();
                lp_reply_sent(&proto);
            }
            sel_bytes = 0;
            lp_deselect(&proto);
        } else {
            sel_bytes++;
            lp_byte(&proto, lp_word_dc(w), lp_word_byte(w));
        }
        unsigned n;
        const uint8_t *r;
        if (!tx_armed && (r = lp_reply(&proto, &n)) != 0)
            tx_arm(r, n);
    }
}
