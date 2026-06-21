#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include "display.h"
#include "protocol.h"

/* --------------------------------------------------------------------------
 * Internal helpers
 * -------------------------------------------------------------------------- */

static int backend_write(usbmon_t *m, const uint8_t *buf, size_t len)
{
    int rc = m->backend->write(m->backend, buf, len);
    if (rc != 0)
        fprintf(stderr, "ch340disp: write error: %s\n", strerror(-rc));
    return rc;
}

static void send_cmd(usbmon_t *m, usbmon_cmd_t cmd,
                     uint16_t x, uint16_t y, uint16_t ex, uint16_t ey)
{
    usbmon_pkt_t p = usbmon_encode(cmd, x, y, ex, ey);
    backend_write(m, p.b, sizeof(p.b));
}

/* --------------------------------------------------------------------------
 * HELLO handshake with retry
 * -------------------------------------------------------------------------- */
static int do_hello(usbmon_t *m)
{
    uint8_t hello[6];
    memset(hello, CMD_HELLO, sizeof(hello));

    for (int attempt = 0; attempt < 3; attempt++) {
        if (attempt > 0) {
            m->backend->flush_input(m->backend);
            usleep(200000);
        }

        int rc = backend_write(m, hello, sizeof(hello));
        if (rc != 0) continue;

        uint8_t resp[6];
        int got = m->backend->read(m->backend, resp, 6, 1500);
        if (got == 6) {
            m->backend->flush_input(m->backend);
            usbmon_identify(&m->info, resp);
            return 0;
        }
        fprintf(stderr, "ch340disp: HELLO attempt %d: got %d bytes\n",
                attempt + 1, got);
    }
    /* Fell through — default to Turing 3.5" and continue anyway */
    fprintf(stderr, "ch340disp: HELLO failed after 3 attempts, assuming 320x480\n");
    uint8_t fallback[6] = {0};
    usbmon_identify(&m->info, fallback);
    return -1;
}

/* --------------------------------------------------------------------------
 * Public API
 * -------------------------------------------------------------------------- */

int usbmon_open(usbmon_t *m, usbmon_backend_t *backend, const char *port)
{
    m->backend = backend;
    pthread_mutex_init(&m->lock, NULL);

    int rc = backend->open(backend, port);
    if (rc != 0) return -1;

    do_hello(m);
    printf("[ch340disp] %s  native=%ux%u\n",
           m->info.model, m->info.native_w, m->info.native_h);
    return 0;
}

void usbmon_close(usbmon_t *m)
{
    pthread_mutex_lock(&m->lock);
    m->backend->close(m->backend);
    pthread_mutex_unlock(&m->lock);
    pthread_mutex_destroy(&m->lock);
}

void usbmon_reset(usbmon_t *m)
{
    pthread_mutex_lock(&m->lock);
    send_cmd(m, CMD_RESET, 0, 0, 0, 0);
    pthread_mutex_unlock(&m->lock);
}

void usbmon_screen_off(usbmon_t *m)
{
    pthread_mutex_lock(&m->lock);
    send_cmd(m, CMD_SCREEN_OFF, 0, 0, 0, 0);
    pthread_mutex_unlock(&m->lock);
}

void usbmon_screen_on(usbmon_t *m)
{
    pthread_mutex_lock(&m->lock);
    send_cmd(m, CMD_SCREEN_ON, 0, 0, 0, 0);
    pthread_mutex_unlock(&m->lock);
}

void usbmon_clear_white(usbmon_t *m)
{
    pthread_mutex_lock(&m->lock);
    /* CLEAR works in portrait; set portrait, clear, restore orientation */
    usbmon_orient_t saved = m->info.orientation;
    if (saved != ORIENT_PORTRAIT) {
        usbmon_info_t tmp = m->info;
        tmp.orientation = ORIENT_PORTRAIT;
        /* send orientation command inline without recursing */
        uint8_t buf[16] = {0};
        buf[5]  = CMD_SET_ORIENTATION;
        buf[6]  = ORIENT_PORTRAIT + 100;
        buf[7]  = (uint8_t)(tmp.native_w >> 8);
        buf[8]  = (uint8_t)(tmp.native_w & 0xFF);
        buf[9]  = (uint8_t)(tmp.native_h >> 8);
        buf[10] = (uint8_t)(tmp.native_h & 0xFF);
        backend_write(m, buf, sizeof(buf));
    }
    send_cmd(m, CMD_CLEAR, 0, 0, 0, 0);
    pthread_mutex_unlock(&m->lock);
    if (saved != ORIENT_PORTRAIT)
        usbmon_set_orientation(m, saved);
}

void usbmon_clear_black(usbmon_t *m)
{
    pthread_mutex_lock(&m->lock);
    send_cmd(m, CMD_TO_BLACK, 0, 0, 0, 0);
    pthread_mutex_unlock(&m->lock);
}

void usbmon_set_brightness(usbmon_t *m, int pct)
{
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    int absolute = 255 - (pct * 255) / 100;
    pthread_mutex_lock(&m->lock);
    send_cmd(m, CMD_SET_BRIGHTNESS, (uint16_t)absolute, 0, 0, 0);
    pthread_mutex_unlock(&m->lock);
}

void usbmon_set_orientation(usbmon_t *m, usbmon_orient_t o)
{
    pthread_mutex_lock(&m->lock);
    m->info.orientation = o;
    uint8_t buf[16] = {0};
    buf[5]  = CMD_SET_ORIENTATION;
    buf[6]  = (uint8_t)((int)o + 100);
    /* Always send native (pre-rotation) dimensions */
    buf[7]  = (uint8_t)(m->info.native_w >> 8);
    buf[8]  = (uint8_t)(m->info.native_w & 0xFF);
    buf[9]  = (uint8_t)(m->info.native_h >> 8);
    buf[10] = (uint8_t)(m->info.native_h & 0xFF);
    backend_write(m, buf, sizeof(buf));
    pthread_mutex_unlock(&m->lock);
}

void usbmon_set_mirror(usbmon_t *m, int enable)
{
    pthread_mutex_lock(&m->lock);
    send_cmd(m, CMD_SET_MIRROR, (uint16_t)enable, 0, 0, 0);
    pthread_mutex_unlock(&m->lock);
}

/* --------------------------------------------------------------------------
 * Blit canvas region → display
 * -------------------------------------------------------------------------- */
void usbmon_blit(usbmon_t *m, const canvas_t *c,
                 int sx, int sy, int sw, int sh,
                 int dx, int dy, int chunk_rows)
{
    uint16_t disp_w, disp_h;
    usbmon_effective_size(&m->info, &disp_w, &disp_h);

    /* Clip source to canvas */
    if (sx < 0) { dx -= sx; sw += sx; sx = 0; }
    if (sy < 0) { dy -= sy; sh += sy; sy = 0; }
    if (sx + sw > c->w) sw = c->w - sx;
    if (sy + sh > c->h) sh = c->h - sy;
    /* Clip to display */
    if (dx < 0) { sx -= dx; sw += dx; dx = 0; }
    if (dy < 0) { sy -= dy; sh += dy; dy = 0; }
    if (dx + sw > disp_w) sw = disp_w - dx;
    if (dy + sh > disp_h) sh = disp_h - dy;
    if (sw <= 0 || sh <= 0) return;

    uint16_t x0 = (uint16_t)dx, y0 = (uint16_t)dy;
    uint16_t x1 = (uint16_t)(dx + sw - 1);
    uint16_t y1 = (uint16_t)(dy + sh - 1);

    /* chunk_rows controls write granularity; use native_w (not effective) rows
     * since the USB Full Speed limit is 64-byte packets — native_w * rows * 2 bytes */
    if (chunk_rows <= 0) chunk_rows = 8;
    size_t row_bytes = (size_t)sw * 2;           /* RGB565: 2 bytes/pixel */
    size_t chunk = row_bytes * (size_t)chunk_rows;
    uint16_t *rgb565_row = (uint16_t *)malloc(chunk);
    if (!rgb565_row) return;

    pthread_mutex_lock(&m->lock);
    send_cmd(m, CMD_DISPLAY_BITMAP, x0, y0, x1, y1);

    for (int row = 0; row < sh; ) {
        int rows_this = chunk_rows;
        if (row + rows_this > sh) rows_this = sh - row;

        for (int r = 0; r < rows_this; r++) {
            int src_row = sy + row + r;
            const uint8_t *src = c->buf + (src_row * c->w + sx) * 3;
            rgb888_to_rgb565_le(src, rgb565_row + r * sw, (size_t)sw);
        }
        backend_write(m, (const uint8_t *)rgb565_row,
                      row_bytes * (size_t)rows_this);
        row += rows_this;
    }

    pthread_mutex_unlock(&m->lock);
    free(rgb565_row);
}

void usbmon_display_canvas(usbmon_t *m, canvas_t *c)
{
    int x, y, w, h;
    if (!canvas_get_dirty(c, &x, &y, &w, &h)) return;
    usbmon_blit(m, c, x, y, w, h, x, y, 8);
    canvas_clear_dirty(c);
}
