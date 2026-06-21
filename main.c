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
#include "module.h"

/* --------------------------------------------------------------------------
 * Signal handling
 * -------------------------------------------------------------------------- */
static volatile int g_running = 1;
static void sighandler(int s) { (void)s; g_running = 0; }

/* --------------------------------------------------------------------------
 * Colour constants for sysmon
 * -------------------------------------------------------------------------- */
#define COL_BG      rgb(0,0,0)
#define COL_TITLE   rgb(30,30,30)
#define COL_TEXT    rgb(200,200,200)
#define COL_LABEL   rgb(130,130,130)
#define COL_OK      rgb(155,155,155)
#define COL_WARN    rgb(105,105,105)
#define COL_CRIT    rgb(210,100,100)   /* pastel red — only colour */
#define COL_BAR_BG  rgb(35,35,35)
#define COL_BORDER  rgb(55,55,55)

static rgb_t pct_color(float pct, float hot)
{
    if (pct >= hot) return COL_CRIT;
    if (pct >= hot * 0.75f) return COL_WARN;
    return COL_OK;
}

/* --------------------------------------------------------------------------
 * Format helpers
 * -------------------------------------------------------------------------- */
__attribute__((unused)) static void fmt_bytes(char *buf, size_t sz, uint64_t kb)
{
    if (kb >= 1024*1024)
        snprintf(buf, sz, "%.1f GB", kb / (1024.0*1024.0));
    else if (kb >= 1024)
        snprintf(buf, sz, "%.1f MB", kb / 1024.0);
    else
        snprintf(buf, sz, "%llu KB", (unsigned long long)kb);
}

/* Compact form for scale-2 display — max 5 chars, no spaces ("3.2G", "512M"). */
static void fmt_bytes_short(char *buf, size_t sz, uint64_t kb)
{
    if (kb >= 1024*1024)
        snprintf(buf, sz, "%.1fG", kb / (1024.0*1024.0));
    else if (kb >= 1024)
        snprintf(buf, sz, "%.0fM", kb / 1024.0);
    else
        snprintf(buf, sz, "%lluK", (unsigned long long)kb);
}

/* Thick-ish diagonal line via Bresenham (canvas only has h/v primitives). */
static void draw_line(canvas_t *c, int x0, int y0, int x1, int y1,
                      int thick, rgb_t col)
{
    int dx =  abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    int t = thick < 1 ? 1 : thick;
    for (;;) {
        canvas_fill_rect(c, x0 - t/2, y0 - t/2, t, t, col);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}


/* --------------------------------------------------------------------------
 * Module-based sysmon rendering
 *
 * Each stat is an independent module_t with a weight controlling its share
 * of the screen height.  module_layout() tiles them top-to-bottom with no
 * gaps.  Each render function caches a key string and skips drawing (and
 * therefore skips marking the canvas dirty) when nothing has changed.
 * -------------------------------------------------------------------------- */
#define PAD    6
#define BAR_H  12

/* Pick font scale so text fits comfortably in the available height. */
static inline int mod_scale(int h) { return (h >= 40) ? 2 : 1; }

/* Shared stats — populated once per tick before module renders,
 * so every module sees the same snapshot and read_cpu() delta is accurate. */
static cpu_stats_t  g_cpu;
static mem_stats_t  g_mem;
static temp_stats_t g_tmp;

/* ---- file key-value reader ---- */
static int kv_get(const char *path, const char *key, char *out, size_t sz)
{
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    char line[256];
    size_t kl = strlen(key);
    int found = 0;
    while (!found && fgets(line, sizeof(line), f)) {
        if (strncmp(line, key, kl) == 0 && line[kl] == '=') {
            char *v  = line + kl + 1;
            char *nl = v + strcspn(v, "\r\n"); *nl = '\0';
            snprintf(out, sz, "%s", v);
            found = 1;
        }
    }
    fclose(f);
    return found;
}

/* ---- compact combined sysmon ---- */
static void mod_sysmon_render(module_t *m, canvas_t *c)
{
    static char prev_key[64];
    static time_t last_check = 0;

    time_t now = time(NULL);
    if (prev_key[0] && now - last_check < 5) return;
    last_check = now;

    struct tm *lt = localtime(&now);
    char timebuf[8];
    strftime(timebuf, sizeof(timebuf), "%H:%M", lt);

    char key[64];
    snprintf(key, sizeof(key), "%s|%.0f|%llu|%.0f",
             timebuf, g_cpu.total_pct,
             (unsigned long long)(g_mem.total_kb - g_mem.avail_kb),
             g_tmp.deg_c);
    if (strcmp(key, prev_key) == 0) return;
    memcpy(prev_key, key, sizeof(key));

    int x = m->x, y = m->y, w = m->w, h = m->h;
    rgb_t bg = COL_BG;
    canvas_fill_rect(c, x, y, w, h, bg);

    /* Row 1: time (scale 2, prominent) · hostname · uptime (scale 1) */
    int ly = y + PAD;
    canvas_draw_text(c, x + PAD, ly, timebuf, COL_TEXT, bg, 2);  /* 80px wide */

    const char *hn = sysmon_hostname();
    int hn_x = x + w/2 - (int)strlen(hn) * 4;
    canvas_draw_text(c, hn_x, ly + 4, hn, rgb(140,140,140), bg, 1);

    char upbuf[24]; sysmon_uptime_str(upbuf, sizeof(upbuf));
    int uw = (int)strlen(upbuf) * 8;
    canvas_draw_text(c, x + w - uw - PAD, ly + 4, upbuf, rgb(90,90,90), bg, 1);

    /* Three stat blocks (CPU | RAM | TEMP):
     *   label at scale 1, value at scale 2, then a tall bar to the bottom. */
    int bw       = (w - 2*PAD) / 3;      /* ~102px each */
    int stat_y   = ly + 16 + 6;          /* y+28 — below scale-2 time */
    int val_y    = stat_y + 8 + 2;       /* y+38 — scale-2 value       */
    int bar_y    = val_y  + 16 + 4;      /* y+58 — tall bar starts     */
    int bar_h    = (y + h - PAD) - bar_y; /* ~56px                      */

    /* CPU */
    {
        int bx = x + PAD;
        rgb_t col = pct_color(g_cpu.total_pct, 90.0f);
        char val[8]; snprintf(val, sizeof(val), "%.0f%%", g_cpu.total_pct);
        canvas_draw_text(c, bx, stat_y, "CPU", COL_LABEL, bg, 1);
        canvas_draw_text(c, bx, val_y,  val,   col,       bg, 2);
        if (bar_h >= 4)
            canvas_hbar(c, bx, bar_y, bw - 2, bar_h,
                        g_cpu.total_pct / 100.0f, col, COL_BAR_BG, COL_BORDER);
    }
    /* RAM */
    {
        int bx = x + PAD + bw;
        float ram_pct = (g_mem.total_kb > 0)
                      ? (float)(g_mem.total_kb - g_mem.avail_kb) / (float)g_mem.total_kb
                      : 0.0f;
        rgb_t col = pct_color(ram_pct * 100.0f, 90.0f);
        char val[12]; fmt_bytes_short(val, sizeof(val), g_mem.total_kb - g_mem.avail_kb);
        canvas_draw_text(c, bx, stat_y, "RAM", COL_LABEL, bg, 1);
        canvas_draw_text(c, bx, val_y,  val,   col,       bg, 2);
        if (bar_h >= 4)
            canvas_hbar(c, bx, bar_y, bw - 2, bar_h,
                        ram_pct, col, COL_BAR_BG, COL_BORDER);
    }
    /* TEMP */
    {
        int bx = x + PAD + 2*bw;
        rgb_t col = (g_tmp.deg_c >= 80.0f) ? COL_CRIT :
                    (g_tmp.deg_c >= 65.0f) ? COL_WARN : COL_OK;
        char val[8];
        snprintf(val, sizeof(val), (g_tmp.deg_c >= 0.0f) ? "%.0fC" : "N/A", g_tmp.deg_c);
        canvas_draw_text(c, bx, stat_y, "TEMP", COL_LABEL, bg, 1);
        canvas_draw_text(c, bx, val_y,  val,    col,       bg, 2);
        if (bar_h >= 4 && g_tmp.deg_c >= 0.0f) {
            float filled = g_tmp.deg_c / 85.0f;
            if (filled > 1.0f) filled = 1.0f;
            canvas_hbar(c, bx, bar_y, (x + w - PAD) - bx - 2, bar_h,
                        filled, col, COL_BAR_BG, COL_BORDER);
        }
    }
}

/* ---- Claude API usage: weekly utilisation line chart ----
 *
 * Data file: $HOME/.cache/ch340disp/claude.txt
 *   week_limit=100000      (token budget for the current week)
 *   day_tokens=N,N,N,N,N,N,N  (tokens used Mon–Sun; 0 for future days)
 *   week_pct=67.3          (optional; weekly % — computed from the above if absent)
 *   session_pct=42         (current rolling 5-hour window usage %, shown at the dot)
 *
 * Renders a line tracing cumulative weekly utilisation from Mon up to today,
 * a marker dot at today's point, and the live 5-hour-window % beside it. */
static void mod_claude_render(module_t *m, canvas_t *c)
{
    static char prev_key[96];
    static char data_path[256];
    static int  path_rdy = 0;
    if (!path_rdy) {
        const char *home = getenv("HOME");
        snprintf(data_path, sizeof(data_path), "%s/.cache/ch340disp/claude.txt",
                 home ? home : "/root");
        path_rdy = 1;
    }

    char tmp[64];
    float week_pct    = -1.0f;
    float session_pct = -1.0f;
    long  week_limit  = 100000L;
    char  day_str[64] = "";
    if (kv_get(data_path, "week_pct",    tmp, sizeof(tmp))) week_pct    = atof(tmp);
    if (kv_get(data_path, "session_pct", tmp, sizeof(tmp))) session_pct = atof(tmp);
    if (kv_get(data_path, "week_limit",  tmp, sizeof(tmp))) week_limit  = atol(tmp);
    kv_get(data_path, "day_tokens", day_str, sizeof(day_str));

    time_t tnow = time(NULL);
    struct tm *lt = localtime(&tnow);
    int today = (lt->tm_wday == 0) ? 6 : lt->tm_wday - 1;  /* 0=Mon … 6=Sun */

    long day_tok[7] = {0,0,0,0,0,0,0};
    if (day_str[0]) {
        char *p = day_str;
        for (int di = 0; di < 7; di++) {
            day_tok[di] = strtol(p, &p, 10);
            if (*p == ',') p++; else break;
        }
    }
    /* Cumulative % of the weekly budget at each day. */
    float cum_pct[7];
    long cum = 0;
    for (int di = 0; di < 7; di++) {
        cum += day_tok[di];
        cum_pct[di] = (week_limit > 0) ? (float)cum / (float)week_limit : 0.0f;
        if (cum_pct[di] > 1.0f) cum_pct[di] = 1.0f;
    }
    if (week_pct < 0.0f) week_pct = cum_pct[today] * 100.0f;

    char key[96];
    snprintf(key, sizeof(key), "%.1f|%.1f|%d|%s",
             week_pct, session_pct, today, day_str);
    if (strcmp(key, prev_key) == 0) return;
    memcpy(prev_key, key, sizeof(key));

    int x = m->x, y = m->y, w = m->w, h = m->h;
    rgb_t bg = COL_BG;
    canvas_fill_rect(c, x, y, w, h, bg);

    /* Header: "CLAUDE" left, weekly % right */
    int ly = y + PAD;
    canvas_draw_text(c, x + PAD, ly, "CLAUDE", rgb(110,110,110), bg, 1);
    {
        char pct_s[12]; snprintf(pct_s, sizeof(pct_s), "wk %.0f%%", week_pct);
        rgb_t col = (week_pct >= 90.0f) ? COL_CRIT :
                    (week_pct >= 70.0f) ? COL_WARN : COL_OK;
        int tw = (int)strlen(pct_s) * 8;
        canvas_draw_text(c, x + w - tw - PAD, ly, pct_s, col, bg, 1);
    }

    /* Line chart: cumulative weekly utilisation, Mon→today. */
    int chart_top = ly + 8 + 4;            /* y+18 */
    int chart_bot = y + h - PAD;           /* y+54 */
    int chart_h   = chart_bot - chart_top; /* 36px */
    int left      = x + PAD;
    int right     = x + w - PAD;
    int span      = right - left;

    /* Baseline + faint day ticks (Mon..Sun). */
    canvas_hline(c, left, chart_bot, span, COL_BORDER);
    for (int di = 0; di < 7; di++) {
        int px = left + di * span / 6;
        rgb_t tc = (di == today) ? rgb(80,80,80) : rgb(30,30,30);
        canvas_vline(c, px, chart_bot - 2, 3, tc);
    }

    /* Plot the cumulative line from Mon up to today. */
    rgb_t line_col = rgb(130,130,130);
    int px_prev = 0, py_prev = 0;
    for (int di = 0; di <= today; di++) {
        int px = left + di * span / 6;
        int py = chart_bot - (int)(cum_pct[di] * (float)chart_h);
        if (di > 0)
            draw_line(c, px_prev, py_prev, px, py, 2, line_col);
        px_prev = px; py_prev = py;
    }

    /* Marker dot at today's point + the current 5-hour window % beside it. */
    int dot_x = px_prev, dot_y = py_prev;
    canvas_fill_rect(c, dot_x - 2, dot_y - 2, 5, 5, rgb(200,200,200));
    canvas_rect(c, dot_x - 3, dot_y - 3, 7, 7, rgb(60,60,60));

    if (session_pct >= 0.0f) {
        char s[8]; snprintf(s, sizeof(s), "%.0f%%", session_pct);
        rgb_t scol = (session_pct >= 90.0f) ? COL_CRIT :
                     (session_pct >= 70.0f) ? COL_WARN : COL_OK;
        int tw = (int)strlen(s) * 8;
        /* Keep the label on-screen: left of the dot if it's near the right. */
        int lx = (dot_x + 6 + tw > right) ? dot_x - 6 - tw : dot_x + 6;
        int lyy = dot_y - 4;
        if (lyy < chart_top) lyy = chart_top;
        if (lyy + 8 > chart_bot) lyy = chart_bot - 8;
        canvas_draw_text(c, lx, lyy, s, scol, bg, 1);
    }
}

/* ---- Local inference health ----
 *
 * Data file: $HOME/.cache/ch340disp/llm.txt  (written by llm_health.py)
 *   status=ok              (ok | error | connecting)
 *   active_jobs=0
 *   queue_depth=0
 *   clients=2
 *   version=v0.2.1
 */
static void mod_llm_render(module_t *m, canvas_t *c)
{
    static char prev_key[64];
    static char data_path[256];
    static int  path_rdy = 0;
    if (!path_rdy) {
        const char *home = getenv("HOME");
        snprintf(data_path, sizeof(data_path), "%s/.cache/ch340disp/llm.txt",
                 home ? home : "/root");
        path_rdy = 1;
    }

    char status[16] = "", jobs_s[8] = "", queue_s[8] = "",
         clients_s[8] = "", ver[16] = "";
    int has_data = kv_get(data_path, "status", status, sizeof(status));
    if (has_data) {
        kv_get(data_path, "active_jobs", jobs_s,    sizeof(jobs_s));
        kv_get(data_path, "queue_depth", queue_s,   sizeof(queue_s));
        kv_get(data_path, "clients",     clients_s, sizeof(clients_s));
        kv_get(data_path, "version",     ver,       sizeof(ver));
    }

    char key[64];
    snprintf(key, sizeof(key), "%s|%s|%s|%s", status, jobs_s, queue_s, clients_s);
    if (strcmp(key, prev_key) == 0) return;
    memcpy(prev_key, key, sizeof(key));

    int x = m->x, y = m->y, w = m->w, h = m->h;
    rgb_t bg = COL_BG;
    canvas_fill_rect(c, x, y, w, h, bg);

    int ly = y + PAD;

    if (!has_data) {
        canvas_draw_text(c, x + PAD, ly, "LLM", rgb(110,110,110), bg, 2);
        canvas_draw_text(c, x + PAD, ly + 20, "no data", rgb(50,50,50), bg, 1);
        return;
    }

    int is_ok     = (strcmp(status, "ok") == 0);
    int jobs      = jobs_s[0]    ? atoi(jobs_s)    : 0;
    int queue     = queue_s[0]   ? atoi(queue_s)   : 0;
    int clients   = clients_s[0] ? atoi(clients_s) : 0;

    rgb_t stat_col = !is_ok    ? COL_CRIT :
                     (jobs > 0 || queue > 0) ? COL_WARN : COL_OK;
    const char *stat_str = !is_ok ? "DOWN" : (jobs > 0 ? "BUSY" : "OK");

    /* "LLM" small left, status large right — both scale 2. */
    canvas_draw_text(c, x + PAD, ly, "LLM", rgb(110,110,110), bg, 2);
    int tw = (int)strlen(stat_str) * 16;
    canvas_draw_text(c, x + w - tw - PAD, ly, stat_str, stat_col, bg, 2);

    /* Stats row: jobs / queue / clients at scale 1 */
    int ly2 = ly + 16 + 6;
    char stats[48];
    snprintf(stats, sizeof(stats), "jobs:%-2d  q:%-2d  cli:%-2d", jobs, queue, clients);
    canvas_draw_text(c, x + PAD, ly2, stats, rgb(110,110,110), bg, 1);

    /* Version — dim, right-aligned on the same row */
    if (ver[0]) {
        int vw = (int)strlen(ver) * 8;
        canvas_draw_text(c, x + w - vw - PAD, ly2, ver, rgb(45,45,45), bg, 1);
    }

    /* Health bar: solid color for healthy idle, pulses with busy/down */
    int bar_y = ly2 + 8 + 6;
    int bar_h = (y + h - PAD) - bar_y;
    if (bar_h >= 4) {
        float fill = !is_ok ? 0.08f : (jobs > 0 ? 0.4f + jobs * 0.1f : 0.18f);
        if (fill > 1.0f) fill = 1.0f;
        canvas_hbar(c, x + PAD, bar_y, w - 2*PAD, bar_h,
                    fill, stat_col, COL_BAR_BG, COL_BORDER);
    }
}

/* ---- Sensors / alerts ----
 *
 * Data file: $HOME/.cache/ch340disp/alerts.txt
 * Each non-comment line: LEVEL|title|detail
 * Levels: INFO, WARN, CRIT
 * Example:
 *   INFO|All nominal|SGP30 CO2: 412 ppm
 *   WARN|High disk|/ at 87%
 */
static void mod_alerts_render(module_t *m, canvas_t *c)
{
    static char prev_key[128];
    static char data_path[256];
    static int  path_rdy = 0;
    if (!path_rdy) {
        const char *home = getenv("HOME");
        snprintf(data_path, sizeof(data_path), "%s/.cache/ch340disp/alerts.txt",
                 home ? home : "/root");
        path_rdy = 1;
    }

    char best_title[48] = "", best_detail[64] = "";
    int  best_level = 0, alert_count = 0;

    FILE *f = fopen(data_path, "r");
    if (f) {
        char line[160];
        while (fgets(line, sizeof(line), f)) {
            if (line[0] == '#' || line[0] == '\n') continue;
            char *p1 = strchr(line, '|');
            if (!p1) continue;
            *p1 = '\0';
            char *title  = p1 + 1;
            char *p2     = strchr(title, '|');
            char *detail = p2 ? p2 + 1 : "";
            if (p2) *p2 = '\0';
            char *nl = strchr(detail, '\n'); if (nl) *nl = '\0';
            nl = strchr(title, '\n'); if (nl) *nl = '\0';

            int lv = (strcmp(line,"CRIT")==0) ? 3 :
                     (strcmp(line,"WARN")==0) ? 2 :
                     (strcmp(line,"INFO")==0) ? 1 : 0;
            if (!lv) continue;
            alert_count++;
            if (lv > best_level) {
                best_level = lv;
                snprintf(best_title,  sizeof(best_title),  "%s", title);
                snprintf(best_detail, sizeof(best_detail), "%s", detail);
            }
        }
        fclose(f);
    }

    char key[128];
    snprintf(key, sizeof(key), "%d|%s|%s", best_level, best_title, best_detail);
    if (strcmp(key, prev_key) == 0) return;
    memcpy(prev_key, key, sizeof(key));

    int x = m->x, y = m->y, w = m->w, h = m->h;
    rgb_t bg = COL_BG;
    canvas_fill_rect(c, x, y, w, h, bg);

    rgb_t ind_col;
    const char *tag;
    switch (best_level) {
        case 3: ind_col = COL_CRIT;      tag = "CRIT";    break;
        case 2: ind_col = COL_WARN;      tag = "WARN";    break;
        case 1: ind_col = COL_OK;        tag = "INFO";    break;
        default: ind_col = rgb(60,60,60); tag = "SENSORS"; break;
    }

    int ly = y + PAD;
    canvas_fill_rect(c, x + PAD, ly + 1, 6, 6, ind_col);
    canvas_draw_text(c, x + PAD + 10, ly, tag, ind_col, bg, 1);

    if (alert_count > 1) {
        char cnt_s[16]; snprintf(cnt_s, sizeof(cnt_s), "x%d", alert_count);
        int tw = (int)strlen(cnt_s) * 8;
        canvas_draw_text(c, x + w - tw - PAD, ly, cnt_s, rgb(110,110,110), bg, 1);
    }

    int ly2 = ly + 8 + 4;
    int max_ch = (w - 2*PAD) / 8;
    if (best_title[0]) {
        char disp[48]; snprintf(disp, sizeof(disp), "%.*s", max_ch, best_title);
        canvas_draw_text(c, x + PAD, ly2,
                         disp, (best_level >= 2) ? ind_col : COL_TEXT, bg, 1);
    } else {
        canvas_draw_text(c, x + PAD, ly2, "All clear", rgb(70,70,70), bg, 1);
    }

    int ly3 = ly2 + 8 + 2;
    if (ly3 + 8 <= y + h - PAD && best_detail[0]) {
        char disp[64]; snprintf(disp, sizeof(disp), "%.*s", max_ch, best_detail);
        canvas_draw_text(c, x + PAD, ly3, disp, rgb(90,90,90), bg, 1);
    }
}



/* ---- text-line reader for file-based modules ----
 * Reads up to 16 lines (skipping blanks and #-comments) via a ring buffer
 * and returns the last `n` into out[][80].  Returns count filled. */
static int read_text_lines(const char *path, char out[][80], int n)
{
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    char ring[16][80];
    int  cnt = 0;
    char tmp[256];
    while (fgets(tmp, sizeof(tmp), f)) {
        char *nl = tmp + strcspn(tmp, "\r\n"); *nl = '\0';
        if (tmp[0] == '#' || tmp[0] == '\0') continue;
        snprintf(ring[cnt % 16], 80, "%.79s", tmp);
        cnt++;
    }
    fclose(f);
    int stored = (cnt < 16) ? cnt : 16;
    int want   = (stored < n) ? stored : n;
    int ret = 0;
    for (int i = want; i > 0; i--) {
        int slot = (cnt - i) % 16;
        snprintf(out[ret++], 80, "%s", ring[slot]);
    }
    return ret;
}

/* ---- Communications ----
 *
 * Data file: $HOME/.cache/ch340disp/comms.txt
 * Each non-comment line is a message; last 3 are shown.
 */
static void mod_comms_render(module_t *m, canvas_t *c)
{
    static char prev_key[256];
    static char data_path[256];
    static int  path_rdy = 0;
    if (!path_rdy) {
        const char *home = getenv("HOME");
        snprintf(data_path, sizeof(data_path), "%s/.cache/ch340disp/comms.txt",
                 home ? home : "/root");
        path_rdy = 1;
    }

    char lines[3][80];
    int n = read_text_lines(data_path, lines, 3);

    char key[256];
    snprintf(key, sizeof(key), "%s|%s|%s",
             n > 0 ? lines[0] : "",
             n > 1 ? lines[1] : "",
             n > 2 ? lines[2] : "");
    if (strcmp(key, prev_key) == 0) return;
    memcpy(prev_key, key, sizeof(key));

    int x = m->x, y = m->y, w = m->w, h = m->h;
    canvas_fill_rect(c, x, y, w, h, COL_BG);

    int ly = y + PAD;
    canvas_draw_text(c, x + PAD, ly, "COMMS", rgb(80,80,80), COL_BG, 1);

    int max_ch = (w - 2*PAD) / 8;
    int text_y = ly + 8 + 4;
    if (n == 0) {
        canvas_draw_text(c, x + PAD, text_y, "---", rgb(45,45,45), COL_BG, 1);
    } else {
        for (int i = 0; i < n && text_y + 8 <= y + h - PAD; i++) {
            char disp[80]; snprintf(disp, sizeof(disp), "%.*s", max_ch, lines[i]);
            canvas_draw_text(c, x + PAD, text_y, disp, rgb(80,80,80), COL_BG, 1);
            text_y += 10;
        }
    }
}

/* ---- Reminders ----
 *
 * Data file: $HOME/.cache/ch340disp/reminders.txt
 * Each non-comment line is a reminder; last 3 are shown.
 */
static void mod_reminders_render(module_t *m, canvas_t *c)
{
    static char prev_key[256];
    static char data_path[256];
    static int  path_rdy = 0;
    if (!path_rdy) {
        const char *home = getenv("HOME");
        snprintf(data_path, sizeof(data_path), "%s/.cache/ch340disp/reminders.txt",
                 home ? home : "/root");
        path_rdy = 1;
    }

    char lines[3][80];
    int n = read_text_lines(data_path, lines, 3);

    char key[256];
    snprintf(key, sizeof(key), "%s|%s|%s",
             n > 0 ? lines[0] : "",
             n > 1 ? lines[1] : "",
             n > 2 ? lines[2] : "");
    if (strcmp(key, prev_key) == 0) return;
    memcpy(prev_key, key, sizeof(key));

    int x = m->x, y = m->y, w = m->w, h = m->h;
    canvas_fill_rect(c, x, y, w, h, COL_BG);

    int ly = y + PAD;
    canvas_draw_text(c, x + PAD, ly, "REMIND", rgb(80,80,80), COL_BG, 1);

    int max_ch = (w - 2*PAD) / 8;
    int text_y = ly + 8 + 4;
    if (n == 0) {
        canvas_draw_text(c, x + PAD, text_y, "---", rgb(45,45,45), COL_BG, 1);
    } else {
        for (int i = 0; i < n && text_y + 8 <= y + h - PAD; i++) {
            char disp[80]; snprintf(disp, sizeof(disp), "%.*s", max_ch, lines[i]);
            canvas_draw_text(c, x + PAD, text_y, disp, rgb(80,80,80), COL_BG, 1);
            text_y += 10;
        }
    }
}

/* ---- Pomodoro timer ----
 *
 * Two 30-min cycles per clock hour, aligned to :00 and :30.
 * Work phase (25 min): pastel-blue bar; rest phase (5 min): grey bar.
 * Bar fill runs 1.0 → 0.0 as the phase elapses.
 * Key granularity: 10 s — limits UART traffic while keeping the bar moving.
 */
static void mod_pomodoro_render(module_t *m, canvas_t *c)
{
    static char prev_key[32];

    time_t now = time(NULL);
    struct tm *lt = localtime(&now);
    int sec_in_hour = lt->tm_min * 60 + lt->tm_sec;
    int cycle_sec   = sec_in_hour % 1800;   /* 0..1799 within each 30-min block */
    int is_rest     = (cycle_sec >= 1500);   /* last 5 min of each 30-min block  */
    int phase_sec   = is_rest ? cycle_sec - 1500 : cycle_sec;
    int phase_total = is_rest ? 300 : 1500;
    int secs_left   = phase_total - phase_sec;
    float fill      = (float)secs_left / (float)phase_total;

    char key[32];
    snprintf(key, sizeof(key), "%d|%d", is_rest, phase_sec / 10);
    if (strcmp(key, prev_key) == 0) return;
    memcpy(prev_key, key, sizeof(key));

    int x = m->x, y = m->y, w = m->w, h = m->h;
    canvas_fill_rect(c, x, y, w, h, COL_BG);

    int ly = y + PAD;
    const char *phase_str = is_rest ? "REST" : "WORK";
    canvas_draw_text(c, x + PAD, ly, phase_str, rgb(110,110,110), COL_BG, 1);

    char time_s[12];
    snprintf(time_s, sizeof(time_s), "%d:%02d", secs_left / 60, secs_left % 60);
    int tw = (int)strlen(time_s) * 8;
    canvas_draw_text(c, x + w - tw - PAD, ly, time_s, rgb(80,80,80), COL_BG, 1);

    /* Pastel blue for WORK, mid-grey for REST */
    rgb_t bar_col = is_rest ? rgb(105,105,105) : rgb(100,149,200);
    int bar_y = ly + 8 + 4;
    int bar_h = (y + h - PAD) - bar_y;
    if (bar_h >= 4)
        canvas_hbar(c, x + PAD, bar_y, w - 2*PAD, bar_h,
                    fill, bar_col, COL_BAR_BG, COL_BORDER);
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

        canvas_t *c = canvas_new(dw, dh);
        if (!c) goto done;

        /* weights: 1×7 → portrait ~68px each, last gets remainder */
        static module_t m_sysmon  = { .weight = 1, .render = mod_sysmon_render    };
        static module_t m_claude  = { .weight = 1, .render = mod_claude_render    };
        static module_t m_llm     = { .weight = 1, .render = mod_llm_render       };
        static module_t m_alerts  = { .weight = 1, .render = mod_alerts_render    };
        static module_t m_comms   = { .weight = 1, .render = mod_comms_render     };
        static module_t m_remind  = { .weight = 1, .render = mod_reminders_render };
        static module_t m_pomo    = { .weight = 1, .render = mod_pomodoro_render  };
        module_t *mods[] = {
            &m_sysmon, &m_claude, &m_llm, &m_alerts,
            &m_comms, &m_remind, &m_pomo
        };
        int nmods = (int)(sizeof(mods) / sizeof(mods[0]));
        module_layout(mods, nmods, dw, dh);

        long interval_us = (long)(interval * 1e6);

        read_cpu(&g_cpu);  /* prime the CPU delta counter */
        usleep(200000);

        while (g_running) {
            struct timespec t0;
            clock_gettime(CLOCK_MONOTONIC, &t0);

            read_cpu(&g_cpu);
            read_mem(&g_mem);
            read_temp(&g_tmp);
            for (int i = 0; i < nmods; i++)
                mods[i]->render(mods[i], c);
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
