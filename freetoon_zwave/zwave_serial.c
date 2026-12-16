/*
 * Z-Wave Serial API framing (see zwave_serial.h): open the chip's UART, send
 * a frame and wait for its ACK, read incoming frames (ACK/NAK them) and
 * match a response (RES) to the request that is waiting for it. Requests
 * (REQ) from the chip go to the callback. Single-threaded: the caller polls.
 */
#define _GNU_SOURCE
#include "zwave_serial.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

static speed_t baud_to_speed(int baud) {
    switch (baud) {
        case 9600:   return B9600;
        case 19200:  return B19200;
        case 38400:  return B38400;
        case 57600:  return B57600;
        default:     return B115200;
    }
}

long zw_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long)ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

/* Serial API checksum: 0xFF XOR every byte from the length byte through the
 * last payload byte. */
uint8_t zw_serial_checksum(const uint8_t *buf, size_t len) {
    uint8_t c = 0xFF;
    for (size_t i = 0; i < len; i++) c ^= buf[i];
    return c;
}

/* 1 when a process with the program name `name` runs (/proc/<pid>/comm,
 * the kernel's name of the program: the stock daemon is "hdrv_zwave"; a
 * shell that merely mentions the name in its command line does not count). */
int zw_process_running(const char *name) {
    DIR *d = opendir("/proc");
    if (!d) return 0;
    struct dirent *e;
    int found = 0;
    pid_t self = getpid();
    while (!found && (e = readdir(d)) != NULL) {
        char *end;
        long pid = strtol(e->d_name, &end, 10);
        if (*end || pid <= 0 || pid == (long)self) continue;
        char path[64], comm[64];
        snprintf(path, sizeof path, "/proc/%ld/comm", pid);
        FILE *f = fopen(path, "r");
        if (!f) continue;
        if (fgets(comm, sizeof comm, f)) {
            comm[strcspn(comm, "\n")] = 0;
            if (strcmp(comm, name) == 0) found = 1;
        }
        fclose(f);
    }
    closedir(d);
    return found;
}

int zw_serial_open(zw_serial_t *ctx, const char *path, int baud) {
    if (!ctx || !path) return -1;
    memset(ctx, 0, sizeof(*ctx));
    ctx->fd = open(path, O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (ctx->fd < 0) {
        fprintf(stderr, "[zw] open %s: %s\n", path, strerror(errno));
        return -1;
    }
    /* exclusive: a second open of the port (e.g. hdrv_zwave respawned by
     * inittab) fails with EBUSY instead of sharing the byte stream. baud 0 is
     * the bench test's PTY: no exclusive lock, no speed. */
    if (baud > 0 && ioctl(ctx->fd, TIOCEXCL) != 0)
        fprintf(stderr, "[zw] TIOCEXCL on %s: %s\n", path, strerror(errno));

    int flags = fcntl(ctx->fd, F_GETFL, 0);
    if (flags >= 0) fcntl(ctx->fd, F_SETFL, flags & ~O_NONBLOCK);

    struct termios tio;
    if (tcgetattr(ctx->fd, &tio) == 0) {
        cfmakeraw(&tio);
        if (baud > 0) {
            speed_t spd = baud_to_speed(baud);
            cfsetispeed(&tio, spd);
            cfsetospeed(&tio, spd);
        }
        tio.c_cflag |= (CLOCAL | CREAD);
        tio.c_cflag &= ~(PARENB | CSTOPB | CSIZE | CRTSCTS);
        tio.c_cflag |= CS8;
        tio.c_cc[VMIN]  = 0;
        tio.c_cc[VTIME] = 1;
        tcsetattr(ctx->fd, TCSANOW, &tio);
    }
    tcflush(ctx->fd, TCIOFLUSH);

    /* NAK on open, as the Serial API recommends (and as hdrv_zwave does:
     * its capture starts with a lone ACK): drops a half-received frame */
    uint8_t nak = ZW_NAK;
    ssize_t wr = write(ctx->fd, &nak, 1);
    (void)wr;
    return 0;
}

void zw_serial_close(zw_serial_t *ctx) {
    if (ctx && ctx->fd >= 0) {
        close(ctx->fd);
        ctx->fd = -1;
    }
}

void zw_serial_set_callback(zw_serial_t *ctx, zw_req_cb_t cb, void *user_data) {
    if (!ctx) return;
    ctx->on_req = cb;
    ctx->user_data = user_data;
}

static int read_byte_timeout(int fd, uint8_t *out, int timeout_ms) {
    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(fd, &rfds);
    struct timeval tv;
    tv.tv_sec  = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    int r = select(fd + 1, &rfds, NULL, NULL, timeout_ms >= 0 ? &tv : NULL);
    if (r <= 0) return r == 0 ? 0 : -1;
    ssize_t n = read(fd, out, 1);
    return n == 1 ? 1 : (n == 0 ? 0 : -1);
}

static void send_ctrl_byte(int fd, uint8_t b) {
    ssize_t wr = write(fd, &b, 1);
    (void)wr;
}

static void handle_incoming_sof(zw_serial_t *ctx) {
    uint8_t len = 0;
    /* Serial API: the rest of a frame follows within 1.5 s of its SOF */
    if (read_byte_timeout(ctx->fd, &len, 1500) <= 0 || len < 3 || len > ZW_MAX_FRAME - 2) {
        send_ctrl_byte(ctx->fd, ZW_NAK);
        return;
    }
    uint8_t body[ZW_MAX_FRAME];
    body[0] = len;
    for (size_t i = 1; i <= (size_t)len; i++) {
        if (read_byte_timeout(ctx->fd, &body[i], 1500) <= 0) {
            send_ctrl_byte(ctx->fd, ZW_NAK);
            return;
        }
    }
    uint8_t expected = zw_serial_checksum(body, len);
    if (expected != body[len]) {
        if (ctx->verbose)
            fprintf(stderr, "[zw] bad checksum exp=0x%02x got=0x%02x\n", expected, body[len]);
        send_ctrl_byte(ctx->fd, ZW_NAK);
        return;
    }
    send_ctrl_byte(ctx->fd, ZW_ACK);

    uint8_t type    = body[1];
    uint8_t func_id = body[2];
    const uint8_t *payload = &body[3];
    size_t plen = (size_t)len - 3;

    if (type == ZW_RES && ctx->waiting_res && func_id == ctx->wait_func_id) {
        if (plen > sizeof(ctx->res_buf)) plen = sizeof(ctx->res_buf);
        if (plen > 0) memcpy(ctx->res_buf, payload, plen);
        ctx->res_len = plen;
        ctx->got_res = 1;
    } else if (type == ZW_RES) {
        /* a late answer to an earlier request (timed out): dropped, so it
         * cannot pass for the answer to the next one */
        if (ctx->verbose) fprintf(stderr, "[zw] stray RES 0x%02x dropped\n", func_id);
    } else if (type == ZW_REQ && ctx->on_req) {
        ctx->on_req(func_id, payload, plen, ctx->user_data);
    }
}

int zw_serial_poll(zw_serial_t *ctx, int timeout_ms) {
    if (!ctx || ctx->fd < 0) return -1;
    uint8_t b = 0;
    int r = read_byte_timeout(ctx->fd, &b, timeout_ms);
    if (r <= 0) return r;
    if (b == ZW_SOF) {
        handle_incoming_sof(ctx);
        return 1;
    }
    return 0;   /* a stray ACK / NAK / CAN outside a send */
}

int zw_serial_send_frame(zw_serial_t *ctx, uint8_t type, uint8_t func_id,
                         const uint8_t *payload, size_t len) {
    if (!ctx || ctx->fd < 0 || len + 5 > ZW_MAX_FRAME) return -1;

    uint8_t frame[ZW_MAX_FRAME];
    frame[0] = ZW_SOF;
    frame[1] = (uint8_t)(len + 3);
    frame[2] = type;
    frame[3] = func_id;
    if (len > 0 && payload) memcpy(&frame[4], payload, len);
    frame[4 + len] = zw_serial_checksum(&frame[1], len + 3);

    for (int attempt = 0; attempt < 3; attempt++) {
        size_t total = len + 5, off = 0;
        while (off < total) {
            ssize_t w = write(ctx->fd, frame + off, total - off);
            if (w <= 0) return -1;
            off += (size_t)w;
        }
        /* ACK within 1.6 s; a frame from the chip may cross ours (CAN, or
         * its SOF first): take it in and resend after a back-off */
        long until = zw_now_ms() + 1600;
        int resend = 0;
        while (!resend) {
            long left = until - zw_now_ms();
            if (left <= 0) break;
            uint8_t resp = 0;
            int r = read_byte_timeout(ctx->fd, &resp, (int)left);
            if (r <= 0) break;
            if (resp == ZW_ACK) return 0;
            if (resp == ZW_NAK || resp == ZW_CAN) resend = 1;
            else if (resp == ZW_SOF) handle_incoming_sof(ctx);
        }
        usleep((useconds_t)(100000 + attempt * 1000000));   /* 100 ms, 1.1 s, 2.1 s */
    }
    return -1;
}

int zw_serial_request(zw_serial_t *ctx, uint8_t func_id,
                      const uint8_t *payload, size_t len,
                      uint8_t *resp_out, size_t resp_cap, int timeout_ms) {
    if (!ctx) return -1;
    ctx->waiting_res  = 1;
    ctx->wait_func_id = func_id;
    ctx->got_res      = 0;
    ctx->res_len      = 0;

    if (zw_serial_send_frame(ctx, ZW_REQ, func_id, payload, len) < 0) {
        ctx->waiting_res = 0;
        return -1;
    }
    /* wall-clock timeout: a steady stream of reports must not stretch it */
    long until = zw_now_ms() + timeout_ms;
    while (!ctx->got_res) {
        long left = until - zw_now_ms();
        if (left <= 0) break;
        if (zw_serial_poll(ctx, left > 100 ? 100 : (int)left) < 0) break;
    }
    ctx->waiting_res = 0;
    if (!ctx->got_res) return -1;

    size_t copy = ctx->res_len < resp_cap ? ctx->res_len : resp_cap;
    if (copy > 0 && resp_out) memcpy(resp_out, ctx->res_buf, copy);
    return (int)copy;
}
