#include "card.h"

#include <stdio.h>

#include "cardinfo.h"
#include "hardware/gpio.h"
#include "hardware/pio.h"
#include "hw_config.h"
#include "pico/time.h"
#include "pins.h"
#include "sd_card.h"
#include "vendor.h"

/* carlk3's hardware description (hw_config.h): one card, 4-bit SDIO on PIO1. 150 MHz / 6 = 25 MHz, default speed.
 * PIO1 is carlk3's alone: rp2040_sdio_init() calls pio_clear_instruction_memory() on it at every card start-up
 * (insertion included), so a program of ours there would vanish. Ours are on PIO0 (the bus) and PIO2 (the mic).
 * Its DMA channels come from dma_claim_unused_channel(), as ours do, and its DMA_IRQ_1 handler is enabled from
 * core 0 (card_task -> sd.init), in core 0's NVIC only: core 1 runs with interrupts off and never sees it. */
static sd_sdio_if_t sdio_if = {
    .CMD_gpio = PIN_SDIO_CMD,
    .D0_gpio = PIN_SDIO_D0,
    .SDIO_PIO = pio1,
    .DMA_IRQ_num = DMA_IRQ_1,
    .baud_rate = 150 * 1000 * 1000 / 6,
};

static sd_card_t sd = {
    .type = SD_IF_SDIO,
    .sdio_if_p = &sdio_if,
    .use_card_detect = !CARD_DET_IGNORE,
    .card_detect_gpio = PIN_CARD_DET,
    .card_detected_true = CARD_DET_PRESENT_LEVEL,
    .card_detect_use_pull = true,      /* (R26 pulls up on the board as well) */
    .card_detect_pull_hi = true,
};

size_t sd_get_num(void) { return 1; }
sd_card_t *sd_get_by_num(size_t num) { return num == 0 ? &sd : NULL; }

static_assert(PIN_SDIO_CLK == (PIN_SDIO_D0 + 30) % 32, "carlk3's SDIO wants CLK = D0 - 2");

static bool bd_read(void *ctx, uint32_t s, uint8_t *buf)
{
    (void)ctx;
    return sd.read_blocks(&sd, buf, s, 1) == SD_BLOCK_DEVICE_ERROR_NONE;
}

static bool bd_write(void *ctx, uint32_t s, const uint8_t *buf)
{
    (void)ctx;
    return sd.write_blocks(&sd, buf, s, 1) == SD_BLOCK_DEVICE_ERROR_NONE;
}

const blockdev_t g_card_bd = {bd_read, bd_write, 0};

static absolute_time_t next_try;
static absolute_time_t present_since;
static bool was_present;

void card_init(void)
{
    sd_init_driver();
    next_try = get_absolute_time();
}

void card_task(sdemu_shared_t *sh)
{
    bool present = sd_card_detect(&sd);
    if (!present) {
        if (sh->card != CARD_ABSENT) {
            SDEMU_FENCE();
            sh->card = CARD_ABSENT;
            printf("card: out\n");
        }
        was_present = false;
        return;
    }
    if (!was_present) {                              /* debounce: the push-push socket chatters on the way in */
        was_present = true;
        present_since = get_absolute_time();
        if (sh->card == CARD_ABSENT)
            sh->card = CARD_INIT;
        return;
    }
    if (sh->card != CARD_INIT)
        return;
    if (absolute_time_diff_us(present_since, get_absolute_time()) < 100 * 1000 ||
        absolute_time_diff_us(next_try, get_absolute_time()) < 0)
        return;

    DSTATUS st = sd.init(&sd);                       /* blocks a few hundred ms; core 1 answers "still starting" */
    if (st & STA_NOINIT) {
        next_try = make_timeout_time_ms(500);
        printf("card: start-up failed (%02x), retrying\n", st);
        return;
    }
    uint32_t n = sd.get_num_sectors(&sd);
    cardinfo_fill(sh, n, sd.state.CID, FW_MAJOR, FW_MINOR);
    SDEMU_FENCE();
    sh->card = CARD_READY;
    printf("card: ready, %lu sectors (%lu MiB)\n", (unsigned long)n, (unsigned long)(n / 2048u));
}
