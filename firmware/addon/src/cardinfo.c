#include "cardinfo.h"

#include <string.h>

#include "../../common/fmx_proto.h"
#include "sd_crc.h"

void cardinfo_fill(sdemu_shared_t *sh, uint32_t sectors, const uint8_t *real_cid, uint8_t fw_major, uint8_t fw_minor)
{
    /* CID: our identity (fmx_proto.h), the real card's serial number and date so every addon+card pair differs */
    uint8_t *c = sh->cid;
    memset(c, 0, 16);
    c[0] = 0x00;                                         /* MID */
    memcpy(&c[1], FMX_CID_OID, 2);
    memcpy(&c[3], FMX_CID_PNM, 5);
    c[8] = (uint8_t)((fw_major & 0xFu) << 4 | (fw_minor & 0xFu));   /* PRV, BCD */
    if (real_cid) {
        memcpy(&c[9], &real_cid[9], 4);                  /* PSN */
        c[13] = real_cid[13] & 0x0Fu;                    /* MDT */
        c[14] = real_cid[14];
    } else {
        c[13] = 0x01;                                    /* MDT 2016-01 if we know nothing better */
        c[14] = 0x01;
    }
    sd_reg_seal(c, 16);

    /* CSD version 2.0 (SDHC / SDXC), so the FM-1 uses block addresses whatever the real card is */
    if (sectors < 1024u)
        sectors = 1024u;
    uint32_t c_size = sectors / 1024u - 1u;              /* units of 512 KiB */
    uint8_t *d = sh->csd;
    memset(d, 0, 16);
    d[0] = 0x40;                                         /* CSD_STRUCTURE 1 */
    d[1] = 0x0E;                                         /* TAAC */
    d[2] = 0x00;                                         /* NSAC */
    d[3] = 0x32;                                         /* TRAN_SPEED 25 MHz */
    d[4] = 0x5B;                                         /* CCC 0x5B5 */
    d[5] = 0x59;                                         /*   ... READ_BL_LEN 9 */
    d[6] = 0x00;
    d[7] = (uint8_t)(c_size >> 16 & 0x3Fu);
    d[8] = (uint8_t)(c_size >> 8);
    d[9] = (uint8_t)c_size;
    d[10] = 0x7F;                                        /* ERASE_BLK_EN 1, SECTOR_SIZE 0x7F */
    d[11] = 0x80;
    d[12] = 0x0A;                                        /* R2W_FACTOR 2, WRITE_BL_LEN 9 */
    d[13] = 0x40;
    d[14] = 0x00;
    sd_reg_seal(d, 16);

    /* SCR: SD spec 3.0, SDHC security, 1- and 4-bit bus */
    static const uint8_t scr[8] = {0x02, 0x35, 0x80, 0x00, 0, 0, 0, 0};
    memcpy(sh->scr, scr, 8);

    sh->sectors = (c_size + 1u) * 1024u;
    sh->cid_crc = sd_crc16(sh->cid, 16);
    sh->csd_crc = sd_crc16(sh->csd, 16);
    sh->scr_crc = sd_crc16(sh->scr, 8);
}
