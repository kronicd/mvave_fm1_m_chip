#include "vendor.h"

#include <string.h>

#include "../../common/fmx_proto.h"
#include "mic.h"

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static uint32_t get32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

void vendor_read(sdemu_shared_t *sh, uint32_t arg, uint8_t *out)
{
    uint8_t page = (uint8_t)(arg >> 8);
    memset(out, 0, 512);
    put32(out, FMX_MAGIC);
    out[4] = page;
    if (page == FMX_PAGE_AUDIO) {
        /* fmx_audio_t, built byte by byte: the layout is fixed (little endian) whatever the compiler does */
        int16_t s[FMX_AUDIO_MAX];
        uint32_t seq = 0;
        bool over = false;
        unsigned n = mic_running() ? mic_take(s, FMX_AUDIO_MAX, &seq, &over) : 0u;
        out[5] = (uint8_t)((mic_running() ? FMX_AUDIO_RUNNING : 0u) | (over ? FMX_AUDIO_OVERRUN : 0u));
        out[6] = (uint8_t)n;
        out[7] = (uint8_t)(n >> 8);
        put32(&out[8], seq);
        put32(&out[12], mic_level());
        for (unsigned i = 0; i < n; i++) {
            out[16 + 2 * i] = (uint8_t)s[i];
            out[17 + 2 * i] = (uint8_t)((uint16_t)s[i] >> 8);
        }
        return;
    }
    /* FMX_PAGE_INFO, and the answer to an unknown page (page byte tells which was asked) */
    out[5] = FMX_PROTO_VERSION;
    out[6] = FW_MINOR;
    out[7] = FW_MAJOR;
    put32(&out[8], MIC_RATE_MHZ);
    put32(&out[12], FMX_CAP_MIC);
    put32(&out[16], sh->sectors);
    put32(&out[20], sh->stat_cmds);
    put32(&out[24], sh->stat_crc_errors);
    put32(&out[28], sh->write_errors);
    put32(&out[32], mic_dropped());
}

void vendor_write(sdemu_shared_t *sh, uint32_t arg, const uint8_t *in)
{
    (void)sh;
    if (get32(in) != FMX_MAGIC)
        return;                                    /* not ours: ignored */
    uint32_t a0 = get32(&in[4]);
    switch ((uint8_t)(arg >> 8)) {
    case FMX_CMD_MIC_START:
        mic_start(a0 > 8u ? 8u : (unsigned)a0);
        break;
    case FMX_CMD_MIC_STOP:
        mic_stop();
        break;
    case FMX_CMD_LED:
        board_led_mode((unsigned)a0);
        break;
    default:
        break;
    }
}
