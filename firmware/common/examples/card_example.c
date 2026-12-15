/* Using the addon's card and PSRAM from FM-1 firmware: an example (fmx_proto.h v2, the storage ops).
 *
 * The card is the FM-1's own until it is handed over, so the order matters, and each step below says why:
 *
 *   1. knock and look      fmx_open, fmx_id's version, a storage status: is there an addon, and one that has these ops?
 *   2. unmount, hand over  the FM-1's FatFs lets go (the RP2354 must be the only one on the card), fmx_card(1), then wait
 *                          until the RP2354 has the card up: its FatFs has mounted it (a card is looked for, 0.5 s apart).
 *   3. use it              LIST the root, LOAD a file into PSRAM and read some of it, RECORD a few seconds of the mic to a WAV.
 *                          The RP2354 does this on its own core: the FM-1 only polls, and every poll renews the lease.
 *   4. hand back           fmx_card(0), then fmx_card_wait: the RP2354 finishes what it has in hand (the WAV is closed), unmounts,
 *                          lets go, and only then switches the card back. Mount again only after that.
 *   5. the PSRAM stays     what was loaded is still there after the hand-back (it is not on the card): read it again.
 *
 * Keep the lease: the knock lasts FMX_LEASE_MS (1 s) after the last op. Anything that talks to the addon renews it (every
 * poll below does); a loop that waits without talking must fmx_keepalive at least every FMX_KEEPALIVE_MS (250 ms): step 3's
 * recording wait does. If the FM-1 goes quiet the RP2354 ends the job, finishes the file and gives the card back by itself.
 *
 * Main loop only (these are LCD transfers), never from an interrupt. Compiled and run by firmware/addon/tests/test_fmx.c
 * against the RP2354's protocol engine, storage and FatFs. */
#include <string.h>

#include "../fmx_client.h"

typedef struct {
    fmx_id_t id;
    unsigned entries;              /* in the root directory */
    fmx_fs_entry_t first;          /* the first of them */
    uint32_t handle, size;         /* the file in PSRAM */
    uint8_t head[16];              /* its first bytes, read while the card was the RP2354's, and again after the hand-back */
    uint8_t head_after[16];
    uint32_t rec_samples, rec_lost;
} fmx_card_report_t;

#define CARD_STEP_MS 100u          /* the recording wait's step: well inside FMX_KEEPALIVE_MS */

/* load_path: a file on the card to load; rec_path: the WAV to record (31 characters at most); rec_ms: how long to record.
 * Returns 0, or an FMX_E_* (the card is handed back and mounted again whenever it got as far as being handed over). */
int fmx_card_example(const fmx_io_t *io, const fmx_fm1card_t *fm1, const char *load_path, const char *rec_path, unsigned rec_ms,
                     fmx_card_report_t *r)
{
    int e;
    memset(r, 0, sizeof *r);

    /* 1. the addon, its version, the storage ops (an older addon answers fmx_id but not these: FMX_E_NO_ANSWER) */
    if (!fmx_open(io, &r->id))
        return FMX_E_NO_ANSWER;
    if (r->id.fw_major < 2 || (r->id.fw_major == 2 && r->id.fw_minor < 1))
        return FMX_E_UNSUPPORTED;
    fmx_fs_status_t s;
    if (!fmx_fs_status(io, &s))
        return FMX_E_NO_ANSWER;
    fmx_led(io, 1);                                         /* the addon's LED on while we work: it shows the hand-over */

    /* a fresh knock doesn't free the PSRAM (it may hold what this firmware wants again), so start clean. NO_PSRAM: carry on
     * with the card alone */
    e = fmx_psram_reset(io);
    bool psram = e == 0;
    if (e && e != FMX_E_NO_PSRAM)
        goto out;

    /* 2. the FM-1 lets go of the card first, then the RP2354 takes it and mounts it */
    fm1->unmount(fm1->ctx);
    fmx_card(io, true);
    e = fmx_fs_card_wait(io, 3000);
    if (e)
        goto back;

    /* 3a. the root directory: the RP2354 reads it on its core, the FM-1 pages through the table (6 entries a read) */
    e = fmx_fs_list(io, "/", &r->entries, 2000);
    if (e)
        goto back;
    if (r->entries) {
        unsigned n;
        e = fmx_fs_list_read(io, 0, &r->first, 1, &n);
        if (e)
            goto back;
    }

    /* 3b. a file into PSRAM (at most 4 MiB), and the first bytes of it by MEM_READ (256 bytes a read at most) */
    if (psram && load_path) {
        e = fmx_fs_load(io, load_path, 4u << 20, &r->handle, &r->size, 10000);
        if (e)
            goto back;
        e = fmx_mem_read(io, r->handle, r->head, r->size < sizeof r->head ? r->size : sizeof r->head);
        if (e)
            goto back;
    }

    /* 3c. record the mic to a WAV: the RP2354 moves the samples into a ring and the file; stop it when the time is up.
     * The keepalive is what holds the lease while there is nothing else to say. */
    if (rec_path && rec_ms) {
        e = fmx_rec_start(io, rec_path, 2, 0);              /* gain 2: a left shift of 2 before the 24 -> 16 bit cut */
        if (e)
            goto back;
        for (unsigned t = 0; t < rec_ms; t += CARD_STEP_MS) {
            fmx_keepalive(io);
            io->delay_us(io->ctx, CARD_STEP_MS * 1000u);    /* (the firmware's UI and audio carry on here) */
        }
        e = fmx_rec_stop(io, &r->rec_samples, &r->rec_lost, 3000);
        if (e == FMX_E_ABORTED)
            e = 0;                                          /* ended early by something else: the WAV is whole all the same */
    }

back:
    /* 4. give it back: the RP2354 closes everything and unmounts first, so wait for it, then (and only then) mount. If it never
     * lets go the card is not touched (the FM-1's driver would fight the RP2354's pins). */
    fmx_card(io, false);
    if (!fmx_card_wait(io, 1000)) {
        e = e ? e : FMX_E_TIMEOUT;
        goto out;
    }
    if (!fm1->mount(fm1->ctx))
        e = e ? e : FMX_E_IO;

    /* 5. the PSRAM kept the file */
    if (!e && r->size)
        e = fmx_mem_read(io, r->handle, r->head_after, r->size < sizeof r->head_after ? r->size : sizeof r->head_after);
out:
    fmx_led(io, 2);                                         /* the default blink again */
    return e;
}
