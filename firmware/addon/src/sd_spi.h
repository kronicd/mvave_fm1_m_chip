/* An SD / SDHC / SDXC card in SPI mode: init, single and multi block reads and writes with CRC7 / CRC16 checked, the
 * sector count, card detect. Plain C, hardware free (the SPI port, the clock and the time are reached through sd_hal_t),
 * host tested against a model of a card (tests/test_sd.c). Our own (the SD Physical Layer Simplified Specification
 * 9.0, part 1, chapter 7: the SPI mode), not carlk3's. One caller at a time (core 1: storage.c).
 *
 * The card is the RP2354's only while the FM-1 has handed it over (lcdproto.c, FMX_OP_CARD): sd_init each time it gets
 * it (CMD0 is fine on a card already in SPI mode), sd_release before it goes back. sd_release leaves the card as the
 * FM-1 found it: idle between transfers, CRC checking off (CMD59 0: the FM-1's driver doesn't send CRCs), the block
 * length 512. A transfer is never left half done: the multi block calls end with the stop token / CMD12 on any error,
 * and on an abort request (sd_abort, from another core) between two blocks.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SD_BLOCK 512u

/* The clocks: 100..400 kHz until the card is ready (spec), then up to SD_HZ_MAX (the FM-1 runs it at 10..12 MHz
 * through 150R, with U9's 2R and 7.5 pF in the way: that's known to work on this board). */
#define SD_HZ_INIT 400000u
#ifndef SD_HZ_MAX
#define SD_HZ_MAX 12500000u
#endif

/* Timeouts, in ms (SD Physical Layer spec 4.6.2: reads 100 ms; writes 250 ms for SDSC / SDHC, 500 ms for SDXC, which
 * this driver can't tell from SDHC, so 500 for all; ACMD41 within 1 s) */
#define SD_INIT_TIMEOUT_MS 1000u
#define SD_READ_TIMEOUT_MS 100u            /* from the command's R1 to the data token */
#define SD_WRITE_TIMEOUT_MS 500u           /* the card's busy after a block */
#define SD_BUSY_TIMEOUT_MS 500u            /* waiting for a card to be ready before a command */
#define SD_NCR 8u                          /* bytes the card may take to answer a command (spec: 0..8) */
#define SD_RETRIES 3u                      /* a block read or written again after a CRC error */
/* A supply dip (USB plugged in or pulled out while the card writes: the board's rail falls to ~2.3-2.5 V for up to
 * ~5 ms, sim/power_events.sh, issue #6) can reset the card mid-transfer. sd_read / sd_write then wait SD_RECOVER_MS
 * for the supply, init the card again (the same card: its CID must match) and carry on from the block that failed,
 * up to SD_RECOVER_TRIES times per call. Not for an abort, a pulled card or a bad range. */
#define SD_RECOVER_TRIES 2u
#define SD_RECOVER_MS 20u

typedef enum {
    SD_OK = 0,
    SD_E_NOCARD,       /* nothing in the socket (sd_hal_t.present), or nothing answers CMD0 */
    SD_E_NOINIT,       /* sd_init has not succeeded (or sd_release was called) */
    SD_E_TIMEOUT,      /* no response, no data token, or busy for too long */
    SD_E_CRC,          /* a data block's CRC16, or the card says it saw a bad CRC (command or data) */
    SD_E_CMD,          /* an unexpected R1 (illegal command, error bits) */
    SD_E_UNSUPPORTED,  /* the card's OCR has neither 3.2..3.3 nor 3.3..3.4 V (the board's 3.3 V), or it answers CMD8 wrongly */
    SD_E_TOKEN,        /* a data error token (the card couldn't read the block) */
    SD_E_WRITE,        /* the card rejected a block (write error) */
    SD_E_RANGE,        /* sector or count outside the card */
    SD_E_ABORT,        /* sd_abort was requested: the transfer ended cleanly at a block boundary */
} sd_err_t;

typedef enum { SD_TYPE_NONE = 0, SD_TYPE_SDSC1, SD_TYPE_SDSC2, SD_TYPE_SDHC } sd_type_t;  /* SDHC includes SDXC */

typedef struct {
    void (*cs)(void *ctx, bool select);                          /* the card's CS (low = select) */
    /* n bytes both ways at the current clock: tx 0 sends 0xFF, rx 0 drops what comes back */
    void (*xfer)(void *ctx, const uint8_t *tx, uint8_t *rx, size_t n);
    void (*set_hz)(void *ctx, uint32_t hz);
    uint32_t (*ms)(void *ctx);                                   /* a millisecond clock, wrapping at 2^32 */
    bool (*present)(void *ctx);                                  /* card detect (0: always present) */
    void *ctx;
} sd_hal_t;

typedef struct {
    const sd_hal_t *hal;
    sd_type_t type;                    /* SD_TYPE_NONE until sd_init succeeds */
    uint32_t sectors;                  /* 512 byte sectors (from the CSD) */
    uint8_t cid[16], csd[16];
    uint32_t ocr;
    bool crc_on;                       /* CMD59 1: commands and data are CRC checked (always, while we have the card) */
    volatile bool abort;               /* set from another core: multi block transfers stop at the next block boundary,
                                        * and sd_init gives up (the caller clears it: sd_setup, sd_release do) */
    uint32_t hz;                       /* the clock now */
    /* counters, for the console */
    uint32_t n_reads, n_writes, n_crc_retries, n_errors, n_recoveries;
    sd_err_t last_err;
} sd_t;

void sd_setup(sd_t *sd, const sd_hal_t *hal);         /* the struct ready for sd_init (clears it) */
sd_err_t sd_init(sd_t *sd);                           /* CMD0, CMD8, ACMD41 (HCS), CMD58, CMD59 1, CMD16 (SDSC), CSD, CID */
/* Give the card back as the FM-1 expects it (see the top). Never fails the caller: returns the first problem seen. */
sd_err_t sd_release(sd_t *sd);
void sd_abort(sd_t *sd);                              /* any core: stop a multi block transfer at the next block */
bool sd_ready(const sd_t *sd);                        /* initialised and its type known */

sd_err_t sd_read(sd_t *sd, uint32_t sector, uint8_t *buf, uint32_t count);             /* CMD17, or CMD18 + CMD12 */
sd_err_t sd_write(sd_t *sd, uint32_t sector, const uint8_t *buf, uint32_t count);      /* CMD24, or CMD25 + stop token */
sd_err_t sd_status(sd_t *sd, uint16_t *r2);           /* CMD13 */
const char *sd_err_str(sd_err_t e);
const char *sd_type_str(sd_type_t t);

/* exported for the tests and for other users of the same polynomials */
uint8_t sd_crc7(const uint8_t *p, size_t n);          /* the byte as sent: crc << 1 | 1 */
uint16_t sd_crc16(const uint8_t *p, size_t n);        /* CRC-16/XMODEM (poly 0x1021, init 0) */
