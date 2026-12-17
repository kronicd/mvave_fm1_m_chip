/* A model of an SD card in SPI mode, byte by byte, backed by a RAM image (test_sd.c, test_storage.c). It answers
 * CMD0 / 8 / 9 / 10 / 12 / 13 / 16 / 17 / 18 / 23 / 24 / 25 / 55 / 58 / 59 and ACMD41, checks CRC7 (CMD0 and CMD8 always,
 * the rest once CMD59 has turned it on) and CRC16 (once on), and can be told to misbehave (faults). It keeps time in
 * microseconds from the bytes clocked at the current clock, so the driver's timeouts run without waiting. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "../src/sd_spi.h"

typedef enum { MODEL_SDSC1, MODEL_SDSC2, MODEL_SDHC } model_kind_t;

typedef struct {
    model_kind_t kind;
    bool present;
    uint8_t *img;
    uint32_t sectors;
    /* state */
    bool cs, idle, crc_on, app, in_multi_write, streaming, w_single;
    uint32_t acmd41_polls, acmd41_needed;
    uint32_t blocklen;
    uint32_t cur;                          /* the next sector of a stream, or the one being written */
    uint8_t frame[6];
    unsigned frame_n;
    uint8_t out[1200];                     /* what the card will send, byte by byte (then 0xFF) */
    unsigned out_n, out_pos;
    unsigned busy;                         /* bytes of busy (DO low) left */
    uint8_t wbuf[1 + 512 + 2];             /* a block being written, token excluded */
    unsigned w_n;
    bool w_data;
    uint8_t wtoken;
    uint8_t cid_serial;                    /* a byte of the CID: a different card with the same capacity */
    bool status_sticky;                    /* a persistent fault: CMD0 does not clear status_lo */
    uint8_t status_lo;                     /* the card status's low byte (CMD13's second byte) */
    uint64_t now_ns;
    bool multi_err;                        /* after a bad block of CMD25: tokens are ignored until CMD12 */
    uint32_t busy_after;                   /* busy starts when what the card has queued has gone out */
    uint32_t hz;
    /* faults */
    unsigned bad_read_crc;                 /* the next n data blocks (reads) go out with a wrong CRC16 */
    unsigned read_err_token;               /* the next n reads answer with an error token */
    bool read_no_token;                    /* reads never send a data token */
    bool no_response;                      /* commands get no answer at all */
    bool never_ready;                      /* ACMD41 never leaves idle */
    bool fail_cmd16;                       /* CMD16 is refused (a parameter error): init fails after CRC went on */
    unsigned write_resp_crc;               /* the next n written blocks are answered "CRC error" (and not stored) */
    unsigned write_crc_period;             /* reject the next block after every n accepted blocks (0 disables) */
    unsigned write_resp_err;               /* ... "write error" */
    bool stuck_busy;                       /* after a block, busy for ever */
    uint32_t write_busy_bytes;             /* busy after a block (default 3000) */
    /* a supply dip (issue #6: USB plugged in or pulled out while the card writes): once blocks_written reaches
     * brownout_at (0: never), the card loses power mid-transfer: for dead_ms it answers nothing (DO high), then it is a
     * card just powered up (idle, CRC off, no transfer open: it needs CMD0 and ACMD41 again). The block in hand is lost. */
    unsigned brownout_at;
    unsigned dead_ms;
    uint64_t dead_until_ns;
    unsigned brownouts;
    /* record */
    uint8_t cmds[4096];
    unsigned ncmds;
    uint32_t hz_at_cmd0, hz_at_acmd41, hz_max;
    unsigned blocks_read, blocks_written, stop_tokens, cmd12s, crc_cmd_errors, crc_data_errors;
} sdmodel_t;

void sdmodel_init(sdmodel_t *m, model_kind_t kind, uint32_t sectors, uint8_t *img);
sd_hal_t sdmodel_hal(sdmodel_t *m);        /* the HAL for sd_setup, its ctx the model */
/* true while the card is in the middle of a transfer (a stream being read, a multi block write waiting for blocks) */
bool sdmodel_open_transfer(const sdmodel_t *m);
unsigned sdmodel_count(const sdmodel_t *m, uint8_t cmd);
