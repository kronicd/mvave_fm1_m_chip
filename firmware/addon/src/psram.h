/* U11, the 8 MB APS6404L QSPI PSRAM, on the RP2354's QMI as memory window 1 (chip select 1 = GPIO8, GPIO_FUNC_XIP_CS1).
 * Board build only: a Pico 2 has no PSRAM (PICO_BOARD pico2: this file's functions are the stubs at the bottom of
 * psram.c: size 0). Core 0 or core 1: after psram_init the window is ordinary memory.
 *
 * Mapped at PSRAM_BASE (0x11000000, through the XIP cache) and PSRAM_BASE_UNCACHED (0x15000000, no cache, the same
 * bytes): use the cached one for buffers, and psram_cache_clean() before anything but the CPU (nothing, today) reads
 * what was written. psram_init is called once, from main(), before core 1 starts (it takes the QMI into direct mode
 * for a few tens of us, during which flash code can't run: it runs from RAM with interrupts off).
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PSRAM_BASE 0x11000000u
#define PSRAM_BASE_UNCACHED 0x15000000u
#define PSRAM_BYTES (8u * 1024u * 1024u)

/* ID read (9Fh): the 8 bits after the 3 address bytes are the manufacturer, then the known good die */
#define PSRAM_MF_ID 0x0Du
#define PSRAM_KGD 0x5Du

/* The clock: at most this (the datasheet's 109 MHz at 3.3 V; the QMI never crosses the 1 KiB page: PAGEBREAK). At 150 MHz that
 * is divisor 2: 75 MHz, which is also under the 84 MHz of a linear burst across a page, so it has a margin either way. */
#define PSRAM_MAX_HZ 109000000u
#define PSRAM_TCEM_NS 8000u            /* CE# low at most (85 C and below; 4 us above) */
#define PSRAM_TCPH_NS 18u              /* CE# high between bursts at least */

typedef struct {
    uint32_t divisor;                  /* QMI M1 TIMING.CLKDIV: the PSRAM clock = sys / divisor */
    uint32_t hz;                       /* what that is */
    uint32_t rxdelay;                  /* TIMING.RXDELAY, in half sys clocks */
    uint32_t max_select;               /* TIMING.MAX_SELECT, units of 64 sys clocks: CE# low <= tCEM */
    uint32_t min_deselect;             /* TIMING.MIN_DESELECT, sys clocks (on top of the divisor's half cycle): >= tCPH */
} psram_timing_t;

psram_timing_t psram_timing(uint32_t sys_hz);      /* pure: the numbers for a system clock */

bool psram_init(void);                 /* find the chip (reset, ID) and map it: true if there is one */
uint32_t psram_size(void);             /* 0 if psram_init found nothing (or never ran) */
void psram_clock_changed(void);        /* clk_sys changed: retime the window (the datasheet's limits at the new clock) */
uint32_t psram_hz(void);               /* the PSRAM's clock now, 0 if absent */
void psram_cache_clean(void);          /* write the XIP cache's dirty lines out to the chip */

/* a bump arena over the window, for buffers (samples): not thread safe, never freed singly */
void *psram_alloc(size_t bytes, size_t align);     /* 0 if it doesn't fit (or no PSRAM) */
void psram_reset(void);                            /* everything allocated is forgotten */
size_t psram_used(void);
size_t psram_available(void);
void psram_trim(size_t used);                      /* the arena back to a psram_used() taken earlier (the last allocations are freed) */
/* handles for the FM-1 (FMX_FS_*): an offset in the window. psram_at: its address, 0 if beyond the chip; psram_off: the other way */
void *psram_at(uint32_t off);
uint32_t psram_off(const void *p);

/* The self-test, in slices (the main loop keeps polling the bus between them). Writes and reads back the whole window:
 * address-derived words through the uncached alias, the complement through the cached one (then cache clean, and
 * checked through the uncached alias, which catches a cache that isn't written back), and bytes at odd offsets. */
typedef struct {
    uint8_t phase;
    uint32_t pos;                      /* bytes done in this phase */
    uint32_t errors;
    uint32_t first_bad;                /* offset of the first error */
    uint32_t expect, got;              /* ... what it should have read, what it did */
    uint64_t t_us;                     /* time spent in steps (the board's clock; 0 on the host) */
    bool done;
} psram_test_t;

/* The QMI direct mode's clock divider for the probe at this system clock (at most 15 MHz: the ID read's CE# within
 * the APS6404L's tCEM) */
uint32_t psram_direct_clkdiv(uint32_t sys_hz);
bool psram_test_begin(psram_test_t *t);       /* false: no PSRAM, or the arena is in use. While it runs the test holds
                                               * the whole arena (psram_used() == psram_size()); done, it's empty */
bool psram_test_step(psram_test_t *t, uint32_t budget_bytes);  /* true once done */
