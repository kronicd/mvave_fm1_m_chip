/* The real microSD card: carlk3's SDIO driver, card detect, start-up. Core 0. */
#pragma once
#include "backend.h"
#include "sdemu.h"

extern const blockdev_t g_card_bd;

void card_init(void);
void card_task(sdemu_shared_t *sh);   /* call often: insertion, start-up, removal; sets sh->card */
