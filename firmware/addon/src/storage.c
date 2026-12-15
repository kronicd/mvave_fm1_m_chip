#include "storage.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "ff.h"

#define FENCE() atomic_thread_fence(memory_order_seq_cst)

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
static volatile bool usb_host, msc_enabled = false, ejected;   /* (the USB drive off until the console's `u`: a host plugged in for debugging must not take the card from FatFs) */

static uint32_t next_try;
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

sd_t *storage_sd(void) { return &sd; }

void storage_init(const storage_hw_t *h)
{
    hw = h;
    sd_setup(&sd, &h->sd);
    state = STO_FM1;
    want = false;
    msc_up = false;
    atomic_store(&wr_req, 2);
    atomic_store(&rd_req, 0);
    atomic_store(&list_req, 0);
    rd_n = 0;
    changed_seq = changed_seen = 0;
    msc_enabled = false;
    usb_host = ejected = false;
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

/* ---- core 1 ----------------------------------------------------------------------------------------------------- */
static bool owner_msc(void) { return usb_host && msc_enabled && !ejected; }

static void mark_changed(void)
{
    FENCE();
    changed_seq++;
}

static void unmount_fatfs(void)
{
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
    if (state == STO_MSC)
        leave_msc();
    else if (state == STO_FATFS)
        unmount_fatfs();
    bool card_there = !hw->sd.present || hw->sd.present(hw->sd.ctx);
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
    else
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
        unmount_fatfs();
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

void storage_step(void)
{
    storage_touch();
    bool w = want;
    FENCE();
    if (!w) {
        if (state != STO_FM1)
            detach();
        return;
    }
    uint32_t now = hw->sd.ms(hw->sd.ctx);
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
            unmount_fatfs();               /* FatFs lets go first, then the host gets the card */
            enter_msc();
        } else if (state == STO_MSC && !owner_msc()) {
            leave_msc();                   /* the host is told "no medium", its write finished, then FatFs mounts */
            mount_fatfs();
        } else if (state == STO_MSC) {
            service_msc();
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
}

/* ---- core 0 ----------------------------------------------------------------------------------------------------- */
bool storage_hold(bool w)
{
    if (w) {
        if (!want) {
            sd.abort = false;
            FENCE();
            want = true;
        }
        return true;
    }
    if (want) {
        want = false;
        sd_abort(&sd);                     /* a multi block transfer ends at its next block boundary */
        FENCE();
    }
    return state == STO_FM1;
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
