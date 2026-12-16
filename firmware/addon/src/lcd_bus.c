/* The FM-1's LCD bus: lcd_rx (PIO0 SM0) into a DMA ring, decoded by lcdproto.c; replies sent by lcd_tx (PIO1 SM0) from
 * a DMA channel, with lcd_cs_watch (PIO1 SM1) floating J12-2 at every CS rise; the two switches' selects. */
#include "lcd_bus.h"

#include <string.h>

#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/pio.h"
#include "lcd_bus.pio.h"
#include "pico/time.h"
#include "pins.h"

static_assert(PIN_FM_CS == CS_GPIO && PIN_FM_SCK == SCK_GPIO, "lcd_bus.pio's pin numbers");
static_assert(PIN_FM_SCK == PIN_FM_CS + 1 && PIN_FM_MOSI == PIN_FM_SCK + 1 && PIN_FM_DC == PIN_FM_MOSI + 1,
              "CS, SCK, MOSI, D/C consecutive (lcd_rx: in_base = SCK, mov osr, pins)");

#define BUS_PIO pio0                       /* lcd_rx */
#define TX_PIO pio1                        /* lcd_tx and lcd_cs_watch: GPIO22's function is PIO1 (lcd_rx only reads it) */
#define SM_RX 0u
#define SM_TX 0u
#define SM_WATCH 1u                        /* the higher number wins a same-cycle write to the pin */
#define RING_BITS 14u                      /* the DMA write ring is 2^14 bytes = 16 KiB */
#define RING_WORDS (1u << (RING_BITS - 2u))   /* 4096 words */
/* The DMA's write address says how far it got modulo the ring, so a whole lap between two polls is invisible (the
 * difference reads as nearly nothing: issue #4). The producer count therefore doesn't come from polling: the channel runs
 * in TRIGGER_SELF mode, restarting itself every HALF_WORDS words and raising DMA_IRQ_1 each time, and rx_irq counts those
 * (at the FM-1's fastest, 10 MHz, a word per 0.8 us, one every 1.6 ms). The count is right however late lcd_bus_poll is. */
#define HALF_WORDS (RING_WORDS / 2u)
static_assert(RING_BITS > 0 && RING_BITS <= 15, "RING_SIZE is 4 bits: 1..15 (0 is off)");

static uint32_t ring[RING_WORDS] __attribute__((aligned(RING_WORDS * 4u)));
static int rx_ch = -1, tx_ch = -1;
static uint tx_offset;
static uint32_t rd;                        /* the next word to read, as a running count */
static uint32_t written;                   /* words the DMA has written, a running count (the same width as rd: only
                                            * the difference counts, and it wraps with it; a 64-bit count against a
                                            * 32-bit rd saw an overrun at every poll once past 2^32 words) */
static volatile uint32_t halves;           /* half rings the DMA has completed, counted by rx_irq */
static uint32_t overruns, late_replies;
static lp_t proto;
static bool tx_armed;
static bool arm_in_sel;                    /* armed during the op's own selection: its end isn't the read's */
static unsigned markers_after_reply;       /* selections ended since the reply was made, before lcd_tx was armed */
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

bool lcd_bus_idle(void) { return gpio_get(PIN_FM_CS); }

/* GPIO19..22: the pad isolation (RP2350 resets with it on) and the pull-down both off. The board has its own pulls
 * (R2 on J12-2), and the pins are inputs until lcd_tx drives GPIO22 in a read. */
static void bus_pins_init(void)
{
    pio_gpio_init(BUS_PIO, PIN_FM_CS);
    pio_gpio_init(BUS_PIO, PIN_FM_SCK);
    pio_gpio_init(BUS_PIO, PIN_FM_MOSI);
    pio_gpio_init(TX_PIO, PIN_FM_DC);
    for (uint pin = PIN_FM_CS; pin <= PIN_FM_DC; pin++)
        gpio_disable_pulls(pin);
    pio_sm_set_consecutive_pindirs(BUS_PIO, SM_RX, PIN_FM_CS, 3, false);
    pio_sm_set_consecutive_pindirs(TX_PIO, SM_TX, PIN_FM_DC, 1, false);
    /* the inputs with their synchronisers bypassed: an edge seen within a cycle */
    BUS_PIO->input_sync_bypass |= 1u << PIN_FM_CS | 1u << PIN_FM_SCK | 1u << PIN_FM_MOSI | 1u << PIN_FM_DC;
    TX_PIO->input_sync_bypass |= 1u << PIN_FM_CS | 1u << PIN_FM_SCK;
}

static void __not_in_flash_func(rx_irq)(void)
{
    if (dma_channel_get_irq1_status((uint)rx_ch)) {
        dma_channel_acknowledge_irq1((uint)rx_ch);
        halves++;
    }
}

static void rx_start(void)
{
    uint off = pio_add_program(BUS_PIO, &lcd_rx_program);
    pio_sm_config c = lcd_rx_program_get_default_config(off);
    sm_config_set_in_pins(&c, PIN_FM_SCK);
    sm_config_set_jmp_pin(&c, PIN_FM_CS);
    sm_config_set_in_shift(&c, false, false, 32);   /* left, push by hand */
    sm_config_set_out_shift(&c, true, false, 32);   /* right: out x, 1 takes SCK, the OSR keeps MOSI, D/C */
    sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_RX);
    pio_sm_init(BUS_PIO, SM_RX, off + lcd_rx_offset_start, &c);

    rx_ch = dma_claim_unused_channel(true);
    dma_channel_config d = dma_channel_get_default_config((uint)rx_ch);
    channel_config_set_transfer_data_size(&d, DMA_SIZE_32);
    channel_config_set_read_increment(&d, false);
    channel_config_set_write_increment(&d, true);
    channel_config_set_ring(&d, true, RING_BITS);   /* wrap the writes at the ring's size (ring[] is aligned to it) */
    channel_config_set_dreq(&d, pio_get_dreq(BUS_PIO, SM_RX, false));
    /* RP2350's transfer count mode 0x1, TRIGGER_SELF: HALF_WORDS transfers, an interrupt, and again from where it was (the
     * write address keeps wrapping in the ring). Mode 0xF (endless, as mic.c) never raises one, and its count never moves */
    irq_set_exclusive_handler(DMA_IRQ_1, rx_irq);
    dma_channel_set_irq1_enabled((uint)rx_ch, true);
    irq_set_enabled(DMA_IRQ_1, true);
    dma_channel_configure((uint)rx_ch, &d, ring, &BUS_PIO->rxf[SM_RX], (1u << 28) | HALF_WORDS, true);
    pio_sm_set_enabled(BUS_PIO, SM_RX, true);
}

static void tx_init(void)
{
    tx_offset = pio_add_program(TX_PIO, &lcd_tx_program);
    tx_ch = dma_claim_unused_channel(true);
    /* the watcher runs for good: GPIO22 floats at every CS rise, whatever lcd_tx or the firmware are doing */
    uint off = pio_add_program(TX_PIO, &lcd_cs_watch_program);
    pio_sm_config c = lcd_cs_watch_program_get_default_config(off);
    sm_config_set_set_pins(&c, PIN_FM_DC, 1);
    pio_sm_init(TX_PIO, SM_WATCH, off + lcd_cs_watch_offset_start, &c);
    pio_sm_set_enabled(TX_PIO, SM_WATCH, true);
}

static void tx_stop(void)
{
    pio_sm_set_enabled(TX_PIO, SM_TX, false);
    dma_channel_abort((uint)tx_ch);
    pio_sm_set_consecutive_pindirs(TX_PIO, SM_TX, PIN_FM_DC, 1, false);
    pio_sm_clear_fifos(TX_PIO, SM_TX);
    tx_armed = false;
}

static void tx_arm(const uint8_t *p, unsigned n)
{
    memcpy(tx_buf, p, n);
    memset(tx_buf + n, 0xFF, 4);            /* a few more, for fm1_sd_close's byte: lcd_tx never starves */
    n += 4;
    pio_sm_config c = lcd_tx_program_get_default_config(tx_offset);
    sm_config_set_in_pins(&c, PIN_FM_SCK);
    sm_config_set_out_pins(&c, PIN_FM_DC, 1);
    sm_config_set_set_pins(&c, PIN_FM_DC, 1);
    sm_config_set_jmp_pin(&c, PIN_FM_CS);
    sm_config_set_in_shift(&c, false, false, 32);   /* left (gap's one bit) */
    sm_config_set_out_shift(&c, false, true, 8);    /* left, autopull 8: the byte replicated into bits 31..24 */
    sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_TX);
    pio_sm_init(TX_PIO, SM_TX, tx_offset + lcd_tx_offset_start, &c);
    dma_channel_config d = dma_channel_get_default_config((uint)tx_ch);
    channel_config_set_transfer_data_size(&d, DMA_SIZE_8);
    channel_config_set_read_increment(&d, true);
    channel_config_set_write_increment(&d, false);
    channel_config_set_dreq(&d, pio_get_dreq(TX_PIO, SM_TX, true));
    dma_channel_configure((uint)tx_ch, &d, &TX_PIO->txf[SM_TX], tx_buf, n, true);
    pio_sm_set_enabled(TX_PIO, SM_TX, true);
    tx_armed = true;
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
    bus_pins_init();
    tx_init();
    rx_start();
}

lp_t *lcd_bus_proto(void) { return &proto; }
uint32_t lcd_bus_ring_overruns(void) { return overruns; }
uint32_t lcd_bus_late_replies(void) { return late_replies; }

/* lcd_tx drives the next selection after it is armed, whatever it is, so it is armed only once it is sure to be the
 * read: after the ring is drained (nothing of the read can be in it yet) and not while a selection that began after
 * the op is going. A late arming (the read has begun already) drops the reply: the FM-1 reads the pull-up, its
 * fmx_id / fmx_read_audio says no, and it asks again. */
static void reply_arm(void)
{
    unsigned n;
    const uint8_t *r = lp_reply(&proto, &n);
    if (!r) {
        markers_after_reply = 0;
        return;
    }
    unsigned m = markers_after_reply;
    markers_after_reply = 0;
    if (lp_arm_late(m, sel_bytes, lcd_bus_idle())) {
        late_replies++;
        lp_reply_sent(&proto);
        return;
    }
    arm_in_sel = sel_bytes > 0;             /* still in the op's selection: its end comes first */
    tx_arm(r, n);
}

void lcd_bus_poll(void)
{
    /* words the DMA has produced: the interrupt's half rings, plus how far into the current one (the write address); a half
     * that has just finished but whose interrupt hasn't run is seen through its pending flag. Read again if the count moved */
    uint32_t h1, h2, idx;
    bool pend;
    do {
        h1 = halves;
        pend = dma_channel_get_irq1_status((uint)rx_ch);
        idx = ((uint32_t)dma_hw->ch[rx_ch].write_addr - (uint32_t)ring) / 4u;
        h2 = halves;
    } while (h1 != h2);
    uint32_t produced = lp_produced(h1, pend, idx, HALF_WORDS);
    if ((int32_t)(produced - written) > 0)      /* (never backwards: at the instant a half ends the two can disagree by one) */
        written = produced;
    if (lp_lapped(written, rd, RING_WORDS)) {   /* the DMA lapped us: drop to the newest data */
        overruns++;
        rd = written - RING_WORDS / 2u;
        sel_bytes = 0;
        lp_resync(&proto);                  /* (bytes were lost: an op in progress mustn't take later bytes as its own) */
    }
    while (rd != written) {
        uint32_t w = ring[rd & (RING_WORDS - 1u)];
        rd++;
        if (w == LP_MARKER) {
            if (tx_armed) {
                if (arm_in_sel)
                    arm_in_sel = false;     /* the op's own selection ended: the next one is the read */
                else if (sel_bytes >= 2u) { /* the read selection is over (or ran past the reply) */
                    tx_stop();
                    lp_reply_sent(&proto);
                } else {
                    proto.reply_reading = false;    /* (a short selection that wasn't it: lcd_tx started over) */
                }
            } else if (proto.reply_out) {
                markers_after_reply++;
            }
            sel_bytes = 0;
            lp_deselect(&proto);
        } else {
            if (++sel_bytes == 1u && tx_armed && !arm_in_sel)
                lp_reply_started(&proto);   /* the read: no timeout from here (lcd_tx floats at CS high) */
            lp_byte(&proto, lp_word_dc(w), lp_word_byte(w));
        }
    }
    if (!tx_armed)
        reply_arm();
    lp_tick(&proto, to_ms_since_boot(get_absolute_time()));
    if (tx_armed && !proto.reply_out)       /* timed out unread, or a new knock ended it: stop driving */
        tx_stop();
}
