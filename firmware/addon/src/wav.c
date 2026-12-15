#include "wav.h"

#include <string.h>

static uint32_t rd16(const uint8_t *p) { return (uint32_t)(p[0] | p[1] << 8); }
static uint32_t rd32(const uint8_t *p) { return rd16(p) | rd16(p + 2) << 16; }
static void le16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void le32(uint8_t *p, uint32_t v) { le16(p, v); le16(p + 2, v >> 16); }

bool wav_parse(const uint8_t *p, size_t n, wav_info_t *w)
{
    if (n < 12u || memcmp(p, "RIFF", 4) || memcmp(p + 8, "WAVE", 4))
        return false;
    bool have_fmt = false;
    uint32_t rate = 0, ch = 0, bits = 0;
    uint64_t pos = 12;
    for (unsigned k = 0; k < WAV_CHUNKS_MAX && pos + 8u <= n; k++) {
        const uint8_t *c = p + pos;
        uint64_t size = rd32(c + 4);
        uint64_t body = pos + 8u;
        if (!memcmp(c, "fmt ", 4)) {
            if (size < 16u || body + size > n)
                return false;
            uint32_t tag = rd16(c + 8);
            if (tag == 0xFFFEu) {                      /* extensible: the subformat's first two bytes are the tag */
                if (size < 40u)
                    return false;
                tag = rd16(c + 8 + 24);
            }
            ch = rd16(c + 10);
            rate = rd32(c + 12);
            bits = rd16(c + 22);
            if (tag != 1u || (ch != 1u && ch != 2u) || bits != 16u || rate == 0u)
                return false;
            have_fmt = true;
        } else if (!memcmp(c, "data", 4)) {
            if (!have_fmt)
                return false;                          /* (a data chunk before its fmt can't be read) */
            uint64_t avail = n - body;
            if (size > avail)
                size = avail;                          /* cut short, or a stream's FFFFFFFFh */
            uint32_t fb = ch * 2u;
            w->data_off = (uint32_t)body;
            w->frames = (uint32_t)(size / fb);
            w->data_bytes = w->frames * fb;
            w->rate = rate;
            w->channels = (uint16_t)ch;
            w->bits = (uint16_t)bits;
            return true;
        }
        pos = body + size + (size & 1u);               /* chunks are padded to even */
    }
    return false;
}

void wav_header(uint8_t h[WAV_HDR], uint32_t rate, uint16_t channels, uint32_t data_bytes)
{
    memcpy(h, "RIFF", 4);
    le32(h + 4, 36u + data_bytes);
    memcpy(h + 8, "WAVEfmt ", 8);
    le32(h + 16, 16);                                  /* PCM */
    le16(h + 20, 1);
    le16(h + 22, channels);
    le32(h + 24, rate);
    le32(h + 28, rate * channels * 2u);
    le16(h + 32, channels * 2u);
    le16(h + 34, 16);
    memcpy(h + 36, "data", 4);
    le32(h + 40, data_bytes);
}
