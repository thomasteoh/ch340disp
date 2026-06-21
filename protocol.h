#pragma once
#include <stdint.h>
#include <stddef.h>

/* USB identification */
#define USBMON_VID     0x1A86
#define USBMON_PID     0x5722
#define USBMON_BAUD    115200
#define USBMON_SERIAL  "USB35INCHIPSV2"

typedef enum {
    CMD_RESET           = 101,
    CMD_CLEAR           = 102,
    CMD_TO_BLACK        = 103,
    CMD_SCREEN_OFF      = 108,
    CMD_SCREEN_ON       = 109,
    CMD_SET_BRIGHTNESS  = 110,
    CMD_SET_ORIENTATION = 121,
    CMD_SET_MIRROR      = 122,
    CMD_DISPLAY_PIXELS  = 195,
    CMD_DISPLAY_BITMAP  = 197,
    CMD_LCD_28          = 40,
    CMD_LCD_29          = 41,
    CMD_HELLO           = 69,
} usbmon_cmd_t;

typedef enum {
    ORIENT_PORTRAIT          = 0,
    ORIENT_REVERSE_PORTRAIT  = 1,
    ORIENT_LANDSCAPE         = 2,
    ORIENT_REVERSE_LANDSCAPE = 3,
} usbmon_orient_t;

/* Six-byte protocol packet */
typedef struct { uint8_t b[6]; } usbmon_pkt_t;

typedef struct {
    uint16_t        native_w;    /* physical width  (portrait) */
    uint16_t        native_h;    /* physical height (portrait) */
    usbmon_orient_t orientation;
    const char     *model;
} usbmon_info_t;

/* Encode a 6-byte command packet */
usbmon_pkt_t usbmon_encode(usbmon_cmd_t cmd,
                            uint16_t x, uint16_t y,
                            uint16_t ex, uint16_t ey);

/* Populate info from the 6-byte HELLO response */
void usbmon_identify(usbmon_info_t *info, const uint8_t resp[6]);

/* Effective (post-rotation) width and height */
void usbmon_effective_size(const usbmon_info_t *info,
                            uint16_t *w, uint16_t *h);

/*
 * Convert packed RGB888 to RGB565 little-endian in-place.
 * dst must point to npix*2 bytes; src points to npix*3 bytes.
 * Uses ARM NEON when __ARM_NEON is defined (aarch64 / armv7+neon).
 */
void rgb888_to_rgb565_le(const uint8_t *src, uint16_t *dst, size_t npix);
