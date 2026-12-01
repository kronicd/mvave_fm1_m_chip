/* See emu_wire.h. */
#include "emu_wire.h"

#include <stdlib.h>
#include <string.h>

#include "../../src/backend.h"
#include "../../src/cardinfo.h"
#include "../../src/dmabus.h"
#include "../../src/mic.h"
#include "../../src/sd_crc.h"
#include "../../src/sdemu.h"
#include "../../src/vendor.h"

int ew_fails, ew_checks;

static struct {
    sdemu_shared_t sh;
    sdemu_t eng;
    uint8_t *disk;
    uint32_t sectors;
    unsigned bk_every, bk_count;
    bool sel;
    uint8_t x;                  /* the PIO's X: set at each deselect */
    uint8_t pend[2];
    uint64_t bytes;
    uint32_t disk_reads, disk_writes;
    uint32_t init_ms;           /* >0: the real card takes this long to start (CARD_INIT until then) */
    uint32_t boot_ms;           /* EW_BOOT_MS: the RP2354 itself starts this late (core 1 not running: silent) */
    uint64_t damage_at;         /* >0: the wire byte whose host byte gets a bit flipped */
    /* the DMA bus path (EW_DMA=1): the real dmabus.c (core 1's logic) behind a model of the hardware */
    bool dma;
    unsigned svc;               /* core 1 gets to the ring every svc wire bytes (when no deadline needs it sooner) */
    unsigned r1_delay, r1_wait, r1_hold; /* EW_R1_DELAY: core 1 busy dispatching for that many bytes after a command's CRC */
    unsigned stop_delay;        /* EW_STOP_DELAY: core 1 takes that many bytes to see CMD25's stop token (busy late) */
    dmabus_t bus;
    uint32_t ring[8192] __attribute__((aligned(32768)));
    volatile uint32_t wa_reg;   /* the RX channel's WRITE_ADDR (where the next word lands): dmabus reads it directly */
    volatile uint32_t txf_reg;  /* the PIO TX FIFO register: a store is a FIFO entry (take_txf) */
    volatile uint32_t xreg;     /* the PIO's SMx_INSTR: a store sets X, the idle byte (take_txf) */
    uint32_t head;              /* RX ring: entries landed so far */
    bool lcd_marked;            /* the marker for the current deselect is in */
    uint8_t fifo[4];            /* the PIO's TX FIFO */
    unsigned nfifo;
    const uint32_t *wsp;        /* the TX DMA stream (words, a byte in the top of each) */
    unsigned sn;
    uint8_t out_reg, idle;      /* the byte on the wire now; X, the byte for an empty FIFO */
    uint32_t overflows, misuse; /* a TX push into a full FIFO; a stream started while one was running */
    uint32_t stalls;            /* service passes that did something the hardware could not have waited for */
} ew;

uint32_t ew_ms(void) { return (uint32_t)(ew.bytes / EW_BYTES_PER_MS); }
uint64_t ew_bytes(void) { return ew.bytes; }
uint8_t *ew_disk(void) { return ew.disk; }
uint32_t ew_sectors(void) { return ew.sectors; }
static void catch_up(void);   /* (DMA model: an observer sees the counters after core 1 has serviced the ring) */
uint32_t ew_stat_crc_errors(void) { catch_up(); return ew.sh.stat_crc_errors; }
uint32_t ew_stat_cmds(void) { catch_up(); return ew.sh.stat_cmds; }
uint32_t ew_disk_reads(void) { return ew.disk_reads; }
uint32_t ew_disk_writes(void) { return ew.disk_writes; }
uint8_t ew_fw_bcd(void) { return (uint8_t)(FW_MAJOR << 4 | FW_MINOR); }
bool ew_selected(void) { return ew.sel; }

static bool ew_rd(void *c, uint32_t s, uint8_t *b)
{
    (void)c;
    if (s >= ew.sectors)
        return false;
    memcpy(b, ew.disk + (size_t)s * 512, 512);
    ew.disk_reads++;
    return true;
}

static bool ew_wr(void *c, uint32_t s, const uint8_t *b)
{
    (void)c;
    if (s >= ew.sectors)
        return false;
    memcpy(ew.disk + (size_t)s * 512, b, 512);
    ew.disk_writes++;
    return true;
}

static const blockdev_t ew_bd = {ew_rd, ew_wr, 0};

/* the mic and the LED, mocked: a ramp, 10 samples a ms */
static bool ewm_run;
static uint32_t ewm_seq, ewm_t0;
void mic_init(void) {}
void mic_start(unsigned g)
{
    (void)g;
    ewm_run = true;
    ewm_seq = 0;
    ewm_t0 = ew_ms();
}
void mic_stop(void) { ewm_run = false; }
bool mic_running(void) { return ewm_run; }
bool ew_mic_running(void) { return ewm_run; }
void mic_poll(void) {}
uint32_t mic_level(void) { return ewm_run ? (ew_ms() - ewm_t0) * 10u - ewm_seq : 0u; }
unsigned mic_take(int16_t *dst, unsigned max, uint32_t *seq, bool *over)
{
    uint32_t avail = mic_level();
    unsigned n = avail < max ? avail : max;
    *seq = ewm_seq;
    *over = false;
    for (unsigned i = 0; i < n; i++)
        dst[i] = (int16_t)(ewm_seq + i);
    ewm_seq += n;
    return n;
}
uint32_t mic_dropped(void) { return 0; }
void board_led_mode(unsigned m) { (void)m; }

static void tick(void)
{
    if (ew.boot_ms && ew_ms() >= ew.boot_ms) {          /* the RP2354 is up: main() -> card_task() -> CARD_INIT */
        ew.boot_ms = 0;
        if (ew.init_ms)
            ew.init_ms += ew_ms();                         /* (the real card's start-up begins now) */
        else
            ew.init_ms = ew_ms() + 1u;
        ew.sh.card = CARD_INIT;
    }
    if (ew.init_ms && ew.sh.card == CARD_INIT && ew_ms() >= ew.init_ms) {
        cardinfo_fill(&ew.sh, ew.sectors, 0, FW_MAJOR, FW_MINOR);
        ew.sh.card = CARD_READY;
    }
    if (++ew.bk_count >= ew.bk_every) {
        ew.bk_count = 0;
        backend_service(&ew.sh, &ew_bd);
    }
}

/* --- the DMA bus path, modelled ------------------------------------------------------------------------------------
 * dmabus.c (the code core 1 will run) behind the hardware it expects (dmabus.h): an RX ring the PIO's bytes land in
 * (plus a marker at a deselect), a 4-deep TX FIFO the PIO pulls one byte from at each byte boundary (X, the idle byte,
 * when it is empty), and a TX DMA stream that tops the FIFO up. The lockstep is the byte path's: a byte pushed after
 * byte k landed goes out in byte k + 2, because the PIO pulls byte k + 1's before core 1 has seen byte k.
 * Core 1 is modelled as spinning on dmabus_service(), but away: it looks at the ring every ew.svc bytes, or at every
 * byte while dmabus_watching() (a write waits for its block, a CMD18 streams). */
static uint32_t h_head(void *c) { (void)c; return ew.head; }

static void take_txf(void)                       /* a store to the TX FIFO register: a FIFO entry, in order */
{
    if (ew.xreg) {                                   /* (the idle byte, set directly: 1 = 0xFF, 2 = 0x00) */
        ew.idle = ew.xreg == 1u ? 0xFF : 0x00;
        ew.xreg = 0;
    }
    if (ew.txf_reg != 0xFFFFFFFFu) {                 /* (a sentinel: a real word has its low 24 bits clear) */
        if (ew.nfifo >= 4)
            ew.overflows++;
        else
            ew.fifo[ew.nfifo++] = (uint8_t)(ew.txf_reg >> 24);
        ew.txf_reg = 0xFFFFFFFFu;
    }
}

static void stream_fill(void)
{
    take_txf();
    while (ew.sn && ew.nfifo < 4) {
        ew.fifo[ew.nfifo++] = (uint8_t)(*ew.wsp++ >> 24);
        ew.sn--;
    }
}

static void h_push(void *c, uint8_t b)
{
    (void)c;
    if (ew.nfifo >= 4) {
        ew.overflows++;
        return;
    }
    ew.fifo[ew.nfifo++] = b;
}

static void h_stream(void *c, unsigned n)
{
    (void)c;
    if (ew.sn)
        ew.misuse++;
    ew.wsp = ew.bus.txw;
    ew.sn = n;
    stream_fill();
}

static bool h_busy(void *c) { (void)c; return ew.sn != 0; }
static void h_cut(void *c) { (void)c; ew.sn = 0; }                  /* (what is in the FIFO still goes out) */
static void h_idle(void *c, uint8_t v) { (void)c; ew.idle = v; }

static const dmabus_hal_t ew_hal = {0, h_head, h_push, h_stream, h_busy, h_cut, h_idle};

static void dma_service(void)
{
    dmabus_poll(&ew.bus);
    take_txf();
}

static void catch_up(void)
{
    if (ew.dma)
        dma_service();
}

uint8_t ew_xfer(uint8_t tx)
{
    ew.bytes++;
    tick();
    if (!ew.sel) {                                   /* the LCD's turn */
        if (ew.dma && ew.lcd_marked == false && ew.head) {
            ew.ring[ew.head++ & 8191u] = 0x100u;     /* the PIO saw CS low as a bit began: the marker */
            ew.wa_reg = (uint32_t)(uintptr_t)&ew.ring[ew.head & 8191u];
            ew.lcd_marked = true;
            dma_service();                           /* (core 1 sees it at once: its loop is just spinning) */
        }
        return 0xFF;
    }
    if (ew.damage_at && ew.bytes == ew.damage_at) {
        tx ^= 0x10;
        ew.damage_at = 0;
    }
    if (ew.dma) {
        uint8_t out = ew.out_reg;
        ew.ring[ew.head++ & 8191u] = tx;
        ew.wa_reg = (uint32_t)(uintptr_t)&ew.ring[ew.head & 8191u];
        ew.lcd_marked = false;
        ew.out_reg = ew.nfifo ? ew.fifo[0] : ew.idle;        /* the PIO's pull, for the next byte ... */
        if (ew.nfifo) {
            memmove(ew.fifo, ew.fifo + 1, --ew.nfifo);
            stream_fill();
        }
        if (ew.r1_wait) {                            /* (core 1 still dispatching: nothing else happens) */
            ew.r1_wait--;
        } else if (ew.stop_delay && tx == 0xFD && ew.bus.st == 1 /* S_WTOK */) {
            ew.r1_wait = ew.stop_delay;              /* CMD25's stop: core 1 is away, so busy starts this late */
            ew.r1_hold = 1;
        } else if (ew.r1_delay && ew.bus.ncmd == 5 && (tx & 0x01u)) {
            ew.r1_wait = ew.r1_delay;                /* the command's CRC byte: dispatch starts, and takes this long */
            ew.r1_hold = 1;
        } else if (ew.bytes % ew.svc == 0 || dmabus_watching(&ew.bus)) {   /* ... and then core 1 looks */
            dma_service();
        }
        if (ew.r1_hold && !ew.r1_wait) {             /* dispatch done: the reply is queued now */
            ew.r1_hold = 0;
            dma_service();
        }
        return out;
    }
    uint8_t rx = ew.pend[0];
    ew.pend[0] = ew.pend[1];
    ew.pend[1] = sdemu_step(&ew.eng, tx);
    return rx;
}

void ew_select(bool on)
{
    if (on == ew.sel)
        return;
    ew.sel = on;
    if (on) {
        ew.pend[0] = ew.pend[1] = ew.x;
        if (ew.dma && ew.lcd_marked) {               /* the PIO realigned: its TX FIFO dropped, X for the first bytes */
            ew.nfifo = 0;
            ew.out_reg = ew.idle;
        }
    } else if (!ew.dma) {                            /* bus.c: deselect, then restart with X = the idle byte */
        sdemu_deselect(&ew.eng);
        ew.x = sdemu_idle_byte(&ew.eng);
    }
}

void ew_wait_ms(uint32_t ms)
{
    bool was = ew.sel;
    ew_select(false);
    for (uint64_t n = (uint64_t)ms * EW_BYTES_PER_MS; n; n--)
        ew_xfer(0x00);
    ew_select(was);
}

void ew_fill(uint32_t seed)
{
    for (size_t i = 0; i < (size_t)ew.sectors * 512; i++) {
        seed = seed * 1103515245u + 12345u;
        ew.disk[i] = (uint8_t)(seed >> 16);
    }
}

void ew_damage_tx(uint64_t after) { ew.damage_at = ew.bytes + after; }

void ew_card_out(void) { ew.sh.card = CARD_ABSENT; }

void ew_card_in(void)
{
    cardinfo_fill(&ew.sh, ew.sectors, 0, FW_MAJOR, FW_MINOR);
    ew.sh.card = CARD_READY;
}

void ew_reset(uint32_t sectors, unsigned bk_every, uint32_t init_ms)
{
    static bool crc_ready;
    if (!crc_ready) {
        sd_crc_init();
        crc_ready = true;
    }
    free(ew.disk);
    memset(&ew, 0, sizeof ew);
    ew.disk = calloc(sectors, 512);
    ew.sectors = sectors;
    ew.bk_every = bk_every ? bk_every : 1u;
    ew.x = 0xFF;
    ew.init_ms = init_ms;
    sdemu_init(&ew.eng, &ew.sh);
    dmabus_init(&ew.bus, &ew.eng, &ew_hal, ew.ring, 8192);
    ew.wa_reg = (uint32_t)(uintptr_t)ew.ring;
    ew.txf_reg = 0xFFFFFFFFu;
    ew.bus.head_reg = &ew.wa_reg;      /* as bus_dma.c: the registers read and written directly */
    ew.bus.txf = &ew.txf_reg;
    ew.bus.xreg = &ew.xreg;
    ew.bus.x_ff = 1u;
    ew.bus.x_00 = 2u;
    ew.idle = ew.out_reg = 0xFF;
    const char *bt = getenv("EW_BOOT_MS");
    ew.boot_ms = bt ? (uint32_t)atoi(bt) : 0u;
    if (ew.boot_ms)
        ew.sh.card = CARD_ABSENT;                    /* not up yet: an empty slot (main.c sets CARD_ABSENT) */
    else if (init_ms)
        ew.sh.card = CARD_INIT;
    else
        ew_card_in();
    ewm_run = false;
    const char *d = getenv("EW_DMA"), *sv = getenv("EW_SERVICE");
    ew.dma = d && *d == '1';
    ew.svc = sv && atoi(sv) > 0 ? (unsigned)atoi(sv) : 1u;
    const char *rd = getenv("EW_R1_DELAY");
    ew.r1_delay = rd ? (unsigned)atoi(rd) : 0u;
    const char *sd = getenv("EW_STOP_DELAY");
    ew.stop_delay = sd ? (unsigned)atoi(sd) : 0u;
}

int ew_done(const char *name)
{
    if (ew.dma)
        printf("  [DMA model: dmabus.c, core 1 every %u bytes; %u TX FIFO overflows, %u overlapping streams]\n", ew.svc,
               ew.overflows, ew.misuse);
    printf("%s: %d checks, %d failed (%llu bytes on the wire, %u blocks read / %u written on the card, %u commands)\n",
           name, ew_checks, ew_fails, (unsigned long long)ew.bytes, ew.disk_reads, ew.disk_writes, ew.sh.stat_cmds);
    return ew_fails != 0;
}
