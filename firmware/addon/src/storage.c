#include "storage.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "ff.h"
#include "psram.h"
#include "wav.h"

#define FENCE() atomic_thread_fence(memory_order_seq_cst)
#ifndef STO_TEST_BETWEEN
#define STO_TEST_BETWEEN(where) ((void)0)  /* (the host tests run core 0's side here, to try the cross-core orders) */
#endif

static const storage_hw_t *hw;
static sd_t sd;
static FATFS fs;
static FILINFO fno;

/* published by core 1 (written there only), read on core 0 */
static volatile sto_state_t state;
static volatile bool msc_up;
static volatile uint32_t changed_seq;
static volatile uint32_t alive_ms;
static volatile bool started;
static volatile uint8_t last_err;
static volatile int fs_err;
static volatile bool wr_failed;
static volatile uint32_t attaches, msc_reads, msc_writes;
/* core 0 -> core 1 */
static volatile bool want;
static volatile uint32_t want_seq, want_ack; /* core 0 counts each change of want; core 1 echoes the count it acted on, so
                                             * "the card is free" (STO_FM1) is only believed once core 1 has seen the
                                             * let-go: before, it may have read want still set and be about to attach */
static volatile bool usb_host, msc_enabled = false, ejected;   /* (the USB drive off until the console's `u`: a host plugged in for debugging must not take the card from FatFs) */

static uint32_t next_try;
static uint32_t last_empty;                /* when the socket last read empty (STO_SETTLE_MS) */
static bool seen_empty;
static bool pins;                          /* hw->acquire succeeded and hw->release hasn't been called since */

static void let_go(void)
{
    if (pins)
        hw->release(hw->ctx);
    pins = false;
}
static uint32_t changed_seen;

/* the drive's mailbox: one write queued (wr_req 0 free, 1 posted, 2 closed: the drive isn't up), one read request
 * (rd_req 0 none, 1 posted) and the sectors fetched for it */
static atomic_int wr_req, rd_req;
static uint32_t wr_lba;
static uint8_t wr_buf[SD_BLOCK];
static uint32_t rd_lba, rd_first, rd_n;
static bool rd_failed;
static uint8_t rd_buf[STO_READAHEAD * SD_BLOCK];

/* the listing job */
static atomic_int list_req;                /* 0 none, 1 posted, 2 done, 3 failed */
static char list_text[STO_LIST_MAX];

/* ---- the FM-1's jobs (fmx_proto.h, FMX_OP_FS): posted by core 0, run by core 1 a chunk per storage_step ---------------- */
static fmx_fs_cmd_t jreq;                  /* core 0 -> core 1, with job_posted */
static atomic_int job_posted;              /* 0 none, 1 posted (j_state is BUSY from the post) */
/* published: j_state last, after the rest (core 1 writes them; core 0 sets BUSY and clears the rest at the post) */
static volatile uint8_t j_state, j_err, j_kind;
static volatile uint32_t j_handle, j_size, j_done, j_frames, j_rate;
static volatile uint16_t j_ch, j_bits, j_entries;
static volatile bool j_trunc, j_abort;     /* (j_abort: core 0 asks, FMX_FS_ABORT) */
/* core 1's own */
static bool j_active;
static unsigned j_stage;
static FIL jf;
static bool jf_open;
static DIR jdir;
static bool jd_open;
static FILINFO jfno;
static uint8_t *j_ptr;                     /* LOAD / SAVE: the PSRAM */
static size_t j_mark;                      /* LOAD: the arena before it took its place (given back on a failure) */
static bool j_marked;
static fmx_fs_entry_t list_tab[FMX_LIST_MAX];
static volatile unsigned list_n;
static volatile bool list_valid;

/* the recorder: core 0 is the one producer (rec_w, the samples), core 1 the one consumer (rec_r) */
static int16_t rec_sram[STO_REC_SRAM];
static int16_t *rec_ring;
static uint32_t rec_size;                  /* samples, a power of 2 */
static volatile uint32_t rec_w, rec_r;     /* samples in, samples out (they wrap: only the difference counts) */
static volatile bool rec_feed;             /* core 0 should push samples */
static volatile uint32_t rec_lost;         /* core 0's: samples the mic lost, or that found the ring full */
static uint32_t rec_limit, rec_dropped;    /* (a samples limit, 0 none; samples a hand-back didn't write) */
static bool rec_psram;
static size_t rec_mark;
static uint32_t rec_synced;                /* core 1's: j_done at the last rec_sync */

sd_t *storage_sd(void) { return &sd; }

void storage_init(const storage_hw_t *h)
{
    hw = h;
    sd_setup(&sd, &h->sd);
    state = STO_FM1;
    want = false;
    want_seq = want_ack = 0;
    msc_up = false;
    atomic_store(&wr_req, 2);
    atomic_store(&rd_req, 0);
    atomic_store(&list_req, 0);
    atomic_store(&job_posted, 0);
    j_state = FMX_JOB_IDLE;
    j_err = j_kind = 0;
    j_handle = j_size = j_done = j_frames = j_rate = 0;
    j_ch = j_bits = j_entries = 0;
    j_trunc = j_abort = j_active = jf_open = jd_open = j_marked = false;
    j_stage = 0;
    list_valid = false;
    rec_feed = rec_psram = false;
    rec_w = rec_r = rec_lost = rec_dropped = 0;
    rec_ring = 0;
    rd_n = 0;
    changed_seq = changed_seen = 0;
    msc_enabled = false;
    usb_host = ejected = false;
    seen_empty = false;
    attaches = msc_reads = msc_writes = 0;
    last_err = 0;
    fs_err = 0;
    started = false;
    pins = false;
    memset(&fs, 0, sizeof fs);
    storage_touch();
}

void storage_touch(void) { alive_ms = hw->sd.ms(hw->sd.ctx); }
void storage_alive(uint32_t now_ms) { alive_ms = now_ms; }
void storage_mark_started(void)
{
    storage_touch();
    started = true;
}
bool storage_stalled(uint32_t now_ms) { return started && now_ms - alive_ms > STO_STALL_MS; }


static uint8_t fr_err(FRESULT r)
{
    switch (r) {
    case FR_OK:
        return FMX_E_OK;
    case FR_NO_FILE:
    case FR_NO_PATH:
        return FMX_E_NOT_FOUND;
    case FR_INVALID_NAME:
    case FR_INVALID_PARAMETER:
        return FMX_E_ARG;
    case FR_NO_FILESYSTEM:
    case FR_NOT_ENABLED:
        return FMX_E_NO_FS;
    case FR_NOT_READY:
        return FMX_E_NO_CARD;
    default:
        return FMX_E_IO;
    }
}

static void job_end(uint8_t st, uint8_t err)
{
    j_err = err;
    j_active = false;
    j_stage = 0;
    FENCE();
    j_state = st;
}

static void job_pickup(void)               /* a posted job becomes the one being run */
{
    if (!j_active && atomic_load(&job_posted) == 1) {
        FENCE();
        j_active = true;
        j_stage = 0;
        atomic_store(&job_posted, 0);
    }
}

static void job_file_close(bool card_ok)
{
    if (jf_open && card_ok)
        (void)f_close(&jf);
    jf_open = false;                       /* (a card that isn't there: nothing to write it to; unmounting drops the file) */
}

/* the header's sizes as far as the take has got, and the file synced: a card pulled (or the power lost) mid-take
 * leaves a whole WAV of all but the last STO_REC_SYNC samples, where an unsynced file would be 0 bytes long */
static FRESULT rec_sync(void)
{
    uint8_t h[WAV_HDR];
    UINT bw;
    FSIZE_t at = f_tell(&jf);
    wav_header(h, FMX_REC_RATE, 1, j_done * 2u);
    FRESULT r = f_lseek(&jf, 0);
    if (r == FR_OK)
        r = f_write(&jf, h, sizeof h, &bw);
    if (r == FR_OK && bw != sizeof h)
        r = FR_DISK_ERR;
    if (r == FR_OK)
        r = f_lseek(&jf, at);
    if (r == FR_OK)
        r = f_sync(&jf);
    rec_synced = j_done;
    return r;
}

/* the recording ends: what the ring still holds is written (up to cap samples: a hand-back is waiting), then the header's
 * sizes and the close. Then the ring is given back. */
static uint8_t rec_close(bool card_ok, uint32_t cap)
{
    uint8_t e = FMX_E_OK;
    rec_feed = false;                      /* (core 0 may be mid push: the few samples it adds after this are lost with the rest) */
    if (card_ok && jf_open) {
        while (cap) {
            uint32_t avail = rec_w - rec_r;
            if (!avail)
                break;
            uint32_t n = avail < cap ? avail : cap;
            /* Bound each SD replay just as during recording. Keep draining up to the original cap. */
            if (n > STO_CHUNK / 2u)
                n = STO_CHUNK / 2u;
            uint32_t run = rec_size - (rec_r & (rec_size - 1u));
            if (n > run)
                n = run;
            UINT bw;
            if (f_write(&jf, rec_ring + (rec_r & (rec_size - 1u)), n * 2u, &bw) != FR_OK || bw != n * 2u) {
                e = FMX_E_IO;
                break;
            }
            rec_r += n;
            j_done += n;
            cap -= n;
        }
        uint8_t h[WAV_HDR];
        UINT bw;
        wav_header(h, FMX_REC_RATE, 1, j_done * 2u);
        if (f_lseek(&jf, 0) != FR_OK || f_write(&jf, h, sizeof h, &bw) != FR_OK || bw != sizeof h)
            e = e ? e : FMX_E_IO;
        if (f_close(&jf) != FR_OK)
            e = e ? e : FMX_E_IO;
        jf_open = false;
    } else {
        job_file_close(false);
    }
    rec_dropped += rec_w - rec_r;
    rec_r = rec_w;
    j_size = j_done * 2u;
    if (rec_psram)
        psram_trim(rec_mark);
    rec_psram = false;
    rec_ring = 0;
    return e;
}

/* the job ends now, before the card goes (a hand-back, the USB drive, the card pulled): cleanly if the card is still there */
static void job_abort(uint8_t why, bool card_ok, uint32_t rec_cap)
{
    job_pickup();
    if (!j_active || jreq.cmd == FMX_FS_EDIT)      /* (an EDIT needs no card: it runs on) */
        return;
    switch (jreq.cmd) {
    case FMX_FS_LIST:
        if (jd_open && card_ok)
            (void)f_closedir(&jdir);
        jd_open = false;
        list_valid = false;
        break;
    case FMX_FS_LOAD:
        job_file_close(card_ok);
        if (j_marked)
            psram_trim(j_mark);
        j_marked = false;
        j_handle = j_size = 0;
        break;
    case FMX_FS_SAVE:
        job_file_close(card_ok);           /* (the file stays as far as it got) */
        break;
    case FMX_FS_REC_START: {
        uint8_t e = rec_close(card_ok, rec_cap);
        job_end(FMX_JOB_ERROR, e ? e : why);   /* (the WAV is whole: ABORTED says it ended early) */
        return;
    }
    default:
        break;
    }
    job_end(FMX_JOB_ERROR, why);
}

static void job_step(void)
{
    job_pickup();
    if (!j_active)
        return;
    uint8_t k = jreq.cmd;
    if (k != FMX_FS_EDIT && state != STO_FATFS) {      /* the card went (or never was ours) before the job could start */
        job_abort(state == STO_MSC ? FMX_E_USB : state == STO_FM1 ? FMX_E_NOT_OURS : FMX_E_NO_CARD, false, 0);
        return;
    }
    if (j_abort && k != FMX_FS_REC_START) {
        job_abort(FMX_E_ABORTED, true, 0);
        return;
    }
    switch (k) {
    case FMX_FS_LIST: {
        if (j_stage == 0) {
            FRESULT r = f_opendir(&jdir, jreq.path[0] ? jreq.path : "/");
            if (r != FR_OK) {
                job_end(FMX_JOB_ERROR, fr_err(r));
                return;
            }
            jd_open = true;
            list_n = 0;
            j_stage = 1;
            return;
        }
        for (unsigned i = 0; i < 16u; i++) {            /* (a few entries a step) */
            FRESULT r = f_readdir(&jdir, &jfno);
            if (r != FR_OK || jfno.fname[0] == 0) {
                (void)f_closedir(&jdir);
                jd_open = false;
                if (r != FR_OK) {
                    job_end(FMX_JOB_ERROR, fr_err(r));
                    return;
                }
                j_entries = (uint16_t)list_n;
                list_valid = true;
                job_end(FMX_JOB_DONE, FMX_E_OK);
                return;
            }
            if (list_n >= FMX_LIST_MAX) {               /* more than the table keeps: say so, stop */
                j_trunc = true;
                (void)f_closedir(&jdir);
                jd_open = false;
                j_entries = (uint16_t)list_n;
                list_valid = true;
                job_end(FMX_JOB_DONE, FMX_E_OK);
                return;
            }
            fmx_fs_entry_t *e = &list_tab[list_n++];
            memset(e, 0, sizeof *e);
            e->size = jfno.fsize > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)jfno.fsize;
            e->flags = (uint8_t)((jfno.fattrib & AM_DIR ? FMX_ENT_DIR : 0) | (strlen(jfno.fname) >= FMX_NAME_MAX ? FMX_ENT_TRUNC : 0));
            strncpy(e->name, jfno.fname, FMX_NAME_MAX - 1u);
        }
        break;
    }
    case FMX_FS_LOAD:
        if (j_stage == 0) {
            FRESULT r = f_open(&jf, jreq.path, FA_READ);
            if (r != FR_OK) {
                job_end(FMX_JOB_ERROR, fr_err(r));
                return;
            }
            jf_open = true;
            uint32_t size = f_size(&jf) > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)f_size(&jf);
            j_mark = psram_used();
            j_marked = true;
            j_ptr = 0;
            if ((jreq.a && size > jreq.a) || (size && !(j_ptr = psram_alloc(size, 64)))) {
                job_file_close(true);
                j_marked = false;
                job_end(FMX_JOB_ERROR, FMX_E_NO_MEM);
                return;
            }
            j_handle = j_ptr ? psram_off(j_ptr) : (uint32_t)j_mark;
            j_size = size;
            j_done = 0;
            j_stage = 1;
            return;
        } else {
            uint32_t n = j_size - j_done;
            if (n > STO_CHUNK)
                n = STO_CHUNK;
            UINT br = 0;
            if (n && (f_read(&jf, j_ptr + j_done, n, &br) != FR_OK || br != n)) {
                job_file_close(true);
                psram_trim(j_mark);
                j_marked = false;
                job_end(FMX_JOB_ERROR, FMX_E_IO);
                return;
            }
            j_done += n;
            if (j_done == j_size) {
                FRESULT r = f_close(&jf);
                jf_open = false;
                j_marked = false;
                if (r != FR_OK) {
                    psram_trim(j_mark);
                    job_end(FMX_JOB_ERROR, FMX_E_IO);
                } else {
                    job_end(FMX_JOB_DONE, FMX_E_OK);
                }
            }
        }
        break;
    case FMX_FS_SAVE:
        if (j_stage == 0) {
            FRESULT r = f_open(&jf, jreq.path, FA_WRITE | FA_CREATE_ALWAYS);
            if (r != FR_OK) {
                job_end(FMX_JOB_ERROR, fr_err(r));
                return;
            }
            jf_open = true;
            j_ptr = psram_at(jreq.a);
            j_size = jreq.b;
            j_done = 0;
            j_stage = 1;
            return;
        } else {
            uint32_t n = j_size - j_done;
            if (n > STO_CHUNK)
                n = STO_CHUNK;
            UINT bw = 0;
            if (f_write(&jf, j_ptr + j_done, n, &bw) != FR_OK || bw != n) {
                job_file_close(true);
                job_end(FMX_JOB_ERROR, FMX_E_IO);
                return;
            }
            j_done += n;
            if (j_done == j_size) {
                FRESULT r = f_close(&jf);
                jf_open = false;
                job_end(r == FR_OK ? FMX_JOB_DONE : FMX_JOB_ERROR, r == FR_OK ? FMX_E_OK : FMX_E_IO);
            }
        }
        break;
    case FMX_FS_REC_START: {
        if (j_stage == 0) {
            uint8_t h[WAV_HDR];
            UINT bw;
            FRESULT r = f_open(&jf, jreq.path, FA_WRITE | FA_CREATE_ALWAYS);
            if (r == FR_OK) {
                jf_open = true;
                wav_header(h, FMX_REC_RATE, 1, 0);      /* (the sizes are written at the end) */
                if (f_write(&jf, h, sizeof h, &bw) != FR_OK || bw != sizeof h)
                    r = FR_DISK_ERR;
            }
            if (r != FR_OK) {
                (void)rec_close(true, 0);
                job_end(FMX_JOB_ERROR, fr_err(r));
                return;
            }
            j_done = 0;
            rec_synced = 0;
            j_stage = 1;
            return;
        }
        if (j_abort) {                                  /* (the FM-1's own ABORT: nothing waits, all of it written) */
            job_abort(FMX_E_ABORTED, true, UINT32_MAX);
            return;
        }
        bool feed = rec_feed;                           /* (feed, then the count: core 0 pushes, then clears the feed, */
        FENCE();                                        /* so a stop seen here comes with every sample before it) */
        STO_TEST_BETWEEN(1);
        uint32_t avail = rec_w - rec_r;
        if (!feed && avail == 0) {                      /* stopped (or the limit reached) and everything written */
            uint8_t e = rec_close(true, 0);
            job_end(e ? FMX_JOB_ERROR : FMX_JOB_DONE, e);
            return;
        }
        if (avail >= STO_REC_WRITE || (!feed && avail)) {
            uint32_t n = avail > STO_CHUNK / 2u ? STO_CHUNK / 2u : avail;
            uint32_t run = rec_size - (rec_r & (rec_size - 1u));
            if (n > run)
                n = run;
            UINT bw;
            if (f_write(&jf, rec_ring + (rec_r & (rec_size - 1u)), n * 2u, &bw) != FR_OK || bw != n * 2u) {
                uint8_t e = rec_close(true, 0);
                job_end(FMX_JOB_ERROR, e ? e : FMX_E_IO);
                return;
            }
            rec_r += n;
            j_done += n;
            j_size = j_done * 2u;
            if (j_done - rec_synced >= STO_REC_SYNC && rec_sync() != FR_OK) {
                uint8_t e = rec_close(true, 0);         /* (a card pulled mid-take keeps all but the last second) */
                job_end(FMX_JOB_ERROR, e ? e : FMX_E_IO);
                return;
            }
        }
        break;
    }
    case FMX_FS_EDIT: {
        uint8_t *p = psram_at(jreq.a);
        wav_info_t w;
        if (!p || !wav_parse(p, jreq.b, &w)) {
            job_end(FMX_JOB_ERROR, FMX_E_FORMAT);
            return;
        }
        uint32_t fb = w.channels * 2u, start = 0, end = 0;
        if (jreq.n == FMX_EDIT_TRIM) {
            start = jreq.c;
            end = jreq.d;
            if (jreq.flags & FMX_EDIT_MS) {
                uint64_t s = (uint64_t)jreq.c * w.rate / 1000u, e = (uint64_t)jreq.d * w.rate / 1000u;
                start = s > w.frames ? w.frames : (uint32_t)s;
                end = e > w.frames ? w.frames : (uint32_t)e;
            }
            if ((uint64_t)start + end >= w.frames) {    /* nothing would be left */
                job_end(FMX_JOB_ERROR, FMX_E_RANGE);
                return;
            }
        }
        j_handle = jreq.a + w.data_off + start * fb;
        j_frames = w.frames - start - end;
        j_size = j_frames * fb;
        j_rate = w.rate;
        j_ch = w.channels;
        j_bits = w.bits;
        job_end(FMX_JOB_DONE, FMX_E_OK);
        break;
    }
    default:
        job_end(FMX_JOB_ERROR, FMX_E_UNSUPPORTED);
        break;
    }
}

/* ---- core 1 ----------------------------------------------------------------------------------------------------- */
static bool owner_msc(void) { return usb_host && msc_enabled && !ejected; }

static void mark_changed(void)
{
    FENCE();
    changed_seq++;
}

static void unmount_fatfs(uint8_t why, bool card_ok)
{
    job_abort(why, card_ok, FMX_REC_FLUSH_MAX / 2u);   /* (the files closed before FatFs lets go; a hand-back waits) */
    if (fs.fs_type)
        (void)f_mount(0, "", 0);           /* (nothing is open between jobs: no file is left half written) */
    fs.fs_type = 0;
    fs_err = FR_NOT_ENABLED;
    if (atomic_load(&list_req) == 1) {     /* a listing asked for, now moot */
        strcpy(list_text, "the card went away");
        atomic_store(&list_req, 3);
    }
}

static void mount_fatfs(void)
{
    FRESULT r = f_mount(&fs, "", 1);
    fs_err = r;
    state = STO_FATFS;
}

static void enter_msc(void)
{
    rd_n = 0;
    rd_failed = false;
    wr_failed = false;
    atomic_store(&rd_req, 0);
    atomic_store(&wr_req, 0);
    FENCE();
    state = STO_MSC;
    msc_up = true;
    mark_changed();
}

static void run_write(void)
{
    sd_err_t e = sd_write(&sd, wr_lba, wr_buf, 1);
    if (e != SD_OK)
        wr_failed = true;
    else
        msc_writes++;
    if (wr_lba + 1u > rd_first && wr_lba < rd_first + rd_n)
        rd_n = 0;                          /* the read-ahead is stale */
    FENCE();
}

/* the drive goes away: the host is told first (msc_up), the write in hand is finished, then the queue is closed */
static void leave_msc(void)
{
    msc_up = false;
    FENCE();
    for (;;) {
        int exp = 0;
        if (atomic_compare_exchange_strong(&wr_req, &exp, 2))
            break;
        if (exp == 1) {
            run_write();
            atomic_store(&wr_req, 0);
        } else {
            break;                         /* already closed */
        }
    }
    atomic_store(&rd_req, 0);
    rd_n = 0;
    mark_changed();
}

static void detach(void)
{
    bool card_there = !hw->sd.present || hw->sd.present(hw->sd.ctx);
    if (state == STO_MSC)
        leave_msc();
    else if (state == STO_FATFS)
        unmount_fatfs(FMX_E_ABORTED, card_there);
    if (sd_ready(&sd) && card_there)
        (void)sd_release(&sd);             /* never fails the hand-back: the FM-1 deals with a card that's stuck */
    else
        sd.type = SD_TYPE_NONE;
    sd.abort = false;
    let_go();
    ejected = false;
    FENCE();
    state = STO_FM1;
}

static void attach(uint32_t now)
{
    if (!hw->acquire(hw->ctx))
        return;                            /* U9 isn't ours (yet): the pins stay untouched */
    pins = true;
    sd_err_t e;
    if (hw->sd.present && !hw->sd.present(hw->sd.ctx))
        e = SD_E_NOCARD;
    else if (seen_empty && (int32_t)(now - last_empty) < (int32_t)STO_SETTLE_MS) {
        let_go();                          /* just put in: let its contacts and its supply settle first */
        next_try = last_empty + STO_SETTLE_MS;
        return;
    } else
        e = sd_init(&sd);
    last_err = (uint8_t)e;
    if (e != SD_OK) {
        let_go();
        next_try = now + (e == SD_E_ABORT ? 0u : STO_RETRY_MS);
        return;
    }
    attaches++;
    if (owner_msc())
        enter_msc();
    else
        mount_fatfs();
}

/* the card was taken out of the socket while it was ours */
static void card_lost(uint32_t now)
{
    if (state == STO_MSC)
        leave_msc();
    else if (state == STO_FATFS)
        unmount_fatfs(FMX_E_NO_CARD, false);
    sd.type = SD_TYPE_NONE;
    let_go();
    last_err = SD_E_NOCARD;
    state = STO_ATTACH;
    next_try = now + STO_RETRY_MS;
}

static void run_list(void)
{
    DIR dir;
    unsigned n = 0, len = 0;
    list_text[0] = 0;
    FRESULT r = f_opendir(&dir, "/");
    while (r == FR_OK) {
        r = f_readdir(&dir, &fno);
        if (r != FR_OK || fno.fname[0] == 0)
            break;
        if (len + 64u + 16u > sizeof list_text) {
            len += (unsigned)snprintf(list_text + len, sizeof list_text - len, "  ...\n");
            break;
        }
        if (fno.fattrib & AM_DIR)
            len += (unsigned)snprintf(list_text + len, sizeof list_text - len, "  %-40.40s <DIR>\n", fno.fname);
        else
            len += (unsigned)snprintf(list_text + len, sizeof list_text - len, "  %-40.40s %lu\n", fno.fname,
                                      (unsigned long)fno.fsize);
        n++;
    }
    if (r == FR_OK)
        (void)snprintf(list_text + len, sizeof list_text - len, "%u entries\n", n);
    else
        (void)snprintf(list_text, sizeof list_text, "FatFs error %d\n", (int)r);
    (void)f_closedir(&dir);
    atomic_store(&list_req, r == FR_OK ? 2 : 3);
}

static void service_msc(void)
{
    if (atomic_load(&wr_req) == 1) {       /* writes first: a read after it must see it */
        run_write();
        atomic_store(&wr_req, 0);
    }
    if (atomic_load(&rd_req) == 1) {
        uint32_t n = sd.sectors - rd_lba;
        if (rd_lba >= sd.sectors)
            n = 0;
        if (n > STO_READAHEAD)
            n = STO_READAHEAD;
        sd_err_t e = n ? sd_read(&sd, rd_lba, rd_buf, n) : SD_E_RANGE;
        rd_failed = e != SD_OK;
        rd_first = rd_lba;
        rd_n = e == SD_OK ? n : 0;
        if (e == SD_OK)
            msc_reads += n;
        FENCE();
        atomic_store(&rd_req, 0);
    }
}

static void storage_step_as(bool w);

void storage_step(void)
{
    storage_touch();
    uint32_t seq = want_seq;
    FENCE();
    bool w = want;
    FENCE();
    STO_TEST_BETWEEN(2);
    storage_step_as(w);
    FENCE();
    want_ack = seq;                        /* (everything this step did, it did knowing want as of seq) */
}

static void storage_step_as(bool w)
{
    if (!w) {
        if (state != STO_FM1)
            detach();
        job_step();                        /* (an EDIT still runs: it needs no card; a card job found no card and fails) */
        return;
    }
    uint32_t now = hw->sd.ms(hw->sd.ctx);
    if (hw->sd.present && !hw->sd.present(hw->sd.ctx)) {
        last_empty = now;
        seen_empty = true;
    }
    switch (state) {
    case STO_FM1:
        state = STO_ATTACH;
        next_try = now;
        /* fall through */
    case STO_ATTACH:
        if ((int32_t)(now - next_try) >= 0)
            attach(now);
        break;
    case STO_FATFS:
    case STO_MSC:
        if (hw->sd.present && !hw->sd.present(hw->sd.ctx)) {
            card_lost(now);
        } else if (state == STO_FATFS && owner_msc()) {
            unmount_fatfs(FMX_E_USB, true);    /* FatFs lets go first, then the host gets the card */
            enter_msc();
        } else if (state == STO_MSC && !owner_msc()) {
            leave_msc();                   /* the host is told "no medium", its write finished, then FatFs mounts */
            mount_fatfs();
        } else if (state == STO_MSC) {
            service_msc();
            if (!sd_ready(&sd)) {          /* a failed recovery (another card, or none): withdraw the medium, so the host
                                            * drops its caches, and attach afresh (issue #7) */
                card_lost(now);
                last_err = SD_E_NOINIT;
            }
        } else if (atomic_load(&list_req) == 1) {
            if (fs.fs_type) {
                run_list();
            } else {
                strcpy(list_text, "no filesystem\n");
                atomic_store(&list_req, 3);
            }
        }
        break;
    }
    job_step();
    /* Recovery can lose the card during a FatFs job even while card detect stays asserted. */
    if (state == STO_FATFS && !sd_ready(&sd)) {
        card_lost(hw->sd.ms(hw->sd.ctx));
        last_err = SD_E_NOINIT;
    }
}

/* ---- core 0 ----------------------------------------------------------------------------------------------------- */
bool storage_hold(bool w)
{
    if (w) {
        if (!want) {
            sd.abort = false;
            FENCE();
            want = true;
            FENCE();
            want_seq++;
        }
        return true;
    }
    if (want) {
        want = false;
        if (!(state == STO_FATFS && j_state == FMX_JOB_BUSY && j_kind != FMX_FS_EDIT))
            sd_abort(&sd);                 /* a multi block transfer ends at its next block boundary (a FatFs job's chunk, a few
                                            * ms, is let finish: core 1 closes its files first, and that needs the card) */
        FENCE();
        want_seq++;
    }
    uint32_t seq = want_seq;
    FENCE();
    return want_ack == seq && state == STO_FM1;   /* (core 1 has stepped since the let-go, and is on the FM-1's side) */
}

void storage_set_usb(bool host)
{
    if (!host)
        ejected = false;
    usb_host = host;
}

void storage_msc_enable(bool on)
{
    msc_enabled = on;
    if (on)
        ejected = false;
}

void storage_msc_eject(bool e) { ejected = e; }
bool storage_msc_ready(void) { return msc_up; }
uint32_t storage_msc_sectors(void) { return msc_up ? sd.sectors : 0; }
bool storage_msc_idle(void) { return atomic_load(&wr_req) != 1 && atomic_load(&rd_req) == 0; }

bool storage_msc_take_changed(void)
{
    uint32_t c = changed_seq;
    FENCE();
    if (c == changed_seen)
        return false;
    changed_seen = c;
    return true;
}

int storage_msc_read(uint32_t lba, uint8_t *dst)
{
    if (!msc_up)
        return -1;
    if (wr_failed) {
        wr_failed = false;
        return -1;
    }
    if (atomic_load(&wr_req) == 1 || atomic_load(&rd_req) == 1)
        return 0;                          /* a queued write lands first; a read is out */
    FENCE();
    if (rd_failed) {
        rd_failed = false;
        return -1;
    }
    if (lba >= rd_first && lba - rd_first < rd_n) {
        memcpy(dst, rd_buf + (size_t)(lba - rd_first) * SD_BLOCK, SD_BLOCK);
        return 1;
    }
    rd_lba = lba;
    FENCE();
    atomic_store(&rd_req, 1);
    return 0;
}

int storage_msc_flush(void)
{
    if (atomic_load(&wr_req) == 1)
        return 0;
    FENCE();
    if (wr_failed) {
        wr_failed = false;
        return -1;
    }
    return 1;
}

int storage_msc_write(uint32_t lba, const uint8_t *src)
{
    if (!msc_up)
        return -1;
    if (wr_failed) {
        wr_failed = false;
        return -1;
    }
    int cur = atomic_load(&wr_req);
    if (cur == 2)
        return -1;
    if (cur != 0)
        return 0;
    wr_lba = lba;
    memcpy(wr_buf, src, SD_BLOCK);
    FENCE();
    int exp = 0;
    if (!atomic_compare_exchange_strong(&wr_req, &exp, 1))
        return exp == 2 ? -1 : 0;          /* the drive closed meanwhile: the host is told so already */
    return 1;
}

bool storage_list_start(void)
{
    if (state != STO_FATFS || !fs.fs_type || atomic_load(&list_req) != 0)
        return false;
    atomic_store(&list_req, 1);
    return true;
}

int storage_list_poll(const char **text)
{
    int r = atomic_load(&list_req);
    if (r < 2)
        return 0;
    FENCE();
    *text = list_text;
    atomic_store(&list_req, 0);            /* (the text stays put until the next start) */
    return r == 2 ? 1 : -1;
}

void storage_get_info(storage_info_t *o)
{
    memset(o, 0, sizeof *o);
    o->state = (uint8_t)state;
    o->err = last_err;
    o->type = (uint8_t)sd.type;
    o->fs_type = state == STO_FATFS ? fs.fs_type : 0;
    o->fs_err = fs_err;
    o->msc_up = msc_up;
    o->msc_enabled = msc_enabled;
    o->usb_host = usb_host;
    o->ejected = ejected;
    o->sectors = sd.type != SD_TYPE_NONE ? sd.sectors : 0;
    o->cluster_sectors = o->fs_type ? fs.csize : 0;
    o->attaches = attaches;
    o->n_reads = sd.n_reads;
    o->n_writes = sd.n_writes;
    o->n_crc_retries = sd.n_crc_retries;
    o->n_errors = sd.n_errors;
    o->msc_reads = msc_reads;
    o->msc_writes = msc_writes;
    memcpy(o->cid, sd.cid, sizeof o->cid);
}

/* ---- core 0: the FM-1's jobs ------------------------------------------------------------------------------------ */
static uint8_t card_err(void)
{
    switch (state) {
    case STO_FM1:
        return FMX_E_NOT_OURS;
    case STO_ATTACH:
        return FMX_E_NO_CARD;
    case STO_MSC:
        return FMX_E_USB;
    default:
        return fs.fs_type ? FMX_E_OK : FMX_E_NO_FS;
    }
}

static bool path_ok(const fmx_fs_cmd_t *c, bool empty_ok)
{
    return memchr(c->path, 0, FMX_PATH_MAX) && (empty_ok || c->path[0]);
}

uint8_t storage_job_start(const fmx_fs_cmd_t *c)
{
    uint8_t k = c->cmd;
    bool busy = j_state == FMX_JOB_BUSY;
    switch (k) {
    case FMX_FS_ABORT:
        if (!busy)
            return FMX_E_NO_JOB;
        j_abort = true;                    /* (a recording stops; the others at their next chunk) */
        return FMX_E_OK;
    case FMX_FS_REC_STOP:
        if (!busy || j_kind != FMX_FS_REC_START)
            return FMX_E_NO_JOB;
        rec_feed = false;                  /* (core 1 writes what is in the ring, the header, and closes) */
        return FMX_E_OK;
    case FMX_FS_FREE:
    case FMX_FS_RESET:
        if (busy)
            return FMX_E_BUSY;
        if (!psram_size())
            return FMX_E_NO_PSRAM;
        if (k == FMX_FS_RESET)
            psram_reset();
        else if (c->a > psram_used())
            return FMX_E_RANGE;
        else
            psram_trim(c->a);
        return FMX_E_OK;
    case FMX_FS_LIST:
    case FMX_FS_LOAD:
    case FMX_FS_SAVE:
    case FMX_FS_REC_START:
    case FMX_FS_EDIT:
        break;
    default:
        return FMX_E_ARG;
    }
    if (busy)
        return FMX_E_BUSY;
    if (k == FMX_FS_EDIT) {
        if (!psram_size())
            return FMX_E_NO_PSRAM;
        if (c->n > FMX_EDIT_REVERSE)
            return FMX_E_ARG;
        if (c->n != FMX_EDIT_INFO && c->n != FMX_EDIT_TRIM)
            return FMX_E_UNSUPPORTED;
        if ((uint64_t)c->a + c->b > psram_used() || c->b < 12u)
            return FMX_E_RANGE;
    } else {
        uint8_t e = card_err();
        if (e)
            return e;
        if (!path_ok(c, k == FMX_FS_LIST))
            return FMX_E_ARG;
        if ((k == FMX_FS_LOAD || k == FMX_FS_SAVE) && !psram_size())
            return FMX_E_NO_PSRAM;
        if (k == FMX_FS_SAVE && (c->b == 0 || (uint64_t)c->a + c->b > psram_used()))
            return FMX_E_RANGE;
    }
    jreq = *c;
    j_kind = k;
    j_err = 0;
    j_handle = j_size = j_done = j_frames = j_rate = 0;
    j_ch = j_bits = j_entries = 0;
    j_trunc = j_abort = false;
    if (k == FMX_FS_LIST)
        list_valid = false;
    if (k == FMX_FS_REC_START) {           /* (the ring: core 0 has the arena while no job runs) */
        rec_psram = false;
        if (psram_size() && psram_available() >= STO_REC_PSRAM * 2u + 64u) {
            rec_mark = psram_used();
            void *p = psram_alloc(STO_REC_PSRAM * 2u, 64);
            if (p) {
                rec_ring = p;
                rec_size = STO_REC_PSRAM;
                rec_psram = true;
            }
        }
        if (!rec_psram) {
            rec_ring = rec_sram;
            rec_size = STO_REC_SRAM;
        }
        rec_w = rec_r = rec_lost = rec_dropped = 0;
        rec_limit = c->a && c->a < STO_REC_MAX ? c->a : STO_REC_MAX;   /* (a WAV's sizes are 32 bits, FAT32's files too) */
        FENCE();
        rec_feed = true;
    }
    FENCE();
    j_state = FMX_JOB_BUSY;
    atomic_store(&job_posted, 1);
    return FMX_E_OK;
}

void storage_job_status(fmx_fs_status_t *o)
{
    memset(o, 0, sizeof *o);
    o->state = j_state;
    FENCE();
    o->err = j_err;
    o->kind = j_kind;
    o->card = state == STO_ATTACH ? FMX_CARD_ATTACH : state == STO_FATFS ? FMX_CARD_FATFS : state == STO_MSC ? FMX_CARD_USB : FMX_CARD_FM1;
    o->flags = j_trunc ? FMX_FSF_TRUNC : 0;
    o->entries = j_entries;
    o->psram_size = psram_size();
    o->psram_free = (uint32_t)psram_available();
    o->handle = j_handle;
    o->size = j_size;
    o->done = j_done;
    o->lost = rec_lost + rec_dropped;
    o->frames = j_frames;
    o->rate = j_rate;
    o->channels = j_ch;
    o->bits = j_bits;
    if (j_kind == FMX_FS_REC_START) {
        o->rate = FMX_REC_RATE;
        o->channels = 1;
        o->bits = 16;
    }
}

void storage_list_page(unsigned first, unsigned max, fmx_fs_page_t *pg)
{
    memset(pg, 0, sizeof *pg);
    if (j_state == FMX_JOB_BUSY) {
        pg->err = FMX_E_BUSY;
        return;
    }
    if (!list_valid) {
        pg->err = FMX_E_NO_JOB;
        return;
    }
    unsigned total = list_n;
    pg->total = (uint16_t)total;
    pg->flags = j_trunc ? FMX_FSF_TRUNC : 0;
    if (max > FMX_LIST_PAGE)
        max = FMX_LIST_PAGE;
    unsigned n = first < total ? total - first : 0;
    if (n > max)
        n = max;
    memcpy(pg->e, list_tab + first, n * sizeof pg->e[0]);
    pg->count = (uint16_t)n;
}

static uint8_t mem_check(uint32_t addr, unsigned n)
{
    if (j_state == FMX_JOB_BUSY)
        return FMX_E_BUSY;
    if (!psram_size())
        return FMX_E_NO_PSRAM;
    if (n == 0 || (uint64_t)addr + n > psram_used())
        return FMX_E_RANGE;
    return FMX_E_OK;
}

uint8_t storage_mem_read(uint32_t addr, void *dst, unsigned n)
{
    uint8_t e = mem_check(addr, n);
    if (!e)
        memcpy(dst, psram_at(addr), n);
    return e;
}

uint8_t storage_mem_write(uint32_t addr, const void *src, unsigned n)
{
    uint8_t e = mem_check(addr, n);
    if (!e)
        memcpy(psram_at(addr), src, n);
    return e;
}

bool storage_rec_active(void) { return rec_feed; }

unsigned storage_rec_space(void)
{
    if (!rec_feed)
        return 0;
    uint32_t room = rec_size - (rec_w - rec_r);
    if (rec_limit && rec_limit - rec_w < room)
        room = rec_limit - rec_w;
    return room;
}

void storage_rec_push(const int16_t *s, unsigned n, uint32_t lost)
{
    if (!rec_feed)
        return;
    rec_lost += lost;
    uint32_t room = rec_size - (rec_w - rec_r);
    if (rec_limit && rec_limit - rec_w < room)
        room = rec_limit - rec_w;
    if (n > room)
        n = room;
    uint32_t pad = lost < room - n ? lost : room - n;      /* (silence where the mic lost samples, as far as there is room) */
    uint32_t w = rec_w;
    for (uint32_t i = 0; i < pad; i++)
        rec_ring[(w + i) & (rec_size - 1u)] = 0;
    w += pad;
    for (unsigned i = 0; i < n; i++)
        rec_ring[(w + i) & (rec_size - 1u)] = s[i];
    FENCE();
    rec_w = w + n;
    if (rec_limit && rec_w >= rec_limit)
        rec_feed = false;                  /* (the limit: core 1 writes the rest and finishes) */
}
