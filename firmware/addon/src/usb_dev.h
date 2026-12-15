/* USB (through the tab's cable): a CDC serial port for the console and a mass storage drive that is the card when the
 * RP2354 has it (storage.h: one owner at a time). TinyUSB runs on core 1, beside storage.c, so neither the USB
 * interrupt nor a drive's card access ever holds up the bus loop on core 0. Core 0 only puts console bytes into one
 * ring and takes them out of another (never blocks: what doesn't fit is dropped, as pico_stdio_usb did with
 * PICO_STDIO_USB_STDOUT_TIMEOUT_US=0). */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define USB_CON_TX_RING 1024u
#define USB_CON_RX_RING 64u

void usb_core1_init(void);             /* core 1: TinyUSB up (its interrupt on core 1) */
void usb_core1_task(void);             /* core 1: the stack, the console's bytes both ways, the drive's media changes */

/* core 0 */
unsigned usb_con_write(const char *p, unsigned n);    /* bytes queued (the rest dropped) */
int usb_con_getc(void);                               /* a byte from the host, or -1 */
bool usb_mounted(void);                               /* the host has configured us */
uint32_t usb_con_dropped(void);
