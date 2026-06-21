#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "bench.h"
#include "display.h"
#include "canvas.h"
#include "protocol.h"

static double mono_secs(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC_RAW, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

/* --------------------------------------------------------------------------
 * RGB565 encoding benchmark (no display needed)
 * -------------------------------------------------------------------------- */
void bench_encode(int w, int h, int nrep)
{
    size_t npix = (size_t)w * h;
    uint8_t  *src = (uint8_t  *)malloc(npix * 3);
    uint16_t *dst = (uint16_t *)malloc(npix * 2);
    if (!src || !dst) { fprintf(stderr, "bench_encode: OOM\n"); goto done; }

    /* Fill with a colour gradient */
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            src[(y*w+x)*3+0] = (uint8_t)(x * 255 / w);
            src[(y*w+x)*3+1] = (uint8_t)(y * 255 / h);
            src[(y*w+x)*3+2] = 128;
        }

    /* Warm up */
    rgb888_to_rgb565_le(src, dst, npix);

    double t0 = mono_secs();
    for (int i = 0; i < nrep; i++)
        rgb888_to_rgb565_le(src, dst, npix);
    double elapsed = mono_secs() - t0;

    double mbps = (double)(npix * 3 * nrep) / elapsed / 1e6;
    double fps  = nrep / elapsed;

    printf("encode  %dx%d  %d reps  %.1f ms/frame  %.0f fps  %.0f MB/s input\n",
           w, h, nrep, elapsed / nrep * 1000.0, fps, mbps);
#ifdef __ARM_NEON
    printf("  (NEON path)\n");
#else
    printf("  (scalar path)\n");
#endif

done:
    free(src);
    free(dst);
}

/* --------------------------------------------------------------------------
 * End-to-end throughput: encode + write to display
 * -------------------------------------------------------------------------- */
void bench_display(usbmon_t *m, int nframes)
{
    uint16_t disp_w, disp_h;
    usbmon_size(m, &disp_w, &disp_h);

    canvas_t *c = canvas_new(disp_w, disp_h);
    if (!c) { fprintf(stderr, "bench_display: OOM\n"); return; }

    /* Colour-stripe test pattern */
    static const rgb_t STRIPES[] = {
        {255,0,0},{0,255,0},{0,0,255},{255,255,0},{0,255,255}
    };
    int stripe_w = disp_w / 5;
    for (int i = 0; i < 5; i++)
        canvas_fill_rect(c, i * stripe_w, 0,
                         (i == 4) ? disp_w - i*stripe_w : stripe_w,
                         disp_h, STRIPES[i]);

    printf("bench   %dx%d  %d frames\n", disp_w, disp_h, nframes);

    double t0 = mono_secs();
    for (int i = 0; i < nframes; i++) {
        /* Vary one pixel so the compiler can't optimise the loop away */
        canvas_fill_rect(c, i % disp_w, 0, 1, 1, (rgb_t){(uint8_t)i,0,0});
        usbmon_display_canvas(m, c);
    }
    double elapsed = mono_secs() - t0;

    double fps     = nframes / elapsed;
    size_t bytes   = (size_t)disp_w * disp_h * 2;
    double mbps    = (double)(bytes * nframes) / elapsed / 1e6;

    printf("  total %.2f s  %.1f ms/frame  %.2f fps  %.2f MB/s\n",
           elapsed, elapsed / nframes * 1000.0, fps, mbps);
    printf("  USB FS ceiling: 12 Mbit/s = 1.5 MB/s raw\n");
    printf("  frame size: %zu bytes (%.1f KB)\n", bytes, bytes / 1024.0);

    canvas_free(c);
}
