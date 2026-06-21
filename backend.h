#pragma once
#include <stdint.h>
#include <stddef.h>

/*
 * Abstract I/O backend.  Both termios (cdc_acm) and libusb paths implement
 * this interface so protocol code is identical regardless of backend.
 */
typedef struct usbmon_backend {
    /* Open device.  port may be NULL for auto-detect.
     * Returns 0 on success, -errno on failure. */
    int  (*open)(struct usbmon_backend *b, const char *port);

    /* Write len bytes.  Handles EINTR internally.
     * Returns 0 on success, -errno on failure. */
    int  (*write)(struct usbmon_backend *b, const uint8_t *buf, size_t len);

    /* Read up to len bytes with a timeout in ms.
     * Returns bytes read (may be < len), or -errno on error. */
    int  (*read)(struct usbmon_backend *b,
                 uint8_t *buf, size_t len, int timeout_ms);

    /* Discard any pending input */
    void (*flush_input)(struct usbmon_backend *b);

    /* Close and release all resources */
    void (*close)(struct usbmon_backend *b);

    void *priv;   /* implementation-specific state */
} usbmon_backend_t;

/* Always available */
extern usbmon_backend_t backend_tty;

/* Only functional when compiled with HAVE_LIBUSB */
extern usbmon_backend_t backend_usb;
