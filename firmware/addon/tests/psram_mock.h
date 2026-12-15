/* psram.h's arena over 1 MiB of plain memory, with the rules of psram.c (tested against its own model in test_psram.c): for
 * the host tests of storage.c (test_storage.c, test_fmx.c). Include it once, in the test's own file. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "../src/psram.h"

static uint8_t pmem[1u << 20];
static size_t pused;
static bool ppresent = true;
uint32_t psram_size(void) { return ppresent ? (uint32_t)sizeof pmem : 0; }
void *psram_alloc(size_t bytes, size_t align)
{
    if (!ppresent || !bytes)
        return 0;
    size_t off = (pused + align - 1u) / align * align;
    if (off > sizeof pmem || bytes > sizeof pmem - off)
        return 0;
    pused = off + bytes;
    return pmem + off;
}
void psram_reset(void) { pused = 0; }
size_t psram_used(void) { return pused; }
size_t psram_available(void) { return ppresent ? sizeof pmem - pused : 0; }
void psram_trim(size_t used)
{
    if (used < pused)
        pused = used;
}
void *psram_at(uint32_t off) { return ppresent && off < sizeof pmem ? pmem + off : 0; }
uint32_t psram_off(const void *p) { return (uint32_t)((const uint8_t *)p - pmem); }
static void pmem_reset(bool present)
{
    pused = 0;
    ppresent = present;
    memset(pmem, 0, sizeof pmem);
}

