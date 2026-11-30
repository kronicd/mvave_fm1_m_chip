/* The backend: core 0's side of sdemu_shared_t. It serves the engine's requests from a block device (the real card
 * through carlk3's SDIO driver on the board; a RAM disk in the tests). */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "sdemu.h"

typedef struct {
    bool (*read)(void *ctx, uint32_t sector, uint8_t *buf);          /* true: ok */
    bool (*write)(void *ctx, uint32_t sector, const uint8_t *buf);
    void *ctx;
} blockdev_t;

/* One pass: every pending write, then the CMD56 requests, then every pending read. Returns true if it did anything. */
bool backend_service(sdemu_shared_t *sh, const blockdev_t *bd);
