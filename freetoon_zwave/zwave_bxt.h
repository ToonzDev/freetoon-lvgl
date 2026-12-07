#ifndef ZWAVE_BXT_H
#define ZWAVE_BXT_H

#include "zwave_proto.h"
#include "zwave_serial.h"

#define BXT_DEFAULT_HOST "127.0.0.1"
#define BXT_DEFAULT_PORT 1337
#define BXT_RX_BUF_SZ    16384

typedef struct {
    int              sock_fd;
    char             our_uuid[96];
    char             rx_buf[BXT_RX_BUF_SZ];
    size_t           rx_len;
    zw_serial_t     *ser;
    zw_controller_t *ctrl;
    const char      *store_path;
} zw_bxt_t;

/* Initialize context and derive qb-<hostname>:hdrv_zwave UUID. */
void zw_bxt_init(zw_bxt_t *bxt, zw_serial_t *ser, zw_controller_t *ctrl,
                 const char *store_path);

/* Connect to hcb_comm (127.0.0.1:1337) and send ssdp:connect + ssdp:alive. */
int  zw_bxt_connect(zw_bxt_t *bxt, const char *host, int port);

/* Attach an already-open socket fd (e.g., socketpair in --bench) and announce. */
int  zw_bxt_attach_fd(zw_bxt_t *bxt, int fd);

void zw_bxt_close(zw_bxt_t *bxt);

/* Re-send ssdp:alive discovery frame. */
int  zw_bxt_announce(zw_bxt_t *bxt);

/* Non-blocking/select-backed read of incoming BoxTalk frames. */
int  zw_bxt_poll(zw_bxt_t *bxt, int timeout_ms);

#endif /* ZWAVE_BXT_H */
