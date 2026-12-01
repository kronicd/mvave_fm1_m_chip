/* Core 1: one received byte in, sdemu_step(), one byte queued out, with nothing else on this core. See sdemu.h for the
 * timing contract and spi_target.pio for the wire. */
#include "bus.h"

#include <stdio.h>

#include "hardware/gpio.h"
#include "hardware/pio.h"
#include "hardware/structs/sio.h"
#include "hardware/sync.h"
#include "pins.h"
#include "spi_target.pio.h"

sdemu_shared_t g_shared;
sdemu_t g_eng;
volatile uint32_t g_bus_late;

#define BUS_PIO pio0
#define SM_RX 0u
#define SM_GUARD 1u

static uint g_entry;   /* the offset of sd_spi_target's entry point */

static_assert(PIN_LCD_CS == CS_GPIO && PIN_SCK == SCK_GPIO, "pins.h vs spi_target.pio");

/* The idle byte (what goes out when nothing is queued) in the shifter's X. A forced instruction: safe while the state
 * machine runs or waits, it doesn't touch the program counter. spi_target.pio realigns itself on CS, so this is all
 * core 1 does at a deselect (with sdemu_deselect). */
static void __not_in_flash_func(set_idle)(uint8_t idle)
{
    /* replies queued for the old selection after the PIO drained its TX FIFO: drop them (a forced pull each) */
    while (!(BUS_PIO->fstat & (1u << (PIO_FSTAT_TXEMPTY_LSB + SM_RX))))
        pio_sm_exec(BUS_PIO, SM_RX, pio_encode_pull(false, false));
    pio_sm_exec(BUS_PIO, SM_RX, idle ? pio_encode_mov_not(pio_x, pio_null) : pio_encode_mov(pio_x, pio_null));
}

void bus_init(void)
{
    PIO p = BUS_PIO;
    uint off_rx = pio_add_program(p, &sd_spi_target_program);
    uint off_guard = pio_add_program(p, &sd_spi_guard_program);
    g_entry = off_rx + sd_spi_target_offset_entry;

    /* inputs: CS, SCK, MOSI (the FM-1 drives them; keep pulls off so the LCD's lines aren't loaded) */
    for (uint pin = PIN_LCD_CS; pin <= PIN_MOSI; pin++) {
        gpio_init(pin);
        gpio_set_dir(pin, false);
        gpio_disable_pulls(pin);
        pio_gpio_init(p, pin);    /* (inputs are read by PIO whatever the function; this keeps the pad set up) */
    }
    p->input_sync_bypass |= (1u << PIN_LCD_CS) | (1u << PIN_SCK) | (1u << PIN_MOSI);

    /* MISO: PIO-driven; R2 on the board pulls it up while floating */
    pio_gpio_init(p, PIN_MISO);
    gpio_set_slew_rate(PIN_MISO, GPIO_SLEW_RATE_FAST);
    gpio_set_drive_strength(PIN_MISO, GPIO_DRIVE_STRENGTH_8MA);

    pio_sm_config c = sd_spi_target_program_get_default_config(off_rx);
    sm_config_set_out_pins(&c, PIN_MISO, 1);
    sm_config_set_in_pins(&c, PIN_MOSI);
    sm_config_set_out_shift(&c, false, false, 8);    /* left, no autopull; PULL IFEMPTY at 8 bits */
    sm_config_set_in_shift(&c, false, false, 8);     /* left, no autopush; PUSH IFFULL at 8 bits */
    sm_config_set_jmp_pin(&c, PIN_LCD_CS);
    sm_config_set_mov_status(&c, STATUS_TX_LESSTHAN, 1);   /* STATUS: all ones when the TX FIFO is empty */
    sm_config_set_clkdiv(&c, 1.0f);
    pio_sm_init(p, SM_RX, g_entry, &c);
    pio_sm_set_pins_with_mask(p, SM_RX, 1u << PIN_MISO, 1u << PIN_MISO);   /* idle level high */
    pio_sm_exec(p, SM_RX, pio_encode_mov_not(pio_x, pio_null));            /* X = idle byte 0xFF */

    pio_sm_config g = sd_spi_guard_program_get_default_config(off_guard);
    sm_config_set_set_pins(&g, PIN_MISO, 1);
    sm_config_set_clkdiv(&g, 1.0f);
    pio_sm_init(p, SM_GUARD, off_guard, &g);
    pio_sm_set_consecutive_pindirs(p, SM_GUARD, PIN_MISO, 1, false);      /* floating until the card is selected */

    pio_sm_set_enabled(p, SM_GUARD, true);
    pio_sm_set_enabled(p, SM_RX, true);
}

void __not_in_flash_func(bus_core1_main)(void)
{
    (void)save_and_disable_interrupts();             /* nothing may delay a byte: no interrupts on this core, ever */
    PIO p = BUS_PIO;
    io_ro_32 *rxf = &p->rxf[SM_RX];
    io_wo_32 *txf = &p->txf[SM_RX];
    const uint32_t rx_empty = 1u << (PIO_FSTAT_RXEMPTY_LSB + SM_RX);

    for (;;) {
        if (!(p->fstat & rx_empty)) {
            uint32_t w = *rxf;
            if (w > 0xFFu) {                         /* the marker: the LCD took the bus (spi_target.pio realigned) */
                sdemu_deselect(&g_eng);
                set_idle(sdemu_idle_byte(&g_eng));
                continue;
            }
            uint8_t out = sdemu_step(&g_eng, (uint8_t)w);
            /* The reply is for byte k + 2, and lands there only if byte k + 1 is still on the wire. If it's already
             * in (we were late), its slot has gone (it goes out as X): queuing the reply now would shift every later
             * byte by one, for good. So hand it back: the engine sends it in the next slot, one byte late, which
             * the host's polling (R1, data tokens, busy) takes in its stride. */
            if (p->fstat & rx_empty) {
                *txf = (uint32_t)out << 24;
            } else {
                g_bus_late++;
                sdemu_unsend(&g_eng, out);
            }
        }
    }
}

void bus_report(void)
{
    printf("bus (per byte): late %lu\n", (unsigned long)g_bus_late);
}
