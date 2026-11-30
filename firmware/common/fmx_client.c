#include "fmx_client.h"

#include <string.h>

bool fmx_detect(const fmx_io_t *io, uint8_t *fw_bcd)
{
    uint8_t cid[16];
    bool ok = io->cmd(io->ctx, 10, 0) == 0 && io->rx_block(io->ctx, cid, 16);
    io->end(io->ctx);
    if (!ok || memcmp(&cid[1], FMX_CID_OID, 2) || memcmp(&cid[3], FMX_CID_PNM, 5))
        return false;
    if (fw_bcd)
        *fw_bcd = cid[8];
    return true;
}

static bool read_page(const fmx_io_t *io, uint8_t page, void *buf)
{
    bool ok = io->cmd(io->ctx, 56, FMX_ARG(page, FMX_DIR_READ)) == 0 && io->rx_block(io->ctx, (uint8_t *)buf, 512);
    io->end(io->ctx);
    return ok && ((const uint8_t *)buf)[4] == page && memcmp(buf, "FMX1", 4) == 0;
}

bool fmx_get_info(const fmx_io_t *io, fmx_info_t *info) { return read_page(io, FMX_PAGE_INFO, info); }

bool fmx_command(const fmx_io_t *io, uint8_t cmd, uint32_t arg0)
{
    fmx_cmd_t c;
    memset(&c, 0, sizeof c);
    c.magic = FMX_MAGIC;
    c.arg[0] = arg0;
    bool ok = io->cmd(io->ctx, 56, FMX_ARG(cmd, FMX_DIR_WRITE)) == 0 && io->tx_block(io->ctx, (const uint8_t *)&c) == 0x05;
    io->end(io->ctx);
    return ok;
}

int fmx_read_audio(const fmx_io_t *io, fmx_audio_t *a)
{
    if (!read_page(io, FMX_PAGE_AUDIO, a))
        return -1;
    return a->count <= FMX_AUDIO_MAX ? (int)a->count : -1;
}
