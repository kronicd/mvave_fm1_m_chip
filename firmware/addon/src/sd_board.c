/* The card's bus on the board (SPI1 through U9's B side) for sd_spi.c and storage.c. Core 1 only. The pins are SPI1's
 * only between acquire and release, and acquire refuses unless GPIO6 (SEL_SD) is driving U9 to the RP2354's side. */
#include "hardware/gpio.h"
#include "hardware/spi.h"
#include "pico/time.h"
#include "pins.h"
#include "sd_board.h"
#include "storage.h"

#define SD_SPI spi1

static void b_cs(void *c, bool sel)
{
    (void)c;
    gpio_put(PIN_SD_CS, !sel);
}

static void b_xfer(void *c, const uint8_t *tx, uint8_t *rx, size_t n)
{
    (void)c;
    if (tx && rx) {
        spi_write_read_blocking(SD_SPI, tx, rx, n);
    } else if (tx) {
        spi_write_blocking(SD_SPI, tx, n);
    } else if (rx) {
        spi_read_blocking(SD_SPI, 0xFF, rx, n);
    } else {
        uint8_t dump[16];
        while (n) {
            size_t k = n < sizeof dump ? n : sizeof dump;
            spi_read_blocking(SD_SPI, 0xFF, dump, k);
            n -= k;
        }
    }
}

static void b_hz(void *c, uint32_t hz)
{
    (void)c;
    spi_set_baudrate(SD_SPI, hz);          /* (at or below hz: 150 MHz / 12 = 12.5 MHz exactly) */
}

static uint32_t b_ms(void *c)
{
    (void)c;
    uint32_t t = to_ms_since_boot(get_absolute_time());
    storage_alive(t);                      /* every wait in sd_spi.c asks the time: core 1 is alive */
    return t;
}

static bool b_present(void *c)
{
    (void)c;
    return gpio_get(PIN_CARD_DET) == CARD_DET_PRESENT_LEVEL;
}

static bool b_acquire(void *c)
{
    (void)c;
    if (!gpio_get_out_level(PIN_SEL_SD) || !gpio_is_dir_out(PIN_SEL_SD))
        return false;                      /* U9 is on the FM-1's side: the B side isn't ours to drive */
    gpio_init(PIN_SD_CS);                  /* CS high (deselected) before it drives */
    gpio_put(PIN_SD_CS, 1);
    gpio_set_dir(PIN_SD_CS, true);
    spi_init(SD_SPI, SD_HZ_INIT);
    spi_set_format(SD_SPI, 8, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);
    gpio_set_function(PIN_SD_SCK, GPIO_FUNC_SPI);
    gpio_set_function(PIN_SD_MOSI, GPIO_FUNC_SPI);
    gpio_set_function(PIN_SD_MISO, GPIO_FUNC_SPI);
    gpio_disable_pulls(PIN_SD_MISO);       /* the board has 10k pull-ups on CMD and DAT0..3 */
    return true;
}

static void b_release(void *c)
{
    (void)c;
    spi_deinit(SD_SPI);
    gpio_deinit(PIN_SD_SCK);               /* function NULL: nothing driven (U9 goes back after this) */
    gpio_deinit(PIN_SD_MOSI);
    gpio_deinit(PIN_SD_MISO);
    gpio_deinit(PIN_SD_CS);
}

const storage_hw_t sd_board_hw = {
    {b_cs, b_xfer, b_hz, b_ms, b_present, 0},
    b_acquire,
    b_release,
    0,
};
