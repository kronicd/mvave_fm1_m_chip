/* FMX (FM-1 eXpansion) v2: the addon's protocol in the switching design (hardware/sd-mic-board/DESIGN.md). Shared by the addon's RP2354 firmware and
 * any FM-1 firmware that wants the extras. Plain C99, no dependencies; all multi-byte fields little endian.
 *
 * The board, by default, is m-card: the card is wired to the FM-1 (its CS = NOT LCD_CS) and the LCD to J12, through
 * two bus switches that start on the FM-1's side. The RP2354 only listens. Stock firmware never notices it.
 *
 * FM-1 firmware reaches the RP2354 on the LCD's own select (LCD_CS low), with the LCD's 4-wire protocol: D/C low for
 * a command byte, high for data. Everything here is something an ST7789 ignores, so it is safe while the panel is on
 * the bus too (the default):
 *
 *   Knock:   command 00h (NOP), then the data bytes FMX_KNOCK. Until it has seen this, the RP2354 ignores everything.
 *   Ops:     command FMX_OP_*, then its data bytes (FMX_OP_ARGS of them). CS may go high between the command and its
 *            data, as fm1-base's lcd_cmd / lcd_data do. The ST7789 has no command in F0h..F8h.
 *   Reads:   an op that answers (ID, MIC_READ) is followed, within FMX_READ_DELAY_US, by one read selection: LCD_CS
 *            low, one byte the RP2354 doesn't drive (felucca-bsp's fm1_sd_open sends the panel's NOP there), then with
 *            PC8 (the panel's D/C, J12-2) as SPI1's input, the reply: FMX_SYNC, then the reply's bytes. While reading,
 *            the FM-1 sends 0xFF (so that a panel on the bus sees only bytes it ignores). No other LCD selection may
 *            come between an op and its read. The reply's first bit comes from the line's pull-up, which is why
 *            FMX_SYNC's top bit is 1.
 *
 * Speed:  the knock, the ops and their data are sent at a SPI clock of at most FMX_WRITE_HZ_MAX (10 MHz), the read at
 *            most FMX_READ_HZ_MAX (10 MHz): not at the panel's 60 MHz (lcd_rx polls: lcd_bus.pio). Whatever the FM-1
 *            sends faster is only ever garbled, which is harmless: an exact knock at the slow clock is what counts.
 * Lease:   the knock lasts FMX_LEASE_MS after the last valid op. If none comes (the FM-1 reset or crashed) the RP2354
 *            gives the panel and the card back (between transfers), stops the mic and forgets the knock: the FM-1
 *            is an m-card again. FMX_OP_KEEPALIVE does nothing else; send an op at least every FMX_KEEPALIVE_MS.
 *            A knock always starts from m-card: it gives back whatever an earlier FM-1 had taken.
 * Replies: a reply nobody reads within FMX_REPLY_TIMEOUT_MS of its op is dropped (so is one whose read began before
 *            the RP2354 was ready: the FM-1 reads 0xFF, the sync byte is missing, it asks again).
 * Switches: change only between transfers (LCD_CS high): an op that takes or gives the display or the card takes
 *            effect when its selection ends. FMX_OP_FILL is queued (4 deep, more are dropped and counted) and drawn once U8 is on
 *            the RP2354's side and the panel is free, so it may follow FMX_OP_DISPLAY at once; the FM-1's own LCD writes may not:
 *            wait for FMX_ST_DISPLAY (fmx_display_wait). FMX_ST_BUSY is set while a fill is queued or drawing; FMX_OP_DISPLAY 0
 *            takes effect only when it is clear. The FM-1's LCD bytes sent behind a fill are held and drawn after it.
 *
 * The display (FMX_OP_DISPLAY 1): the RP2354 takes the panel (switch U8). From then on, LCD commands below F0h and
 * their data (and FAh, FCh, FEh) are passed on to the panel as the FM-1 sends them, so the firmware's own LCD driver
 * keeps working, and FMX_OP_FILL draws on the RP2354's side. FMX_OP_DISPLAY 0 gives the panel back.
 * The card (FMX_OP_CARD 1): the card goes to the RP2354 (switch U9). Only once the FM-1 has stopped using it: the FM-1
 * must unmount first, and remount after FMX_OP_CARD 0 (the card stays in SPI mode, so no power cycle is needed).
 * The RP2354 gives the card back only when it has finished with it: a write in hand done, its filesystem unmounted, the
 * card idle with CRC checking off (as the FM-1 found it). That is a few ms at most (a card's busy after a block can
 * be 250 ms): the FM-1 must not touch the card until FMX_OP_ID's state has FMX_ST_CARD clear (poll it, e.g. every
 * 5 ms, and give up after a second or so); FMX_ST_CARD means the switch is on the RP2354's side right now.
 *
 * Storage and PSRAM (FMX_OP_FS, FMX_OP_MEM_WRITE: the card's files and the addon's 8 MB PSRAM, reached with the card on
 * the RP2354's side, FMX_OP_CARD 1, and FatFs owning it, which is the default: the USB drive is off):
 *   The ops are F9h and FBh. The ST7789V's command table (docs/parts/ST7789V_Sitronix_datasheet.pdf, section 9.2, read
 *            with pdftotext) has nothing at F0h..F9h, FBh, FDh or FFh: its last commands are EC (PROMCTRL), FAh (PROMEN),
 *            FCh (NVMSET) and FEh (PROMACT). Those three are the panel's, so display mode still passes FAh, FCh and FEh
 *            on, and FMX_OP_ARGS says "not an op" at FAh. FDh and FFh stay free (FFh is also what a read selection sends).
 *   So few op numbers are left that FMX_OP_FS is one op with a sub-command (fmx_fs_cmd_t, always FMX_FS_ARGS bytes, the
 *            fields a sub-command doesn't use 0; a path is a 32-byte NUL padded field of FMX_PATH_MAX - 1 characters at
 *            most). Most sub-commands answer nothing: they start a job (or do a quick thing) and return. A job runs on
 *            the RP2354's core 1 (FatFs) and never holds up the bus; the FM-1 polls FMX_FS_STATUS until the state isn't
 *            FMX_JOB_BUSY. STATUS, LIST_READ and MEM_READ answer (one read selection each, as for every op that answers).
 *            Every op, whatever it does, renews the lease.
 *   One job at a time. A command that can't be taken (a job is running, the card isn't ours, ...) changes nothing; its
 *            result is status.rej (0: taken) until the next command. The job's own result is state and err. The jobs:
 *     LIST      a directory (path) into a table of up to FMX_LIST_MAX entries; LIST_READ then pages through it.
 *     LOAD      a file into PSRAM, at the next free place: status.handle is where, status.size its length.
 *     SAVE      PSRAM [a, a + b) to a file (created, or overwritten).
 *     REC_START the mic (at the gain in flags) to a 16-bit mono WAV file, through a ring in PSRAM (SRAM if there is none)
 *               so that the card's latency doesn't lose samples. REC_STOP (or a samples limit in a, or a hand-back)
 *               finishes it: the WAV's header gets its sizes. Its header is also updated and the file synced every
 *               second, so a card pulled mid-take (or the power lost) keeps all but the last second of it. A recording
 *               stops itself just under 4 GiB (about 13.5 h), as a WAV's 32-bit sizes need. While it records the mic is the recorder's:
 *               FMX_OP_MIC_START and MIC_STOP are ignored and MIC_READ answers no samples (FMX_AUDIO_RECORDING).
 *     EDIT      an operation on a WAV that LOAD put in PSRAM (PSRAM only: no card needed). FMX_EDIT_TRIM cuts samples off
 *               the start and the end. It moves no data: it parses the RIFF header and answers a new handle that is a
 *               window on the PCM inside the file's own place (the trim moves its start and cuts its length), with the
 *               format (frames, rate, channels, bits): raw PCM, ready for MEM_READ.
 *   The PSRAM is a bump arena and a handle is an offset in it. FMX_FS_FREE gives back everything from a handle on (what was
 *            allocated last first), FMX_FS_RESET everything. The bytes of what was allocated are the FM-1's to MEM_READ
 *            (FMX_MEM_MAX at a time) and MEM_WRITE (FMX_OP_MEM_WRITE, FMX_MEM_WR_MAX) whenever no job is running. They stay
 *            when the card is handed back, and when the FM-1 re-knocks (RESET to start clean).
 *   The hand-back: FMX_OP_CARD 0, a new knock or the lease running out stops a recording (its WAV is finished), ends a LOAD
 *            or SAVE at its next chunk (a SAVE's file stays as far as it got: err FMX_E_ABORTED), closes the files and
 *            unmounts FatFs; only then does U9 go back (FMX_ST_CARD clear, as before). A recorder holding more than
 *            FMX_REC_FLUSH_MAX bytes then drops the rest (counted in lost).
 *   Sizes: the biggest reply is MIC_READ's, 8 + 2 x FMX_AUDIO_MAX + the sync byte = 505 bytes: 0.4 ms at
 *            FMX_READ_HZ_MAX, well inside FMX_REPLY_TIMEOUT_MS once it starts (a MEM_READ is FMX_MEM_MAX + 4 + 1 = 261); the RP2354 copies it out of PSRAM in some 10 us, inside FMX_READ_DELAY_US.
 *   An addon without these ops (older firmware) ignores FMX_OP_FS with its data; the read that follows gets no sync byte
 *            (the client says FMX_E_NO_ANSWER).
 */
#pragma once
#include <stdint.h>

#define FMX_KNOCK "FMX2"
#define FMX_MAGIC 0x32584D46u               /* "FMX2", little endian */
#define FMX_PROTO_VERSION 2u
#define FMX_SYNC 0xA5u
#define FMX_READ_DELAY_US 50u               /* the FM-1 waits this long between an op and its read */
#define FMX_REPLY_TIMEOUT_MS 3u             /* the RP2354 drops a reply not read within this long of the op */
#define FMX_LEASE_MS 1000u                  /* the knock lasts this long after the last valid op (FMX_OP_KEEPALIVE) */
#define FMX_KEEPALIVE_MS 250u               /* clients send an op at least this often: 4 per lease, so one may be lost */
/* The SPI clock for what the RP2354 must hear (the knock and every op, command and data): at most this. lcd_rx
 * (lcd_bus.pio) polls at 4 cycles of 150 MHz; the panel's own 60 MHz is far too fast for it (that traffic is only
 * ever garbled, harmlessly). The read has its own limit, the same today: lcd_tx's first bit comes up to 5 cycles after
 * a clock falls. Both are at 10 MHz with a margin of 4 cycles a bit; each phase of the clock at least 40 ns. */
#define FMX_WRITE_HZ_MAX 10000000u
#define FMX_READ_HZ_MAX 10000000u

enum {
    FMX_OP_ID = 0xF0,          /* reply: fmx_id_t */
    FMX_OP_MIC_START = 0xF1,   /* arg: gain, a left shift 0..8 before the 24 -> 16 bit cut */
    FMX_OP_MIC_STOP = 0xF2,
    FMX_OP_MIC_READ = 0xF3,    /* arg: the most samples wanted (u16, 1..FMX_AUDIO_MAX); reply: fmx_audio_t (always
                                * the whole size for that many: hdr.count says how many are real) */
    FMX_OP_LED = 0xF4,         /* arg: 0 off, 1 on, 2 the default blink */
    FMX_OP_DISPLAY = 0xF5,     /* arg: 1 the panel to the RP2354, 0 back to the FM-1 */
    FMX_OP_FILL = 0xF6,        /* args: x0, y0, x1, y1 (u16, inclusive), colour (RGB565): needs the display */
    FMX_OP_CARD = 0xF7,        /* arg: 1 the card to the RP2354, 0 back to the FM-1 */
    FMX_OP_KEEPALIVE = 0xF8,   /* no args, no reply: renews the lease */
    FMX_OP_FS = 0xF9,          /* args: fmx_fs_cmd_t (FMX_FS_ARGS bytes); reply (STATUS, LIST_READ, MEM_READ only) by sub-command */
    /* 0xFA is the ST7789's PROMEN: not ours (nor are FCh, FEh) */
    FMX_OP_MEM_WRITE = 0xFB,   /* args: fmx_mem_wr_t (FMX_MEM_WR_ARGS bytes), no reply: PSRAM bytes */
};
#define FMX_OP_FIRST FMX_OP_ID
#define FMX_OP_LAST FMX_OP_MEM_WRITE

/* the data bytes each op takes, F0h.. FBh (FMX_ARGS_NONE: not an op, the panel's) */
#define FMX_ARGS_NONE 0xFFu
#define FMX_OP_ARGS {0u, 1u, 0u, 2u, 1u, 1u, 10u, 1u, 0u, FMX_FS_ARGS, FMX_ARGS_NONE, FMX_MEM_WR_ARGS}

typedef struct {
    uint32_t magic;            /* FMX_MAGIC */
    uint8_t proto;             /* FMX_PROTO_VERSION */
    uint8_t fw_major, fw_minor;
    uint8_t caps;              /* FMX_CAP_* */
    uint32_t mic_rate_mhz;     /* the mic's rate in mHz: 44117647 = 24 MHz / 544, the FM-1's own */
    uint8_t state;             /* FMX_ST_* */
    uint8_t pad[3];
} fmx_id_t;

#define FMX_CAP_MIC 0x1u
#define FMX_CAP_DISPLAY 0x2u
#define FMX_CAP_CARD 0x4u

#define FMX_ST_DISPLAY 0x1u    /* the panel's switch (U8) is on the RP2354's side right now (after FMX_OP_DISPLAY 1, once
                                * the switch has moved, at the next gap; clear again once it's back) */
#define FMX_ST_CARD 0x2u       /* the card's switch (U9) is on the RP2354's side: still, after FMX_OP_CARD 0, until it is let go */
#define FMX_ST_CARD_IN 0x4u    /* a card is in the socket */
#define FMX_ST_MIC 0x8u        /* the mic is running */
#define FMX_ST_BUSY 0x10u      /* the display is busy: a FILL is queued or being drawn, or LCD bytes sent behind it are waiting for
                                * it. FMX_OP_FILL is queued (a few deep; more are dropped), and FMX_OP_DISPLAY 0 only takes
                                * effect (FMX_ST_DISPLAY clear) once it is clear. Poll FMX_OP_ID (fmx_display_wait) before
                                * relying on the pixels, or on U8 having moved */

#define FMX_AUDIO_MAX 248u

typedef struct {
    uint16_t count;            /* real samples, 0..the number asked for */
    uint8_t flags;             /* FMX_AUDIO_RUNNING, FMX_AUDIO_OVERRUN (samples were lost since the last read) */
    uint8_t pad;
    uint32_t seq;              /* index of samples[0] since FMX_OP_MIC_START: a gap means samples were lost */
} fmx_audio_hdr_t;

typedef struct {
    fmx_audio_hdr_t h;
    int16_t samples[FMX_AUDIO_MAX];   /* mono, signed 16-bit */
} fmx_audio_t;

#define FMX_AUDIO_RUNNING 0x1u
#define FMX_AUDIO_OVERRUN 0x2u
#define FMX_AUDIO_RECORDING 0x4u   /* the mic is recording to a file (FMX_FS_REC_START): count is 0 */

/* ---- storage and PSRAM (FMX_OP_FS, FMX_OP_MEM_WRITE) ---- */
#define FMX_PATH_MAX 32u           /* a path field: 31 characters and the NUL */
#define FMX_NAME_MAX 32u           /* a name in a listing: longer ones are cut (FMX_ENT_TRUNC) */
#define FMX_LIST_MAX 128u          /* entries a LIST keeps */
#define FMX_LIST_PAGE 6u           /* entries a LIST_READ answers at most: 8 + 6 * 40 = 248 bytes */
#define FMX_MEM_MAX 256u           /* bytes a MEM_READ answers at most */
#define FMX_MEM_WR_MAX 128u        /* bytes a MEM_WRITE takes (always sent whole: the op's length is fixed) */
#define FMX_REC_FLUSH_MAX 32768u   /* a hand-back writes at most this much of what a recording still holds */
#define FMX_REC_RATE 44118u        /* the WAV's rate (44117.647 Hz, rounded as a WAV's must be) */

enum {                             /* fmx_fs_cmd_t.cmd */
    FMX_FS_STATUS = 0,             /* reply fmx_fs_status_t */
    FMX_FS_LIST = 1,               /* job: path = a directory */
    FMX_FS_LIST_READ = 2,          /* a = first entry, n = how many (1..FMX_LIST_PAGE); reply fmx_fs_page_t, sized for n */
    FMX_FS_LOAD = 3,               /* job: path = a file; a = the most bytes to take (0: no limit) */
    FMX_FS_SAVE = 4,               /* job: path = a file to write; a = PSRAM handle, b = bytes */
    FMX_FS_MEM_READ = 5,           /* a = PSRAM address (handle + offset), n = bytes (1..FMX_MEM_MAX); reply fmx_fs_mem_t, sized for n */
    FMX_FS_REC_START = 6,          /* job: path = the WAV; flags = the mic's gain 0..8; a = the most samples (0: until REC_STOP) */
    FMX_FS_REC_STOP = 7,           /* finish the recording (job state stays BUSY until the file is closed) */
    FMX_FS_EDIT = 8,               /* job: n = FMX_EDIT_*, a = handle, b = bytes at the handle, c, d = the operation's, flags = FMX_EDIT_MS.. */
    FMX_FS_FREE = 9,               /* a = handle: the PSRAM from there on is free again (not while a job is busy) */
    FMX_FS_RESET = 10,             /* all the PSRAM is free again (not while a job is busy) */
    FMX_FS_ABORT = 11,             /* end the job at its next chunk (a recording is finished all the same): state ERROR, err FMX_E_ABORTED */
};

enum {                             /* fmx_fs_cmd_t.n of FMX_FS_EDIT */
    FMX_EDIT_INFO = 0,             /* parse only: the format and the whole PCM data as a handle */
    FMX_EDIT_TRIM = 1,             /* c samples off the start, d off the end (flags FMX_EDIT_MS: milliseconds). c + d must leave at least 1 sample */
    FMX_EDIT_GAIN = 2,             /* reserved (FMX_E_UNSUPPORTED today), as are */
    FMX_EDIT_FADE = 3,
    FMX_EDIT_REVERSE = 4,
};
#define FMX_EDIT_MS 0x1u           /* flags: c and d are milliseconds, not frames */

typedef struct {
    uint8_t cmd;                   /* FMX_FS_* */
    uint8_t flags;
    uint16_t n;
    uint32_t a, b, c, d;
    char path[FMX_PATH_MAX];
} fmx_fs_cmd_t;
#define FMX_FS_ARGS 52u

typedef struct {
    uint32_t addr;                 /* PSRAM address: a handle + offset */
    uint16_t len;                  /* 1..FMX_MEM_WR_MAX: the bytes that count */
    uint16_t pad;
    uint8_t data[FMX_MEM_WR_MAX];
} fmx_mem_wr_t;
#define FMX_MEM_WR_ARGS 136u
#define FMX_ARGS_MAX FMX_MEM_WR_ARGS

enum {                             /* fmx_fs_status_t.state */
    FMX_JOB_IDLE = 0,              /* nothing since the start */
    FMX_JOB_BUSY = 1,
    FMX_JOB_DONE = 2,              /* the last job finished: its results are in the status */
    FMX_JOB_ERROR = 3,             /* the last job failed: err says why (the results are as far as it got) */
};

enum {                             /* fmx_fs_status_t.card: who has the card, as far as the RP2354 knows */
    FMX_CARD_FM1 = 0,              /* the FM-1's (or handed over, and not asked for yet) */
    FMX_CARD_ATTACH = 1,           /* the RP2354's: initialising it, or no card (poll: it retries) */
    FMX_CARD_FATFS = 2,            /* the RP2354's and mounted: the storage ops work */
    FMX_CARD_USB = 3,              /* the RP2354's, shown to a USB host as a drive (the console's 'u'): no storage ops */
};

enum {                             /* the errors: status.err and status.rej, a reply's err; 0x80 and up are the client's own */
    FMX_E_OK = 0,
    FMX_E_BUSY,                    /* a job is running */
    FMX_E_NOT_OURS,                /* the card isn't on the RP2354's side (FMX_OP_CARD 1, and the gap after it) */
    FMX_E_USB,                     /* the USB drive has the card */
    FMX_E_NO_CARD,                 /* no card in the socket, or it didn't start (yet): poll status.card for FATFS */
    FMX_E_NO_FS,                   /* the card has no filesystem FatFs knows */
    FMX_E_NO_PSRAM,                /* this board has none */
    FMX_E_NO_MEM,                  /* the PSRAM has too little free (or the file is bigger than the limit) */
    FMX_E_NOT_FOUND,               /* no such file or directory */
    FMX_E_IO,                      /* the card or FatFs failed */
    FMX_E_RANGE,                   /* a handle, address or length outside what is allocated; a trim that leaves nothing */
    FMX_E_ARG,                     /* a bad argument: an empty or unterminated path, an unknown sub-command */
    FMX_E_FORMAT,                  /* not a WAV the RP2354 knows (16-bit PCM, mono or stereo) */
    FMX_E_ABORTED,                 /* the job was ended early (FMX_FS_ABORT, a hand-back, the lease) */
    FMX_E_UNSUPPORTED,             /* a sub-command or edit this firmware doesn't have */
    FMX_E_NO_JOB,                  /* REC_STOP with no recording */
    FMX_E_NO_ANSWER = 0x80,        /* (client) no sync byte: no addon, an older one, or the reply was missed */
    FMX_E_TIMEOUT = 0x81,          /* (client) the job was still busy at the client's timeout */
};

typedef struct {
    uint8_t state;                 /* FMX_JOB_* */
    uint8_t err;                   /* the job's FMX_E_* (0 unless state is ERROR; an aborted recording: ABORTED, its WAV is whole) */
    uint8_t kind;                  /* FMX_FS_* of the job */
    uint8_t rej;                   /* FMX_E_* of the last command that came: 0 if it was taken */
    uint8_t card;                  /* FMX_CARD_* */
    uint8_t flags;                 /* FMX_FSF_* */
    uint16_t entries;              /* LIST: entries found */
    uint32_t psram_size, psram_free;
    uint32_t handle;               /* LOAD, EDIT: where the data is in PSRAM */
    uint32_t size;                 /* LOAD, EDIT: its bytes; SAVE: the bytes to write; REC: the data written so far */
    uint32_t done;                 /* LOAD, SAVE: bytes so far; REC: samples written so far */
    uint32_t lost;                 /* REC: samples lost (the mic or the ring ran over) */
    uint32_t frames, rate;         /* EDIT: the PCM's frames and rate (REC: FMX_REC_RATE) */
    uint16_t channels, bits;       /* EDIT: 1 or 2, 16 */
} fmx_fs_status_t;

#define FMX_FSF_TRUNC 0x1u         /* LIST: more entries than FMX_LIST_MAX */

typedef struct {
    uint32_t size;
    uint8_t flags;                 /* FMX_ENT_* */
    uint8_t pad[3];
    char name[FMX_NAME_MAX];       /* NUL terminated (cut at FMX_NAME_MAX - 1 characters) */
} fmx_fs_entry_t;

#define FMX_ENT_DIR 0x1u
#define FMX_ENT_TRUNC 0x2u         /* the name was longer */

typedef struct {
    uint16_t count;                /* real entries in this page, 0..the number asked for */
    uint16_t total;                /* entries in the listing */
    uint8_t err;                   /* FMX_E_*: NO_JOB if no LIST has finished */
    uint8_t flags;                 /* FMX_FSF_* */
    uint16_t pad;
    fmx_fs_entry_t e[FMX_LIST_PAGE];
} fmx_fs_page_t;

typedef struct {
    uint16_t len;                  /* the bytes that are real (all of them, or 0 with err) */
    uint8_t err;                   /* FMX_E_* */
    uint8_t pad;
    uint8_t data[FMX_MEM_MAX];
} fmx_fs_mem_t;

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(fmx_id_t) == 16, "fmx_id_t");
_Static_assert(sizeof(fmx_audio_hdr_t) == 8, "fmx_audio_hdr_t");
_Static_assert(sizeof(fmx_fs_cmd_t) == FMX_FS_ARGS, "fmx_fs_cmd_t");
_Static_assert(sizeof(fmx_mem_wr_t) == FMX_MEM_WR_ARGS, "fmx_mem_wr_t");
_Static_assert(sizeof(fmx_fs_status_t) == 44, "fmx_fs_status_t");
_Static_assert(sizeof(fmx_fs_entry_t) == 40, "fmx_fs_entry_t");
_Static_assert(sizeof(fmx_fs_page_t) == 248, "fmx_fs_page_t");
_Static_assert(sizeof(fmx_fs_mem_t) == 4 + FMX_MEM_MAX, "fmx_fs_mem_t");
#endif
