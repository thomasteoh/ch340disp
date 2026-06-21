#pragma once
#include <stdint.h>

/* Simple 2-D drawing surface backed by a flat RGB888 buffer.
 * Pixels are stored row-major, 3 bytes per pixel (R,G,B).
 * dirty_x1 < 0 means clean; otherwise dirty_{x1,y1,x2,y2} is the
 * inclusive bounding box of all pixels written since the last clear. */
typedef struct {
    uint8_t *buf;
    int      w, h;
    int      dirty_x1, dirty_y1;
    int      dirty_x2, dirty_y2;
} canvas_t;

typedef struct { uint8_t r, g, b; } rgb_t;

/* Convenience colour constructors */
static inline rgb_t rgb(uint8_t r, uint8_t g, uint8_t b)
    { return (rgb_t){r, g, b}; }
static inline rgb_t rgb_hex(uint32_t hex)
    { return (rgb_t){(hex>>16)&0xFF,(hex>>8)&0xFF,hex&0xFF}; }

/* Allocate / free a canvas */
canvas_t *canvas_new(int w, int h);
void      canvas_free(canvas_t *c);

/* Dirty-region tracking.
 * canvas_get_dirty returns 1 and fills x,y,w,h if any pixels are dirty;
 * returns 0 if nothing has been drawn since the last clear. */
void canvas_clear_dirty(canvas_t *c);
int  canvas_get_dirty(canvas_t *c, int *x, int *y, int *w, int *h);

/* Fill entire canvas */
void canvas_fill(canvas_t *c, rgb_t col);

/* Fill rectangle (clipped) */
void canvas_fill_rect(canvas_t *c, int x, int y, int w, int h, rgb_t col);

/* Horizontal / vertical lines (1 px wide, clipped) */
void canvas_hline(canvas_t *c, int x, int y, int len, rgb_t col);
void canvas_vline(canvas_t *c, int x, int y, int len, rgb_t col);

/* Rectangle outline */
void canvas_rect(canvas_t *c, int x, int y, int w, int h, rgb_t col);

/*
 * Draw a single ASCII character from the embedded 8x8 bitmap font.
 * scale=1 → 8×8 px, scale=2 → 16×16 px, etc.
 * Returns the x advance (scale*8).
 */
int canvas_draw_char(canvas_t *c, int x, int y, char ch,
                     rgb_t fg, rgb_t bg, int scale);

/*
 * Draw a NUL-terminated string.  Wraps if wrap!=0 and text exceeds canvas.
 * Returns the x position after the last character.
 */
int canvas_draw_text(canvas_t *c, int x, int y, const char *s,
                     rgb_t fg, rgb_t bg, int scale);

/*
 * Horizontal progress bar.
 * Draws a bar of total width `w` pixels.  `filled` (0.0–1.0) is the
 * fraction filled.  A 1-px border in `border` colour surrounds the bar.
 */
void canvas_hbar(canvas_t *c, int x, int y, int w, int h,
                 float filled, rgb_t fill_col, rgb_t empty_col, rgb_t border);
