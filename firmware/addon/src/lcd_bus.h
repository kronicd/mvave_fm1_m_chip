/* The FM-1's LCD bus (lcd_bus.pio, DMA) and the switches, feeding lcdproto.c. Core 0. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "lcdproto.h"

void lcd_bus_init(const lp_hw_t *hw);
void lcd_bus_poll(void);               /* call often: everything the FM-1 sent since, decoded and answered */
lp_t *lcd_bus_proto(void);
uint32_t lcd_bus_ring_overruns(void);  /* the receive ring ran over: bytes were lost */
uint32_t lcd_bus_late_replies(void);   /* replies dropped because the FM-1's read began before lcd_tx was armed */
bool lcd_bus_idle(void);               /* LCD_CS is high: the switches may change (lp_hw_t.bus_idle) */

/* the switches, for the console (lcdproto.c works them through lp_hw_t) */
void sw_set_display(bool rp);
void sw_set_card(bool rp);
