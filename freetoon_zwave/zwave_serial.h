#ifndef ZWAVE_SERIAL_H
#define ZWAVE_SERIAL_H
/*
 * Z-Wave Serial API framing on the controller chip's UART (or a PTY for the
 * bench tests): SOF/len/type/func/payload/checksum frames, ACK handling and
 * request/response matching.
 */

#include <stddef.h>
#include <stdint.h>

/* Z-Wave Serial API framing bytes */
#define ZW_SOF 0x01
#define ZW_ACK 0x06
#define ZW_NAK 0x15
#define ZW_CAN 0x18

/* Frame types */
#define ZW_REQ 0x00
#define ZW_RES 0x01

/* Common Z-Wave Serial API Function IDs */
#define FUNC_ID_SERIAL_API_GET_INIT_DATA     0x02
#define FUNC_ID_APPLICATION_COMMAND_HANDLER  0x04
#define FUNC_ID_ZW_SEND_DATA                 0x13
#define FUNC_ID_ZW_GET_VERSION               0x15
#define FUNC_ID_MEMORY_GET_ID                0x20
#define FUNC_ID_ZW_GET_NODE_PROTOCOL_INFO    0x41
#define FUNC_ID_ZW_SET_DEFAULT               0x42
#define FUNC_ID_ZW_REQUEST_NODE_NEIGHBOR_UPDATE 0x48
#define FUNC_ID_APPLICATION_UPDATE           0x49
#define FUNC_ID_ZW_ADD_NODE_TO_NETWORK       0x4A
#define FUNC_ID_ZW_REMOVE_NODE_FROM_NETWORK  0x4B
#define FUNC_ID_ZW_REQUEST_NODE_INFO         0x60
#define FUNC_ID_ZW_SEND_DATA_ABORT           0x16
#define FUNC_ID_SERIAL_API_APPL_NODE_INFO    0x03
#define FUNC_ID_ZW_ENABLE_SUC                0x52
#define FUNC_ID_ZW_SET_SUC_NODE_ID           0x54
#define FUNC_ID_ZW_GET_SUC_NODE_ID           0x56
#define FUNC_ID_ZW_GET_CONTROLLER_CAPS       0x05
#define FUNC_ID_ZW_REMOVE_FAILED_NODE_ID     0x61
#define FUNC_ID_ZW_IS_FAILED_NODE_ID         0x62

/* ZW_SEND_DATA TX options */
#define TRANSMIT_OPTION_ACK        0x01
#define TRANSMIT_OPTION_LOW_POWER  0x02
#define TRANSMIT_OPTION_AUTO_ROUTE 0x04
#define TRANSMIT_OPTION_EXPLORE    0x20

/* ZW_ADD_NODE / ZW_REMOVE_NODE modes & callbacks */
#define ADD_NODE_ANY               0x01
#define ADD_NODE_STOP              0x05
#define ADD_NODE_STATUS_LEARN_READY       0x01
#define ADD_NODE_STATUS_NODE_FOUND        0x02
#define ADD_NODE_STATUS_ADDING_SLAVE      0x03
#define ADD_NODE_STATUS_ADDING_CONTROLLER 0x04
#define ADD_NODE_STATUS_PROTOCOL_DONE     0x05
#define ADD_NODE_STATUS_DONE              0x06
#define ADD_NODE_STATUS_FAILED            0x07

#define REMOVE_NODE_ANY            0x01
#define REMOVE_NODE_STOP           0x05
#define REMOVE_NODE_STATUS_LEARN_READY    0x01
#define REMOVE_NODE_STATUS_NODE_FOUND     0x02
#define REMOVE_NODE_STATUS_REMOVING_SLAVE 0x03
#define REMOVE_NODE_STATUS_DONE           0x06
#define REMOVE_NODE_STATUS_FAILED         0x07

#define ZW_MAX_FRAME 256

typedef void (*zw_req_cb_t)(uint8_t func_id, const uint8_t *payload,
                            size_t len, void *user_data);

typedef struct {
    int         fd;
    int         verbose;
    zw_req_cb_t on_req;
    void       *user_data;

    /* Pending synchronous RES wait */
    int         waiting_res;
    uint8_t     wait_func_id;
    int         got_res;
    uint8_t     res_buf[ZW_MAX_FRAME];
    size_t      res_len;
} zw_serial_t;

/* Milliseconds on a monotonic clock. */
long zw_now_ms(void);
/* 1 when a process whose program name (/proc/<pid>/comm) is `name` runs. */
int  zw_process_running(const char *name);

/* Open a real UART (baud=115200; locked with TIOCEXCL) or a PTY (baud=0). */
int  zw_serial_open(zw_serial_t *ctx, const char *path, int baud);
void zw_serial_close(zw_serial_t *ctx);
void zw_serial_set_callback(zw_serial_t *ctx, zw_req_cb_t cb, void *user_data);

/* Compute Z-Wave XOR checksum over [len, type, func_id, payload...]. */
uint8_t zw_serial_checksum(const uint8_t *buf, size_t len);

/* Send a raw frame and wait for ACK: up to 3 tries in all, resent after a
 * back-off on NAK/CAN/timeout. 0 = ACKed, -1 = failed. */
int zw_serial_send_frame(zw_serial_t *ctx, uint8_t type, uint8_t func_id,
                         const uint8_t *payload, size_t len);

/* Poll for incoming frames up to timeout_ms; dispatches REQ callbacks. */
int zw_serial_poll(zw_serial_t *ctx, int timeout_ms);

/* Send REQ and wait for matching RES frame. Returns payload length or -1. */
int zw_serial_request(zw_serial_t *ctx, uint8_t func_id,
                      const uint8_t *payload, size_t len,
                      uint8_t *resp_out, size_t resp_cap, int timeout_ms);

#endif /* ZWAVE_SERIAL_H */
