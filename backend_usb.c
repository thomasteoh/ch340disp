#include <stdio.h>
#include <errno.h>
#include <string.h>
#include "backend.h"
#include "protocol.h"

#ifdef HAVE_LIBUSB
#include <libusb-1.0/libusb.h>

/* --------------------------------------------------------------------------
 * libusb backend — bypasses cdc_acm, claims interface 1 directly.
 *
 * Endpoint layout (confirmed from lsusb -v):
 *   Interface 0 (CDC ACM control): ep 0x81 interrupt IN 8 bytes
 *   Interface 1 (CDC data):        ep 0x02 bulk OUT 64 bytes max
 *                                  ep 0x82 bulk IN  64 bytes max
 *
 * We only need interface 1 for bulk I/O.
 * -------------------------------------------------------------------------- */

#define EP_OUT   0x02
#define EP_IN    0x82
#define IFACE    1
#define TIMEOUT  5000  /* ms for bulk transfers */

typedef struct {
    libusb_context       *ctx;
    libusb_device_handle *dev;
    int                   kernel_attached; /* was cdc_acm active? */
} usb_priv_t;

/* CDC SET_LINE_CODING — firmware may check baud rate */
static int set_line_coding(libusb_device_handle *dev, uint32_t baud)
{
    struct __attribute__((packed)) {
        uint32_t baud;
        uint8_t  stop_bits;  /* 0=1 stop */
        uint8_t  parity;     /* 0=none */
        uint8_t  data_bits;  /* 8 */
    } lc = { baud, 0, 0, 8 };
    int r = libusb_control_transfer(dev,
        0x21,        /* bmRequestType: host→device, class, interface */
        0x20,        /* bRequest: SET_LINE_CODING */
        0,           /* wValue */
        IFACE,       /* wIndex: interface 1 */
        (uint8_t *)&lc, sizeof(lc), 1000);
    return (r < 0) ? r : 0;
}

static int usb_open(usbmon_backend_t *b, const char *port)
{
    (void)port;  /* libusb ignores path; identifies by VID/PID */
    usb_priv_t *p = (usb_priv_t *)b->priv;

    int r = libusb_init(&p->ctx);
    if (r < 0) {
        fprintf(stderr, "ch340disp: libusb_init: %s\n", libusb_error_name(r));
        return -EIO;
    }

    p->dev = libusb_open_device_with_vid_pid(p->ctx, USBMON_VID, USBMON_PID);
    if (!p->dev) {
        fprintf(stderr, "ch340disp: device %04x:%04x not found\n",
                USBMON_VID, USBMON_PID);
        libusb_exit(p->ctx);
        p->ctx = NULL;
        return -ENOENT;
    }

    /* Detach cdc_acm from interface 1 if active */
    p->kernel_attached = 0;
    if (libusb_kernel_driver_active(p->dev, IFACE) == 1) {
        r = libusb_detach_kernel_driver(p->dev, IFACE);
        if (r < 0) {
            fprintf(stderr, "ch340disp: detach kernel driver: %s\n",
                    libusb_error_name(r));
            libusb_close(p->dev);
            libusb_exit(p->ctx);
            p->dev = NULL; p->ctx = NULL;
            return -EIO;
        }
        p->kernel_attached = 1;
    }

    r = libusb_claim_interface(p->dev, IFACE);
    if (r < 0) {
        fprintf(stderr, "ch340disp: claim interface: %s\n", libusb_error_name(r));
        if (p->kernel_attached)
            libusb_attach_kernel_driver(p->dev, IFACE);
        libusb_close(p->dev);
        libusb_exit(p->ctx);
        p->dev = NULL; p->ctx = NULL;
        return -EIO;
    }

    /* Firmware may need this even though baud is meaningless over USB */
    set_line_coding(p->dev, USBMON_BAUD);

    return 0;
}

static int usb_write(usbmon_backend_t *b, const uint8_t *buf, size_t len)
{
    usb_priv_t *p = (usb_priv_t *)b->priv;
    size_t sent = 0;
    while (sent < len) {
        int transferred = 0;
        size_t chunk = len - sent;
        int r = libusb_bulk_transfer(p->dev, EP_OUT,
                                     (uint8_t *)(buf + sent),
                                     (int)(chunk < 65536 ? chunk : 65536),
                                     &transferred, TIMEOUT);
        if (r < 0 && r != LIBUSB_ERROR_TIMEOUT) {
            fprintf(stderr, "ch340disp: bulk write: %s\n", libusb_error_name(r));
            return -EIO;
        }
        if (transferred > 0)
            sent += (size_t)transferred;
        else if (r == LIBUSB_ERROR_TIMEOUT)
            return -ETIMEDOUT;
    }
    return 0;
}

static int usb_read(usbmon_backend_t *b, uint8_t *buf, size_t len, int timeout_ms)
{
    usb_priv_t *p = (usb_priv_t *)b->priv;
    int transferred = 0;
    int r = libusb_bulk_transfer(p->dev, EP_IN, buf, (int)len,
                                 &transferred, timeout_ms);
    if (r < 0 && r != LIBUSB_ERROR_TIMEOUT) {
        fprintf(stderr, "ch340disp: bulk read: %s\n", libusb_error_name(r));
        return -EIO;
    }
    return transferred;
}

static void usb_flush_input(usbmon_backend_t *b)
{
    usb_priv_t *p = (usb_priv_t *)b->priv;
    uint8_t tmp[64];
    int transferred = 0;
    /* Drain up to 10 packets with a short timeout */
    for (int i = 0; i < 10; i++) {
        int r = libusb_bulk_transfer(p->dev, EP_IN, tmp, sizeof(tmp),
                                     &transferred, 50);
        if (r == LIBUSB_ERROR_TIMEOUT || transferred == 0) break;
    }
}

static void usb_close(usbmon_backend_t *b)
{
    usb_priv_t *p = (usb_priv_t *)b->priv;
    if (p->dev) {
        libusb_release_interface(p->dev, IFACE);
        if (p->kernel_attached)
            libusb_attach_kernel_driver(p->dev, IFACE);
        libusb_close(p->dev);
        p->dev = NULL;
    }
    if (p->ctx) {
        libusb_exit(p->ctx);
        p->ctx = NULL;
    }
}

static usb_priv_t _usb_priv;

usbmon_backend_t backend_usb = {
    .open        = usb_open,
    .write       = usb_write,
    .read        = usb_read,
    .flush_input = usb_flush_input,
    .close       = usb_close,
    .priv        = &_usb_priv,
};

#else /* !HAVE_LIBUSB */

/* Stub: libusb not available at build time */
static int usb_stub_open(usbmon_backend_t *b, const char *port)
{
    (void)b; (void)port;
    fprintf(stderr, "ch340disp: libusb backend not compiled in "
            "(install libusb1-devel and rebuild with HAVE_LIBUSB)\n");
    return -ENOSYS;
}
static int usb_stub_write(usbmon_backend_t *b, const uint8_t *buf, size_t len)
    { (void)b;(void)buf;(void)len; return -ENOSYS; }
static int usb_stub_read(usbmon_backend_t *b, uint8_t *buf, size_t len, int t)
    { (void)b;(void)buf;(void)len;(void)t; return -ENOSYS; }
static void usb_stub_flush(usbmon_backend_t *b) { (void)b; }
static void usb_stub_close(usbmon_backend_t *b) { (void)b; }

usbmon_backend_t backend_usb = {
    .open        = usb_stub_open,
    .write       = usb_stub_write,
    .read        = usb_stub_read,
    .flush_input = usb_stub_flush,
    .close       = usb_stub_close,
    .priv        = NULL,
};

#endif /* HAVE_LIBUSB */
