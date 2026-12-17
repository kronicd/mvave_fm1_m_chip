/* sd_spi.c against a model of a card in SPI mode (sdmodel.c): init for SDSC v1 / v2 and SDHC, byte and block
 * addressing, single and multi block reads and writes, CRC7 / CRC16 both ways, retries, timeouts, the stop token,
 * aborts at a block boundary, and giving the card back the way the FM-1 expects it. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sdmodel.h"

static int fails, checks;
#define CHECK(c, ...)                                                                                                 \
    do {                                                                                                              \
        checks++;                                                                                                     \
        if (!(c)) {                                                                                                   \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                                               \
            printf(__VA_ARGS__);                                                                                      \
            printf("\n");                                                                                             \
            fails++;                                                                                                  \
        }                                                                                                             \
    } while (0)

#define SECTORS 4096u                       /* 2 MiB: a multiple of 1024 (SDHC's CSD) and of 512 (SDSC's) */
static uint8_t img[SECTORS * 512u];
static sdmodel_t m;
static sd_hal_t hal;
static sd_t sd;

static void fill(uint8_t *p, size_t n, uint32_t seed)
{
    for (size_t i = 0; i < n; i++) {
        seed = seed * 1664525u + 1013904223u;
        p[i] = (uint8_t)(seed >> 24);
    }
}

static void start(model_kind_t k)
{
    sdmodel_init(&m, k, SECTORS, img);
    fill(img, sizeof img, 7);
    hal = sdmodel_hal(&m);
    sd_setup(&sd, &hal);
}

static void start_ready(model_kind_t k)
{
    start(k);
    sd_err_t e = sd_init(&sd);
    CHECK(e == SD_OK, "init: %s", sd_err_str(e));
}

static int cmd_pos(uint8_t c, int from)
{
    for (unsigned i = (unsigned)from; i < m.ncmds; i++)
        if (m.cmds[i] == c)
            return (int)i;
    return -1;
}

int main(void)
{
    /* 1. the CRCs: the SD spec's own examples (CMD0 -> 0x95, CMD8 0x1AA -> 0x87), and CRC-16/XMODEM's check value */
    {
        const uint8_t c0[5] = {0x40, 0, 0, 0, 0}, c8[5] = {0x48, 0, 0, 1, 0xAA}, c17[5] = {0x51, 0, 0, 0, 0};
        CHECK(sd_crc7(c0, 5) == 0x95, "crc7 cmd0 %02x", sd_crc7(c0, 5));
        CHECK(sd_crc7(c8, 5) == 0x87, "crc7 cmd8 %02x", sd_crc7(c8, 5));
        CHECK(sd_crc7(c17, 5) == 0x55, "crc7 cmd17 %02x", sd_crc7(c17, 5));   /* the spec's CMD17 example: 0x55 */
        CHECK(sd_crc16((const uint8_t *)"123456789", 9) == 0x31C3, "crc16 %04x", sd_crc16((const uint8_t *)"123456789", 9));
        uint8_t z[512];
        memset(z, 0xFF, sizeof z);
        CHECK(sd_crc16(z, 512) == 0x7FA1, "crc16 of 512 x FF: %04x", sd_crc16(z, 512));   /* spec: the all-FF block's CRC16 */
    }

    /* 2. init: an SDHC card */
    {
        start(MODEL_SDHC);
        sd_err_t e = sd_init(&sd);
        CHECK(e == SD_OK && sd_ready(&sd), "init %s", sd_err_str(e));
        CHECK(sd.type == SD_TYPE_SDHC && sd.sectors == SECTORS, "type %d sectors %u", sd.type, sd.sectors);
        CHECK(sd.crc_on && m.crc_on, "CRC on");
        CHECK(m.hz_at_cmd0 == SD_HZ_INIT && m.hz_at_acmd41 == SD_HZ_INIT, "init clock %u / %u", m.hz_at_cmd0, m.hz_at_acmd41);
        CHECK(m.hz == SD_HZ_MAX && sd.hz == SD_HZ_MAX, "then %u Hz (max %u)", m.hz, SD_HZ_MAX);
        CHECK(m.hz_max <= SD_HZ_MAX, "never above the maximum");
        int c0 = cmd_pos(0, 0), c8 = cmd_pos(8, c0), a41 = cmd_pos(0x80 | 41, c8), c58 = cmd_pos(58, a41),
            c59 = cmd_pos(59, c58), c9 = cmd_pos(9, c59), c10 = cmd_pos(10, c9);
        CHECK(c0 >= 0 && c8 > c0 && a41 > c8 && c58 > a41 && c59 > c58 && c9 > c59 && c10 > c9, "order %d %d %d %d %d %d %d", c0, c8,
              a41, c58, c59, c9, c10);
        CHECK(sdmodel_count(&m, 0x80 | 41) == 3, "ACMD41 polled until ready: %u", sdmodel_count(&m, 0x80 | 41));
        CHECK(sdmodel_count(&m, 16) == 0, "no CMD16 for SDHC");
        CHECK(!memcmp(sd.cid, "MODELSD", 7), "CID");
        CHECK(m.crc_cmd_errors == 0, "no command CRC errors sent");
    }

    /* 3. SDSC v2 (byte addressed) and v1 (no CMD8) */
    {
        start(MODEL_SDSC2);
        CHECK(sd_init(&sd) == SD_OK && sd.type == SD_TYPE_SDSC2 && sd.sectors == SECTORS, "sdsc2: type %d sectors %u", sd.type,
              sd.sectors);
        CHECK(sdmodel_count(&m, 16) == 1 && m.blocklen == 512, "CMD16 512");
        uint8_t b[512];
        CHECK(sd_read(&sd, 5, b, 1) == SD_OK && !memcmp(b, img + 5 * 512, 512), "byte addressed read");
        start(MODEL_SDSC1);
        CHECK(sd_init(&sd) == SD_OK && sd.type == SD_TYPE_SDSC1 && sd.sectors == SECTORS, "sdsc1: type %d sectors %u", sd.type,
              sd.sectors);
        CHECK(sd_read(&sd, SECTORS - 1, b, 1) == SD_OK && !memcmp(b, img + (SECTORS - 1) * 512, 512), "last sector");
    }

    /* 4. no card, a card that doesn't answer, one that never leaves idle */
    {
        start(MODEL_SDHC);
        m.present = false;
        CHECK(sd_init(&sd) == SD_E_NOCARD && !sd_ready(&sd), "no card");
        start(MODEL_SDHC);
        m.no_response = true;
        CHECK(sd_init(&sd) == SD_E_NOCARD, "silent card");
        start(MODEL_SDHC);
        m.never_ready = true;
        sd_err_t e = sd_init(&sd);
        CHECK(e == SD_E_TIMEOUT, "stuck in idle: %s", sd_err_str(e));
        CHECK(m.now_ns / 1000000u >= SD_INIT_TIMEOUT_MS && m.now_ns / 1000000u < SD_INIT_TIMEOUT_MS + 50u, "after ~1 s: %u ms",
              (unsigned)(m.now_ns / 1000000u));
        CHECK(sd_read(&sd, 0, img, 1) == SD_E_NOINIT, "no reads without init");
    }

    /* 5. single and multi block reads */
    {
        start_ready(MODEL_SDHC);
        static uint8_t b[16 * 512];
        CHECK(sd_read(&sd, 3, b, 1) == SD_OK && !memcmp(b, img + 3 * 512, 512), "read 1");
        CHECK(sdmodel_count(&m, 17) == 1 && sdmodel_count(&m, 18) == 0, "CMD17");
        CHECK(sd_read(&sd, 100, b, 16) == SD_OK && !memcmp(b, img + 100 * 512, 16 * 512), "read 16");
        CHECK(sdmodel_count(&m, 18) == 1 && m.cmd12s == 1, "CMD18 + CMD12");
        CHECK(!sdmodel_open_transfer(&m), "the stream is closed");
        CHECK(sd_read(&sd, SECTORS - 16, b, 16) == SD_OK && !memcmp(b, img + (SECTORS - 16) * 512, 16 * 512), "to the end");
        CHECK(sd_read(&sd, SECTORS - 15, b, 16) == SD_E_RANGE, "past the end");
        CHECK(sd_read(&sd, SECTORS + 1, b, 1) == SD_E_RANGE, "start past the end");
        CHECK(sd_read(&sd, 0, b, 0) == SD_OK, "nothing");
    }

    /* 6. single and multi block writes */
    {
        start_ready(MODEL_SDHC);
        static uint8_t b[16 * 512], r[16 * 512];
        fill(b, sizeof b, 99);
        CHECK(sd_write(&sd, 10, b, 1) == SD_OK && !memcmp(img + 10 * 512, b, 512), "write 1");
        CHECK(sdmodel_count(&m, 24) == 1, "CMD24");
        CHECK(sd_write(&sd, 200, b, 16) == SD_OK && !memcmp(img + 200 * 512, b, 16 * 512), "write 16");
        CHECK(sdmodel_count(&m, 25) == 1 && m.stop_tokens == 1, "CMD25 + the stop token");
        CHECK(sdmodel_count(&m, 0x80 | 23) == 1, "ACMD23 pre-erase");
        CHECK(!sdmodel_open_transfer(&m), "no transfer left open");
        CHECK(img[199 * 512] != b[0] || img[199 * 512 + 1] != b[1], "(the block before is untouched)");
        CHECK(sd_read(&sd, 200, r, 16) == SD_OK && !memcmp(r, b, sizeof b), "read back");
        CHECK(m.crc_data_errors == 0 && m.crc_cmd_errors == 0, "the model saw no CRC errors from the driver");
        uint16_t st = 1;
        CHECK(sd_status(&sd, &st) == SD_OK && st == 0, "CMD13 %04x", st);
        /* the same on a byte addressed card */
        start_ready(MODEL_SDSC2);
        CHECK(sd_write(&sd, 7, b, 3) == SD_OK && !memcmp(img + 7 * 512, b, 3 * 512), "SDSC write 3");
    }

    /* 7. read faults: a bad CRC16 once (retried), always (given up), an error token, no token at all */
    {
        start_ready(MODEL_SDHC);
        static uint8_t b[8 * 512];
        m.bad_read_crc = 1;
        CHECK(sd_read(&sd, 20, b, 1) == SD_OK && !memcmp(b, img + 20 * 512, 512), "one CRC error: retried");
        CHECK(sd.n_crc_retries == 1, "counted");
        m.bad_read_crc = 1;
        memset(b, 0, sizeof b);
        CHECK(sd_read(&sd, 30, b, 8) == SD_OK && !memcmp(b, img + 30 * 512, 8 * 512), "a CRC error inside a stream: carried on");
        CHECK(!sdmodel_open_transfer(&m), "stream closed");
        m.bad_read_crc = 100;
        sd_err_t e = sd_read(&sd, 20, b, 1);
        CHECK(e == SD_E_CRC, "always bad: %s", sd_err_str(e));
        CHECK(m.blocks_read > 0 && sd.n_errors == 1, "gave up after the retries");
        m.bad_read_crc = 0;
        m.read_err_token = 1;
        CHECK(sd_read(&sd, 21, b, 1) == SD_OK, "an error token once: retried");
        m.read_err_token = 100;
        e = sd_read(&sd, 21, b, 4);
        CHECK(e == SD_E_TOKEN, "error token always: %s", sd_err_str(e));
        CHECK(!sdmodel_open_transfer(&m), "stream closed after the error");
        m.read_err_token = 0;
        m.read_no_token = true;
        uint64_t t0 = m.now_ns;
        e = sd_read(&sd, 22, b, 4);
        CHECK(e == SD_E_TIMEOUT, "no token: %s", sd_err_str(e));
        CHECK((m.now_ns - t0) / 1000000u >= SD_READ_TIMEOUT_MS &&
                  (m.now_ns - t0) / 1000000u < (1u + SD_RECOVER_TRIES) * (SD_READ_TIMEOUT_MS + SD_RECOVER_MS + 50u),
              "after ~100 ms a try, with the recoveries: %u", (unsigned)((m.now_ns - t0) / 1000000u));
        CHECK(!sdmodel_open_transfer(&m), "the stream was stopped (CMD12)");
        m.read_no_token = false;
        CHECK(sd_read(&sd, 22, b, 4) == SD_OK, "and the card still works");
    }

    /* 8. write faults */
    {
        start_ready(MODEL_SDHC);
        static uint8_t b[8 * 512];
        fill(b, sizeof b, 5);
        m.write_resp_crc = 1;
        CHECK(sd_write(&sd, 50, b, 1) == SD_OK && !memcmp(img + 50 * 512, b, 512), "a CRC response once: rewritten");
        m.write_resp_crc = 1;
        CHECK(sd_write(&sd, 60, b, 8) == SD_OK && !memcmp(img + 60 * 512, b, 8 * 512), "a CRC response in a multi write: CMD12, then on");
        CHECK(!sdmodel_open_transfer(&m), "no transfer open");
        CHECK(m.cmd12s >= 1, "CMD12 sent");
        m.write_resp_crc = 100;
        sd_err_t e = sd_write(&sd, 70, b, 8);
        CHECK(e == SD_E_CRC, "CRC response always: %s", sd_err_str(e));
        CHECK(!sdmodel_open_transfer(&m) && !m.multi_err, "never left in a multi block write");
        m.write_resp_crc = 0;
        m.write_resp_err = 1;
        unsigned rec0 = sd.n_recoveries;
        e = sd_write(&sd, 80, b, 8);
        CHECK(e == SD_OK && sd.n_recoveries > rec0 && !memcmp(img + 80 * 512, b, 8 * 512),
              "a write error once: recovered (init again) and rewritten: %s", sd_err_str(e));
        m.status_lo = 0;
        m.write_resp_err = 100;
        rec0 = sd.n_recoveries;
        e = sd_write(&sd, 80, b, 8);
        CHECK(e == SD_E_WRITE, "write error always: %s", sd_err_str(e));
        CHECK(sd.n_recoveries == rec0 + SD_RECOVER_TRIES, "after SD_RECOVER_TRIES recoveries: %u", sd.n_recoveries - rec0);
        CHECK(!sdmodel_open_transfer(&m), "closed after a write error");
        m.write_resp_err = 0;
        m.status_lo = 0;
        CHECK(sd_write(&sd, 80, b, 8) == SD_OK, "the card still works");
        /* the card never finishes programming */
        m.stuck_busy = true;
        uint64_t t0 = m.now_ns;
        e = sd_write(&sd, 90, b, 1);
        CHECK(e == SD_E_TIMEOUT, "stuck busy: %s", sd_err_str(e));
        CHECK((m.now_ns - t0) / 1000000u < 3u * (SD_WRITE_TIMEOUT_MS + SD_BUSY_TIMEOUT_MS), "bounded: %u ms", (unsigned)((m.now_ns - t0) / 1000000u));
    }

    /* 8b. a supply dip mid-write (issue #6: USB plugged in or pulled out while the card writes): the card resets and
     *     answers nothing for a few ms; the write waits, inits the card again and finishes, every block right */
    {
        start_ready(MODEL_SDHC);
        static uint8_t b[16 * 512];
        fill(b, sizeof b, 9);
        m.brownout_at = m.blocks_written + 5u;
        m.dead_ms = 5;
        unsigned rec0 = sd.n_recoveries;
        sd_err_t e = sd_write(&sd, 500, b, 16);
        CHECK(m.brownouts == 1, "the dip happened");
        CHECK(e == SD_OK && !memcmp(img + 500 * 512, b, sizeof b), "a dip mid multi-block write: finished, all right: %s", sd_err_str(e));
        CHECK(sd.n_recoveries == rec0 + 1u && sd_ready(&sd) && m.crc_on, "one recovery, the card ready again, CRC on");
        CHECK(!sdmodel_open_transfer(&m), "nothing left open");
        /* in a single block write, and a dip longer than the wait: the second try catches it */
        m.brownout_at = m.blocks_written + 1u;
        m.dead_ms = SD_RECOVER_MS + 10u;
        CHECK(sd_write(&sd, 600, b, 1) == SD_OK && sd_write(&sd, 601, b + 512, 1) == SD_OK &&
                  !memcmp(img + 600 * 512, b, 1024), "a long dip around single block writes: written");
        /* a read across a dip */
        m.brownout_at = m.blocks_written + 1u;
        m.dead_ms = 5;
        static uint8_t r[16 * 512];
        CHECK(sd_write(&sd, 700, b, 1) == SD_OK, "write");
        CHECK(sd_read(&sd, 500, r, 16) == SD_OK && !memcmp(r, b, sizeof r), "a read after a dip");
        /* a card that never comes back: bounded, reported */
        m.brownout_at = m.blocks_written + 1u;
        m.dead_ms = 100000;
        uint64_t t0 = m.now_ns;
        e = sd_write(&sd, 800, b, 4);
        CHECK(e != SD_OK, "a card that stays dead: %s", sd_err_str(e));
        CHECK((m.now_ns - t0) / 1000000u < 10000u, "bounded: %u ms", (unsigned)((m.now_ns - t0) / 1000000u));
        /* a pulled card is not retried */
        start_ready(MODEL_SDHC);
        m.brownout_at = m.blocks_written + 1u;
        m.dead_ms = 1;
        m.present = false;
        rec0 = sd.n_recoveries;
        e = sd_write(&sd, 900, b, 4);
        CHECK(e != SD_OK && sd.n_recoveries == rec0, "card pulled: no recovery: %s", sd_err_str(e));
    }

    /* 8c. issue #7: a write is only done when the card's final status says so. A failed status or a dip in the busy
     *     period leaves the whole run unconfirmed: it is replayed from its first block, never skipped */
    {
        static uint8_t b[16 * 512];
        fill(b, sizeof b, 11);
        /* a transient fault (status_lo set once, a reset clears it), one block: CMD24 twice, data in the image */
        start_ready(MODEL_SDHC);
        m.status_lo = 0x02;
        unsigned rec0 = sd.n_recoveries, w0 = m.blocks_written;
        sd_err_t e = sd_write(&sd, 40, b, 1);
        CHECK(e == SD_OK && sd.n_recoveries == rec0 + 1u && m.blocks_written == w0 + 2u && !memcmp(img + 40 * 512, b, 512),
              "bad status after one block (transient): recovered, written again: %s", sd_err_str(e));
        /* a persistent fault: an error, and no pretence */
        start_ready(MODEL_SDHC);
        m.status_sticky = true;
        m.status_lo = 0x02;
        e = sd_write(&sd, 41, b, 1);
        CHECK(e != SD_OK, "bad status after one block (persistent): an error: %s", sd_err_str(e));
        CHECK(sd.n_recoveries <= SD_RECOVER_TRIES + 1u, "bounded recoveries");
        m.status_sticky = false;
        /* the dip in the busy period, a single block: the block is not programmed, the write must still land */
        start_ready(MODEL_SDHC);
        memset(img + 42 * 512, 0xA5, 512);
        m.brownout_at = m.blocks_written + 1u;
        m.dead_ms = 5;
        e = sd_write(&sd, 42, b, 1);
        CHECK(m.brownouts == 1 && e == SD_OK && !memcmp(img + 42 * 512, b, 512),
              "a dip in the busy period (1 block): the block is there: %s", sd_err_str(e));
        /* the same in a 16 block write, at block 5: every block right, none skipped */
        start_ready(MODEL_SDHC);
        memset(img + 100 * 512, 0xA5, 16 * 512);
        m.brownout_at = m.blocks_written + 5u;
        m.dead_ms = 5;
        e = sd_write(&sd, 100, b, 16);
        CHECK(m.brownouts == 1 && e == SD_OK && !memcmp(img + 100 * 512, b, 16 * 512),
              "a dip in the busy period (block 5 of 16): all 16 right: %s", sd_err_str(e));
        /* the last block of a multi block write */
        start_ready(MODEL_SDHC);
        memset(img + 200 * 512, 0xA5, 4 * 512);
        m.brownout_at = m.blocks_written + 4u;
        m.dead_ms = 5;
        e = sd_write(&sd, 200, b, 4);
        CHECK(m.brownouts == 1 && e == SD_OK && !memcmp(img + 200 * 512, b, 4 * 512),
              "a dip in the busy period (the last of 4): all right: %s", sd_err_str(e));
    }

    /* 9. an abort between blocks ends the transfer properly, a hand-back's safety rule */
    {
        start_ready(MODEL_SDHC);
        static uint8_t b[16 * 512];
        fill(b, sizeof b, 3);
        sd.abort = true;
        sd_err_t e = sd_write(&sd, 300, b, 16);
        CHECK(e == SD_E_ABORT, "write aborted: %s", sd_err_str(e));
        CHECK(m.blocks_written == 1 && m.stop_tokens == 1 && !sdmodel_open_transfer(&m), "one block, the stop token, closed (%u, %u)",
              m.blocks_written, m.stop_tokens);
        CHECK(!memcmp(img + 300 * 512, b, 512), "that block is complete");
        e = sd_read(&sd, 400, b, 16);
        CHECK(e == SD_E_ABORT && !sdmodel_open_transfer(&m), "read aborted and closed: %s", sd_err_str(e));
        sd.abort = false;
        CHECK(sd_read(&sd, 400, b, 16) == SD_OK, "works again once cleared");
        sd.abort = true;
        CHECK(sd_write(&sd, 301, b, 1) == SD_OK, "a single block write is never cut");
    }

    /* 10. sd_release leaves the card as the FM-1 found it: CRC off, idle between transfers; a new init works on it */
    {
        start_ready(MODEL_SDHC);
        uint8_t b[512];
        CHECK(m.crc_on, "CRC on while we have it");
        CHECK(sd_release(&sd) == SD_OK, "release");
        CHECK(!m.crc_on, "CRC checking off again");
        CHECK(!sdmodel_open_transfer(&m) && !m.cs, "idle, CS high");
        CHECK(!m.idle, "still initialised (the FM-1 needs no new init)");
        CHECK(!sd_ready(&sd) && sd_read(&sd, 0, b, 1) == SD_E_NOINIT, "and ours is closed");
        CHECK(sd_init(&sd) == SD_OK && sd.crc_on, "init again on a card that is already ready");
        CHECK(sdmodel_count(&m, 0) == 2, "CMD0 again");
        CHECK(sd_read(&sd, 1, b, 1) == SD_OK, "reads");
        /* released while the card is still programming a block: the wait is bounded */
        m.stuck_busy = true;
        static uint8_t w[512];
        (void)sd_write(&sd, 5, w, 1);
        m.busy = 0x7FFFFFFFu;
        CHECK(sd_release(&sd) == SD_E_TIMEOUT && !m.cs, "a card stuck busy: reported, CS released");
    }

    /* 11. a bad command CRC is seen by the card as such (the model checks what the driver sends) and the model checks
     *     writes: a driver that sent a wrong CRC16 would be refused */
    {
        start_ready(MODEL_SDHC);
        static uint8_t b[512];
        fill(b, 512, 1);
        CHECK(sd_write(&sd, 1, b, 1) == SD_OK && m.crc_data_errors == 0, "CRC16 on writes is right");
    }

    printf("test_sd: %d checks, %s\n", checks, fails ? "FAILED" : "all passed");
    return fails != 0;
}
