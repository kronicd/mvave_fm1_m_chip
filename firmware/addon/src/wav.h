/* WAV files, both ways: the RIFF header of a file in memory (LOAD, then FMX_FS_EDIT), and the 44-byte header of a
 * recording. Plain C, hardware free, host tested (tests/test_wav.c). 16-bit PCM only, mono or stereo, at any rate. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define WAV_HDR 44u                    /* the header wav_header writes: RIFF, fmt (16 bytes), data */
#define WAV_CHUNKS_MAX 256u            /* chunks looked at before giving up (a file of nothing but chunks) */

typedef struct {
    uint32_t data_off;                 /* the PCM's offset in the file */
    uint32_t data_bytes;               /* its length, whole frames, as far as the file goes (a data chunk cut short, or one that
                                        * claims more (FFFFFFFFh in a stream), is what is there) */
    uint32_t frames, rate;
    uint16_t channels, bits;
} wav_info_t;

/* the file's start .. n bytes: RIFF/WAVE, a fmt chunk (PCM, or WAVE_FORMAT_EXTENSIBLE with a PCM subformat) and then a data
 * chunk, other chunks (LIST, ...) skipped, odd sizes padded. false: anything else (the format is not 16-bit PCM mono or
 * stereo, no data chunk after fmt, a header cut short) */
bool wav_parse(const uint8_t *p, size_t n, wav_info_t *w);
/* a recording's header: mono 16-bit at rate, data_bytes of PCM to follow */
void wav_header(uint8_t h[WAV_HDR], uint32_t rate, uint16_t channels, uint32_t data_bytes);
