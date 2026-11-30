/* CMD56 pages (../common/fmx_proto.h). Runs on core 0, called by the backend for vrd / vwr. */
#pragma once
#include <stdint.h>

#include "sdemu.h"

#define FW_MAJOR 0
#define FW_MINOR 1

void vendor_read(sdemu_shared_t *sh, uint32_t arg, uint8_t *out);         /* fills a 512-byte block */
void vendor_write(sdemu_shared_t *sh, uint32_t arg, const uint8_t *in);   /* runs a command block */

/* Provided by the board (main.c), or a test */
void board_led_mode(unsigned mode);                                       /* FMX_CMD_LED's arg */
