/* The addon's RP2354 firmware, switching design (hardware/sd-mic-board/DESIGN.md).
 *
 * By default the board is an m-card: both switches on the FM-1's side, the card and the LCD the FM-1's own, and this
 * firmware only listens on the LCD's select (lcd_bus.c). FM-1 firmware that knocks (fmx_proto.h) can then read the
 * mic, take the display or the card, and set the LED.
 *
 * Debug console: on USB (CDC serial, through the tab's cable: works while the board is in the FM-1 and running) and on
 * UART0 (GPIO0 / GPIO1, TP16 / TP17, 115200). 'h' lists the commands. Its output goes through a ring that the main
 * loop empties as fast as the UART takes it (USB: into usb_dev.c's ring, whatever fits, the rest dropped), so it can
 * never hold up the bus: a message that doesn't fit is dropped whole.
 *
 * Core 1 runs the storage side (storage.c, sd_board.c: the card when the FM-1 hands it over, FatFs) and TinyUSB
 * (usb_dev.c: the console's USB port and the card as a USB drive), so a card's busy, a slow init or a USB transfer
 * never holds up the bus poll here. Core 0 only posts requests to it and reads what it published. The PSRAM (psram.c)
 * is set up before core 1 starts.
 *
 * The watchdog (WATCHDOG_MS) resets the chip if the main loop stops, or if core 1 has been silent for STO_STALL_MS:
 * the switches' pull-downs then put the board back on the FM-1's side (m-card). FMX_CONSOLE_SWITCHES (off) adds 'd' / 'c': switches flipped by hand, with no knock.
 */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "hardware/clocks.h"
#include "hardware/gpio.h"
#include "hardware/uart.h"
#include "hardware/watchdog.h"
#include "lcd_bus.h"
#include "mic.h"
#include "panel.h"
#include "pico/multicore.h"
#include "pico/stdlib.h"
#include "pins.h"
#include "psram.h"
#include "sd_board.h"
#include "storage.h"
#include "usb_dev.h"

#define WATCHDOG_MS 500u                   /* a fill goes out in slices between bus polls; finishing one in one go
                                            * (~35 ms, the FM-1 drawing over it) is the longest the loop is away */
#define PSRAM_TEST_SLICE 256u              /* bytes of the PSRAM self-test per pass of the loop: ~23 us, from the ~1.5 ms
                                            * estimated for 16 KiB (not measured), well under the FM-1's 50 us read
                                            * delay, so a reply is still armed in time. Measure it on the board */
#define CON_UART uart0
#define CON_RING 2048u

static unsigned led_mode = 2;              /* FMX_OP_LED: 0 off, 1 on, 2 the default blink */
static bool trace;                         /* 't': report protocol events as they happen */

static bool card_in(void)
{
    return gpio_get(PIN_CARD_DET) == CARD_DET_PRESENT_LEVEL;
}

/* ---- the console's output: never blocks ------------------------------------------------------------------------ */
static char con_buf[CON_RING];
static uint32_t con_w, con_r, con_dropped;

static void con_printf(const char *fmt, ...)
{
    char tmp[256];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    if (n <= 0)
        return;
    if ((unsigned)n >= sizeof tmp)
        n = (int)sizeof tmp - 1;
    if (CON_RING - (con_w - con_r) < (unsigned)n) {
        con_dropped++;
        return;
    }
    for (int i = 0; i < n; i++)
        con_buf[con_w++ % CON_RING] = tmp[i];
}

/* the UART takes what its FIFO has room for (32 bytes, then it drains at 115200); USB gets the same bytes (usb_dev.c's
 * ring: core 1 sends them, and drops them when no host has the port open) */
static void con_pump(void)
{
    char out[32];
    unsigned n = 0;
    while (con_r != con_w && n < sizeof out && uart_is_writable(CON_UART)) {
        char ch = con_buf[con_r++ % CON_RING];
        uart_get_hw(CON_UART)->dr = (uint8_t)ch;
        out[n++] = ch;
    }
    if (n)
        (void)usb_con_write(out, n);
}

static int con_getc(void)
{
    if (uart_is_readable(CON_UART))
        return (int)uart_get_hw(CON_UART)->dr & 0xFF;
    return usb_con_getc();
}

/* ---- the hardware behind lcdproto.c ---------------------------------------------------------------------------- */
static void h_panel_byte(void *c, bool dc, uint8_t b) { (void)c; panel_byte(dc, b); }
static void h_panel_end(void *c) { (void)c; panel_end(); }
static void h_panel_fill(void *c, uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1, uint16_t col)
{
    (void)c;
    panel_fill(x0, y0, x1, y1, col);
}
static void h_set_display(void *c, bool rp)
{
    (void)c;
    if (!rp)
        panel_fill_finish();           /* (a fill still in slices: finished while the panel is still ours) */
    sw_set_display(rp);
    if (trace)
        con_printf("[fmx] display -> %s\n", rp ? "RP2354" : "FM-1");
}
static void h_set_card(void *c, bool rp)
{
    (void)c;
    sw_set_card(rp);
    if (trace)
        con_printf("[fmx] card -> %s\n", rp ? "RP2354" : "FM-1");
}
static void h_mic_start(void *c, unsigned g)
{
    (void)c;
    mic_start(g);
    if (trace)
        con_printf("[fmx] mic start, gain %u\n", g);
}
static void h_mic_stop(void *c) { (void)c; mic_stop(); }
static bool h_mic_running(void *c) { (void)c; return mic_running(); }
static unsigned h_mic_take(void *c, int16_t *d, unsigned max, uint32_t *seq, bool *over)
{
    (void)c;
    return mic_take(d, max, seq, over);   /* (what the loop's mic_poll has decoded: none decoded in a reply's time) */
}
static void h_led(void *c, unsigned m) { (void)c; led_mode = m; }
static bool h_card_in(void *c) { (void)c; return card_in(); }
static bool h_panel_busy(void *c) { (void)c; return panel_busy(); }
static bool h_bus_idle(void *c) { (void)c; return lcd_bus_idle(); }
static bool h_card_hold(void *c, bool want)
{
    (void)c;
    bool free = storage_hold(want);    /* (wanted: core 1 attaches; not: it finishes, unmounts, lets go, then true) */
    if (trace && !want && free)
        con_printf("[fmx] card let go: U9 may go back\n");
    return free;
}

static const lp_hw_t hw = {h_panel_byte, h_panel_end, h_panel_fill, h_set_display, h_set_card, h_mic_start,
                           h_mic_stop, h_mic_running, h_mic_take, h_led, h_card_in, h_panel_busy, h_bus_idle, h_card_hold, 0};

/* ---- the LED --------------------------------------------------------------------------------------------------- */
static void led_task(void)
{
    static uint32_t last_ops;
    static absolute_time_t off_at;
    lp_t *p = lcd_bus_proto();
    if (led_mode != 2) {
        gpio_put(PIN_LED, led_mode == 1);
        return;
    }
    if (p->st.ops != last_ops) {           /* protocol activity: on for 30 ms */
        last_ops = p->st.ops;
        off_at = make_timeout_time_ms(30);
    }
    bool busy = absolute_time_diff_us(get_absolute_time(), off_at) > 0;
    /* a heartbeat: one short blink every 2 s in m-card mode, two once the FM-1 has knocked */
    uint32_t t = to_ms_since_boot(get_absolute_time()) % 2000u;
    bool beat = t < 40u || (p->knocked && t >= 200u && t < 240u);
    gpio_put(PIN_LED, busy || beat);
}

/* ---- the debug console (USB and UART) -------------------------------------------------------------------------- */
static void status(void)
{
    lp_t *p = lcd_bus_proto();
    con_printf("FMX addon 2.0 (switching), sys %lu MHz\n", (unsigned long)(clock_get_hz(clk_sys) / 1000000u));
    con_printf("  mode: %s; display %s, card %s (%s)\n", p->knocked ? "knocked (FMX live)" : "m-card (listening)",
           p->display ? "RP2354" : "FM-1", p->card ? "RP2354" : "FM-1", card_in() ? "card in" : "no card");
    con_printf("  bus: %lu bytes, %lu deselects, %lu ignored in reads, ring overruns %lu, late replies %lu, fills dropped %lu\n",
               (unsigned long)p->st.bytes, (unsigned long)p->st.deselects, (unsigned long)p->st.ignored,
               (unsigned long)lcd_bus_ring_overruns(),
               (unsigned long)lcd_bus_late_replies(), (unsigned long)p->st.fill_drops);
    con_printf("  panel: hold overflowed %lu times\n", (unsigned long)panel_hold_overflows());
    con_printf("  lease: %lu replies timed out, %lu leases lapsed, %lu console messages dropped\n",
               (unsigned long)p->st.reply_timeouts, (unsigned long)p->st.lease_expiries, (unsigned long)con_dropped);
    con_printf("  fmx: %lu knocks, %lu ops, %lu replies, %lu cut short; %lu bytes passed to the panel (%lu sent)\n",
           (unsigned long)p->st.knocks, (unsigned long)p->st.ops, (unsigned long)p->st.replies,
           (unsigned long)p->st.bad_args, (unsigned long)p->st.forwarded, (unsigned long)panel_bytes());
    con_printf("  mic: %s, %lu waiting, %lu dropped\n", mic_running() ? "on" : "off", (unsigned long)mic_level(),
           (unsigned long)mic_dropped());
    storage_info_t si;
    storage_get_info(&si);
    static const char *const sto[] = {"the FM-1's", "attaching", "FatFs", "USB drive"};
    con_printf("  card: %s; USB %s, drive %s; PSRAM %lu KiB\n", sto[si.state & 3u], usb_mounted() ? "host" : "none",
               si.msc_up ? "up" : "down", (unsigned long)(psram_size() / 1024u));
}

/* ---- storage and PSRAM on the console -------------------------------------------------------------------------- */
static bool listing;                       /* 'l' asked core 1 for the root directory */
static bool psram_testing;
static psram_test_t ptest;

static void card_info(void)
{
    storage_info_t i;
    storage_get_info(&i);
    static const char *const sto[] = {"the FM-1's (U9 on its side)", "the RP2354's, attaching", "the RP2354's, FatFs",
                                      "the RP2354's, the USB drive"};
    static const char *const fst[] = {"none", "FAT12", "FAT16", "FAT32", "exFAT"};
    con_printf("card: %s; socket %s\n", sto[i.state & 3u], card_in() ? "card in" : "empty");
    if (i.state == STO_ATTACH)
        con_printf("  last attempt: %s\n", sd_err_str((sd_err_t)i.err));
    if (i.type)
        con_printf("  %s, %lu sectors (%lu MiB), CID %.2s %.5s\n", sd_type_str((sd_type_t)i.type),
                   (unsigned long)i.sectors, (unsigned long)(i.sectors / 2048u), (const char *)i.cid + 1,
                   (const char *)i.cid + 3);
    if (i.state == STO_FATFS)
        con_printf("  FatFs: %s (result %d), cluster %lu sectors\n", fst[i.fs_type <= 4 ? i.fs_type : 0], i.fs_err,
                   (unsigned long)i.cluster_sectors);
    con_printf("  USB: host %s, drive %s%s%s; %lu sectors read, %lu written for it\n", i.usb_host ? "there" : "none",
               i.msc_up ? "up" : "down", i.msc_enabled ? "" : " (off: 'u')", i.ejected ? " (ejected)" : "",
               (unsigned long)i.msc_reads, (unsigned long)i.msc_writes);
    con_printf("  sd: %lu blocks read, %lu written, %lu CRC retries, %lu errors, %lu attaches\n",
               (unsigned long)i.n_reads, (unsigned long)i.n_writes, (unsigned long)i.n_crc_retries,
               (unsigned long)i.n_errors, (unsigned long)i.attaches);
}

static void psram_info(void)
{
    if (!psram_size()) {
        con_printf("PSRAM: none found%s\n",
#ifdef RASPBERRYPI_PICO2
                   " (a Pico 2 build has none)"
#else
                   " (no ID 0D/5D on GPIO8's CS1)"
#endif
        );
        return;
    }
    con_printf("PSRAM: %lu KiB at %08lx, %lu MHz; arena %lu used, %lu free\n", (unsigned long)(psram_size() / 1024u),
               (unsigned long)PSRAM_BASE, (unsigned long)(psram_hz() / 1000000u), (unsigned long)psram_used(),
               (unsigned long)psram_available());
    if (psram_testing) {
        con_printf("  self-test running: phase %u\n", ptest.phase);
        return;
    }
    fmx_fs_status_t js;
    storage_job_status(&js);
    if (js.state == FMX_JOB_BUSY || !psram_test_begin(&ptest)) {   /* the self-test writes the whole window: not over */
        con_printf("  self-test skipped: the arena is in use (the FM-1's data, or a job); FMX_FS_RESET first\n");
        return;                            /* what the FM-1 has put there (it holds the arena while it runs) */
    }
    psram_testing = true;
    con_printf("  self-test: the whole window, in slices (the bus keeps going)\n");
}

static void storage_console_task(void)
{
    const char *text;
    if (listing) {
        int r = storage_list_poll(&text);
        if (r) {
            listing = false;
            while (*text) {                /* a line at a time (con_printf takes 255 bytes at most) */
                const char *nl = strchr(text, '\n');
                int n = nl ? (int)(nl - text) : (int)strlen(text);
                con_printf("%.*s\n", n, text);     /* (one that doesn't fit the ring is dropped, as any) */
                text += n + (nl ? 1 : 0);
            }
        }
    }
    if (psram_testing && psram_test_step(&ptest, PSRAM_TEST_SLICE)) {
        psram_testing = false;
        if (ptest.errors)
            con_printf("PSRAM self-test: %lu errors, first at +%06lx (wrote %08lx, read %08lx)\n",
                       (unsigned long)ptest.errors, (unsigned long)ptest.first_bad, (unsigned long)ptest.expect,
                       (unsigned long)ptest.got);
        else
            con_printf("PSRAM self-test: passed (%lu ms)\n", (unsigned long)(ptest.t_us / 1000u));
    }
}

static void console_task(void)
{
    int c = con_getc();
    if (c < 0)
        return;
    lp_t *p = lcd_bus_proto();
    switch (c) {
    case 's':
        status();
        break;
    case 't':
        trace = !trace;
        con_printf("trace %s\n", trace ? "on" : "off");
        break;
    case 'm':
        if (p->rec_mic)                    /* (a recording owns the mic, as for the FM-1's MIC_START / MIC_STOP) */
            con_printf("mic: a recording has it\n");
        else if (mic_running())
            mic_stop();
        else
            mic_start(0);
        if (!p->rec_mic)
            con_printf("mic %s\n", mic_running() ? "on" : "off");
        break;
    case 'a': {                            /* a few samples, to see the mic is alive */
        int16_t s[16];
        uint32_t seq;
        bool over;
        mic_poll();
        unsigned n = mic_take(s, 16, &seq, &over);
        con_printf("seq %lu:", (unsigned long)seq);
        for (unsigned i = 0; i < n; i++)
            con_printf(" %d", s[i]);
        con_printf("\n");
        break;
    }
#ifdef FMX_CONSOLE_SWITCHES
    case 'd':                              /* the display switch, by hand (bring-up: no knock, no gap, no lease) */
        p->display = p->sw_display = !p->display;
        sw_set_display(p->display);
        con_printf("display -> %s\n", p->display ? "RP2354" : "FM-1");
        break;
    case 'c':                              /* (going back waits for storage to let go, as an FMX_OP_CARD 0 does) */
        if (!p->card) {
            p->card = p->sw_card = true;
            sw_set_card(true);
        } else {
            p->card = false;               /* lp_tick flips U9 once storage_hold says the card is free */
        }
        con_printf("card -> %s\n", p->card ? "RP2354" : "FM-1 (once let go)");
        break;
#endif
    case 'f':                              /* a test fill, in display mode */
        if (p->display) {
            panel_fill(0, 0, 239, 239, 0xF800);
            con_printf("filled red\n");
        } else {
            con_printf("not in display mode (FMX_OP_DISPLAY)\n");
        }
        break;
    case 'k':                              /* the card: who has it, what it is */
        card_info();
        break;
    case 'l':                              /* the card's root directory (FatFs, on core 1) */
        if (listing)
            con_printf("still listing\n");
        else if (storage_list_start())
            listing = true;
        else
            con_printf("no filesystem mounted here (the card: 'k')\n");
        break;
    case 'u': {                            /* the USB drive on / off (off: FatFs has the card) */
        storage_info_t i;
        storage_get_info(&i);
        storage_msc_enable(!i.msc_enabled);
        con_printf("USB drive %s\n", i.msc_enabled ? "off" : "on");
        break;
    }
    case 'p':                              /* PSRAM: what there is, and the self-test */
        psram_info();
        break;
    case 'r':                              /* back to m-card mode */
        lp_release(p);                     /* the knock forgotten, the switches back at the next gap */
        con_printf("m-card mode\n");
        break;
    case 'h':
    default:
        con_printf("s status, t trace, m mic on/off, a samples, f test fill, r m-card mode, k card, l list the card, "
                   "u USB drive on/off, p PSRAM + self-test"
#ifdef FMX_CONSOLE_SWITCHES
                   ", d display switch, c card switch"
#endif
                   "\n");
        break;
    }
}

static void core1_main(void)
{
    usb_core1_init();                      /* TinyUSB's interrupt on this core */
    storage_mark_started();
    for (;;) {
        usb_core1_task();
        storage_step();
    }
}

int main(void)
{
    /* The switches first: the select lines' pull-downs already hold both on the FM-1's side, and this keeps them
     * there (m-card mode) from the first instruction. The mic's exact 44117.647 Hz assumes the default 150 MHz. */
    lcd_bus_init(&hw);
    uart_init(CON_UART, 115200);           /* (UART0 is the console's own: con_pump; USB is usb_dev.c's, on core 1) */
    gpio_set_function(PIN_UART_TX, GPIO_FUNC_UART);
    gpio_set_function(PIN_UART_RX, GPIO_FUNC_UART);
    gpio_init(PIN_LED);
    gpio_set_dir(PIN_LED, true);
    gpio_init(PIN_CARD_DET);
    gpio_set_dir(PIN_CARD_DET, false);
    gpio_pull_up(PIN_CARD_DET);            /* R26 (47k) is its pull-up; the pad resets with its PULL-DOWN on (PDE = 1,
                                            * which gpio_init leaves), and that ~50k against R26 put an open switch near
                                            * mid-rail (issue #2). The internal pull-up instead: with R26, or without it
                                            * on a Pico 2 */
    panel_init();
    mic_init();
    bool psram = psram_init();             /* before core 1: it takes the QMI for a moment */
    storage_init(&sd_board_hw);
    multicore_launch_core1(core1_main);
    con_printf("\nFMX addon 2.0 (switching): m-card mode, listening%s; PSRAM %s. 'h' for the console's commands\n",
               watchdog_caused_reboot() ? " (after a watchdog reset)" : "", psram ? "8 MiB" : "none");
    watchdog_enable(WATCHDOG_MS, true);    /* a hung loop resets the chip: the selects' pull-downs mean m-card */

    for (;;) {
        if (!storage_stalled(to_ms_since_boot(get_absolute_time())))
            watchdog_update();             /* (core 1 silent too long: let the watchdog have it) */
        lcd_bus_poll();
        mic_poll();
        led_task();
        console_task();
        storage_console_task();
        lcd_bus_poll();
        con_pump();
        lcd_bus_poll();
        panel_fill_step();                 /* a fill's next slice (~33 us), between the bus's polls */
        lcd_bus_poll();
    }
}
