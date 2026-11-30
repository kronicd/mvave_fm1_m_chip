/* m-apps' card driver (refs/jvitkauskas_m-apps/kit/card.rs, Rust) against the addon. There is no Rust toolchain
 * here, and card.rs writes the FM-1's SPI1 registers itself, so its protocol functions are ported to C below, one
 * for one, keeping their names, loops and limits; only the bus (x, select_card), the DMA (a byte loop) and the delay
 * are the host's. Its clock steps are left out (the wire here has no clock to get wrong).
 *
 * What it shows: m-apps' start-up (CMD0 x 20, CMD8 x 5 with its echo, ACMD41 for 1 s, CMD58, CMD59 on), the size from
 * the CSD, its probe reads (MBR, partition, 16 sectors), CMD17 reads with retries, the MP3 player's CMD18 stream
 * stopped by CMD12 while still selected, CMD24 writes each followed by CMD13 (status must be 0), the USB disk's CMD25
 * stream (busy waited after every block, the card kept selected), and finish() turning the CRCs back off. */
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "emu_wire.h"

#define CHECK EW_CHECK
#define RETRIES 3u
#define TOKEN_WAIT 200000u
#define BUSY_WAIT 2000000u
#define START_ATTEMPTS 3u
static uint32_t bit(unsigned n) { return 1u << n; }

static struct {
    bool block_addressed;
    uint32_t stream_at, write_at;
    uint16_t write_crc;
    uint16_t crc_table[256];
    uint32_t failures;
    char last_failure[32];
} c;

static void log_failure(const char *what, uint32_t sector, uint32_t d, uint32_t m)
{
    (void)sector, (void)d, (void)m;
    c.failures++;
    strncpy(c.last_failure, what, sizeof c.last_failure - 1);
}

/* ---- card.rs, ported --------------------------------------------------------------------------------------------- */
static uint8_t x(uint8_t b) { return ew_xfer(b); }
static void select_card(bool on) { ew_select(on); }
static void end_transaction(void) { select_card(false); x(0xff); }
static void hal_delay_us(unsigned us) { ew_wait_ms(us / 1000u); }

static uint8_t crc7(const uint8_t *p, unsigned n)
{
    uint8_t k = 0;
    for (unsigned i = 0; i < n; i++) {
        uint8_t d = p[i];
        for (int j = 0; j < 8; j++) {
            k = (uint8_t)(k << 1);
            if ((d ^ k) & 0x80)
                k ^= 0x09;
            d = (uint8_t)(d << 1);
        }
    }
    return k & 0x7f;
}

static uint16_t crc16(const uint8_t *p, unsigned n)
{
    uint16_t k = 0;
    for (unsigned i = 0; i < n; i++)
        k = (uint16_t)((k << 8) ^ c.crc_table[(uint8_t)((k >> 8) ^ p[i])]);
    return k;
}

static void send_frame(const uint8_t frame[5])
{
    for (int i = 0; i < 5; i++)
        x(frame[i]);
    x((uint8_t)(crc7(frame, 5) << 1 | 1));
}

static uint8_t answer(void)
{
    uint8_t r = 0xff;
    for (int i = 0; i < 16; i++) {
        r = x(0xff);
        if (!(r & 0x80))
            break;
    }
    return r;
}

static uint8_t command(uint8_t k, uint32_t a)
{
    select_card(false);
    x(0xff);
    select_card(true);
    x(0xff);
    uint8_t f[5] = {(uint8_t)(0x40 | k), (uint8_t)(a >> 24), (uint8_t)(a >> 16), (uint8_t)(a >> 8), (uint8_t)a};
    send_frame(f);
    return answer();
}

static uint32_t address(uint32_t sector) { return c.block_addressed ? sector : sector << 9; }

static bool block_token(uint32_t sector)
{
    uint8_t r = 0xff;
    for (uint32_t i = 0; i < TOKEN_WAIT; i++) {
        r = x(0xff);
        if (r != 0xff)
            break;
    }
    if (r != 0xfe)
        log_failure("token", sector, r, 0);
    return r == 0xfe;
}

static bool block_check(const uint8_t *p, unsigned n, uint32_t sector)
{
    uint16_t got = (uint16_t)(x(0xff) << 8);
    got |= x(0xff);
    uint16_t want = crc16(p, n);
    if (got != want)
        log_failure("crc", sector, got, want);
    return got == want;
}

static bool read_block(uint8_t *p, unsigned n, uint32_t sector)
{
    if (!block_token(sector))
        return false;
    for (unsigned i = 0; i < n; i++)         /* (was: SPI1's DMA receive) */
        p[i] = x(0xff);
    return block_check(p, n, sector);
}

static uint32_t read_size(void)
{
    uint8_t csd[16];
    uint8_t a = command(9, 0);
    bool ok = a == 0 && read_block(csd, 16, 0);
    end_transaction();
    if (!ok)
        return 0;
    if (csd[0] >> 6 == 1)
        return ((((uint32_t)csd[7] & 0x3f) << 16 | (uint32_t)csd[8] << 8 | csd[9]) + 1) * 1024;
    uint32_t size = (((uint32_t)csd[6] & 3) << 10 | (uint32_t)csd[7] << 2 | csd[8] >> 6) + 1;
    uint32_t multiply = (((uint32_t)csd[9] & 3) << 1 | csd[10] >> 7) + 2;
    uint32_t block = csd[5] & 15;
    return size << multiply << block >> 9;
}

static bool start_once(void)
{
    select_card(false);
    for (int i = 0; i < 10; i++)
        x(0xff);
    uint8_t r = 0xff;
    for (int i = 0; i < 20; i++) {
        r = command(0, 0);
        if (r == 1)
            break;
    }
    if (r != 1)
        return false;
    bool v2 = false;
    for (int i = 0; i < 5; i++) {
        uint8_t a = command(8, 0x1aa), echo = 0;
        for (int j = 0; j < 4; j++)
            echo = x(0xff);
        v2 = a == 1 && echo == 0xaa;
        if (v2 || a == 5)
            break;
    }
    for (int i = 0; i < 1000; i++) {
        if (command(55, 0) <= 1) {
            r = command(41, v2 ? bit(30) : 0);
            if (r == 0)
                break;
        }
        hal_delay_us(1000);
    }
    if (r != 0)
        return false;
    c.block_addressed = false;
    if (v2 && command(58, 0) == 0) {
        c.block_addressed = (x(0xff) & 0x40) != 0;
        for (int i = 0; i < 3; i++)
            x(0xff);
    }
    bool ok = command(59, 1) == 0 && (c.block_addressed || command(16, 512) == 0);
    end_transaction();
    return ok;
}

static bool start(void)
{
    for (unsigned i = 0; i < START_ATTEMPTS; i++)
        if (start_once())
            return true;
    return false;
}

static uint8_t probe_block[512];
static bool probe_read(uint32_t sector)
{
    bool ok = command(17, address(sector)) == 0 && read_block(probe_block, 512, sector);
    end_transaction();
    return ok;
}

static bool probe_reads(uint32_t size)
{
    if (!probe_read(0))
        return false;
    const uint8_t *b = probe_block;
    uint32_t partition = b[510] == 0x55 && b[511] == 0xaa && b[450] != 0
                             ? (uint32_t)b[454] | (uint32_t)b[455] << 8 | (uint32_t)b[456] << 16 | (uint32_t)b[457] << 24
                             : 0;
    if (partition >= size)
        partition = 0;
    if (!probe_read(partition))
        return false;
    uint32_t reserved = (uint32_t)probe_block[14] | (uint32_t)probe_block[15] << 8;
    for (uint32_t i = 0; i < 16 && partition + reserved + i < size; i++)
        if (!probe_read(partition + reserved + i))
            return false;
    return true;
}

static uint32_t start_card(void)
{
    for (unsigned i = 0; i < 256; i++) {
        uint16_t v = (uint16_t)(i << 8);
        for (int j = 0; j < 8; j++)
            v = (uint16_t)(v & 0x8000 ? (v << 1) ^ 0x1021 : v << 1);
        c.crc_table[i] = v;
    }
    if (start()) {                            /* (card.rs walks its CLOCKS here; one step on the host) */
        uint32_t size = read_size();
        if (size != 0 && probe_reads(size))
            return size;
    }
    return 0;
}

static void finish(void)
{
    if (start()) {
        command(59, 0);
        end_transaction();
    }
}

static bool card_read(uint32_t sector, uint8_t *data)
{
    for (unsigned i = 0; i < RETRIES; i++) {
        uint8_t a = command(17, address(sector));
        if (a != 0)
            log_failure("read", sector, a, 0);
        bool ok = a == 0 && read_block(data, 512, sector);
        end_transaction();
        if (ok)
            return true;
        if (a != 0 && !start())
            return false;
    }
    return false;
}

static bool stream_start(uint32_t sector)
{
    uint8_t a = command(18, address(sector));
    if (a != 0) {
        log_failure("stream", sector, a, 0);
        end_transaction();
        if (a & 0x7e)
            start();
        return false;
    }
    c.stream_at = sector;
    return true;
}

static bool stream_read(uint8_t *data)
{
    if (!block_token(c.stream_at))
        return false;
    for (int i = 0; i < 512; i++)
        data[i] = x(0xff);
    uint32_t at = c.stream_at++;
    return block_check(data, 512, at);
}

static bool wait_ready(void)
{
    for (uint32_t i = 0; i < BUSY_WAIT; i++)
        if (x(0xff) == 0xff)
            return true;
    return false;
}

static void stream_stop(void)
{
    static const uint8_t f[5] = {0x40 | 12, 0, 0, 0, 0};
    send_frame(f);                            /* (still selected: the stream runs until this) */
    x(0xff);
    uint8_t r = answer();
    bool ready = wait_ready();
    end_transaction();
    if ((r & 0x7e) || !ready) {
        log_failure("stream stop", c.stream_at, r, ready);
        start();
    }
}

static bool write_status(const char *what, uint32_t sector)
{
    uint8_t first = command(13, 0), second = x(0xff);
    bool ok = first == 0 && second == 0;
    if (!ok)
        log_failure(what, sector, first, second);
    return ok;
}

static bool card_write(uint32_t sector, const uint8_t *data)
{
    uint16_t k = crc16(data, 512);
    for (unsigned i = 0; i < RETRIES; i++) {
        bool ok = false;
        uint8_t a = command(24, address(sector));
        if (a == 0) {
            x(0xff);
            x(0xfe);
            for (int j = 0; j < 512; j++)
                x(data[j]);
            x((uint8_t)(k >> 8));
            x((uint8_t)k);
            uint8_t accepted = x(0xff) & 0x1f;
            ok = accepted == 0x05 && wait_ready();
            if (!ok)
                log_failure("write", sector, accepted, 0);
        } else {
            log_failure("write command", sector, a, 0);
        }
        if (ok)
            ok = write_status("write status", sector);
        end_transaction();
        if (ok)
            return true;
        if (!start())
            return false;
    }
    return false;
}

static bool write_stream_start(uint32_t sector)
{
    uint8_t a = command(25, address(sector));
    if (a != 0) {
        log_failure("write stream", sector, a, 0);
        end_transaction();
        start();
        return false;
    }
    x(0xff);
    c.write_at = sector;
    return true;
}

static bool write_stream_block(const uint8_t *data)   /* write_stream_begin + Writing::complete */
{
    c.write_crc = crc16(data, 512);
    x(0xfc);
    for (int i = 0; i < 512; i++)             /* (was: SPI1's DMA send) */
        x(data[i]);
    x((uint8_t)(c.write_crc >> 8));
    x((uint8_t)c.write_crc);
    uint8_t accepted = x(0xff) & 0x1f;
    bool ok = accepted == 0x05 && wait_ready();
    if (!ok)
        log_failure("write stream data", c.write_at, accepted, 0);
    c.write_at++;
    return ok;
}

static bool write_stream_stop(void)
{
    x(0xfd);
    x(0xff);
    bool ok = wait_ready() ? write_status("write stream status", c.write_at) : false;
    end_transaction();
    if (!ok)
        start();
    return ok;
}
/* ---- end of the port --------------------------------------------------------------------------------------------- */

static int same(const uint8_t *p, uint32_t s, uint32_t n) { return !memcmp(p, ew_disk() + (size_t)s * 512, (size_t)n * 512); }

static void run(const char *what, unsigned every)
{
    ew_reset(32768, every, 0);
    ew_fill(every);
    memset(&c, 0, sizeof c);
    uint32_t size = start_card();
    CHECK(size == 32768u && c.block_addressed, "%s: start_card: %u sectors, block addressed", what, size);

    uint8_t b[512];
    CHECK(card_read(123, b) && same(b, 123, 1), "%s: read", what);

    /* the MP3 player: a stream of blocks, then CMD12 while selected */
    bool ok = stream_start(500);
    for (int i = 0; ok && i < 40; i++)
        ok = stream_read(b) && same(b, 500u + (uint32_t)i, 1);
    stream_stop();
    CHECK(ok, "%s: a 40-block stream", what);
    CHECK(card_read(9, b) && same(b, 9, 1), "%s: a read after the stream's stop", what);

    /* writes, each with its CMD13 */
    for (int i = 0; i < 512; i++)
        b[i] = (uint8_t)(i ^ every);
    CHECK(card_write(1000, b) && same(b, 1000, 1), "%s: CMD24 + CMD13 status 0", what);

    /* the USB disk: CMD25, busy waited after each block, then the stop and CMD13 */
    static uint8_t blocks[32][512];
    for (int k = 0; k < 32; k++)
        for (int i = 0; i < 512; i++)
            blocks[k][i] = (uint8_t)(k * 5 + i + every);
    ok = write_stream_start(2000);
    for (int k = 0; ok && k < 32; k++)
        ok = write_stream_block(blocks[k]);
    ok = write_stream_stop() && ok;
    int all = 1;
    for (int k = 0; k < 32; k++)
        all &= same(blocks[k], 2000u + (uint32_t)k, 1);
    CHECK(ok && all, "%s: a 32-block CMD25 stream, status 0 after (%s)", what, c.last_failure);

    /* a USB-disk-like mix: reads, streams and writes at random */
    uint32_t seed = every * 7u + 1u;
    int bad = 0;
    for (int r = 0; r < 60; r++) {
        seed = seed * 1664525u + 1013904223u;
        uint32_t s = (seed >> 8) % 30000u;
        switch ((seed >> 4) % 3) {
        case 0:
            bad += !(card_read(s, b) && same(b, s, 1));
            break;
        case 1: {
            bool k = stream_start(s);
            for (int i = 0; k && i < 5; i++)
                k = stream_read(b) && same(b, s + (uint32_t)i, 1);
            stream_stop();
            bad += !k;
            break;
        }
        default:
            for (int i = 0; i < 512; i++)
                b[i] = (uint8_t)(seed >> (i & 7));
            bad += !(card_write(s, b) && same(b, s, 1));
            break;
        }
    }
    CHECK(bad == 0, "%s: a random mix of 60 operations (%d failed)", what, bad);

    CHECK(c.failures == 0, "%s: no failure logged (%u, last: %s)", what, c.failures, c.last_failure);

    /* a line fault in a written block: the addon refuses it (CRC on); m-apps starts the card again (CMD0) and
     * writes it once more, and that write's CMD13 must be clean: a reset clears the card's status */
    for (int i = 0; i < 512; i++)
        b[i] = (uint8_t)(i * 7 + 1);
    uint32_t f0 = c.failures, cmds0 = ew_stat_cmds();
    ew_damage_tx(40 + 6 + 2 + 2 + 200);       /* (into the data: past the command, R1 and the token) */
    CHECK(card_write(3333, b) && same(b, 3333, 1), "%s: a damaged block written again", what);
    CHECK(c.failures == f0 + 1, "%s: exactly one failure, the refused block (%u)", what, c.failures - f0);
    (void)cmds0;

    finish();
    CHECK(card_read(77, b) && same(b, 77, 1), "%s: reads after finish() turned the CRCs off", what);
}

int main(void)
{
    setvbuf(stdout, 0, _IONBF, 0);
    run("backend every 1", 1);
    run("backend every 60", 60);
    run("backend every 800", 800);

    ew_reset(32768, 60, 700);
    memset(&c, 0, sizeof c);
    CHECK(start_card() == 32768u, "the real card starts in 700 ms: m-apps waits through it");
    ew_reset(32768, 60, 0);
    ew_card_out();
    memset(&c, 0, sizeof c);
    CHECK(start_card() == 0, "no card: start_card gives 0");
    return ew_done("m-apps kit/card.rs (ported)");
}
