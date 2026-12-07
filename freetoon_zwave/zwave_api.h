#ifndef ZWAVE_API_H
#define ZWAVE_API_H
/* The driver's local HTTP API for FreeToon (see zwave_api.c). */
#include "zwave_proto.h"
#include "zwave_serial.h"

#define ZW_API_PORT 10082

typedef struct {
    int              listen_fd;
    zw_serial_t     *ser;
    zw_controller_t *ctrl;
    const char      *store_path;
    int              writable;     /* 0: the probe (read-only requests only) */
} zw_api_t;

/* Listen on 127.0.0.1:port. 0 = ok. */
int  zw_api_open(zw_api_t *api, int port, zw_serial_t *ser, zw_controller_t *ctrl,
                 const char *store_path, int writable);
void zw_api_close(zw_api_t *api);
/* Answer one waiting request (waits at most timeout_ms for one). */
int  zw_api_poll(zw_api_t *api, int timeout_ms);

#endif
