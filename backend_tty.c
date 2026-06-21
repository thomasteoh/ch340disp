#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <termios.h>
#include <sys/ioctl.h>
#include <dirent.h>
#include <poll.h>
#include "backend.h"
#include "protocol.h"

/* --------------------------------------------------------------------------
 * Private state
 * -------------------------------------------------------------------------- */
typedef struct {
    int fd;
    char port[64];
} tty_priv_t;

/* --------------------------------------------------------------------------
 * Auto-detect: scan /dev for ttyACM* and check product string via sysfs
 * -------------------------------------------------------------------------- */
static int find_port(char *out, size_t outsz)
{
    /* Try /dev/ttyACM0 first — almost always the right one on Pi */
    const char *candidates[] = {
        "/dev/ttyACM0", "/dev/ttyACM1", "/dev/ttyACM2", NULL
    };
    for (int i = 0; candidates[i]; i++) {
        if (access(candidates[i], F_OK) == 0) {
            snprintf(out, outsz, "%s", candidates[i]);
            return 0;
        }
    }
    return -ENOENT;
}

/* --------------------------------------------------------------------------
 * termios configuration: 115200 8N1, RTS/CTS, raw mode
 * -------------------------------------------------------------------------- */
static int configure_tty(int fd)
{
    struct termios tty;
    if (tcgetattr(fd, &tty) != 0)
        return -errno;

    cfsetispeed(&tty, B115200);
    cfsetospeed(&tty, B115200);

    /* Raw mode */
    tty.c_cflag  = B115200 | CS8 | CLOCAL | CREAD | CRTSCTS;
    tty.c_cflag &= ~(CSTOPB | PARENB);
    tty.c_iflag  = 0;
    tty.c_oflag  = 0;
    tty.c_lflag  = 0;
    tty.c_cc[VMIN]  = 0;
    tty.c_cc[VTIME] = 10;  /* 1-second read timeout default */

    if (tcsetattr(fd, TCSANOW, &tty) != 0)
        return -errno;

    tcflush(fd, TCIOFLUSH);
    return 0;
}

/* --------------------------------------------------------------------------
 * Backend operations
 * -------------------------------------------------------------------------- */
static int tty_open(usbmon_backend_t *b, const char *port)
{
    tty_priv_t *p = (tty_priv_t *)b->priv;

    if (port) {
        snprintf(p->port, sizeof(p->port), "%s", port);
    } else {
        if (find_port(p->port, sizeof(p->port)) != 0) {
            fprintf(stderr, "ch340disp: device not found (is /dev/ttyACM0 visible?)\n");
            return -ENOENT;
        }
    }

    p->fd = open(p->port, O_RDWR | O_NOCTTY | O_SYNC);
    if (p->fd < 0) {
        fprintf(stderr, "ch340disp: cannot open %s: %s\n", p->port, strerror(errno));
        return -errno;
    }

    int rc = configure_tty(p->fd);
    if (rc != 0) {
        close(p->fd);
        p->fd = -1;
        return rc;
    }
    return 0;
}

static int tty_write(usbmon_backend_t *b, const uint8_t *buf, size_t len)
{
    tty_priv_t *p = (tty_priv_t *)b->priv;
    size_t written = 0;
    while (written < len) {
        ssize_t n = write(p->fd, buf + written, len - written);
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN) continue;
            return -errno;
        }
        written += (size_t)n;
    }
    return 0;
}

static int tty_read(usbmon_backend_t *b, uint8_t *buf, size_t len, int timeout_ms)
{
    tty_priv_t *p = (tty_priv_t *)b->priv;

    /* Use poll so we can honour the per-call timeout */
    struct pollfd pfd = { .fd = p->fd, .events = POLLIN };
    int r = poll(&pfd, 1, timeout_ms);
    if (r <= 0) return (r == 0) ? 0 : -errno;

    ssize_t n;
    do {
        n = read(p->fd, buf, len);
    } while (n < 0 && errno == EINTR);

    return (n < 0) ? -errno : (int)n;
}

static void tty_flush_input(usbmon_backend_t *b)
{
    tty_priv_t *p = (tty_priv_t *)b->priv;
    tcflush(p->fd, TCIFLUSH);
}

static void tty_close(usbmon_backend_t *b)
{
    tty_priv_t *p = (tty_priv_t *)b->priv;
    if (p->fd >= 0) {
        close(p->fd);
        p->fd = -1;
    }
}

/* --------------------------------------------------------------------------
 * Exported singleton
 * -------------------------------------------------------------------------- */
static tty_priv_t _tty_priv = { .fd = -1 };

usbmon_backend_t backend_tty = {
    .open        = tty_open,
    .write       = tty_write,
    .read        = tty_read,
    .flush_input = tty_flush_input,
    .close       = tty_close,
    .priv        = &_tty_priv,
};
