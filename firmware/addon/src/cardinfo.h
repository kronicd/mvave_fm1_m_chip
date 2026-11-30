/* The registers the FM-1 sees: a CID that names the addon, a CSD 2.0 with the real card's size, an SCR. */
#pragma once
#include <stdint.h>

#include "sdemu.h"

/* Fills sh->cid / csd / scr, their CRC16s and sh->sectors (rounded down to 512 KiB, as CSD 2.0 counts).
 * real_cid: the real card's CID (16 bytes) for its serial number and date, or 0. Call before sh->card = CARD_READY. */
void cardinfo_fill(sdemu_shared_t *sh, uint32_t sectors, const uint8_t *real_cid, uint8_t fw_major, uint8_t fw_minor);
