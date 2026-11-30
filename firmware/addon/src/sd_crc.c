#include "sd_crc.h"

#include "sdemu.h"   /* SDEMU_RAM: sd_crc7 checks commands on core 1 */

uint16_t sd_crc16_table[256];   /* in RAM: the bus loop runs from RAM and must not wait on flash */
uint8_t sd_crc7_table[256];     /* CRC7 of each byte value, left-aligned (crc << 1): one lookup per byte */

static uint8_t crc7_bitwise(const uint8_t *p, size_t n)
{
    uint8_t crc = 0;
    for (size_t i = 0; i < n; i++) {
        uint8_t d = p[i];
        for (int b = 0; b < 8; b++) {
            crc = (uint8_t)(crc << 1);
            if ((d ^ crc) & 0x80u)
                crc ^= 0x09u;
            d = (uint8_t)(d << 1);
        }
    }
    return crc & 0x7Fu;
}

void sd_crc_init(void)
{
    for (unsigned i = 0; i < 256; i++) {
        uint8_t v = (uint8_t)i;
        sd_crc7_table[i] = (uint8_t)(crc7_bitwise(&v, 1) << 1);
    }
    for (unsigned i = 0; i < 256; i++) {
        uint16_t c = (uint16_t)(i << 8);
        for (int b = 0; b < 8; b++)
            c = (uint16_t)((c & 0x8000u) ? ((unsigned)c << 1) ^ 0x1021u : (unsigned)c << 1);
        sd_crc16_table[i] = c;
    }
}

SDEMU_RAM uint8_t sd_crc7(const uint8_t *p, size_t n)
{
    uint8_t crc = 0;                                 /* kept left-aligned: crc << 1 */
    for (size_t i = 0; i < n; i++)
        crc = sd_crc7_table[crc ^ p[i]];
    return crc >> 1;
}

uint8_t sd_crc7_slow(const uint8_t *p, size_t n) { return crc7_bitwise(p, n); }

uint16_t sd_crc16(const uint8_t *p, size_t n)
{
    uint16_t crc = 0;
    for (size_t i = 0; i < n; i++)
        crc = sd_crc16_byte(crc, p[i]);
    return crc;
}
