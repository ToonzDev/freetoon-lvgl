#ifndef TOON_BLE_DECODE_H
#define TOON_BLE_DECODE_H
/*
 * ble_decode: Bluetooth LE advertisements -> sensor values (pure C, no LVGL,
 * no sockets; host-tested in tests/ble_decode_test.c).
 *
 * Input is what a raw HCI socket hands over: an HCI event packet
 * (04 3E <len> 02 <n> ...: LE Meta, LE Advertising Report). Only the
 * advertisement data is used; nothing is ever sent to a device.
 *
 * Decoded (unencrypted only):
 *   BTHome v2     service data 0xFCD2 (Shelly BLU, PVVX/ATC firmware in
 *                 BTHome mode, ESPHome, ...): temperature, humidity, battery,
 *                 illuminance, pressure, CO2, voltage, motion, window, door,
 *                 opening, occupancy, button events, packet id.
 *   ATC1441       service data 0x181A, 13 bytes (LYWSD03MMC custom firmware)
 *   PVVX custom   service data 0x181A, 15 bytes (same, pvvx firmware)
 *   Govee H5075   manufacturer data 0xEC88 (also H5072/H5101/H5102/H5177)
 *   Govee H5179   manufacturer data 01 88 EC, 11 bytes (layout from the
 *                 Theengs decoder; not seen on real hardware here)
 *   SwitchBot     service data 0x0D00 / 0xFD3D, device 'T' (Meter) or 'i'
 *                 (Meter Plus)
 * Everything else is "unknown": it only gets a vendor hint (Apple,
 * Microsoft, Google, Sonos, ...) for the list in the settings page.
 */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

typedef struct {
    uint8_t  addr[6];     /* as printed: addr[0] is "AA" of "AA:BB:CC:DD:EE:FF" */
    uint8_t  addr_type;   /* 0 public, 1 random */
    uint8_t  evt_type;    /* 0 ADV_IND, 1 DIRECT, 2 SCAN_IND, 3 NONCONN_IND, 4 SCAN_RSP */
    int8_t   rssi;        /* dBm; 127 = not available */
    uint8_t  len;         /* advertisement data length (0..31) */
    const uint8_t * data;
} ble_adv_t;

typedef void (*ble_adv_cb)(const ble_adv_t * a, void * ctx);

/* One HCI packet as read from a raw HCI socket ([0] = 0x04 event packet).
 * Calls cb for every report of an LE Advertising Report event. Returns the
 * number of reports, 0 for any other packet, -1 for a malformed report
 * event (lengths that run past the packet: nothing is reported then). */
int ble_hci_parse(const uint8_t * pkt, size_t n, ble_adv_cb cb, void * ctx);

enum {
    BLE_K_NONE = 0,       /* not a sensor we know */
    BLE_K_BTHOME,
    BLE_K_BTHOME_ENC,     /* BTHome, but encrypted: listed, no values */
    BLE_K_ATC,            /* ATC1441 format */
    BLE_K_PVVX,           /* PVVX custom format */
    BLE_K_GOVEE,
    BLE_K_SWITCHBOT,
    BLE_K_COUNT
};
const char * ble_kind_name(int kind);   /* "BTHome", "ATC", ... ; "" for NONE */

/* which fields of ble_reading_t are set */
#define BV_TEMP     (1u << 0)
#define BV_HUM      (1u << 1)
#define BV_BATT     (1u << 2)
#define BV_ILLUM    (1u << 3)
#define BV_MOTION   (1u << 4)
#define BV_WINDOW   (1u << 5)
#define BV_DOOR     (1u << 6)
#define BV_OPENING  (1u << 7)
#define BV_BUTTON   (1u << 8)
#define BV_PID      (1u << 9)
#define BV_VOLT     (1u << 10)
#define BV_PRESS    (1u << 11)
#define BV_CO2      (1u << 12)
#define BV_OCCUPANCY (1u << 13)
#define BV_COUNTER  (1u << 14)   /* ATC/PVVX frame counter (in pid) */

#define BLE_MAX_BUTTONS 4   /* buttons per device we act on (Shelly BLU RC Button 4) */

/* BTHome button events (object 0x3A) */
enum { BLE_BTN_NONE = 0, BLE_BTN_PRESS = 1, BLE_BTN_DOUBLE = 2, BLE_BTN_TRIPLE = 3,
       BLE_BTN_LONG = 4, BLE_BTN_LONG_DOUBLE = 5, BLE_BTN_LONG_TRIPLE = 6,
       BLE_BTN_HOLD = 0x80, BLE_BTN_HOLD_RELEASE = 0x81 };

typedef struct {
    int      kind;          /* BLE_K_* */
    unsigned have;          /* BV_* */
    float    temp_c;
    float    hum_pct;
    float    illum_lux;
    float    volt_v;
    float    press_hpa;
    int      batt_pct;
    int      co2_ppm;
    int      motion, window, door, opening, occupancy;   /* 0/1 */
    int      button;        /* BLE_BTN_*, the first button with an event */
    int      button_idx;    /* 0-based index of that button */
    int      nbtn;          /* button objects in the packet (one per button, also "none") */
    uint8_t  btn[BLE_MAX_BUTTONS];   /* the event of each of the first BLE_MAX_BUTTONS buttons */
    int      pid;           /* BTHome packet id / ATC counter, 0..255 */
    int      trigger;       /* BTHome "trigger based" flag (buttons, sensors on change) */
    char     name[24];      /* local name in the advertisement, "" = none */
    char     vendor[20];    /* for unknown devices: "Apple", "iBeacon", ... ; "" = none */
} ble_reading_t;

/* Decode one advertisement. Fills *out (zeroed first) and returns its kind. */
int ble_decode(const ble_adv_t * a, ble_reading_t * out);

/* "AA:BB:CC:DD:EE:FF" (buf >= 18) */
char * ble_addr_str(const uint8_t addr[6], char * buf);
/* parse "AA:BB:CC:DD:EE:FF" or "AABBCCDDEEFF"; 0 = ok */
int ble_addr_parse(const char * s, uint8_t addr[6]);

/* hcidump --raw text (the capture format of docs/BLE-SENSORS.md): the next
 * received ('>') packet into buf. Returns its length, 0 at end of file. */
size_t ble_hcidump_next(FILE * f, uint8_t * buf, size_t cap);

#endif
