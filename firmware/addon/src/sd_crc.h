/* CRC7 (commands, CID / CSD) and CRC16-CCITT (data blocks), as the SD spec defines them. */
#pragma once
#include <stddef.h>
#include <stdint.h>

extern uint16_t sd_crc16_table[256];
extern uint8_t sd_crc7_table[256];

void sd_crc_init(void);                                 /* fills sd_crc16_table: call once at start */
uint8_t sd_crc7(const uint8_t *p, size_t n);            /* the 7-bit CRC, not shifted (table driven) */
uint8_t sd_crc7_slow(const uint8_t *p, size_t n);       /* the same, bit by bit: the tests check one against the other */
uint16_t sd_crc16(const uint8_t *p, size_t n);          /* init 0, poly 0x1021, no reflection */

static inline uint16_t sd_crc16_byte(uint16_t crc, uint8_t b)
{
    return (uint16_t)((crc << 8) ^ sd_crc16_table[(uint8_t)((crc >> 8) ^ b)]);
}

/* A register block (CID, CSD) ends in CRC7 << 1 | 1: write it into p[n - 1] over the first n - 1 bytes. */
static inline void sd_reg_seal(uint8_t *p, size_t n) { p[n - 1] = (uint8_t)(sd_crc7(p, n - 1) << 1 | 1u); }
