/* FMX: the SD + mic addon's vendor protocol, over the SD card's own SPI link (no extra wires).
 *
 * Shared by the addon's RP2354 firmware and any FM-1 firmware that wants the extras. Plain C99, no dependencies.
 *
 * Detect the addon: read the card's CID (CMD10). OID "FX" (bytes 1-2) and PNM "FMX01" (bytes 3-7) mean it's the
 * addon; byte 8 (PRV) is the addon firmware's version (BCD, major.minor). Old firmware never looks, and just sees an
 * SD card.
 *
 * Talk to it: CMD56 (GEN_CMD), one 512-byte data block each way, interleaved freely with normal card I/O:
 *   CMD56 argument = FMX_ARG(page, dir): bit 0 = direction (1: read a block from the addon, 0: write one to it),
 *                                        bits 15:8 = the page (what to read, or the command written).
 *   Read  (dir 1): R1, then a data block (token 0xFE, 512 bytes, CRC16), like CMD17.
 *   Write (dir 0): R1, then the host sends a data block (token 0xFE), like CMD24; data response; busy while it runs.
 * All multi-byte fields are little endian.
 */
#pragma once
#include <stdint.h>

#define FMX_MAGIC 0x31584D46u                                  /* "FMX1" */
#define FMX_ARG(page, dir) ((uint32_t)(page) << 8 | (uint32_t)((dir) & 1u))
#define FMX_DIR_WRITE 0u
#define FMX_DIR_READ 1u

/* The CID's identity */
#define FMX_CID_OID "FX"
#define FMX_CID_PNM "FMX01"

/* Read pages (CMD56 read) */
enum {
    FMX_PAGE_INFO = 0x00,   /* fmx_info_t */
    FMX_PAGE_AUDIO = 0x01,  /* fmx_audio_t: the next mic samples, consumed by the read */
};

/* Write pages (CMD56 write): the page is the command; the block is fmx_cmd_t */
enum {
    FMX_CMD_NOP = 0x00,
    FMX_CMD_MIC_START = 0x10,  /* arg[0]: gain, a left shift 0..8 applied before the 24 -> 16 bit cut (default 0) */
    FMX_CMD_MIC_STOP = 0x11,
    FMX_CMD_LED = 0x20,        /* arg[0]: 0 off, 1 on, 2 the default activity blink */
};

typedef struct {
    uint32_t magic;          /* FMX_MAGIC */
    uint32_t arg[4];
    uint8_t pad[512 - 20];
} fmx_cmd_t;

typedef struct {
    uint32_t magic;          /* FMX_MAGIC */
    uint8_t page;            /* FMX_PAGE_INFO */
    uint8_t proto;           /* FMX_PROTO_VERSION */
    uint16_t fw_version;     /* major << 8 | minor */
    uint32_t sample_rate_mhz;/* the mic's sample rate in mHz: 44117647 = 24 MHz / 544, the FM-1's own rate */
    uint32_t caps;           /* FMX_CAP_* */
    uint32_t card_sectors;   /* the real card's size, 512-byte sectors */
    uint32_t stat_cmds;      /* SPI commands seen */
    uint32_t stat_crc_errors;/* commands or blocks refused for a bad CRC */
    uint32_t stat_write_errors; /* blocks the real card failed to take */
    uint32_t stat_mic_dropped;  /* mic samples lost to a full buffer since start */
    uint8_t pad[512 - 36];
} fmx_info_t;

#define FMX_PROTO_VERSION 1u
#define FMX_CAP_MIC 0x1u

#define FMX_AUDIO_MAX 248u   /* samples per block */

typedef struct {
    uint32_t magic;          /* FMX_MAGIC */
    uint8_t page;            /* FMX_PAGE_AUDIO */
    uint8_t flags;           /* FMX_AUDIO_RUNNING, FMX_AUDIO_OVERRUN (samples were lost since the last read) */
    uint16_t count;          /* valid samples in samples[], 0..FMX_AUDIO_MAX */
    uint32_t seq;            /* index of samples[0] since FMX_CMD_MIC_START: a gap means samples were lost */
    uint32_t level;          /* the buffer's fill after this read, samples */
    int16_t samples[FMX_AUDIO_MAX]; /* mono, signed 16-bit */
} fmx_audio_t;

#define FMX_AUDIO_RUNNING 0x1u
#define FMX_AUDIO_OVERRUN 0x2u

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(fmx_cmd_t) == 512, "fmx_cmd_t");
_Static_assert(sizeof(fmx_info_t) == 512, "fmx_info_t");
_Static_assert(sizeof(fmx_audio_t) == 512, "fmx_audio_t");
#endif
