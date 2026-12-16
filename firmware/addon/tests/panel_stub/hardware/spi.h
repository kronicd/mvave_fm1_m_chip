/* Just enough of the SDK's spi.h for panel.c on the host (test_panel.c): each byte written goes to spi_sent, with
 * the panel's CS and D/C as they were */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "hardware/gpio.h"
typedef struct spi_inst spi_inst_t;
#define spi0 ((spi_inst_t *)0)
#define SPI_CPOL_0 0
#define SPI_CPHA_0 0
#define SPI_MSB_FIRST 0
static inline unsigned spi_init(spi_inst_t *s, unsigned hz) { (void)s; return hz; }
static inline void spi_set_format(spi_inst_t *s, unsigned b, int pol, int pha, int o)
{
    (void)s; (void)b; (void)pol; (void)pha; (void)o;
}
void spi_write_blocking(spi_inst_t *s, const uint8_t *p, size_t n);
