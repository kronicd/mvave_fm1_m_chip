/* The addon's RP2354 firmware, switching design (hardware/sd-mic-board/DESIGN.md).
 *
 * By default the board is an m-card: both switches on the FM-1's side, the card and the LCD the FM-1's own, and this
 * firmware only listens on the LCD's select (lcd_bus.c). FM-1 firmware that knocks (fmx_proto.h) can then read the
 * mic, take the display or the card, and set the LED.
 *
 * Debug console: on USB (CDC serial, through the tab's cable: works while the board is in the FM-1 and running) and on
 * UART0 (GPIO0 / GPIO1, TP16 / TP17, 115200). 'h' lists the commands. Its output goes through a ring that the main
 * loop empties as fast as the UART takes it (USB: whatever fits, the rest dropped), so it can never hold up the bus:
 * a message that doesn't fit is dropped whole.
 *
 * The watchdog (WATCHDOG_MS) resets the chip if the main loop stops: the switches' pull-downs then put the board back
 * on the FM-1's side (m-card). FMX_CONSOLE_SWITCHES (off) adds 'd' / 'c': switches flipped by hand, with no knock.
 */
#include <stdarg.h>
#include <stdio.h>

#include "hardware/clocks.h"
#include "hardware/gpio.h"
#include "hardware/uart.h"
#include "hardware/watchdog.h"
#include "lcd_bus.h"
#include "mic.h"
#include "panel.h"
#include "pico/stdlib.h"
#include "pins.h"

#define WATCHDOG_MS 500u                   /* panel_fill (~35 ms) is the longest the loop is away */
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

/* the UART takes what its FIFO has room for (32 bytes, then it drains at 115200); USB gets the same bytes, and drops
 * them when its host isn't reading (PICO_STDIO_USB_STDOUT_TIMEOUT_US is 0) */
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
        stdio_put_string(out, (int)n, false, false);
}

static int con_getc(void)
{
    if (uart_is_readable(CON_UART))
        return (int)uart_get_hw(CON_UART)->dr & 0xFF;
    return getchar_timeout_us(0);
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
    mic_poll();
    return mic_take(d, max, seq, over);
}
static void h_led(void *c, unsigned m) { (void)c; led_mode = m; }
static bool h_card_in(void *c) { (void)c; return card_in(); }
static bool h_bus_idle(void *c) { (void)c; return lcd_bus_idle(); }

static const lp_hw_t hw = {h_panel_byte, h_panel_end, h_panel_fill, h_set_display, h_set_card, h_mic_start,
                           h_mic_stop, h_mic_running, h_mic_take, h_led, h_card_in, h_bus_idle, 0};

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
    con_printf("  bus: %lu bytes, %lu deselects, %lu ignored in reads, ring overruns %lu, late replies %lu\n",
               (unsigned long)p->st.bytes, (unsigned long)p->st.deselects, (unsigned long)p->st.ignored,
               (unsigned long)lcd_bus_ring_overruns(), (unsigned long)lcd_bus_late_replies());
    con_printf("  lease: %lu replies timed out, %lu leases lapsed, %lu console messages dropped\n",
               (unsigned long)p->st.reply_timeouts, (unsigned long)p->st.lease_expiries, (unsigned long)con_dropped);
    con_printf("  fmx: %lu knocks, %lu ops, %lu replies, %lu cut short; %lu bytes passed to the panel (%lu sent)\n",
           (unsigned long)p->st.knocks, (unsigned long)p->st.ops, (unsigned long)p->st.replies,
           (unsigned long)p->st.bad_args, (unsigned long)p->st.forwarded, (unsigned long)panel_bytes());
    con_printf("  mic: %s, %lu waiting, %lu dropped\n", mic_running() ? "on" : "off", (unsigned long)mic_level(),
           (unsigned long)mic_dropped());
}

static void console_task(void)
{
    int c = con_getc();
    if (c == PICO_ERROR_TIMEOUT)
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
        if (mic_running())
            mic_stop();
        else
            mic_start(0);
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
    case 'c':
        p->card = p->sw_card = !p->card;
        sw_set_card(p->card);
        con_printf("card -> %s\n", p->card ? "RP2354" : "FM-1");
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
    case 'r':                              /* back to m-card mode */
        lp_release(p);                     /* the knock forgotten, the switches back at the next gap */
        con_printf("m-card mode\n");
        break;
    case 'h':
    default:
        con_printf("s status, t trace, m mic on/off, a samples, f test fill, r m-card mode"
#ifdef FMX_CONSOLE_SWITCHES
                   ", d display switch, c card switch"
#endif
                   "\n");
        break;
    }
}

int main(void)
{
    /* The switches first: the select lines' pull-downs already hold both on the FM-1's side, and this keeps them
     * there (m-card mode) from the first instruction. The mic's exact 44117.647 Hz assumes the default 150 MHz. */
    lcd_bus_init(&hw);
    stdio_init_all();                      /* USB CDC (UART0 is the console's own: con_pump) */
    uart_init(CON_UART, 115200);
    gpio_set_function(PIN_UART_TX, GPIO_FUNC_UART);
    gpio_set_function(PIN_UART_RX, GPIO_FUNC_UART);
    gpio_init(PIN_LED);
    gpio_set_dir(PIN_LED, true);
    gpio_init(PIN_CARD_DET);
    gpio_set_dir(PIN_CARD_DET, false);     /* R26 is its pull-up */
    panel_init();
    mic_init();
    con_printf("\nFMX addon 2.0 (switching): m-card mode, listening%s. 'h' for the console's commands\n",
               watchdog_caused_reboot() ? " (after a watchdog reset)" : "");
    watchdog_enable(WATCHDOG_MS, true);    /* a hung loop resets the chip: the selects' pull-downs mean m-card */

    for (;;) {
        watchdog_update();
        lcd_bus_poll();
        mic_poll();
        led_task();
        console_task();
        con_pump();
        lcd_bus_poll();
    }
}
