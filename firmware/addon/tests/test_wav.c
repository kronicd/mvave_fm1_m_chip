/* wav.c: the RIFF parser the RP2354 runs on a loaded file (FMX_FS_EDIT), and the recorder's header. */
#include <stdio.h>
#include <string.h>

#include "../src/wav.h"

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

static uint8_t buf[4096];
static size_t len;

static void put32(uint32_t v)
{
    for (int i = 0; i < 4; i++)
        buf[len++] = (uint8_t)(v >> (8 * i));
}
static void put16(uint32_t v)
{
    buf[len++] = (uint8_t)v;
    buf[len++] = (uint8_t)(v >> 8);
}
static void begin(void)
{
    memset(buf, 0, sizeof buf);
    len = 0;
    memcpy(buf, "RIFF", 4);
    len = 4;
    put32(0);
    memcpy(buf + len, "WAVE", 4);
    len += 4;
}
static void fmt(unsigned tag, unsigned ch, uint32_t rate, unsigned bits, unsigned extra)   /* extra: bytes after the 16 */
{
    memcpy(buf + len, "fmt ", 4);
    len += 4;
    put32(16 + extra);
    put16(tag);
    put16(ch);
    put32(rate);
    put32(rate * ch * bits / 8);
    put16(ch * bits / 8);
    put16(bits);
    len += extra;
}
static void chunk(const char *id, uint32_t size, uint32_t body_len)    /* body_len bytes of 0x11 after the header (size may lie) */
{
    memcpy(buf + len, id, 4);
    len += 4;
    put32(size);
    memset(buf + len, 0x11, body_len);
    len += body_len;
    if (body_len & 1u)
        len++;
}
static void data(uint32_t size, uint32_t have)          /* a data chunk saying size, with `have` bytes of 0x22.. after it */
{
    memcpy(buf + len, "data", 4);
    len += 4;
    put32(size);
    for (uint32_t i = 0; i < have; i++)
        buf[len++] = (uint8_t)(0x22 + i);
}

int main(void)
{
    wav_info_t w;

    /* the plainest file: 44 bytes of header, 100 mono samples */
    begin();
    fmt(1, 1, 44100, 16, 0);
    data(200, 200);
    CHECK(wav_parse(buf, len, &w) && w.data_off == 44 && w.frames == 100 && w.data_bytes == 200 && w.rate == 44100 && w.channels == 1 &&
              w.bits == 16,
          "plain mono: off %u frames %u", w.data_off, w.frames);

    /* the recorder's own header reads back */
    {
        uint8_t h[WAV_HDR];
        wav_header(h, 44118, 1, 6000);
        CHECK(!memcmp(h, "RIFF", 4) && h[4] == (36 + 6000) % 256 && !memcmp(h + 8, "WAVEfmt ", 8) && !memcmp(h + 36, "data", 4), "header layout");
        memset(buf, 0, sizeof buf);
        memcpy(buf, h, sizeof h);
        CHECK(wav_parse(buf, sizeof h + 6000, &w) && w.data_off == 44 && w.frames == 3000 && w.rate == 44118 && w.channels == 1, "wav_header parses");
        CHECK(wav_parse(buf, sizeof h + 6000 - 1, &w) && w.frames == 2999, "(a file one byte short: a frame less)");
        wav_header(h, 22050, 2, 400);
        memcpy(buf, h, sizeof h);
        CHECK(wav_parse(buf, sizeof h + 400, &w) && w.frames == 100 && w.channels == 2 && w.rate == 22050, "stereo header");
    }

    /* stereo, 22050; chunks before data: JUNK before fmt, an odd-sized LIST (padded) after it */
    begin();
    chunk("JUNK", 5, 5);
    fmt(1, 2, 22050, 16, 0);
    chunk("LIST", 5, 5);
    chunk("fact", 4, 4);
    data(40, 40);
    CHECK(wav_parse(buf, len, &w) && w.frames == 10 && w.channels == 2 && w.rate == 22050 && w.data_bytes == 40 &&
              !memcmp(buf + w.data_off, "\x22\x23", 2),
          "odd chunks, LIST before data: off %u frames %u", w.data_off, w.frames);

    /* a bigger fmt chunk (18 bytes: cbSize), and WAVE_FORMAT_EXTENSIBLE with a PCM subformat */
    begin();
    fmt(1, 1, 8000, 16, 2);
    data(8, 8);
    CHECK(wav_parse(buf, len, &w) && w.frames == 4 && w.rate == 8000, "fmt of 18 bytes");
    begin();
    fmt(0xFFFE, 2, 48000, 16, 24);
    size_t ext = len - 24;                                   /* the 24 extra bytes: cbSize 2, valid bits 2, mask 4, GUID 16 */
    buf[ext + 8] = 1;                                        /* the subformat's first two bytes: PCM */
    data(16, 16);
    CHECK(wav_parse(buf, len, &w) && w.frames == 4 && w.channels == 2 && w.rate == 48000, "extensible, PCM subformat");
    buf[ext + 8] = 3;                                        /* IEEE float */
    CHECK(!wav_parse(buf, len, &w), "extensible, float subformat: rejected");

    /* a data chunk that says more than the file has, or "a stream" (FFFFFFFFh): what is there, whole frames only */
    begin();
    fmt(1, 2, 44100, 16, 0);
    data(1000, 18);
    CHECK(wav_parse(buf, len, &w) && w.data_bytes == 16 && w.frames == 4, "cut short: %u bytes", w.data_bytes);
    begin();
    fmt(1, 1, 44100, 16, 0);
    data(0xFFFFFFFFu, 10);
    CHECK(wav_parse(buf, len, &w) && w.data_bytes == 10 && w.frames == 5, "a stream's FFFFFFFFh");
    begin();
    fmt(1, 1, 44100, 16, 0);
    data(0, 0);
    CHECK(wav_parse(buf, len, &w) && w.frames == 0, "an empty data chunk is a file of no frames");

    /* wrong formats */
    begin();
    fmt(1, 1, 44100, 8, 0);
    data(10, 10);
    CHECK(!wav_parse(buf, len, &w), "8-bit");
    begin();
    fmt(1, 1, 44100, 24, 0);
    data(12, 12);
    CHECK(!wav_parse(buf, len, &w), "24-bit");
    begin();
    fmt(3, 1, 44100, 32, 0);
    data(12, 12);
    CHECK(!wav_parse(buf, len, &w), "float");
    begin();
    fmt(2, 1, 44100, 16, 0);
    data(12, 12);
    CHECK(!wav_parse(buf, len, &w), "ADPCM");
    begin();
    fmt(1, 3, 44100, 16, 0);
    data(12, 12);
    CHECK(!wav_parse(buf, len, &w), "3 channels");
    begin();
    fmt(1, 0, 44100, 16, 0);
    data(12, 12);
    CHECK(!wav_parse(buf, len, &w), "0 channels");
    begin();
    fmt(1, 1, 0, 16, 0);
    data(12, 12);
    CHECK(!wav_parse(buf, len, &w), "rate 0");
    begin();
    data(12, 12);
    fmt(1, 1, 44100, 16, 0);
    CHECK(!wav_parse(buf, len, &w), "data before fmt");
    begin();
    fmt(1, 1, 44100, 16, 0);
    chunk("LIST", 4, 4);
    CHECK(!wav_parse(buf, len, &w), "no data chunk");
    begin();
    fmt(1, 1, 44100, 16, 0);
    CHECK(!wav_parse(buf, len - 6, &w), "cut inside the fmt chunk");
    begin();
    memcpy(buf + len, "fmt ", 4);
    len += 4;
    put32(10);
    len += 10;
    data(4, 4);
    CHECK(!wav_parse(buf, len, &w), "fmt chunk of 10 bytes");
    begin();
    fmt(0xFFFE, 1, 44100, 16, 8);
    data(4, 4);
    CHECK(!wav_parse(buf, len, &w), "extensible fmt chunk too short for its subformat");
    begin();
    fmt(1, 1, 44100, 16, 0);
    data(4, 4);
    memcpy(buf, "RIFX", 4);
    CHECK(!wav_parse(buf, len, &w), "not RIFF");
    memcpy(buf, "RIFF", 4);
    memcpy(buf + 8, "AVI ", 4);
    CHECK(!wav_parse(buf, len, &w), "not WAVE");
    CHECK(!wav_parse(buf, 11, &w) && !wav_parse(buf, 0, &w), "too short");

    /* a chunk whose size runs off the end, and a file of nothing but chunks: no data, no hang */
    begin();
    fmt(1, 1, 44100, 16, 0);
    memcpy(buf + len, "JUNK", 4);
    len += 4;
    put32(0xFFFFFFF0u);
    CHECK(!wav_parse(buf, len, &w), "a chunk that claims 4 GB");
    begin();
    fmt(1, 1, 44100, 16, 0);
    for (unsigned i = 0; i < WAV_CHUNKS_MAX + 4u; i++)
        chunk("JUNK", 0, 0);
    data(4, 4);
    CHECK(!wav_parse(buf, len, &w), "more than %u chunks before the data: given up", WAV_CHUNKS_MAX);

    printf("test_wav: %d checks, %s\n", checks, fails ? "FAILED" : "all passed");
    return fails != 0;
}
