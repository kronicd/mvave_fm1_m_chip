/* Who has the card, and what they do with it: the RP2354's side of the card (FMX_OP_CARD), above sd_spi.c. Plain C,
 * hardware free (the pins and the clock come in as storage_hw_t), host tested (tests/test_storage.c).
 *
 * One owner at a time, whatever the card's switch (U9) says:
 *   STO_FM1     the card is the FM-1's. Nothing here touches SPI1 or GPIO24..27 / 12..15.
 *   STO_ATTACH  the FM-1 handed it over; sd_init is tried (again every STO_RETRY_MS: a card put in later is found).
 *   STO_FATFS   initialised, FatFs mounted: the console's 'l', and whatever else wants the files.
 *   STO_MSC     initialised, shown to the USB host as a drive (usb_msc.c). FatFs is NOT mounted then.
 * The USB host gets the card when it is there (storage_set_usb), hasn't ejected the drive and the console hasn't
 * turned the drive off ('u'); otherwise FatFs does. The change either way goes through a full unmount: the host is
 * told "medium not present" (a media change) before FatFs mounts, and FatFs is unmounted before the host gets it.
 *
 * Two contexts, no locks. Core 1 (storage_step in a loop, storage_core1.c) is the only one that touches the card, SPI1,
 * the pins and FatFs; core 0 (the bus loop, the console, TinyUSB) only posts requests and reads what core 1 published,
 * and never waits for it. The hand-back rule (lcdproto.c asks storage_hold(false) again and again until it says
 * true, and only then flips U9): core 1 finishes the write in hand and ends a multi block write at a block boundary
 * with the stop token (sd_abort), closes the drive's write queue, unmounts, gives the card back as the FM-1 expects
 * it (sd_release: CRC off, not busy), lets the pins go, and only then reports STO_FM1.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "../../common/fmx_proto.h"
#include "sd_spi.h"

#define STO_RETRY_MS 500u              /* between attempts to initialise a card that wouldn't */
#define STO_SETTLE_MS 100u             /* a card just put in is left this long after the socket last read empty before sd_init:
                                        * its contacts bounce, and its supply (R72 / C30) takes a few ms to come up (sim/power_events.sh:
                                        * SD_VDD dips to ~2.2 V as the card's own capacitance charges) */
#define STO_STALL_MS 5000u             /* core 1 silent this long: storage_stalled (the main loop stops feeding the watchdog) */
#define STO_READAHEAD 8u               /* sectors a drive read fetches at once */
#define STO_LIST_MAX 1024u             /* the listing's text */
#define STO_CHUNK 4096u                /* bytes a job moves per storage_step (a few ms: core 1 also runs TinyUSB) */
#define STO_REC_SRAM 32768u            /* the recorder's ring in SRAM when there is no PSRAM (samples, a power of 2: 0.74 s) */
#define STO_REC_PSRAM 131072u          /* ... in PSRAM (samples: 2.97 s) */
#define STO_REC_SYNC 44118u             /* samples between a recording's header updates and f_syncs (1 s): what a card
                                        * pulled mid-take loses at most */
#define STO_REC_MAX 0x7FFFFF00u          /* samples a recording takes at most (~13.5 h): its WAV under 4 GiB, as the 32-bit
                                        * RIFF sizes and FAT32 need */
#define STO_REC_WRITE 1024u            /* samples waiting before the recorder writes (it writes what is there at the end) */

typedef enum { STO_FM1 = 0, STO_ATTACH, STO_FATFS, STO_MSC } sto_state_t;

typedef struct {
    sd_hal_t sd;                       /* the card's bus */
    bool (*acquire)(void *ctx);        /* the pins to SPI1 (false: U9 isn't on the RP2354's side: touch nothing) */
    void (*release)(void *ctx);        /* the pins let go (inputs, SPI off) */
    void *ctx;
} storage_hw_t;

typedef struct {
    uint8_t state;                     /* sto_state_t */
    uint8_t err;                       /* sd_err_t of the last attach */
    uint8_t type;                      /* sd_type_t */
    uint8_t fs_type;                   /* FatFs's FS_FAT12.. FS_EXFAT, 0: no filesystem found / not mounted */
    int fs_err;                        /* FRESULT of the mount */
    bool msc_up;                       /* the drive is presented to the host */
    bool msc_enabled, usb_host, ejected;
    uint32_t sectors, cluster_sectors, attaches;
    char label[24];
    uint32_t n_reads, n_writes, n_crc_retries, n_errors, msc_reads, msc_writes;
    uint8_t cid[16];
} storage_info_t;

/* ---- setup and the core 1 loop ---- */
void storage_init(const storage_hw_t *hw);
void storage_step(void);               /* core 1: one pass (forever, in a loop); host tests call it by hand */
void storage_touch(void);              /* core 1 is alive (storage_step does it) */
void storage_alive(uint32_t now_ms);   /* the same, from inside a long wait: the board's sd_hal_t.ms() calls it */
bool storage_stalled(uint32_t now_ms); /* core 1 started and has been silent for STO_STALL_MS */
void storage_mark_started(void);       /* core 1 is running: storage_stalled now means something */
sd_t *storage_sd(void);                /* diskio.c's card */

/* ---- core 0: the switch's side ---- */
/* the card's switch is (about to be) on the RP2354's side, or must go back: lcdproto's card_hold. want = true starts
 * (or keeps) the attach; want = false asks for the hand-back and returns true only once the card is the FM-1's again
 * (nothing is open, the pins are let go): call it until it does. */
bool storage_hold(bool want);
void storage_get_info(storage_info_t *out);

/* ---- core 0: the USB drive ---- */
void storage_set_usb(bool host_present);   /* the USB host is there (configured): call as it changes, or every pass */
void storage_msc_enable(bool on);          /* the console: the drive on or off (off: FatFs takes the card) */
void storage_msc_eject(bool ejected);      /* the host ejected (true) or loaded (false) the medium: START STOP UNIT */
bool storage_msc_ready(void);              /* the medium is there for the host: reads and writes work */
uint32_t storage_msc_sectors(void);
/* a sector for the host: 1 = in dst, 0 = asked for, ask again, -1 = no medium or the card failed */
int storage_msc_read(uint32_t lba, uint8_t *dst);
/* a sector from the host, taken into the write queue (one deep): 1 = taken, 0 = busy, ask again, -1 = no medium */
int storage_msc_write(uint32_t lba, const uint8_t *src);
bool storage_msc_idle(void);               /* nothing queued for the card */
int storage_msc_flush(void);               /* the queued write: 1 done, 0 still queued, -1 it failed */
/* (the drive's calls may come from any core; usb_dev.c makes them on core 1 and runs storage_step itself while one
 * says 0, so a TinyUSB callback never returns "not ready": that would spin inside tud_task) */
/* the medium changed (hand-over, hand-back, eject, FatFs took it) since the last call: the host must be told */
bool storage_msc_take_changed(void);

/* ---- core 0: FatFs jobs (the console) ---- */
bool storage_list_start(void);             /* the root directory: false if FatFs isn't mounted or a job is running */
int storage_list_poll(const char **text);  /* 1: done (text), 0: running, -1: failed (text says why) */

/* ---- core 0: the FM-1's storage jobs (fmx_proto.h's FMX_OP_FS), run on core 1 ----
 * One job at a time: LIST, LOAD, SAVE, REC (a recording), EDIT. The first four need FatFs to have the card (state STO_FATFS);
 * EDIT works on PSRAM alone and runs whatever the card does. Core 0 posts a job and goes on; it polls storage_job_status.
 * The PSRAM arena belongs to the running job (LOAD and a recording's ring allocate on core 1 or at the post, and a recording
 * gives its ring back); with no job running core 0 may use it (MEM ops, FREE, RESET). A hand-back, a card taken out or the
 * USB drive taking the card ends the job first (storage.c's unmount_fatfs): a recording is finished (its header written, up
 * to FMX_REC_FLUSH_MAX bytes of what it holds still written), a LOAD or SAVE stops at its chunk, the files are closed. */
uint8_t storage_job_start(const fmx_fs_cmd_t *c);   /* FMX_E_OK: taken (or done, for FREE / RESET); else why not; nothing changed */
void storage_job_status(fmx_fs_status_t *out);      /* everything but .rej (lcdproto's) */
/* entries first.. of the last LIST into pg (up to max, FMX_LIST_PAGE at most); pg->err is FMX_E_BUSY / FMX_E_NO_JOB when there is none */
void storage_list_page(unsigned first, unsigned max, fmx_fs_page_t *pg);
/* PSRAM bytes [addr, addr + n) inside what is allocated, while no job runs: FMX_E_OK, BUSY, NO_PSRAM or RANGE */
uint8_t storage_mem_read(uint32_t addr, void *dst, unsigned n);
uint8_t storage_mem_write(uint32_t addr, const void *src, unsigned n);
/* the recorder's ring (core 0 is the one producer): wanted while a recording is taking samples; free room in samples;
 * samples added, with lost = how many the mic lost before them (padded with silence where there is room, counted anyway) */
bool storage_rec_active(void);
unsigned storage_rec_space(void);
void storage_rec_push(const int16_t *s, unsigned n, uint32_t lost);

