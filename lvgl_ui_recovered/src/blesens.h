#ifndef TOON_BLESENS_H
#define TOON_BLESENS_H
/*
 * blesens: listen-only Bluetooth LE sensors (Toon 2 under ReToon; off by
 * default, Instellingen -> Bluetooth-sensoren). Design and device test:
 * docs/BLE-SENSORS.md.
 *
 * A thread holds a raw HCI socket on hci0 (no libbluetooth, no helper
 * binary), sets a passive LE scan without the duplicate filter and reads
 * the advertising reports through a kernel-side event filter. Nothing is
 * sent to any device: no pairing, no connections, no scan requests. The
 * reports are decoded by ble_decode.c; every device seen in the last 10
 * minutes is in the list, sensors first.
 *
 * The user picks sensors ("gebruiken") and names them (room); a picked
 * sensor can be put on a tile ("local:ble1".."local:ble8"). Actions of a
 * picked BTHome sensor (ble_events.h decides what is a new event):
 *   - a button's press / double press / long press -> an action per button
 *     (Boost, a preset, program on/off, wake the screen, nothing);
 *   - motion -> wake the screen (opt-in);
 *   - a window/door open for N minutes -> heating paused: preset Weg held,
 *     back to the program (or the previous temperature) when it closes,
 *     with an Inbox message (opt-in, N default 5).
 * Thermostat actions go through thermostat.h (toon-boilerd on ReToon) and
 * are skipped in client mode (the master decides); waking always works.
 * The room temperature the thermostat regulates on is never changed.
 *
 * Settings (toonui.cfg): ble_enabled=0/1 and
 *   ble_sensors=<AABBCCDDEEFF>,<name>,<acts>,<wake>,<window minutes>;...
 * <acts>: 12 digits, BLESENS_ACT_* for button 1 press/double/long, button 2
 * ..., button 4; <wake> 0/1; <window minutes> 0 = no pause.
 */
#include "ble_decode.h"
#include "ble_events.h"
#include <stddef.h>
#include <stdint.h>
#include <time.h>

#define BLESENS_SEEN_MAX  40
#define BLESENS_PICK_MAX  8
#define BLESENS_NAME_MAX  24
#define BLESENS_LIST_AGE  600   /* seconds: devices not seen for longer drop off the list */
#define BLESENS_STALE     1800  /* seconds: values older than this show as "--" */

enum { BLESENS_ACT_NONE = 0, BLESENS_ACT_BOOST, BLESENS_ACT_COMFORT, BLESENS_ACT_HOME,
       BLESENS_ACT_SLEEP, BLESENS_ACT_AWAY, BLESENS_ACT_PROGRAM, BLESENS_ACT_WAKE,
       BLESENS_ACT_COUNT };
#define BLESENS_WINMIN_DEFAULT 5
enum { BLESENS_BTN_PRESS = 0, BLESENS_BTN_DOUBLE, BLESENS_BTN_LONG, BLESENS_BTN_N };

typedef struct {
    uint8_t  addr[6];
    int      kind;          /* BLE_K_* (NONE: unknown device) */
    ble_reading_t v;        /* merged values: v.have says which are known */
    int      rssi;
    time_t   seen;          /* last advertisement */
    time_t   values_at;     /* last decoded reading */
    unsigned count;
    char     adv_name[24];
    char     vendor[20];
    int      pick;          /* index in the picks, -1 = not picked */
    int      last_button;   /* last BTHome button event (BLE_BTN_*), 0 = none yet */
    int      last_button_idx;
    time_t   last_button_at;
    int      nbtn;          /* most button objects seen in one packet */
    ble_evstate_t ev;       /* event dedupe (ble_events.h) */
    ble_winstate_t win;     /* window pause timing */
} blesens_dev_t;

typedef struct {
    uint8_t addr[6];
    char    name[BLESENS_NAME_MAX];
    uint8_t act[BLE_MAX_BUTTONS][BLESENS_BTN_N];
    uint8_t wake;           /* motion wakes the screen */
    uint8_t winmin;         /* window open this many minutes: pause heating; 0 = off */
} blesens_pick_t;

int  blesens_available(void);       /* ReToon on a Toon 2 (sim: SIM_RETOON=1, not sim1) */
void blesens_start(void);           /* main.c, UI thread, after ui_init */
void blesens_set_enabled(int on);   /* the switch: saves the settings */

/* the list for the settings page: picked first, then sensors, then the rest,
 * each by signal strength. Returns the count. */
int  blesens_list(blesens_dev_t * out, int max);
/* one line for the page: "Luistert..." / "Uit" / an error */
void blesens_status(char * buf, size_t n);

int  blesens_pick_count(void);
int  blesens_pick_get(int i, blesens_pick_t * p);          /* 1 = ok */
int  blesens_pick_find(const uint8_t addr[6]);             /* index or -1 */
int  blesens_pick_add(const uint8_t addr[6], const char * name);   /* index or -1 (full) */
void blesens_pick_remove(int i);
void blesens_pick_set_name(int i, const char * name);
void blesens_pick_set_action(int i, int button, int which, int act);
void blesens_pick_set_wake(int i, int on);
void blesens_pick_set_winmin(int i, int minutes);
/* the heating is paused for an open window (and since when), for the page */
int  blesens_window_paused(time_t * since);
/* the latest values of pick i: 1 = seen since start */
int  blesens_pick_values(int i, blesens_dev_t * out);

const char * blesens_action_name(int act);   /* Dutch/English per settings */

/* Tiles: "local:ble1".."local:ble8" = pick 0..7 */
const char * blesens_tile_id(int k);
const char * blesens_tile_label(int k);
int  blesens_tile_enabled(int k);
/* the texts of a tile bound to `id`; 1 = it is a BLE tile */
int  blesens_tile_text(const char * id, char * title, size_t tn, char * main, size_t mn,
                       char * sub, size_t sn);

/* "21.3 °C · 54 % · bat 90 %" (values only), "" when none */
void blesens_values_text(const blesens_dev_t * d, char * buf, size_t n);
/* "5 s", "3 min", "2 u" */
void blesens_age_text(time_t t, char * buf, size_t n);

#endif
