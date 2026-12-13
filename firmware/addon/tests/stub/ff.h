/* A small stand-in for FatFs, enough for mic_example.c's recording: one file, in memory (test_lcdproto.c). */
#pragma once
#include <stdint.h>

typedef unsigned int UINT;
typedef unsigned char BYTE;
typedef enum { FR_OK = 0, FR_DISK_ERR = 1 } FRESULT;
typedef struct {
    uint32_t pos;
} FIL;
#define FA_WRITE 0x02
#define FA_CREATE_ALWAYS 0x08

FRESULT f_open(FIL *f, const char *path, BYTE mode);
FRESULT f_write(FIL *f, const void *buf, UINT n, UINT *bw);
FRESULT f_lseek(FIL *f, uint32_t ofs);
FRESULT f_close(FIL *f);
