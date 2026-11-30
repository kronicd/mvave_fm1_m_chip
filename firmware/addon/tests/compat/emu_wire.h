/* The addon as other firmwares' SD drivers see it (emu_wire.c): the emulator (sdemu), its backend on a RAM disk, and
 * the wire between them modelled the way the RP2354 runs it (bus.c):
 *   - the byte sdemu_step() returns for host byte k reaches the host at byte k + 2;
 *   - on a deselect, core 1 restarts the shifter with X = sdemu_idle_byte(), and the first two bytes of the next
 *     selection are that X (0x00 while a write is busy, else 0xFF);
 *   - bytes clocked while deselected go to the LCD: the emulator never sees them;
 *   - the backend (core 0) runs every bk_every bytes; the clock advances one ms every EW_BYTES_PER_MS bytes.
 * Only this small interface is visible to a test, so a foreign driver compiles in its own unit, with its own names. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#define EW_BYTES_PER_MS 1000u   /* ~8 MHz SPI */

void ew_reset(uint32_t sectors, unsigned bk_every, uint32_t init_ms);   /* init_ms > 0: the real card starts late */
uint8_t ew_xfer(uint8_t tx);
void ew_select(bool card);
bool ew_selected(void);
uint32_t ew_ms(void);
uint64_t ew_bytes(void);
void ew_wait_ms(uint32_t ms);                    /* time passing with the LCD on the bus */
uint8_t *ew_disk(void);                          /* the real card's sectors */
uint32_t ew_sectors(void);
void ew_card_out(void);                          /* pulled */
void ew_card_in(void);                           /* put back (ready at once) */
uint32_t ew_stat_crc_errors(void);
uint32_t ew_stat_cmds(void);
uint32_t ew_disk_reads(void), ew_disk_writes(void);
bool ew_mic_running(void);
uint8_t ew_fw_bcd(void);                         /* the CID's PRV: firmware major << 4 | minor */
void ew_fill(uint32_t seed);                     /* the card's sectors set to a seeded pattern */
void ew_damage_tx(uint64_t after);               /* flip a bit in the host's byte that many bytes from now (a line fault) */

extern int ew_fails, ew_checks;
#define EW_CHECK(c, ...)                                                                                               \
    do {                                                                                                               \
        ew_checks++;                                                                                                   \
        if (!(c)) {                                                                                                    \
            ew_fails++;                                                                                                \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                                                \
            printf(__VA_ARGS__);                                                                                       \
            printf("\n");                                                                                              \
        }                                                                                                              \
    } while (0)
int ew_done(const char *name);
