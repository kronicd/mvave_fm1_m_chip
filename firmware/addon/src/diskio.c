/* FatFs's disk layer over sd_spi.c. The card is initialised by storage.c when the FM-1 hands it over (sd_init), not
 * by FatFs: disk_initialize only reports whether that has happened. */
#include "diskio.h"

#include "sd_spi.h"
#include "storage.h"

DSTATUS disk_status(BYTE pdrv)
{
    return pdrv == 0 && sd_ready(storage_sd()) ? 0 : STA_NOINIT;
}

DSTATUS disk_initialize(BYTE pdrv) { return disk_status(pdrv); }

DRESULT disk_read(BYTE pdrv, BYTE *buff, LBA_t sector, UINT count)
{
    if (pdrv != 0 || !sd_ready(storage_sd()))
        return RES_NOTRDY;
    return sd_read(storage_sd(), (uint32_t)sector, buff, count) == SD_OK ? RES_OK : RES_ERROR;
}

DRESULT disk_write(BYTE pdrv, const BYTE *buff, LBA_t sector, UINT count)
{
    if (pdrv != 0 || !sd_ready(storage_sd()))
        return RES_NOTRDY;
    return sd_write(storage_sd(), (uint32_t)sector, buff, count) == SD_OK ? RES_OK : RES_ERROR;
}

DRESULT disk_ioctl(BYTE pdrv, BYTE cmd, void *buff)
{
    sd_t *sd = storage_sd();
    if (pdrv != 0 || !sd_ready(sd))
        return RES_NOTRDY;
    switch (cmd) {
    case CTRL_SYNC:
        return RES_OK;                     /* every write is finished (the card's busy waited out) when sd_write returns */
    case GET_SECTOR_COUNT:
        *(LBA_t *)buff = sd->sectors;
        return RES_OK;
    case GET_SECTOR_SIZE:
        *(WORD *)buff = SD_BLOCK;
        return RES_OK;
    case GET_BLOCK_SIZE:
        *(DWORD *)buff = 1;                /* the erase block isn't read from the card (SSR): unknown */
        return RES_OK;
    default:
        return RES_PARERR;
    }
}
