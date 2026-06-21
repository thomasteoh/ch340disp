#include <stdlib.h>
#include <string.h>
#include "canvas.h"
#include "font8x8.h"

canvas_t *canvas_new(int w, int h)
{
    canvas_t *c = (canvas_t *)malloc(sizeof(canvas_t));
    if (!c) return NULL;
    c->buf = (uint8_t *)calloc((size_t)(w * h), 3);
    if (!c->buf) { free(c); return NULL; }
    c->w = w;
    c->h = h;
    c->dirty_x1 = c->dirty_y1 = c->dirty_x2 = c->dirty_y2 = -1;
    return c;
}

void canvas_clear_dirty(canvas_t *c)
{
    c->dirty_x1 = c->dirty_y1 = c->dirty_x2 = c->dirty_y2 = -1;
}

int canvas_get_dirty(canvas_t *c, int *x, int *y, int *w, int *h)
{
    if (c->dirty_x1 < 0) return 0;
    int x1 = c->dirty_x1;
    int y1 = c->dirty_y1;
    int x2 = c->dirty_x2 >= c->w ? c->w - 1 : c->dirty_x2;
    int y2 = c->dirty_y2 >= c->h ? c->h - 1 : c->dirty_y2;
    if (x1 > x2 || y1 > y2) return 0;
    *x = x1; *y = y1; *w = x2 - x1 + 1; *h = y2 - y1 + 1;
    return 1;
}

static inline void mark_dirty(canvas_t *c, int x, int y, int x2, int y2)
{
    if (c->dirty_x1 < 0) {
        c->dirty_x1 = x;  c->dirty_y1 = y;
        c->dirty_x2 = x2; c->dirty_y2 = y2;
    } else {
        if (x  < c->dirty_x1) c->dirty_x1 = x;
        if (y  < c->dirty_y1) c->dirty_y1 = y;
        if (x2 > c->dirty_x2) c->dirty_x2 = x2;
        if (y2 > c->dirty_y2) c->dirty_y2 = y2;
    }
}

void canvas_free(canvas_t *c)
{
    if (c) { free(c->buf); free(c); }
}

static inline void setpix(canvas_t *c, int x, int y, rgb_t col)
{
    uint8_t *p = c->buf + (y * c->w + x) * 3;
    p[0] = col.r; p[1] = col.g; p[2] = col.b;
}

void canvas_fill(canvas_t *c, rgb_t col)
{
    canvas_fill_rect(c, 0, 0, c->w, c->h, col);
}

void canvas_fill_rect(canvas_t *c, int x, int y, int w, int h, rgb_t col)
{
    /* Clip */
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > c->w) w = c->w - x;
    if (y + h > c->h) h = c->h - y;
    if (w <= 0 || h <= 0) return;
    mark_dirty(c, x, y, x + w - 1, y + h - 1);

    /* Fill first row, then memcpy for remaining rows (fast for large rects) */
    uint8_t *row0 = c->buf + (y * c->w + x) * 3;
    for (int i = 0; i < w; i++) {
        row0[i*3+0] = col.r;
        row0[i*3+1] = col.g;
        row0[i*3+2] = col.b;
    }
    size_t rowbytes = (size_t)w * 3;
    for (int r = 1; r < h; r++) {
        uint8_t *dst = c->buf + ((y + r) * c->w + x) * 3;
        memcpy(dst, row0, rowbytes);
    }
}

void canvas_hline(canvas_t *c, int x, int y, int len, rgb_t col)
{
    canvas_fill_rect(c, x, y, len, 1, col);
}

void canvas_vline(canvas_t *c, int x, int y, int len, rgb_t col)
{
    if (x < 0 || x >= c->w) return;
    if (y < 0) { len += y; y = 0; }
    if (y + len > c->h) len = c->h - y;
    if (len <= 0) return;
    mark_dirty(c, x, y, x, y + len - 1);
    for (int i = 0; i < len; i++) setpix(c, x, y + i, col);
}

void canvas_rect(canvas_t *c, int x, int y, int w, int h, rgb_t col)
{
    canvas_hline(c, x,         y,         w, col);
    canvas_hline(c, x,         y + h - 1, w, col);
    canvas_vline(c, x,         y + 1,     h - 2, col);
    canvas_vline(c, x + w - 1, y + 1,     h - 2, col);
}

int canvas_draw_char(canvas_t *c, int x, int y, char ch, rgb_t fg, rgb_t bg, int scale)
{
    if (scale <= 0) scale = 1;
    int idx = (int)(unsigned char)ch - 0x20;
    if (idx < 0 || idx >= 96) idx = 0; /* space for unknown */

    mark_dirty(c, x, y, x + scale * 8 - 1, y + scale * 8 - 1);
    const uint8_t *glyph = font8x8[idx];
    for (int row = 0; row < 8; row++) {
        uint8_t bits = glyph[row];
        for (int col = 0; col < 8; col++) {
            rgb_t pix = (bits & (1 << col)) ? fg : bg;
            if (scale == 1) {
                int px = x + col, py = y + row;
                if (px >= 0 && px < c->w && py >= 0 && py < c->h)
                    setpix(c, px, py, pix);
            } else {
                canvas_fill_rect(c,
                    x + col * scale, y + row * scale,
                    scale, scale, pix);
            }
        }
    }
    return scale * 8;
}

int canvas_draw_text(canvas_t *c, int x, int y, const char *s,
                     rgb_t fg, rgb_t bg, int scale)
{
    int cx = x;
    for (; *s; s++) {
        if (cx + scale * 8 > c->w && cx != x) break; /* no wrap */
        cx += canvas_draw_char(c, cx, y, *s, fg, bg, scale);
    }
    return cx;
}

void canvas_hbar(canvas_t *c, int x, int y, int w, int h,
                 float filled, rgb_t fill_col, rgb_t empty_col, rgb_t border)
{
    canvas_rect(c, x, y, w, h, border);
    int inner_x = x + 1, inner_y = y + 1;
    int inner_w = w - 2, inner_h = h - 2;
    if (inner_w <= 0 || inner_h <= 0) return;

    if (filled < 0.0f) filled = 0.0f;
    if (filled > 1.0f) filled = 1.0f;
    int fill_w = (int)(filled * inner_w);

    if (fill_w > 0)
        canvas_fill_rect(c, inner_x, inner_y, fill_w, inner_h, fill_col);
    if (fill_w < inner_w)
        canvas_fill_rect(c, inner_x + fill_w, inner_y,
                         inner_w - fill_w, inner_h, empty_col);
}
