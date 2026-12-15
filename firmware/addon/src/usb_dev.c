#include "usb_dev.h"

#include <stdatomic.h>
#include <string.h>

#include "device/usbd_pvt.h"
#include "hardware/watchdog.h"
#include "pico/bootrom.h"
#include "pico/unique_id.h"
#include "storage.h"
#include "tusb.h"

#define FENCE() atomic_thread_fence(memory_order_seq_cst)

/* ---- descriptors: CDC (2 interfaces) + MSC (1) + picotool's reset interface (1) --------------------------------- */
#define USB_VID 0x2E8Au                    /* Raspberry Pi */
#define USB_PID 0x0009u                    /* the SDK's CDC one; bcdDevice 2.11 tells this layout apart (hosts key on it) */
#define USB_BCD 0x0211u                    /* (2.11: CDC + MSC + the reset interface; 2.10 had no reset interface) */

enum { ITF_CDC = 0, ITF_CDC_DATA, ITF_MSC, ITF_RESET, ITF_TOTAL };
#define EP_CDC_NOTIF 0x81u
#define EP_CDC_OUT 0x02u
#define EP_CDC_IN 0x82u
#define EP_MSC_OUT 0x03u
#define EP_MSC_IN 0x83u
/* picotool's reset interface (`picotool reboot -f`, `picotool load -x -f`): a vendor interface with no endpoints, as
 * the SDK's pico_stdio_usb has (reset_interface.c: its class, subclass, protocol and two requests, which picotool
 * looks for). Ours is a small class driver of the same shape: the SDK's file also defines the CDC baud-rate callback,
 * which this file has its own of. */
#define RESET_ITF_SUBCLASS 0x00u           /* (the SDK's RESET_INTERFACE_SUBCLASS / _PROTOCOL / RESET_REQUEST_*) */
#define RESET_ITF_PROTOCOL 0x01u
#define RESET_REQ_BOOTSEL 0x01u
#define RESET_REQ_FLASH 0x02u
#define RESET_ITF_DESC(itf, str) 9, TUSB_DESC_INTERFACE, (itf), 0, 0, TUSB_CLASS_VENDOR_SPECIFIC, RESET_ITF_SUBCLASS, \
                                 RESET_ITF_PROTOCOL, (str)
#define CONFIG_LEN (TUD_CONFIG_DESC_LEN + TUD_CDC_DESC_LEN + TUD_MSC_DESC_LEN + 9)

static const tusb_desc_device_t dev_desc = {
    .bLength = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0200,
    .bDeviceClass = TUSB_CLASS_MISC,       /* an IAD composite */
    .bDeviceSubClass = MISC_SUBCLASS_COMMON,
    .bDeviceProtocol = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor = USB_VID,
    .idProduct = USB_PID,
    .bcdDevice = USB_BCD,
    .iManufacturer = 1,
    .iProduct = 2,
    .iSerialNumber = 3,
    .bNumConfigurations = 1,
};

static const uint8_t config_desc[] = {
    TUD_CONFIG_DESCRIPTOR(1, ITF_TOTAL, 0, CONFIG_LEN, 0, 250),
    TUD_CDC_DESCRIPTOR(ITF_CDC, 4, EP_CDC_NOTIF, 8, EP_CDC_OUT, EP_CDC_IN, 64),
    TUD_MSC_DESCRIPTOR(ITF_MSC, 5, EP_MSC_OUT, EP_MSC_IN, 64),
    RESET_ITF_DESC(ITF_RESET, 6),
};

const uint8_t *tud_descriptor_device_cb(void) { return (const uint8_t *)&dev_desc; }
const uint8_t *tud_descriptor_configuration_cb(uint8_t index)
{
    (void)index;
    return config_desc;
}

const uint16_t *tud_descriptor_string_cb(uint8_t index, uint16_t langid)
{
    static uint16_t buf[1 + 32];
    static const char *const strs[] = {0, "BonziTech", "FMX addon", 0, "FMX addon console", "FMX addon card", "Reset"};
    char serial[2 * PICO_UNIQUE_BOARD_ID_SIZE_BYTES + 1];
    const char *s;
    unsigned n;
    (void)langid;
    if (index == 0) {
        buf[1] = 0x0409;                   /* English */
        n = 1;
    } else {
        if (index >= sizeof strs / sizeof strs[0])
            return 0;
        s = strs[index];
        if (index == 3) {
            pico_get_unique_board_id_string(serial, sizeof serial);
            s = serial;
        }
        for (n = 0; s[n] && n < 32u; n++)
            buf[1 + n] = (uint8_t)s[n];
    }
    buf[0] = (uint16_t)(TUSB_DESC_STRING << 8 | (2u * n + 2u));
    return buf;
}

/* ---- the console's bytes: core 0 <-> core 1, one ring each way (one writer, one reader) ------------------------ */
static char tx_ring[USB_CON_TX_RING];
static volatile uint32_t tx_w, tx_r;
static uint8_t rx_ring[USB_CON_RX_RING];
static volatile uint32_t rx_w, rx_r;
static volatile uint32_t dropped;
static volatile bool mounted;

unsigned usb_con_write(const char *p, unsigned n)
{
    uint32_t r = tx_r;
    FENCE();
    uint32_t room = USB_CON_TX_RING - (tx_w - r);
    unsigned k = n < room ? n : room;
    for (unsigned i = 0; i < k; i++)
        tx_ring[(tx_w + i) % USB_CON_TX_RING] = p[i];
    FENCE();
    tx_w += k;
    if (k < n)
        dropped += n - k;
    return k;
}

int usb_con_getc(void)
{
    if (rx_r == rx_w)
        return -1;
    FENCE();
    int c = rx_ring[rx_r % USB_CON_RX_RING];
    FENCE();
    rx_r++;
    return c;
}

bool usb_mounted(void) { return mounted; }
uint32_t usb_con_dropped(void) { return dropped; }

static void con_task(void)
{
    uint32_t w = tx_w;
    FENCE();
    if (!tud_cdc_connected()) {            /* nobody listening: dropped, as pico_stdio_usb did */
        tx_r = w;
    } else {
        while (tx_r != w) {
            uint32_t room = tud_cdc_write_available();
            if (!room)
                break;                     /* the host isn't reading: kept until the ring overflows (then dropped at the writer) */
            uint32_t at = tx_r % USB_CON_TX_RING, n = w - tx_r;
            if (n > USB_CON_TX_RING - at)
                n = USB_CON_TX_RING - at;
            if (n > room)
                n = room;
            n = tud_cdc_write(tx_ring + at, n);
            FENCE();
            tx_r += n;
        }
        tud_cdc_write_flush();
    }
    while (tud_cdc_available() && rx_w - rx_r < USB_CON_RX_RING) {
        int c = tud_cdc_read_char();
        if (c < 0)
            break;
        rx_ring[rx_w % USB_CON_RX_RING] = (uint8_t)c;
        FENCE();
        rx_w++;
    }
}

/* the reset interface's class driver: BOOTSEL (wValue: the ROM's interface-disable mask in bits 0..6; bit 8 set: an
 * activity LED, its GPIO in bits 9.., which this board doesn't need) or a plain reboot */
static uint8_t reset_itf = 0xFFu;

static void resetd_init(void) {}
static bool resetd_deinit(void) { return true; }
static void resetd_reset(uint8_t rhport)
{
    (void)rhport;
    reset_itf = 0xFFu;
}

static uint16_t resetd_open(uint8_t rhport, const tusb_desc_interface_t *d, uint16_t max_len)
{
    (void)rhport;
    TU_VERIFY(d->bInterfaceClass == TUSB_CLASS_VENDOR_SPECIFIC && d->bInterfaceSubClass == RESET_ITF_SUBCLASS &&
              d->bInterfaceProtocol == RESET_ITF_PROTOCOL, 0);
    TU_VERIFY(max_len >= sizeof(tusb_desc_interface_t), 0);
    reset_itf = d->bInterfaceNumber;
    return sizeof(tusb_desc_interface_t);
}

static bool resetd_control_xfer_cb(uint8_t rhport, uint8_t stage, const tusb_control_request_t *r)
{
    (void)rhport;
    if (stage != CONTROL_STAGE_SETUP)
        return true;
    if (r->wIndex != reset_itf)
        return false;
    if (r->bRequest == RESET_REQ_BOOTSEL)
        rom_reset_usb_boot_extra(-1, r->wValue & 0x7Fu, false);   /* (doesn't return) */
    if (r->bRequest == RESET_REQ_FLASH) {
        watchdog_reboot(0, 0, 100);        /* (after the status stage) */
        return tud_control_status(rhport, r);
    }
    return false;
}

static bool resetd_xfer_cb(uint8_t rhport, uint8_t ep, xfer_result_t res, uint32_t n)
{
    (void)rhport; (void)ep; (void)res; (void)n;
    return true;
}

static const usbd_class_driver_t resetd = {
#if CFG_TUSB_DEBUG >= 2
    .name = "RESET",
#endif
    .init = resetd_init,
    .deinit = resetd_deinit,
    .reset = resetd_reset,
    .open = resetd_open,
    .control_xfer_cb = resetd_control_xfer_cb,
    .xfer_cb = resetd_xfer_cb,
    .sof = NULL,
};

const usbd_class_driver_t *usbd_app_driver_get_cb(uint8_t *count)
{
    *count = 1;
    return &resetd;
}

/* 1200 baud: reboot into the bootloader, as pico_stdio_usb does (picotool and the IDEs use it) */
void tud_cdc_line_coding_cb(uint8_t itf, const cdc_line_coding_t *lc)
{
    (void)itf;
    if (lc->bit_rate == 1200u)
        reset_usb_boot(0, 0);
}

/* ---- the drive ------------------------------------------------------------------------------------------------ */
void tud_msc_inquiry_cb(uint8_t lun, uint8_t vendor_id[8], uint8_t product_id[16], uint8_t product_rev[4])
{
    (void)lun;
    memcpy(vendor_id, "BonziTch", 8);
    memcpy(product_id, "FMX addon card  ", 16);
    memcpy(product_rev, "2.0 ", 4);
}

bool tud_msc_test_unit_ready_cb(uint8_t lun)
{
    if (storage_msc_take_changed() && storage_msc_ready()) {
        tud_msc_set_sense(lun, SCSI_SENSE_UNIT_ATTENTION, 0x28, 0x00);   /* not ready to ready: the medium may have changed */
        return false;
    }
    if (!storage_msc_ready()) {
        tud_msc_set_sense(lun, SCSI_SENSE_NOT_READY, 0x3A, 0x00);        /* medium not present */
        return false;
    }
    return true;
}

void tud_msc_capacity_cb(uint8_t lun, uint32_t *block_count, uint16_t *block_size)
{
    (void)lun;
    *block_count = storage_msc_sectors();
    *block_size = SD_BLOCK;
}

bool tud_msc_start_stop_cb(uint8_t lun, uint8_t power_condition, bool start, bool load_eject)
{
    (void)lun;
    (void)power_condition;
    if (load_eject)
        storage_msc_eject(!start);         /* ejected: FatFs gets the card (storage.c); loaded: the drive again */
    return true;
}

bool tud_msc_prevent_allow_medium_removal_cb(uint8_t lun, uint8_t prohibit_removal, uint8_t control)
{
    (void)lun;
    (void)prohibit_removal;
    (void)control;
    return true;                           /* (the FM-1 can always take the card back: the host sees "medium not present") */
}

/* storage.c's drive calls say 0 while core 1 hasn't done the work yet; we are core 1, so do it here */
int32_t tud_msc_read10_cb(uint8_t lun, uint32_t lba, uint32_t offset, void *buffer, uint32_t bufsize)
{
    (void)lun;
    if (offset != 0 || bufsize < SD_BLOCK)
        return -1;
    int r;
    while ((r = storage_msc_read(lba, buffer)) == 0)
        storage_step();
    return r < 0 ? -1 : (int32_t)SD_BLOCK;
}

int32_t tud_msc_write10_cb(uint8_t lun, uint32_t lba, uint32_t offset, uint8_t *buffer, uint32_t bufsize)
{
    (void)lun;
    if (offset != 0 || bufsize < SD_BLOCK)
        return -1;
    int r;
    while ((r = storage_msc_write(lba, buffer)) == 0)
        storage_step();
    if (r < 0)
        return -1;
    while ((r = storage_msc_flush()) == 0)  /* written before the host hears so: its status is the card's */
        storage_step();
    return r < 0 ? -1 : (int32_t)SD_BLOCK;
}

int32_t tud_msc_scsi_cb(uint8_t lun, const uint8_t scsi_cmd[16], void *buffer, uint16_t bufsize)
{
    (void)buffer;
    (void)bufsize;
    switch (scsi_cmd[0]) {
    case 0x35:                             /* SYNCHRONIZE CACHE (10): every write is on the card when it's acknowledged */
        return 0;
    default:
        tud_msc_set_sense(lun, SCSI_SENSE_ILLEGAL_REQUEST, 0x20, 0x00);
        return -1;
    }
}

/* ---- core 1 --------------------------------------------------------------------------------------------------- */
void usb_core1_init(void) { tusb_init(); }

void usb_core1_task(void)
{
    tud_task();
    bool m = tud_mounted() && !tud_suspended();
    mounted = m;
    storage_set_usb(m);
    con_task();
}
