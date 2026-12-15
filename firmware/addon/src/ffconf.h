/* FatFs R0.15 configuration for the addon (third_party/fatfs/ff.h includes this one: src/ is on the include path).
 * Only what differs from the stock file's reasoning is commented. FF_USE_MKFS is off in the firmware; the host tests
 * build ff.c with -DFF_USE_MKFS=1 to format their RAM card. */
#define FFCONF_DEF 80286

#define FF_FS_READONLY 0
#define FF_FS_MINIMIZE 0
#define FF_USE_FIND 0
#ifndef FF_USE_MKFS
#define FF_USE_MKFS 0
#endif
#define FF_USE_FASTSEEK 0
#define FF_USE_EXPAND 0
#define FF_USE_CHMOD 0
#define FF_USE_LABEL 1                     /* f_getlabel: the console's 'm' shows it */
#define FF_USE_FORWARD 0
#define FF_USE_STRFUNC 0

#define FF_CODE_PAGE 437
#define FF_USE_LFN 1                       /* long names, in a static buffer (one owner of FatFs at a time: core 1) */
#define FF_MAX_LFN 255
#define FF_LFN_UNICODE 0                   /* names are OEM (code page 437) */
#define FF_LFN_BUF 255
#define FF_SFN_BUF 12
#define FF_FS_RPATH 0

#define FF_VOLUMES 1
#define FF_STR_VOLUME_ID 0
#define FF_VOLUME_STRS "SD"
#define FF_MULTI_PARTITION 0
#define FF_MIN_SS 512
#define FF_MAX_SS 512
#define FF_LBA64 0
#define FF_MIN_GPT 0x10000000
#define FF_USE_TRIM 0

#define FF_FS_TINY 0
#define FF_FS_EXFAT 1                      /* SDXC cards come exFAT */
#define FF_FS_NORTC 1                      /* no clock on the board: files get this date */
#define FF_NORTC_MON 1
#define FF_NORTC_MDAY 1
#define FF_NORTC_YEAR 2026
#define FF_FS_NOFSINFO 0
#define FF_FS_LOCK 0
#define FF_FS_REENTRANT 0                  /* FatFs is only ever called from storage.c's one context */
#define FF_FS_TIMEOUT 1000
