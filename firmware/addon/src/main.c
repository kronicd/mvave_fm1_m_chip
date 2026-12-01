/* The SD + mic addon's RP2354 firmware.
 *
 * Core 1 (bus.c): the FM-1's SD bus, byte by byte, as an SD card in SPI mode (sdemu.c).
 * Core 0 (here): the real card over 4-bit SD (card.c, carlk3's driver), the requests core 1 posts (backend.c), the
 *                mic (mic.c), CMD56 (vendor.c), the LED and a debug console on UART0 (GPIO0 / GPIO1, 115200).
 */
#include <stdio.h>

#include "../../common/fmx_proto.h"
#include "backend.h"
#include "bus.h"
#include "card.h"
#include "hardware/clocks.h"
#include "hardware/gpio.h"
#include "mic.h"
#include "pico/multicore.h"
#include "pico/stdlib.h"
#include "pins.h"
#include "sd_crc.h"
#include "vendor.h"

static unsigned led_mode = 2;                /* FMX_CMD_LED: 0 off, 1 on, 2 activity */

void board_led_mode(unsigned mode) { led_mode = mode; }

static void led_task(void)
{
    static uint32_t last_cmds;
    static absolute_time_t off_at;
    if (led_mode != 2) {
        gpio_put(PIN_LED, led_mode == 1);
        return;
    }
    if (g_shared.stat_cmds != last_cmds) {   /* card activity: on for 30 ms */
        last_cmds = g_shared.stat_cmds;
        off_at = make_timeout_time_ms(30);
    }
    bool ready = g_shared.card == CARD_READY;
    bool busy = absolute_time_diff_us(get_absolute_time(), off_at) > 0;
    /* ready and idle: dim heartbeat; activity: on; no card: off */
    bool beat = (to_ms_since_boot(get_absolute_time()) % 2000u) < 40u;
    gpio_put(PIN_LED, busy || (ready && beat));
}

static void console_task(void)
{
    int c = getchar_timeout_us(0);
    if (c == PICO_ERROR_TIMEOUT)
        return;
    if (c == 's') {
        printf("card %d, %lu sectors; cmds %lu, crc errors %lu, write errors %lu; mic %s, level %lu, dropped %lu\n",
               g_shared.card, (unsigned long)g_shared.sectors, (unsigned long)g_shared.stat_cmds,
               (unsigned long)g_shared.stat_crc_errors, (unsigned long)g_shared.write_errors,
               mic_running() ? "on" : "off", (unsigned long)mic_level(), (unsigned long)mic_dropped());
        bus_report();
    } else if (c == 'm') {
        if (mic_running())
            mic_stop();
        else
            mic_start(0);
        printf("mic %s\n", mic_running() ? "on" : "off");
    } else if (c == 'a') {                   /* a few samples, to see the mic is alive */
        int16_t s[16];
        uint32_t seq;
        bool over;
        unsigned n = mic_take(s, 16, &seq, &over);
        printf("seq %lu:", (unsigned long)seq);
        for (unsigned i = 0; i < n; i++)
            printf(" %d", s[i]);
        printf("\n");
    } else {
        printf("s: status, m: mic on/off, a: some samples\n");
    }
}

int main(void)
{
    /* The RP2354 runs at its default 150 MHz: spi_target.pio's timing and the mic's exact 44117.647 Hz assume it.
     *
     * The bus first, before anything else: the FM-1 and the addon power up together (J12 pin 7), and the FM-1's
     * drivers give up after a few CMD0s with no answer (m-bootloader: 20, in well under a millisecond). From the moment
     * core 1 runs, the card answers as "still starting" (CARD_INIT: R1 idle, ACMD41 not done), which every driver
     * waits through for about 1 s. card_task() then makes it CARD_READY, or CARD_ABSENT if the socket is empty. */
    sd_crc_init();
    sdemu_init(&g_eng, &g_shared);
    g_shared.card = CARD_INIT;
    bus_init();
    multicore_launch_core1(bus_core1_main);

    stdio_init_all();
    gpio_init(PIN_LED);
    gpio_set_dir(PIN_LED, true);
    card_init();
    mic_init();
    printf("\nFMX addon %d.%d, sys %lu MHz\n", FW_MAJOR, FW_MINOR, (unsigned long)(clock_get_hz(clk_sys) / 1000000u));

    for (;;) {
        card_task(&g_shared);
        backend_service(&g_shared, &g_card_bd);
        mic_poll();
        led_task();
        console_task();
    }
}
