#pragma once
#include <stdint.h>

/* Per-CPU snapshot (one entry per logical CPU) */
typedef struct {
    int     ncpu;
    float   pct[16];   /* per-core utilisation 0..100 */
    float   total_pct; /* aggregate */
} cpu_stats_t;

typedef struct {
    uint64_t total_kb;
    uint64_t avail_kb;
    float    used_pct;
} mem_stats_t;

typedef struct {
    float deg_c;  /* -1 if unavailable */
} temp_stats_t;

typedef struct {
    uint64_t total_kb;
    uint64_t used_kb;
    float    used_pct;
} disk_stats_t;

typedef struct {
    float rx_kbps;
    float tx_kbps;
    char  iface[32];
} net_stats_t;

/* Read CPU utilisation since the last call (first call returns 0 %).
 * Reads /proc/stat for all logical CPUs. */
void read_cpu(cpu_stats_t *out);

/* Read /proc/meminfo */
void read_mem(mem_stats_t *out);

/* Read CPU temperature from /sys/class/thermal/.
 * Selects the sensor whose 'type' file contains "cpu" or picks zone0. */
void read_temp(temp_stats_t *out);

/* Read filesystem usage for path (typically "/"). */
void read_disk(disk_stats_t *out, const char *path);

/* Read /proc/net/dev for the first non-loopback interface.
 * Returns rate since the last call; first call returns 0 kbps. */
void read_net(net_stats_t *out);

/* Cached hostname (re-reads only if empty) */
const char *sysmon_hostname(void);

/* Uptime string, e.g. "2d 14h" */
void sysmon_uptime_str(char *buf, size_t len);
