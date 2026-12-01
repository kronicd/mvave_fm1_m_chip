/* Core 1: the FM-1's SD bus. Owns PIO0 (two state machines) and the sdemu engine. */
#pragma once
#include "sdemu.h"

extern sdemu_shared_t g_shared;
extern sdemu_t g_eng;

void bus_init(void);         /* core 0, before multicore_launch_core1: PIO programs and pins */
void bus_core1_main(void);   /* core 1's entry: never returns, interrupts off, runs from RAM */

/* Bytes the bus loop saw while it was too slow (RX FIFO more than one deep): a health counter for the console.
 * bus.c only; the DMA path's counters are bus_report()'s. */
extern volatile uint32_t g_bus_late;

/* One line of the bus's health for the console: what went wrong on the wire, if anything */
void bus_report(void);
