#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <dirent.h>
#include <sys/statvfs.h>
#include <unistd.h>
#include <time.h>
#include "sysmon.h"

/* --------------------------------------------------------------------------
 * CPU utilisation via /proc/stat
 * -------------------------------------------------------------------------- */

typedef struct { uint64_t idle, total; } cpu_snap_t;

static cpu_snap_t prev_snap[17]; /* [0]=aggregate, [1..16]=per-core */
static int        prev_valid;

static int parse_stat_line(const char *line, uint64_t *idle, uint64_t *total)
{
    /* cpu  user nice system idle iowait irq softirq steal guest guest_nice */
    unsigned long long u, n, s, id, iow, irq, sirq, steal;
    if (sscanf(line, "%*s %llu %llu %llu %llu %llu %llu %llu %llu",
               &u, &n, &s, &id, &iow, &irq, &sirq, &steal) != 8)
        return 0;
    *idle  = (uint64_t)(id + iow);
    *total = (uint64_t)(u + n + s + id + iow + irq + sirq + steal);
    return 1;
}

void read_cpu(cpu_stats_t *out)
{
    FILE *f = fopen("/proc/stat", "r");
    if (!f) { out->ncpu = 0; out->total_pct = 0; return; }

    cpu_snap_t snap[17];
    int ncpu = 0;
    char line[256];

    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "cpu", 3) != 0) break;
        int idx = (line[3] == ' ') ? 0 : (line[3] - '0' + 1);
        if (idx < 0 || idx >= 17) continue;
        if (!parse_stat_line(line, &snap[idx].idle, &snap[idx].total))
            continue;
        if (idx > 0) ncpu = (idx > ncpu) ? idx : ncpu;
    }
    fclose(f);

    out->ncpu = ncpu;

    if (!prev_valid) {
        memcpy(prev_snap, snap, sizeof(snap));
        prev_valid = 1;
        out->total_pct = 0;
        memset(out->pct, 0, sizeof(out->pct));
        return;
    }

    /* Aggregate */
    uint64_t di = snap[0].idle  - prev_snap[0].idle;
    uint64_t dt = snap[0].total - prev_snap[0].total;
    out->total_pct = (dt > 0) ? (float)(dt - di) / (float)dt * 100.0f : 0.0f;

    /* Per-core */
    for (int i = 1; i <= ncpu && i < 17; i++) {
        uint64_t cdi = snap[i].idle  - prev_snap[i].idle;
        uint64_t cdt = snap[i].total - prev_snap[i].total;
        out->pct[i-1] = (cdt > 0) ? (float)(cdt - cdi) / (float)cdt * 100.0f : 0.0f;
    }

    memcpy(prev_snap, snap, sizeof(snap));
}

/* --------------------------------------------------------------------------
 * Memory via /proc/meminfo
 * -------------------------------------------------------------------------- */

void read_mem(mem_stats_t *out)
{
    FILE *f = fopen("/proc/meminfo", "r");
    if (!f) { out->total_kb = 0; out->avail_kb = 0; out->used_pct = 0; return; }

    out->total_kb = 0; out->avail_kb = 0;
    char line[128];
    while (fgets(line, sizeof(line), f)) {
        unsigned long val;
        if (sscanf(line, "MemTotal: %lu kB", &val) == 1)
            out->total_kb = val;
        else if (sscanf(line, "MemAvailable: %lu kB", &val) == 1)
            out->avail_kb = val;
        if (out->total_kb && out->avail_kb) break;
    }
    fclose(f);

    if (out->total_kb > 0) {
        uint64_t used = out->total_kb - out->avail_kb;
        out->used_pct = (float)used / (float)out->total_kb * 100.0f;
    } else {
        out->used_pct = 0;
    }
}

/* --------------------------------------------------------------------------
 * CPU temperature via /sys/class/thermal/
 * -------------------------------------------------------------------------- */

void read_temp(temp_stats_t *out)
{
    out->deg_c = -1.0f;

    /* Look for a zone whose type contains "cpu", else fall back to zone0 */
    const char *base = "/sys/class/thermal";
    DIR *d = opendir(base);
    if (!d) return;

    char fallback_path[512] = {0};
    char best_path[512] = {0};

    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (strncmp(ent->d_name, "thermal_zone", 12) != 0) continue;

        char type_path[512], temp_path[512];
        snprintf(type_path, sizeof(type_path), "%s/%s/type", base, ent->d_name);
        snprintf(temp_path, sizeof(temp_path), "%s/%s/temp", base, ent->d_name);

        /* Save first zone as fallback */
        if (!fallback_path[0]) {
            snprintf(fallback_path, sizeof(fallback_path), "%s", temp_path);
        }

        /* Read type */
        FILE *tf = fopen(type_path, "r");
        if (!tf) continue;
        char type_str[64] = {0};
        if (fgets(type_str, sizeof(type_str), tf))
            /* Check for cpu-related sensor */
            if (strstr(type_str, "cpu") || strstr(type_str, "CPU") ||
                strstr(type_str, "thermal")) {
                snprintf(best_path, sizeof(best_path), "%s", temp_path);
            }
        fclose(tf);
        if (best_path[0]) break;
    }
    closedir(d);

    const char *path = best_path[0] ? best_path : fallback_path;
    if (!path[0]) return;

    FILE *tf = fopen(path, "r");
    if (!tf) return;
    long raw = 0;
    if (fscanf(tf, "%ld", &raw) == 1)
        out->deg_c = (float)raw / 1000.0f;
    fclose(tf);
}

/* --------------------------------------------------------------------------
 * Disk usage via statvfs
 * -------------------------------------------------------------------------- */

void read_disk(disk_stats_t *out, const char *path)
{
    struct statvfs st;
    if (statvfs(path, &st) != 0) {
        out->total_kb = 0; out->used_kb = 0; out->used_pct = 0; return;
    }
    uint64_t total = (uint64_t)st.f_blocks * st.f_frsize / 1024;
    uint64_t avail = (uint64_t)st.f_bavail * st.f_frsize / 1024;
    out->total_kb = total;
    out->used_kb  = total - avail;
    out->used_pct = (total > 0) ? (float)out->used_kb / (float)total * 100.0f : 0.0f;
}

/* --------------------------------------------------------------------------
 * Network via /proc/net/dev
 * -------------------------------------------------------------------------- */

typedef struct { uint64_t rx, tx; } net_snap_t;

static net_snap_t  prev_net;
static struct timespec prev_net_ts;
static int         prev_net_valid;

static int parse_net_dev(const char *iface_filter,
                          char *iface_out, size_t iface_sz,
                          uint64_t *rx, uint64_t *tx)
{
    FILE *f = fopen("/proc/net/dev", "r");
    if (!f) return 0;

    char line[256];
    fgets(line, sizeof(line), f); /* skip header 1 */
    fgets(line, sizeof(line), f); /* skip header 2 */

    int found = 0;
    while (fgets(line, sizeof(line), f)) {
        char iface[32];
        unsigned long long r_bytes, t_bytes;
        /* format: iface: rx_bytes rx_packets ... tx_bytes ... */
        if (sscanf(line, " %31[^:]: %llu %*u %*u %*u %*u %*u %*u %*u %llu",
                   iface, &r_bytes, &t_bytes) != 3) continue;
        /* Skip loopback */
        if (strcmp(iface, "lo") == 0) continue;
        /* Filter by prefix if requested */
        if (iface_filter && iface_filter[0] &&
            strncmp(iface, iface_filter, strlen(iface_filter)) != 0) continue;
        snprintf(iface_out, iface_sz, "%s", iface);
        *rx = (uint64_t)r_bytes;
        *tx = (uint64_t)t_bytes;
        found = 1;
        break;
    }
    fclose(f);
    return found;
}

void read_net(net_stats_t *out)
{
    out->rx_kbps = 0; out->tx_kbps = 0;

    uint64_t rx = 0, tx = 0;
    if (!parse_net_dev(NULL, out->iface, sizeof(out->iface), &rx, &tx))
        return;

    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);

    if (!prev_net_valid) {
        prev_net.rx = rx; prev_net.tx = tx;
        prev_net_ts = now;
        prev_net_valid = 1;
        return;
    }

    double dt = (double)(now.tv_sec  - prev_net_ts.tv_sec) +
                (double)(now.tv_nsec - prev_net_ts.tv_nsec) * 1e-9;
    if (dt < 0.01) return;

    out->rx_kbps = (float)((rx - prev_net.rx) / 1024.0 / dt);
    out->tx_kbps = (float)((tx - prev_net.tx) / 1024.0 / dt);

    prev_net.rx = rx; prev_net.tx = tx;
    prev_net_ts = now;
}

/* --------------------------------------------------------------------------
 * Hostname (cached)
 * -------------------------------------------------------------------------- */

const char *sysmon_hostname(void)
{
    static char host[64];
    if (!host[0]) gethostname(host, sizeof(host) - 1);
    return host;
}

/* --------------------------------------------------------------------------
 * Uptime string
 * -------------------------------------------------------------------------- */

void sysmon_uptime_str(char *buf, size_t len)
{
    FILE *f = fopen("/proc/uptime", "r");
    if (!f) { snprintf(buf, len, "up ?"); return; }
    double secs;
    if (fscanf(f, "%lf", &secs) != 1) secs = 0;
    fclose(f);

    long s = (long)secs;
    int days = (int)(s / 86400);
    int hours = (int)((s % 86400) / 3600);
    int mins  = (int)((s % 3600) / 60);

    if (days > 0)
        snprintf(buf, len, "%dd %dh", days, hours);
    else if (hours > 0)
        snprintf(buf, len, "%dh %dm", hours, mins);
    else
        snprintf(buf, len, "%dm", mins);
}
