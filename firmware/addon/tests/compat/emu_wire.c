/* See emu_wire.h. */
#include "emu_wire.h"

#include <stdlib.h>
#include <string.h>

#include "../../src/backend.h"
#include "../../src/cardinfo.h"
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
    uint64_t damage_at;         /* >0: the wire byte whose host byte gets a bit flipped */
} ew;

uint32_t ew_ms(void) { return (uint32_t)(ew.bytes / EW_BYTES_PER_MS); }
uint64_t ew_bytes(void) { return ew.bytes; }
uint8_t *ew_disk(void) { return ew.disk; }
uint32_t ew_sectors(void) { return ew.sectors; }
uint32_t ew_stat_crc_errors(void) { return ew.sh.stat_crc_errors; }
uint32_t ew_stat_cmds(void) { return ew.sh.stat_cmds; }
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
    if (ew.init_ms && ew.sh.card == CARD_INIT && ew_ms() >= ew.init_ms) {
        cardinfo_fill(&ew.sh, ew.sectors, 0, FW_MAJOR, FW_MINOR);
        ew.sh.card = CARD_READY;
    }
    if (++ew.bk_count >= ew.bk_every) {
        ew.bk_count = 0;
        backend_service(&ew.sh, &ew_bd);
    }
}

uint8_t ew_xfer(uint8_t tx)
{
    ew.bytes++;
    tick();
    if (!ew.sel)
        return 0xFF;                                 /* the LCD's turn */
    if (ew.damage_at && ew.bytes == ew.damage_at) {
        tx ^= 0x10;
        ew.damage_at = 0;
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
    } else {                                         /* bus.c: deselect, then restart with X = the idle byte */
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
    if (init_ms)
        ew.sh.card = CARD_INIT;
    else
        ew_card_in();
    ewm_run = false;
}

int ew_done(const char *name)
{
    printf("%s: %d checks, %d failed (%llu bytes on the wire, %u blocks read / %u written on the card, %u commands)\n",
           name, ew_checks, ew_fails, (unsigned long long)ew.bytes, ew.disk_reads, ew.disk_writes, ew.sh.stat_cmds);
    return ew_fails != 0;
}
