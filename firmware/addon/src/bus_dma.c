/* Core 1, DMA flavour: the FM-1's SD bus with the bytes moved by DMA and core 1 working per command and per block
 * (dmabus.c, host-tested through emu_wire.c against the four SD drivers). The PIO programs are bus.c's.
 *
 *   RX   one DMA channel copies the PIO RX FIFO into a ring (RING_WORDS 32-bit words, ring wrap on the write
 *        address), endless: core 1 reads the write pointer. Words are bytes (0..0xFF) and deselect markers (0x1FF..).
 *   TX   one DMA channel streams a prepared buffer (a reply, a data block) into the PIO TX FIFO, one byte a word in
 *        the top byte (the PIO shifts the OSR left). Idle is the PIO's own X (spi_target.pio), so nothing streams
 *        while the card has nothing to say.
 *
 * Selected at build time by -DFMX_BUS_DMA=1 (CMakeLists.txt). bus.c remains the byte-by-byte path.
 */
#include "bus.h"

#include <stdio.h>
#include "dmabus.h"
#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/pio.h"
#include "hardware/sync.h"
#include "pins.h"
#include "spi_target.pio.h"

sdemu_shared_t g_shared;
sdemu_t g_eng;
volatile uint32_t g_bus_late;   /* (the byte path's counter: always 0 here; bus_report() has the DMA path's) */

#define BUS_PIO pio0
#define SM_RX 0u
#define SM_GUARD 1u
#define RING_BITS 13u                                  /* 2^13 bytes = 2048 words: ~6 blocks of slack */
#define RING_WORDS (1u << (RING_BITS - 2))

static_assert(PIN_LCD_CS == CS_GPIO && PIN_SCK == SCK_GPIO, "pins.h vs spi_target.pio");

static uint g_entry;
static uint g_rx_ch = ~0u, g_tx_ch = ~0u;
static uint32_t g_ring[RING_WORDS] __attribute__((aligned(RING_WORDS * 4)));   /* ring wrap needs the alignment */
static dmabus_t g_dmabus;

/* RX channel: endless. The write address (which wraps in the ring) gives the position within it; core 1 extends it
 * to a running count. (Core 1 looks at least once a ring, ~2000 bytes, so the difference is never ambiguous.) */
static uint32_t g_head;
static uint32_t __not_in_flash_func(rx_head)(void *c)
{
    (void)c;
    uint32_t pos = ((uint32_t)dma_channel_hw_addr(g_rx_ch)->write_addr - (uint32_t)g_ring) >> 2;
    g_head += (pos - g_head) & (RING_WORDS - 1u);
    return g_head;
}

static void __not_in_flash_func(tx_push)(void *c, uint8_t b)
{
    (void)c;
    BUS_PIO->txf[SM_RX] = (uint32_t)b << 24;        /* the FIFO is empty or nearly: the data response goes alone */
}

static bool __not_in_flash_func(tx_busy)(void *c)
{
    (void)c;
    return dma_channel_is_busy(g_tx_ch);
}

static void __not_in_flash_func(tx_stream)(void *c, unsigned n)
{
    (void)c;
    dma_channel_hw_t *ch = dma_channel_hw_addr(g_tx_ch);
    ch->read_addr = (uintptr_t)g_dmabus.txw;
    ch->al1_transfer_count_trig = n;
}

static void __not_in_flash_func(tx_cut)(void *c)
{
    (void)c;
    dma_channel_abort(g_tx_ch);
}

static void __not_in_flash_func(set_idle)(void *c, uint8_t idle)
{
    (void)c;
    BUS_PIO->sm[SM_RX].instr = idle ? pio_encode_mov_not(pio_x, pio_null) : pio_encode_mov(pio_x, pio_null);
}

void bus_init(void)
{
    PIO p = BUS_PIO;
    uint off_rx = pio_add_program(p, &sd_spi_target_program);
    uint off_guard = pio_add_program(p, &sd_spi_guard_program);
    g_entry = off_rx + sd_spi_target_offset_entry;

    for (uint pin = PIN_LCD_CS; pin <= PIN_MOSI; pin++) {
        gpio_init(pin);
        gpio_set_dir(pin, false);
        gpio_disable_pulls(pin);
        pio_gpio_init(p, pin);
    }
    p->input_sync_bypass |= (1u << PIN_LCD_CS) | (1u << PIN_SCK) | (1u << PIN_MOSI);
    pio_gpio_init(p, PIN_MISO);
    gpio_set_slew_rate(PIN_MISO, GPIO_SLEW_RATE_FAST);
    gpio_set_drive_strength(PIN_MISO, GPIO_DRIVE_STRENGTH_8MA);

    pio_sm_config c = sd_spi_target_program_get_default_config(off_rx);
    sm_config_set_out_pins(&c, PIN_MISO, 1);
    sm_config_set_in_pins(&c, PIN_MOSI);
    sm_config_set_out_shift(&c, false, false, 8);    /* left; PULL IFEMPTY at 8 bits (spi_target.pio) */
    sm_config_set_in_shift(&c, false, false, 8);     /* left; PUSH IFFULL at 8 bits */
    sm_config_set_jmp_pin(&c, PIN_LCD_CS);
    sm_config_set_mov_status(&c, STATUS_TX_LESSTHAN, 1);
    sm_config_set_clkdiv(&c, 1.0f);
    pio_sm_init(p, SM_RX, g_entry, &c);
    pio_sm_set_pins_with_mask(p, SM_RX, 1u << PIN_MISO, 1u << PIN_MISO);
    pio_sm_exec(p, SM_RX, pio_encode_mov_not(pio_x, pio_null));

    pio_sm_config g = sd_spi_guard_program_get_default_config(off_guard);
    sm_config_set_set_pins(&g, PIN_MISO, 1);
    sm_config_set_clkdiv(&g, 1.0f);
    pio_sm_init(p, SM_GUARD, off_guard, &g);
    pio_sm_set_consecutive_pindirs(p, SM_GUARD, PIN_MISO, 1, false);

    /* DMA: claim two channels (carlk3's SDIO driver claims its own, and uses DMA_IRQ_1: neither is touched here, no
     * IRQ is used at all) */
    g_rx_ch = (uint)dma_claim_unused_channel(true);
    g_tx_ch = (uint)dma_claim_unused_channel(true);

    dma_channel_config rc = dma_channel_get_default_config(g_rx_ch);
    channel_config_set_transfer_data_size(&rc, DMA_SIZE_32);
    channel_config_set_read_increment(&rc, false);
    channel_config_set_write_increment(&rc, true);
    channel_config_set_ring(&rc, true, RING_BITS);
    channel_config_set_dreq(&rc, pio_get_dreq(p, SM_RX, false));
    channel_config_set_high_priority(&rc, true);
    dma_channel_configure(g_rx_ch, &rc, g_ring, &p->rxf[SM_RX], 0, false);
    /* endless: TRANS_COUNT mode 0xF with a count of 1 (RP2350) */
    dma_channel_hw_addr(g_rx_ch)->transfer_count = (0xFu << 28) | 1u;
    dma_channel_start(g_rx_ch);

    dma_channel_config tc = dma_channel_get_default_config(g_tx_ch);
    channel_config_set_transfer_data_size(&tc, DMA_SIZE_32);
    channel_config_set_read_increment(&tc, true);
    channel_config_set_write_increment(&tc, false);
    channel_config_set_dreq(&tc, pio_get_dreq(p, SM_RX, true));
    channel_config_set_high_priority(&tc, true);
    dma_channel_configure(g_tx_ch, &tc, &p->txf[SM_RX], g_dmabus.txw, 0, false);

    const dmabus_hal_t hal = {0, rx_head, tx_push, tx_stream, tx_busy, tx_cut, set_idle};   /* (copied into RAM) */
    dmabus_init(&g_dmabus, &g_eng, &hal, g_ring, RING_WORDS);
    g_dmabus.head_reg = &dma_channel_hw_addr(g_rx_ch)->write_addr;   /* the quick look: no call */
    g_dmabus.txf = &p->txf[SM_RX];                                   /* the data response: no call */
    g_dmabus.txf_full = &p->fstat;                                   /* (counted when full: dmabus stats) */
    g_dmabus.xreg = &p->sm[SM_RX].instr;                             /* the idle byte: no call */
    g_dmabus.x_ff = pio_encode_mov_not(pio_x, pio_null);
    g_dmabus.x_00 = pio_encode_mov(pio_x, pio_null);
    g_dmabus.txf_full_bit = 1u << (PIO_FSTAT_TXFULL_LSB + SM_RX);
    pio_sm_set_enabled(p, SM_GUARD, true);
    pio_sm_set_enabled(p, SM_RX, true);
}

void bus_report(void)
{
    const dmabus_stats_t *s = &g_dmabus.stats;
    printf("bus (DMA): overruns %lu, lag max %lu of %u words, data responses late %lu, TX FIFO full %lu\n",
           (unsigned long)s->overruns, (unsigned long)s->lag_max, RING_WORDS, (unsigned long)s->crc_late,
           (unsigned long)s->tx_full);
}

void __not_in_flash_func(bus_core1_main)(void)
{
    (void)save_and_disable_interrupts();             /* nothing may delay the loop: no interrupts on this core */
    for (;;)
        dmabus_poll(&g_dmabus);
}
