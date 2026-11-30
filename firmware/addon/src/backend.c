#include "backend.h"

#include "sd_crc.h"
#include "vendor.h"

bool backend_service(sdemu_shared_t *sh, const blockdev_t *bd)
{
    bool did = false;

    /* writes first: the SD protocol never has a read and a write of one sector in flight together, but if a host
     * ever got there, the read must see the new data */
    for (unsigned i = 0; i < 2; i++) {
        sdemu_buf_t *b = &sh->wr[i];
        if (b->state != BUF_FULL)
            continue;
        SDEMU_FENCE();
        if (!bd->write(bd->ctx, b->sector, b->data))
            sh->write_errors++;
        SDEMU_FENCE();
        b->state = BUF_FREE;
        did = true;
    }

    if (sh->vwr.state == BUF_FULL) {
        SDEMU_FENCE();
        vendor_write(sh, sh->vwr.sector, sh->vwr.data);
        SDEMU_FENCE();
        sh->vwr.state = BUF_FREE;
        did = true;
    }
    if (sh->vrd.state == BUF_REQ) {
        SDEMU_FENCE();
        vendor_read(sh, sh->vrd.sector, sh->vrd.data);
        sh->vrd.crc = sd_crc16(sh->vrd.data, SDEMU_BLOCK);
        SDEMU_FENCE();
        sh->vrd.state = BUF_READY;
        did = true;
    }

    /* reads: the lower sector first, so CMD18's current block comes before its read-ahead */
    for (;;) {
        sdemu_buf_t *a = &sh->rd[0], *c = &sh->rd[1], *b = 0;
        bool ra = a->state == BUF_REQ, rc = c->state == BUF_REQ;
        if (ra && rc)
            b = a->sector <= c->sector ? a : c;
        else if (ra)
            b = a;
        else if (rc)
            b = c;
        if (!b)
            break;
        SDEMU_FENCE();
        bool ok = b->sector < sh->sectors && bd->read(bd->ctx, b->sector, b->data);
        if (ok)
            b->crc = sd_crc16(b->data, SDEMU_BLOCK);
        SDEMU_FENCE();
        b->state = ok ? BUF_READY : BUF_ERR;
        did = true;
    }
    return did;
}
