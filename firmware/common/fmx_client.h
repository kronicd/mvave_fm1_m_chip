/* FMX client: the FM-1 side of the addon's protocol (fmx_proto.h), on top of whatever SD driver the firmware has.
 *
 * The firmware supplies four small hooks around its own SPI SD driver (Optimist's sd_mmc.c and fm1-base's
 * device/sd.c have each of them already, under other names). Plain C99; assumes a little-endian CPU (the FM-1's
 * pi32v2 is).
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "fmx_proto.h"

typedef struct {
    /* select the card, send the command (with CRC7), return R1 (0xFF: no answer). The card stays selected. */
    uint8_t (*cmd)(void *ctx, uint8_t idx, uint32_t arg);
    /* wait for the data token, read n bytes and the CRC16; true if the token was 0xFE and the CRC matched */
    bool (*rx_block)(void *ctx, uint8_t *buf, unsigned n);
    /* token 0xFE, 512 bytes, their CRC16; return the data response (& 0x1F: 0x05 accepted) after the busy time */
    uint8_t (*tx_block)(void *ctx, const uint8_t *buf);
    /* deselect */
    void (*end)(void *ctx);
    void *ctx;
} fmx_io_t;

/* Is the card the addon? Reads the CID (CMD10). fw_bcd, if not 0, gets its firmware version (major << 4 | minor). */
bool fmx_detect(const fmx_io_t *io, uint8_t *fw_bcd);

bool fmx_get_info(const fmx_io_t *io, fmx_info_t *info);
bool fmx_command(const fmx_io_t *io, uint8_t cmd, uint32_t arg0);       /* FMX_CMD_*: MIC_START (gain), MIC_STOP, LED */
/* The next mic samples: returns the count (0..FMX_AUDIO_MAX), or -1 on a bus error. a gets the whole block. */
int fmx_read_audio(const fmx_io_t *io, fmx_audio_t *a);
