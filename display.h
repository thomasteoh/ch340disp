#pragma once
#include <pthread.h>
#include "protocol.h"
#include "backend.h"
#include "canvas.h"

typedef struct {
    usbmon_backend_t *backend;
    usbmon_info_t     info;
    pthread_mutex_t   lock;
} usbmon_t;

/* Open device and run HELLO handshake (retries up to 3 times).
 * port may be NULL for auto-detect (/dev/ttyACM*).
 * Returns 0 on success, -1 on failure. */
int usbmon_open(usbmon_t *m, usbmon_backend_t *backend, const char *port);

void usbmon_close(usbmon_t *m);

/* Screen control */
void usbmon_reset(usbmon_t *m);
void usbmon_screen_off(usbmon_t *m);
void usbmon_screen_on(usbmon_t *m);
void usbmon_clear_white(usbmon_t *m);
void usbmon_clear_black(usbmon_t *m);

/* Brightness: 0=off, 100=maximum */
void usbmon_set_brightness(usbmon_t *m, int pct);

/* Orientation.  Sends native dimensions to firmware regardless of rotation. */
void usbmon_set_orientation(usbmon_t *m, usbmon_orient_t o);

/* Mirror mode (1=enable, 0=disable) */
void usbmon_set_mirror(usbmon_t *m, int enable);

/*
 * Blit a canvas sub-region to the display at display-coords (dx, dy).
 * The region is (sx, sy, sw, sh) within the canvas.
 * Clips to both canvas and display bounds.
 * chunk_rows controls how many rows are sent per write (native_w * chunk_rows * 2 bytes).
 */
void usbmon_blit(usbmon_t *m, const canvas_t *c,
                 int sx, int sy, int sw, int sh,
                 int dx, int dy, int chunk_rows);

/* Blit only the dirty region of the canvas and clear the dirty state.
 * Returns without sending anything if nothing has changed. */
void usbmon_display_canvas(usbmon_t *m, canvas_t *c);

/* Effective width/height (post-rotation) */
static inline void usbmon_size(const usbmon_t *m, uint16_t *w, uint16_t *h)
    { usbmon_effective_size(&m->info, w, h); }
