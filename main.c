#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <signal.h>
#include <unistd.h>
#include <time.h>
#include <math.h>
#include <errno.h>
#include "display.h"
#include "canvas.h"
#include "sysmon.h"
#include "bench.h"
#include "protocol.h"

/* --------------------------------------------------------------------------
 * Signal handling
 * -------------------------------------------------------------------------- */
static volatile int g_running = 1;
static void sighandler(int s) { (void)s; g_running = 0; }

/* --------------------------------------------------------------------------
 * Colour constants for sysmon
 * -------------------------------------------------------------------------- */
#define COL_BG      rgb(0,0,0)
#define COL_TITLE   rgb(40,40,80)
#define COL_TEXT    rgb(220,220,220)
#define COL_LABEL   rgb(160,200,255)
#define COL_OK      rgb(0,200,100)
#define COL_WARN    rgb(255,180,0)
#define COL_CRIT    rgb(220,50,50)
#define COL_BAR_BG  rgb(40,40,40)
#define COL_BORDER  rgb(60,60,60)
#define COL_NET_RX  rgb(50,180,255)
#define COL_NET_TX  rgb(255,140,50)

static rgb_t pct_color(float pct, float hot)
{
    if (pct >= hot) return COL_CRIT;
    if (pct >= hot * 0.75f) return COL_WARN;
    return COL_OK;
}

/* --------------------------------------------------------------------------
 * Format helpers
 * -------------------------------------------------------------------------- */
static void fmt_bytes(char *buf, size_t sz, uint64_t kb)
{
    if (kb >= 1024*1024)
        snprintf(buf, sz, "%.1f GB", kb / (1024.0*1024.0));
    else if (kb >= 1024)
        snprintf(buf, sz, "%.1f MB", kb / 1024.0);
    else
        snprintf(buf, sz, "%llu KB", (unsigned long long)kb);
}

static void fmt_kbps(char *buf, size_t sz, float kbps)
{
    if (kbps >= 1024)
        snprintf(buf, sz, "%.1f MB/s", kbps / 1024.0f);
    else
        snprintf(buf, sz, "%.0f KB/s", kbps);
}

/* --------------------------------------------------------------------------
 * sysmon rendering
 *
 * Layout: title bar + N equal-height rows stacked vertically.
 * Row height is computed dynamically so it adapts to portrait (320x480)
 * and landscape (480x320) — fixing the landscape overflow from Python.
 * -------------------------------------------------------------------------- */
#define NUM_ROWS 5
#define FONT_SCALE 2
#define FONT_H  (8 * FONT_SCALE)    /* 16 px */
#define FONT_W  (8 * FONT_SCALE)    /* 16 px */
#define PAD     6
#define BAR_H  12

static void render_sysmon(canvas_t *c, int brightness_pct)
{
    (void)brightness_pct;
    int cw = c->w, ch = c->h;

    /* --- Title bar --- */
    int title_h = FONT_H + 2 * PAD;
    canvas_fill_rect(c, 0, 0, cw, title_h, COL_TITLE);

    /* Hostname left, time right */
    time_t now = time(NULL);
    struct tm *lt = localtime(&now);
    char timebuf[32];
    strftime(timebuf, sizeof(timebuf), "%H:%M", lt);

    canvas_draw_text(c, PAD, PAD, sysmon_hostname(),
                     COL_TEXT, COL_TITLE, FONT_SCALE);

    int tx = cw - (int)strlen(timebuf) * FONT_W - PAD;
    canvas_draw_text(c, tx, PAD, timebuf,
                     COL_TEXT, COL_TITLE, FONT_SCALE);

    /* --- Rows --- */
    int body_h  = ch - title_h;
    int row_h   = body_h / NUM_ROWS;
    int row_top = title_h;

    cpu_stats_t   cpu;  read_cpu(&cpu);
    mem_stats_t   mem;  read_mem(&mem);
    temp_stats_t  tmp;  read_temp(&tmp);
    disk_stats_t  dsk;  read_disk(&dsk, "/");
    net_stats_t   net;  read_net(&net);

    /* Helper: draw one stat row */
    int r = 0;
    for (; r < NUM_ROWS; r++) {
        int y0 = row_top + r * row_h;
        rgb_t rowbg = (r & 1) ? rgb(14,14,14) : rgb(8,8,8);
        canvas_fill_rect(c, 0, y0, cw, row_h, rowbg);
        canvas_hline(c, 0, y0, cw, COL_BORDER);

        char label[48], value[48];
        rgb_t val_col = COL_OK;
        float pct = 0;
        int show_bar = 1;

        if (r == 0) {
            /* CPU */
            snprintf(label, sizeof(label), "CPU");
            pct = cpu.total_pct;
            val_col = pct_color(pct, 90.0f);
            snprintf(value, sizeof(value), "%.1f%%", pct);

        } else if (r == 1) {
            /* RAM */
            snprintf(label, sizeof(label), "RAM");
            pct = mem.used_pct;
            val_col = pct_color(pct, 90.0f);
            char used[20], total[20];
            fmt_bytes(used,  sizeof(used),  mem.total_kb - mem.avail_kb);
            fmt_bytes(total, sizeof(total), mem.total_kb);
            snprintf(value, sizeof(value), "%s/%s", used, total);

        } else if (r == 2) {
            /* Temperature */
            show_bar = 0;
            snprintf(label, sizeof(label), "TEMP");
            if (tmp.deg_c >= 0) {
                val_col = (tmp.deg_c >= 80.0f) ? COL_CRIT :
                          (tmp.deg_c >= 65.0f) ? COL_WARN : COL_OK;
                snprintf(value, sizeof(value), "%.1fC", tmp.deg_c);
            } else {
                snprintf(value, sizeof(value), "N/A");
            }

        } else if (r == 3) {
            /* Disk */
            snprintf(label, sizeof(label), "DISK");
            pct = dsk.used_pct;
            val_col = pct_color(pct, 90.0f);
            char used[20], total[20];
            fmt_bytes(used,  sizeof(used),  dsk.used_kb);
            fmt_bytes(total, sizeof(total), dsk.total_kb);
            snprintf(value, sizeof(value), "%s/%s", used, total);

        } else {
            /* Network */
            show_bar = 0;
            snprintf(label, sizeof(label), "NET");
            char rxbuf[24], txbuf[24];
            fmt_kbps(rxbuf, sizeof(rxbuf), net.rx_kbps);
            fmt_kbps(txbuf, sizeof(txbuf), net.tx_kbps);
            snprintf(value, sizeof(value), "%s %s", net.iface[0] ? net.iface : "?", "");

            /* Draw arrows + values separately */
            int lx = PAD, ly = y0 + PAD;
            canvas_draw_text(c, lx, ly, label, COL_LABEL, rowbg, FONT_SCALE);
            ly += FONT_H + PAD;
            /* down arrow ↓ RX */
            canvas_draw_text(c, lx, ly, "v", COL_NET_RX, rowbg, FONT_SCALE);
            canvas_draw_text(c, lx + FONT_W + 2, ly, rxbuf, COL_NET_RX, rowbg, FONT_SCALE);
            ly += FONT_H + 2;
            /* up arrow ↑ TX */
            canvas_draw_text(c, lx, ly, "^", COL_NET_TX, rowbg, FONT_SCALE);
            canvas_draw_text(c, lx + FONT_W + 2, ly, txbuf, COL_NET_TX, rowbg, FONT_SCALE);
            continue;
        }

        /* Standard label + value + optional bar */
        int lx = PAD, ly = y0 + PAD;
        canvas_draw_text(c, lx, ly, label, COL_LABEL, rowbg, FONT_SCALE);

        int vx = lx + 5 * FONT_W;
        canvas_draw_text(c, vx, ly, value, val_col, rowbg, FONT_SCALE);

        /* Per-CPU mini bars on the CPU row */
        if (r == 0 && cpu.ncpu > 1) {
            int my = y0 + row_h - BAR_H - PAD;
            int mw = (cw - 2*PAD - (cpu.ncpu-1)*2) / cpu.ncpu;
            for (int ci = 0; ci < cpu.ncpu && ci < 16; ci++) {
                int mx = PAD + ci * (mw + 2);
                canvas_hbar(c, mx, my, mw, BAR_H,
                            cpu.pct[ci] / 100.0f,
                            pct_color(cpu.pct[ci], 90.0f),
                            COL_BAR_BG, COL_BORDER);
            }
        }

        if (show_bar) {
            int by = y0 + row_h - BAR_H - PAD;
            if (r == 0) by -= (cpu.ncpu > 1) ? (BAR_H + 4) : 0;
            canvas_hbar(c, PAD, by, cw - 2*PAD, BAR_H,
                        pct / 100.0f, val_col, COL_BAR_BG, COL_BORDER);
        }
    }

    /* Uptime at very bottom */
    char up[32];
    sysmon_uptime_str(up, sizeof(up));
    canvas_draw_text(c, PAD, row_top + NUM_ROWS * row_h + 2, up,
                     rgb(100,100,100), COL_BG, 1);
}

/* --------------------------------------------------------------------------
 * PPM image loader (P6 binary)
 * -------------------------------------------------------------------------- */
static canvas_t *load_ppm(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); return NULL; }

    char magic[3];
    int w, h, maxval;
    if (fscanf(f, "%2s %d %d %d", magic, &w, &h, &maxval) != 4 ||
        strcmp(magic, "P6") != 0 || maxval != 255) {
        fprintf(stderr, "%s: not a P6 PPM with maxval=255\n", path);
        fclose(f); return NULL;
    }
    fgetc(f); /* consume single whitespace after header */

    canvas_t *c = canvas_new(w, h);
    if (!c) { fclose(f); return NULL; }
    size_t npix = (size_t)w * h;
    if (fread(c->buf, 3, npix, f) != npix) {
        fprintf(stderr, "%s: truncated data\n", path);
        canvas_free(c); fclose(f); return NULL;
    }
    fclose(f);
    return c;
}

/* --------------------------------------------------------------------------
 * Colour-bars test pattern
 * -------------------------------------------------------------------------- */
static void draw_colour_bars(canvas_t *c)
{
    static const rgb_t BARS[] = {
        {255,255,255},{255,255,0},{0,255,255},{0,255,0},
        {255,0,255},{255,0,0},{0,0,255}
    };
    int n = 7, bw = c->w / n;
    for (int i = 0; i < n; i++)
        canvas_fill_rect(c, i*bw, 0,
                         (i == n-1) ? c->w - i*bw : bw, c->h, BARS[i]);
}

/* --------------------------------------------------------------------------
 * CLI
 * -------------------------------------------------------------------------- */
static void usage(const char *prog)
{
    printf(
        "Usage: %s [options] <command> [args]\n"
        "\n"
        "Userspace driver for CH340-based USB display panels (UsbPCMonitor, Turing Smart Screen).\n"
        "Device auto-detected at /dev/ttyACM*. Protocol: 115200 baud, RTS/CTS, RGB565 LE.\n"
        "\n"
        "Options:\n"
        "  --port <dev>         Serial port  (default: auto-detect /dev/ttyACM*)\n"
        "  --backend tty|usb    I/O backend  (default: tty)\n"
        "                         tty  — termios via cdc_acm kernel driver\n"
        "                         usb  — libusb direct bulk transfer (needs HAVE_LIBUSB build)\n"
        "  --brightness <0-100> Backlight level applied on open  (default: 80)\n"
        "  --orient <0-3>       Orientation on open: 0=portrait 1=reverse-portrait\n"
        "                                            2=landscape 3=reverse-landscape\n"
        "  --interval <secs>    sysmon refresh interval  (default: 1.0)\n"
        "  --frames <n>         bench frame count         (default: 10)\n"
        "\n"
        "Options must precede the command name.\n"
        "  --help               Show this help and exit\n"
        "\n"
        "Commands:\n"
        "  probe                Detect display; print model, resolution, orientation\n"
        "  sysmon               Live dashboard: CPU/RAM/temp/disk/net  (Ctrl-C to stop)\n"
        "  bench                End-to-end throughput: encode + write N full frames\n"
        "  bench-encode         RGB565 encode throughput only (no display required)\n"
        "  display <file.ppm>   Push a P6 PPM image; scales to fit if larger than display\n"
        "  test                 Colour bars for 2 s, then text overlay for 3 s\n"
        "  clear                Clear display to black\n"
        "  brightness <0-100>   Set backlight level and exit\n"
        "\n"
        "Examples:\n"
        "  %s probe\n"
        "  %s --brightness 60 sysmon --interval 2\n"
        "  %s --orient 2 display photo.ppm\n"
        "  %s --frames 5 bench\n"
        , prog, prog, prog, prog, prog);
}

int main(int argc, char **argv)
{
    const char *port     = NULL;
    const char *backend_name = "tty";
    int brightness = 80;
    int orient     = -1;  /* -1 = don't change */
    double interval = 1.0;
    int nframes = 10;

    int i = 1;
    for (; i < argc; i++) {
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            usage(argv[0]); return 0;
        } else if (strcmp(argv[i], "--port") == 0 && i+1 < argc)
            port = argv[++i];
        else if (strcmp(argv[i], "--backend") == 0 && i+1 < argc)
            backend_name = argv[++i];
        else if (strcmp(argv[i], "--brightness") == 0 && i+1 < argc)
            brightness = atoi(argv[++i]);
        else if (strcmp(argv[i], "--orient") == 0 && i+1 < argc)
            orient = atoi(argv[++i]);
        else if (strcmp(argv[i], "--interval") == 0 && i+1 < argc)
            interval = atof(argv[++i]);
        else if (strcmp(argv[i], "--frames") == 0 && i+1 < argc)
            nframes = atoi(argv[++i]);
        else
            break;
    }

    if (i >= argc) { usage(argv[0]); return 1; }
    const char *cmd = argv[i++];

    /* bench-encode doesn't need a display */
    if (strcmp(cmd, "bench-encode") == 0) {
        bench_encode(320, 480, 100);
        return 0;
    }

    /* All other commands need an open display */
    usbmon_backend_t *backend = &backend_tty;
    if (strcmp(backend_name, "usb") == 0) backend = &backend_usb;

    usbmon_t mon;
    if (usbmon_open(&mon, backend, port) != 0) return 1;

    usbmon_set_brightness(&mon, brightness);
    if (orient >= 0 && orient <= 3)
        usbmon_set_orientation(&mon, (usbmon_orient_t)orient);

    uint16_t dw, dh;
    usbmon_size(&mon, &dw, &dh);

    /* ---- probe ---- */
    if (strcmp(cmd, "probe") == 0) {
        printf("Model:       %s\n", mon.info.model);
        printf("Native:      %ux%u\n", mon.info.native_w, mon.info.native_h);
        printf("Effective:   %ux%u (orientation=%d)\n", dw, dh, mon.info.orientation);
        printf("Brightness:  %d%%\n", brightness);
        goto done;
    }

    /* ---- clear ---- */
    if (strcmp(cmd, "clear") == 0) {
        usbmon_clear_black(&mon);
        goto done;
    }

    /* ---- brightness ---- */
    if (strcmp(cmd, "brightness") == 0) {
        if (i < argc) usbmon_set_brightness(&mon, atoi(argv[i]));
        goto done;
    }

    /* ---- bench ---- */
    if (strcmp(cmd, "bench") == 0) {
        bench_display(&mon, nframes);
        goto done;
    }

    /* ---- display <file.ppm> ---- */
    if (strcmp(cmd, "display") == 0) {
        if (i >= argc) { fprintf(stderr, "display requires a .ppm file\n"); goto done; }
        canvas_t *img = load_ppm(argv[i]);
        if (!img) goto done;

        /* Scale to fit display if needed */
        if (img->w > dw || img->h > dh) {
            float scale = fminf((float)dw/img->w, (float)dh/img->h);
            int nw = (int)(img->w * scale);
            int nh = (int)(img->h * scale);
            canvas_t *scaled = canvas_new(dw, dh);
            if (scaled) {
                canvas_fill(scaled, COL_BG);
                /* Simple nearest-neighbour scale */
                for (int y = 0; y < nh; y++)
                    for (int x = 0; x < nw; x++) {
                        int sx = (int)(x / scale), sy = (int)(y / scale);
                        uint8_t *s = img->buf + (sy * img->w + sx) * 3;
                        uint8_t *d = scaled->buf + (y * scaled->w + x) * 3;
                        d[0]=s[0]; d[1]=s[1]; d[2]=s[2];
                    }
                canvas_free(img);
                img = scaled;
            }
        }

        usbmon_display_canvas(&mon, img);
        canvas_free(img);
        goto done;
    }

    /* ---- test ---- */
    if (strcmp(cmd, "test") == 0) {
        canvas_t *c = canvas_new(dw, dh);
        if (!c) goto done;

        /* Colour bars */
        draw_colour_bars(c);
        usbmon_display_canvas(&mon, c);
        sleep(2);

        /* Text overlay */
        canvas_fill(c, COL_BG);
        canvas_draw_text(c, PAD, PAD,          "ch340disp", COL_OK, COL_BG, 3);
        canvas_draw_text(c, PAD, PAD + 30,     mon.info.model, COL_TEXT, COL_BG, 2);
        char szbuf[32];
        snprintf(szbuf, sizeof(szbuf), "%ux%u", dw, dh);
        canvas_draw_text(c, PAD, PAD + 60,     szbuf, COL_LABEL, COL_BG, 2);
        canvas_draw_text(c, PAD, PAD + 90,     "NEON:"
#ifdef __ARM_NEON
            " yes",
#else
            " no",
#endif
            COL_LABEL, COL_BG, 2);

        /* Sample bar */
        canvas_hbar(c, PAD, PAD + 130, dw - 2*PAD, 16,
                    0.65f, COL_OK, COL_BAR_BG, COL_BORDER);
        canvas_draw_text(c, PAD, PAD + 154, "65%", COL_OK, COL_BG, 1);

        usbmon_display_canvas(&mon, c);
        sleep(3);
        canvas_free(c);
        goto done;
    }

    /* ---- sysmon ---- */
    if (strcmp(cmd, "sysmon") == 0) {
        signal(SIGINT,  sighandler);
        signal(SIGTERM, sighandler);

        /* Prime CPU reading */
        cpu_stats_t cpu0; read_cpu(&cpu0);
        usleep(200000);

        canvas_t *c = canvas_new(dw, dh);
        if (!c) goto done;

        long interval_us = (long)(interval * 1e6);

        while (g_running) {
            struct timespec t0;
            clock_gettime(CLOCK_MONOTONIC, &t0);

            render_sysmon(c, brightness);
            usbmon_display_canvas(&mon, c);

            struct timespec t1;
            clock_gettime(CLOCK_MONOTONIC, &t1);
            long elapsed_us = (long)((t1.tv_sec - t0.tv_sec) * 1000000L +
                                     (t1.tv_nsec - t0.tv_nsec) / 1000);
            long sleep_us = interval_us - elapsed_us;
            if (sleep_us > 0) usleep((useconds_t)sleep_us);
        }

        usbmon_clear_black(&mon);
        canvas_free(c);
        goto done;
    }

    fprintf(stderr, "unknown command: %s\n", cmd);
    usage(argv[0]);

done:
    usbmon_close(&mon);
    return 0;
}
