/*
 * Host test for ble_decode.c (BLE sensor advertisements). Built with
 * ASan/UBSan by `make test-ble`.
 *
 *   ble_decode_test                 spec / synthetic frames + real frames
 *   ble_decode_test <hcidump.txt>   also: classify every report of a
 *                                   capture (hcidump --raw), print a table
 *
 * Frames:
 *  - BTHome: the example of bthome.io/format (25.00 C, 50.55 %), and the
 *    layouts Shelly BLU Button / H&T / Door-Window / Motion send.
 *  - ATC1441 and PVVX custom (0x181A) per the firmware READMEs.
 *  - Govee H5075 (0xEC88), SwitchBot Meter (0xFD3D).
 *  - Real advertisements from the 2026-12-10 capture on a Toon 2 under
 *    ReToon (Sonos, Apple, iBeacon, Microsoft, Google): none is a sensor,
 *    so none may decode as one. Their addresses are replaced; payloads that
 *    carry a device's own address are not included (the full capture is
 *    not in the repository: it holds the neighbours' device addresses).
 */
#include "../src/ble_decode.h"
#include "../src/ble_events.h"
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails = 0;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)
#define NEAR(a, b) (fabs((double)(a) - (double)(b)) < 0.006)

/* an HCI LE Advertising Report event around one advertisement */
static size_t mk_event(uint8_t * out, const char * addr, int addr_type, int evt,
                       const uint8_t * data, size_t dl, int rssi) {
    uint8_t a[6];
    ble_addr_parse(addr, a);
    size_t o = 0;
    out[o++] = 0x04; out[o++] = 0x3E; out[o++] = 0;   /* len below */
    out[o++] = 0x02; out[o++] = 1;
    out[o++] = (uint8_t)evt; out[o++] = (uint8_t)addr_type;
    for (int k = 5; k >= 0; k--) out[o++] = a[k];
    out[o++] = (uint8_t)dl;
    memcpy(out + o, data, dl); o += dl;
    out[o++] = (uint8_t)(int8_t)rssi;
    out[2] = (uint8_t)(o - 3);
    return o;
}

typedef struct { int n; ble_adv_t a; uint8_t data[64]; } one_t;
static void keep_one(const ble_adv_t * a, void * ctx) {
    one_t * o = ctx;
    o->n++;
    o->a = *a;
    memcpy(o->data, a->data, a->len);
    o->a.data = o->data;
}

/* decode an advertisement given as hex, through the HCI event parser */
static int dec(const char * addr, const char * hex, ble_reading_t * r, int * rssi) {
    uint8_t data[64]; size_t dl = 0;
    for (const char * p = hex; p[0] && p[1]; ) {
        if (*p == ' ') { p++; continue; }
        unsigned v; sscanf(p, "%2x", &v); data[dl++] = (uint8_t)v; p += 2;
    }
    uint8_t ev[128];
    size_t n = mk_event(ev, addr, 1, 0, data, dl, -61);
    one_t o; memset(&o, 0, sizeof o);
    int got = ble_hci_parse(ev, n, keep_one, &o);
    CHECK(got == 1 && o.n == 1);
    if (rssi) *rssi = o.a.rssi;
    char s[18];
    CHECK(!strcmp(ble_addr_str(o.a.addr, s), addr));
    return ble_decode(&o.a, r);
}

static void test_bthome(void) {
    ble_reading_t r;
    int rssi = 0;
    /* bthome.io/format, the full advertisement verbatim: "DIY-sensor",
     * temperature 25.00, humidity 50.55 */
    CHECK(dec("11:22:33:44:55:66", "020106 0B094449592D73656E736F72 0A16D2FC4002C40903BF13", &r, &rssi) == BLE_K_BTHOME);
    CHECK(!strcmp(r.name, "DIY-sensor"));
    CHECK(rssi == -61);
    CHECK((r.have & (BV_TEMP | BV_HUM)) == (BV_TEMP | BV_HUM));
    CHECK(NEAR(r.temp_c, 25.00) && NEAR(r.hum_pct, 50.55));
    CHECK(!(r.have & BV_BATT) && !r.trigger);

    /* Shelly BLU Button1: trigger based, pid 0x1F, battery 100 %, press */
    CHECK(dec("38:39:8F:00:00:01", "020106 0A16D2FC44001F01643A01", &r, NULL) == BLE_K_BTHOME);
    CHECK(r.trigger && (r.have & BV_PID) && r.pid == 0x1F);
    CHECK((r.have & BV_BATT) && r.batt_pct == 100);
    CHECK((r.have & BV_BUTTON) && r.button == BLE_BTN_PRESS && r.button_idx == 0);

    /* two buttons, the second long-pressed */
    CHECK(dec("38:39:8F:00:00:02", "0C16D2FC4400200164 3A00 3A04", &r, NULL) == BLE_K_BTHOME);
    CHECK((r.have & BV_BUTTON) && r.button == BLE_BTN_LONG && r.button_idx == 1);

    /* a button object with no event: no BV_BUTTON */
    CHECK(dec("38:39:8F:00:00:03", "0A16D2FC44002101643A00", &r, NULL) == BLE_K_BTHOME);
    CHECK(!(r.have & BV_BUTTON));

    /* Shelly BLU H&T: battery, humidity 0x2E (1 %), temperature 0x45 (0.1 C), + name */
    CHECK(dec("7C:C6:B6:00:00:04", "020106 0D16D2FC440005015A2E3C45D200 0A09534255485432303030", &r, NULL) == BLE_K_BTHOME);
    CHECK(NEAR(r.temp_c, 21.0) && NEAR(r.hum_pct, 60) && r.batt_pct == 90);
    CHECK(!strcmp(r.name, "SBUHT2000"));

    /* below zero: 0x02 = -2.00 C, 0x45 = -12.3 C */
    CHECK(dec("11:22:33:44:55:67", "0716D2FC400238FF", &r, NULL) == BLE_K_BTHOME);
    CHECK(NEAR(r.temp_c, -2.00));
    CHECK(dec("11:22:33:44:55:68", "0716D2FC404585FF", &r, NULL) == BLE_K_BTHOME);
    CHECK(NEAR(r.temp_c, -12.3));

    /* Shelly BLU Door/Window: illuminance 800.00 lx, window open, rotation */
    CHECK(dec("38:39:8F:00:00:05", "1116D2FC4400220164058038012D013F0000", &r, NULL) == BLE_K_BTHOME);
    CHECK((r.have & BV_WINDOW) && r.window == 1);
    CHECK((r.have & BV_ILLUM) && NEAR(r.illum_lux, 800.00));

    /* Shelly BLU Motion: motion detected */
    CHECK(dec("38:39:8F:00:00:06", "0E16D2FC440023016405102700 2101", &r, NULL) == BLE_K_BTHOME);
    CHECK((r.have & BV_MOTION) && r.motion == 1 && NEAR(r.illum_lux, 100.00));

    /* encrypted: listed as such, no values */
    CHECK(dec("38:39:8F:00:00:07", "0E16D2FC41A1B2C3D4E5F60011223344", &r, NULL) == BLE_K_BTHOME_ENC);
    CHECK(r.have == 0);

    /* BTHome v1 (version bits 1) and junk version: not BTHome v2 */
    CHECK(dec("38:39:8F:00:00:08", "0716D2FC2002C409", &r, NULL) == BLE_K_NONE);

    /* an unknown object id stops parsing: what came before it stays */
    CHECK(dec("38:39:8F:00:00:09", "0B16D2FC4002C409300103BF13", &r, NULL) == BLE_K_BTHOME);
    CHECK((r.have & BV_TEMP) && !(r.have & BV_HUM));

    /* truncated object: nothing from it */
    CHECK(dec("38:39:8F:00:00:0A", "0616D2FC4002C4", &r, NULL) == BLE_K_BTHOME);
    CHECK(!(r.have & BV_TEMP));

    /* spec table examples: 0x2E humidity 35 %, 0x45 27.3 C (0x2E before 0x45) */
    CHECK(dec("11:22:33:44:55:69", "0916D2FC402E23451101", &r, NULL) == BLE_K_BTHOME);
    CHECK(NEAR(r.hum_pct, 35) && NEAR(r.temp_c, 27.3));
    /* 0x57 sint8: -22 C; 0x05 illuminance 13460.67 lx; 0x12 CO2 1250 ppm */
    CHECK(dec("11:22:33:44:55:6A", "0D16D2FC4005138A1412E20457EA", &r, NULL) == BLE_K_BTHOME);
    CHECK(NEAR(r.illum_lux, 13460.67) && r.co2_ppm == 1250 && NEAR(r.temp_c, -22));
    /* 0x3B command (length byte: opcode + 1 argument) is skipped, then the button */
    CHECK(dec("11:22:33:44:55:6B", "0A16D2FC443B0103053A02", &r, NULL) == BLE_K_BTHOME);
    CHECK((r.have & BV_BUTTON) && r.button == BLE_BTN_DOUBLE);
    /* text object (length byte) then battery */
    CHECK(dec("38:39:8F:00:00:0B", "0B16D2FC40 5303686921 0150", &r, NULL) == BLE_K_BTHOME);
    CHECK((r.have & BV_BATT) && r.batt_pct == 0x50 && !(r.have & BV_MOTION));
}

static void test_atc_pvvx(void) {
    ble_reading_t r;
    /* ATC1441: MAC big endian, 22.5 C, 55 %, 90 %, 3000 mV, counter 7 */
    CHECK(dec("A4:C1:38:12:34:56", "020106 10161A18A4C138123456 00E1 37 5A 0BB8 07", &r, NULL) == BLE_K_ATC);
    CHECK(NEAR(r.temp_c, 22.5) && NEAR(r.hum_pct, 55) && r.batt_pct == 90);
    CHECK(NEAR(r.volt_v, 3.0) && r.pid == 7);
    /* ATC with a negative temperature (-5.4 C) */
    CHECK(dec("A4:C1:38:12:34:56", "10161A18A4C138123456 FFCA 37 5A 0BB8 08", &r, NULL) == BLE_K_ATC);
    CHECK(NEAR(r.temp_c, -5.4));
    /* the MAC in the payload must be the sender's: else not ATC */
    CHECK(dec("A4:C1:38:12:34:57", "10161A18A4C138123456 00E1 37 5A 0BB8 07", &r, NULL) == BLE_K_NONE);
    CHECK(!strcmp(r.vendor, "Omgevingssensor"));

    /* PVVX custom: MAC little endian, 21.34 C, 55.23 %, 2950 mV, 85 %, counter 12 */
    CHECK(dec("A4:C1:38:12:34:56", "020106 12161A18563412 38C1A4 5608 9315 860B 55 0C 04", &r, NULL) == BLE_K_PVVX);
    CHECK(NEAR(r.temp_c, 21.34) && NEAR(r.hum_pct, 55.23) && r.batt_pct == 85);
    CHECK(NEAR(r.volt_v, 2.95) && r.pid == 12);
    CHECK(dec("A4:C1:38:12:34:99", "12161A18563412 38C1A4 5608 9315 860B 55 0C 04", &r, NULL) == BLE_K_NONE);
}

static void test_govee_switchbot(void) {
    ble_reading_t r;
    /* Govee H5075: 21.7 C, 50.0 %, 100 % */
    CHECK(dec("A4:C1:38:AA:BB:CC", "020106 0D09475648353037355F31323334 09FF88EC0003519C6400", &r, NULL) == BLE_K_GOVEE);
    CHECK(NEAR(r.temp_c, 21.7) && NEAR(r.hum_pct, 50.0) && r.batt_pct == 100);
    CHECK(!strcmp(r.name, "GVH5075_1234"));
    /* below zero: -5.3 C, 40.2 % */
    CHECK(dec("A4:C1:38:AA:BB:CC", "09FF88EC0080D09A5000", &r, NULL) == BLE_K_GOVEE);
    CHECK(NEAR(r.temp_c, -5.3) && NEAR(r.hum_pct, 40.2) && r.batt_pct == 80);
    /* H5179 (Theengs layout): 23.45 C, 48.00 %, 77 % */
    CHECK(dec("A4:C1:38:AA:BB:CD", "0CFF0188EC00010129 09C012 4D", &r, NULL) == BLE_K_GOVEE);
    CHECK(NEAR(r.temp_c, 23.45) && NEAR(r.hum_pct, 48.0) && r.batt_pct == 77);

    /* SwitchBot Meter: 22.5 C, 45 %, battery 100 */
    CHECK(dec("C1:22:33:44:55:66", "020106 09163DFD5400E405962D", &r, NULL) == BLE_K_SWITCHBOT);
    CHECK(NEAR(r.temp_c, 22.5) && NEAR(r.hum_pct, 45) && r.batt_pct == 100);
    /* below zero (sign bit clear): -3.2 C */
    CHECK(dec("C1:22:33:44:55:66", "09163DFD5400E402032D", &r, NULL) == BLE_K_SWITCHBOT);
    CHECK(NEAR(r.temp_c, -3.2));
    /* another SwitchBot device type (a bot 'H'): not a meter */
    CHECK(dec("C1:22:33:44:55:67", "09163DFD4800E405962D", &r, NULL) == BLE_K_NONE);
}

static void test_real_unknown(void) {
    ble_reading_t r;
    /* from the 2026-12-10 capture, addresses replaced */
    CHECK(dec("F3:33:00:00:00:01", "020104 0303 07FE 14FFA705060012202C00CA000010000000CEF8A833 020A00", &r, NULL) == BLE_K_NONE);
    CHECK(!strcmp(r.vendor, "Sonos"));
    CHECK(dec("C2:00:00:00:00:02", "07FF4C0012020001", &r, NULL) == BLE_K_NONE);
    CHECK(!strcmp(r.vendor, "Apple"));
    CHECK(dec("80:00:00:00:00:03", "020106 1AFF4C000215 74278BDAB64445208F0C720EAF059935 00004463C5", &r, NULL) == BLE_K_NONE);
    CHECK(!strcmp(r.vendor, "iBeacon"));
    CHECK(dec("4E:00:00:00:00:04", "02011A 020A11 0AFF4C0010050F1CF8A650", &r, NULL) == BLE_K_NONE);
    CHECK(!strcmp(r.vendor, "Apple"));
    CHECK(dec("41:00:00:00:00:05", "0303F3FE", &r, NULL) == BLE_K_NONE);
    CHECK(!strcmp(r.vendor, "Google"));
    CHECK(dec("44:00:00:00:00:06", "03039FFE 17169FFE0000000000000000000000000000000000000000", &r, NULL) == BLE_K_NONE);
    CHECK(!strcmp(r.vendor, "Google"));
    CHECK(dec("00:00:00:00:00:07", "020105 03198001 0702 12180F180A18", &r, NULL) == BLE_K_NONE);
    CHECK(!strcmp(r.vendor, "HID"));
}

static void test_hci_parser(void) {
    one_t o;
    /* the two command-complete events at the start of the capture: not reports */
    static const uint8_t cc[] = { 0x04, 0x0E, 0x04, 0x01, 0x0B, 0x20, 0x00 };
    memset(&o, 0, sizeof o);
    CHECK(ble_hci_parse(cc, sizeof cc, keep_one, &o) == 0 && o.n == 0);
    /* first report of the capture, verbatim (40:76:4E:8C:F9:B8, -33 dBm) */
    static const uint8_t ev[] = {
        0x04,0x3E,0x25,0x02,0x01,0x00,0x01,0xB8,0xF9,0x8C,0x4E,0x76,0x40,0x19,0x02,0x01,0x1A,0x03,0x03,0x0A,
        0x18,0x11,0x07,0x24,0xE6,0x7F,0xA8,0x8A,0xB7,0x1C,0x8E,0x7D,0x42,0x3E,0x7E,0xCD,0x50,0x1D,0x3E,0xC8 };
    memset(&o, 0, sizeof o);
    CHECK(ble_hci_parse(ev, sizeof ev, keep_one, &o) == 1 && o.n == 1);
    char s[18];
    CHECK(!strcmp(ble_addr_str(o.a.addr, s), "40:76:4E:8C:F9:B8"));
    CHECK(o.a.addr_type == 1 && o.a.evt_type == 0 && o.a.len == 25 && o.a.rssi == (int8_t)0xC8);
    ble_reading_t r;
    CHECK(ble_decode(&o.a, &r) == BLE_K_NONE);
    /* every truncation of it: malformed or not a report, never a crash */
    for (size_t n = 0; n < sizeof ev; n++) {
        memset(&o, 0, sizeof o);
        int rc = ble_hci_parse(ev, n, keep_one, &o);
        CHECK(rc <= 0 && o.n == 0);
    }
    /* a data length that runs past the event */
    uint8_t bad[sizeof ev]; memcpy(bad, ev, sizeof ev);
    bad[13] = 30;
    memset(&o, 0, sizeof o);
    CHECK(ble_hci_parse(bad, sizeof bad, keep_one, &o) == -1 && o.n == 0);
    /* an extended advertising report with BTHome inside */
    static const uint8_t ext[] = {
        0x04,0x3E,0x25,0x0D,0x01, 0x10,0x00, 0x01, 0x66,0x55,0x44,0x33,0x22,0x11, 0x01,0x00,0xFF,0x7F, 0xC4,
        0x00,0x00, 0x00, 0,0,0,0,0,0, 0x0B, 0x02,0x01,0x06,0x07,0x16,0xD2,0xFC,0x40,0x02,0xC4,0x09 };
    memset(&o, 0, sizeof o);
    CHECK(ble_hci_parse(ext, sizeof ext, keep_one, &o) == 1 && o.n == 1);
    CHECK(o.a.rssi == -60 && o.a.evt_type == 3);
    CHECK(ble_decode(&o.a, &r) == BLE_K_BTHOME && NEAR(r.temp_c, 25.00));
}

/* ---- events: decoding of the button objects, dedupe, window/motion edges */
static int evs(ble_evstate_t * s, const char * hex, time_t now, ble_event_t * e) {
    ble_reading_t r;
    dec("38:39:8F:00:01:00", hex, &r, NULL);
    return ble_events(s, &r, now, e, 8);
}

static void test_events(void) {
    ble_evstate_t s;
    ble_event_t e[8];
    ble_reading_t r;
    /* Shelly BLU RC Button 4 style: four button objects, button 3 double */
    CHECK(dec("38:39:8F:00:01:01", "1016D2FC4400 0A 0164 3A00 3A00 3A02 3A00", &r, NULL) == BLE_K_BTHOME);
    CHECK(r.nbtn == 4 && r.btn[0] == 0 && r.btn[2] == BLE_BTN_DOUBLE && r.button_idx == 2);

    /* packet id dedupe: the same press repeated in 5 advertisements = 1 event */
    memset(&s, 0, sizeof s);
    int total = 0;
    for (int i = 0; i < 5; i++) total += evs(&s, "0A16D2FC44003001643A01", 1000 + i, e);
    CHECK(total == 1);
    /* the next press (new packet id) counts, even with the same event */
    CHECK(evs(&s, "0A16D2FC44003101643A01", 1003, e) == 1 && e[0].type == BLE_EV_BUTTON &&
          e[0].button == 0 && e[0].event == BLE_BTN_PRESS);
    /* a long press, repeated */
    CHECK(evs(&s, "0A16D2FC44003201643A04", 1010, e) == 1 && e[0].event == BLE_BTN_LONG);
    CHECK(evs(&s, "0A16D2FC44003201643A04", 1010, e) == 0);
    /* pid wraps 255 -> 0: still new */
    CHECK(evs(&s, "0A16D2FC4400FF01643A01", 1020, e) == 1);
    CHECK(evs(&s, "0A16D2FC4400 0001643A01", 1021, e) == 1);
    /* two buttons in one packet: two events */
    CHECK(evs(&s, "0C16D2FC44000101643A013A02", 1030, e) == 2 &&
          e[0].button == 0 && e[0].event == 1 && e[1].button == 1 && e[1].event == 2);

    /* without a packet id: repeats within 2 s are one event, later ones count */
    memset(&s, 0, sizeof s);
    CHECK(evs(&s, "0816D2FC4401643A01", 2000, e) == 1);
    CHECK(evs(&s, "0816D2FC4401643A01", 2001, e) == 0);
    CHECK(evs(&s, "0816D2FC4401643A01", 2002, e) == 0);
    CHECK(evs(&s, "0816D2FC4401643A02", 2002, e) == 1 && e[0].event == BLE_BTN_DOUBLE);   /* another event */
    CHECK(evs(&s, "0816D2FC4401643A02", 2006, e) == 1);                                  /* after 2 s */
    /* a "none" in between resets the button: the same press again counts */
    CHECK(evs(&s, "0816D2FC4401643A00", 2007, e) == 0);
    CHECK(evs(&s, "0816D2FC4401643A02", 2007, e) == 1);

    /* window: open first seen -> OPEN; repeats nothing; closed -> CLOSE */
    memset(&s, 0, sizeof s);
    CHECK(evs(&s, "0A16D2FC4400400164 2D01", 3000, e) == 1 && e[0].type == BLE_EV_OPEN);
    CHECK(evs(&s, "0A16D2FC4400400164 2D01", 3001, e) == 0);   /* repeat (same pid) */
    CHECK(evs(&s, "0A16D2FC4400410164 2D01", 3060, e) == 0);   /* still open, new pid */
    CHECK(evs(&s, "0A16D2FC4400420164 2D00", 3120, e) == 1 && e[0].type == BLE_EV_CLOSE);
    /* closed first seen: no event */
    memset(&s, 0, sizeof s);
    CHECK(evs(&s, "0A16D2FC4400400164 2D00", 3000, e) == 0);
    CHECK(evs(&s, "0A16D2FC4400410164 2D01", 3005, e) == 1 && e[0].type == BLE_EV_OPEN);
    /* a door sensor (0x1A) the same way */
    memset(&s, 0, sizeof s);
    CHECK(evs(&s, "0816D2FC400164 1A01", 3000, e) == 1 && e[0].type == BLE_EV_OPEN);

    /* motion with packet ids: each new "motion" packet is an event */
    memset(&s, 0, sizeof s);
    CHECK(evs(&s, "0A16D2FC4400500164 2101", 4000, e) == 1 && e[0].type == BLE_EV_MOTION);
    CHECK(evs(&s, "0A16D2FC4400500164 2101", 4000, e) == 0);
    CHECK(evs(&s, "0A16D2FC4400510164 2100", 4030, e) == 0);   /* clear */
    CHECK(evs(&s, "0A16D2FC4400520164 2101", 4040, e) == 1);
    /* motion without packet id: on the change, then every 30 s while on */
    memset(&s, 0, sizeof s);
    CHECK(evs(&s, "0816D2FC400164 2101", 5000, e) == 1);
    CHECK(evs(&s, "0816D2FC400164 2101", 5010, e) == 0);
    CHECK(evs(&s, "0816D2FC400164 2101", 5030, e) == 1);

    /* window pause timing: 5 minutes */
    ble_winstate_t w;
    memset(&w, 0, sizeof w);
    CHECK(ble_window_step(&w, BLE_EV_OPEN, 6000, 5) == BLE_WIN_NOTHING);
    CHECK(ble_window_step(&w, 0, 6000 + 299, 5) == BLE_WIN_NOTHING);
    CHECK(ble_window_step(&w, 0, 6000 + 300, 5) == BLE_WIN_PAUSE);
    CHECK(ble_window_step(&w, 0, 6000 + 400, 5) == BLE_WIN_NOTHING);    /* once */
    CHECK(ble_window_step(&w, BLE_EV_OPEN, 6000 + 500, 5) == BLE_WIN_NOTHING);
    CHECK(ble_window_step(&w, BLE_EV_CLOSE, 6000 + 900, 5) == BLE_WIN_RESUME);
    CHECK(ble_window_step(&w, 0, 6000 + 1000, 5) == BLE_WIN_NOTHING);
    /* closed again before the time: nothing at all */
    CHECK(ble_window_step(&w, BLE_EV_OPEN, 7000, 5) == BLE_WIN_NOTHING);
    CHECK(ble_window_step(&w, BLE_EV_CLOSE, 7200, 5) == BLE_WIN_NOTHING);
    CHECK(ble_window_step(&w, 0, 7400, 5) == BLE_WIN_NOTHING);
    /* the option off (0 minutes): never pauses; switched off while paused: resume */
    CHECK(ble_window_step(&w, BLE_EV_OPEN, 8000, 0) == BLE_WIN_NOTHING);
    CHECK(ble_window_step(&w, 0, 9000, 0) == BLE_WIN_NOTHING);
    CHECK(ble_window_step(&w, 0, 9000, 5) == BLE_WIN_PAUSE);
    CHECK(ble_window_step(&w, 0, 9001, 0) == BLE_WIN_RESUME);
}

/* random bytes and random mutations of valid frames: the decoders must stay
 * inside their buffers (ASan) and not hang */
static void test_fuzz(void) {
    srand(12345);
    uint8_t pkt[300];
    one_t o;
    ble_reading_t r;
    static const char * seeds[] = {
        "0A16D2FC4002C40903BF13", "10161A18A4C138123456 00E1375A0BB807",
        "12161A18563412 38C1A4 5608 9315 860B 55 0C 04", "09FF88EC0003519C6400",
        "09163DFD5400E405962D", "0D16D2FC440005015A2E3C45D200",
    };
    for (int it = 0; it < 200000; it++) {
        size_t n;
        if (it & 1) {
            n = (size_t)(rand() % 64);
            for (size_t i = 0; i < n; i++) pkt[i] = (uint8_t)rand();
            if (n > 4 && (it & 2)) { pkt[0] = 4; pkt[1] = 0x3E; pkt[2] = (uint8_t)(n - 3); pkt[3] = (it & 4) ? 2 : 0x0D; }
        } else {
            const char * h = seeds[(it / 2) % 6];
            uint8_t d[64]; size_t dl = 0;
            for (const char * p = h; p[0] && p[1]; ) {
                if (*p == ' ') { p++; continue; }
                unsigned v; sscanf(p, "%2x", &v); d[dl++] = (uint8_t)v; p += 2;
            }
            for (int m = rand() % 4; m >= 0; m--) d[rand() % dl] = (uint8_t)rand();
            n = mk_event(pkt, "A4:C1:38:12:34:56", 0, 0, d, dl, -50);
        }
        memset(&o, 0, sizeof o);
        if (ble_hci_parse(pkt, n, keep_one, &o) > 0) {
            ble_decode(&o.a, &r);
            static ble_evstate_t es;
            ble_event_t ev[8];
            ble_events(&es, &r, it, ev, 8);
        }
        /* the decoder straight on random advertisement data too */
        ble_adv_t a; memset(&a, 0, sizeof a);
        a.len = (uint8_t)(rand() % 32); a.data = pkt;
        ble_decode(&a, &r);
    }
}

/* ---- a capture: per address the reports, RSSI range and what it is */
typedef struct { uint8_t addr[6]; int n, kind, rmin, rmax; char vendor[20], name[24]; } dev_t_;
typedef struct { dev_t_ d[64]; int nd, reports, known; } cap_t;
static void cap_one(const ble_adv_t * a, void * ctx) {
    cap_t * c = ctx;
    c->reports++;
    ble_reading_t r;
    int k = ble_decode(a, &r);
    int i;
    for (i = 0; i < c->nd; i++) if (!memcmp(c->d[i].addr, a->addr, 6)) break;
    if (i == c->nd) {
        if (c->nd == 64) return;
        memset(&c->d[i], 0, sizeof c->d[i]);
        memcpy(c->d[i].addr, a->addr, 6);
        c->d[i].rmin = 127; c->d[i].rmax = -128;
        c->nd++;
    }
    dev_t_ * d = &c->d[i];
    d->n++;
    if (a->rssi < d->rmin) d->rmin = a->rssi;
    if (a->rssi > d->rmax) d->rmax = a->rssi;
    if (k != BLE_K_NONE) { d->kind = k; c->known++; }
    if (r.vendor[0]) snprintf(d->vendor, sizeof d->vendor, "%s", r.vendor);
    if (r.name[0]) snprintf(d->name, sizeof d->name, "%s", r.name);
}

static int run_capture(const char * path) {
    FILE * f = fopen(path, "r");
    if (!f) { perror(path); return 1; }
    static cap_t c;
    memset(&c, 0, sizeof c);
    uint8_t pkt[300];
    size_t n;
    int pkts = 0, bad = 0;
    while ((n = ble_hcidump_next(f, pkt, sizeof pkt)) > 0) {
        pkts++;
        if (ble_hci_parse(pkt, n, cap_one, &c) < 0) bad++;
    }
    fclose(f);
    printf("capture %s: %d packets, %d reports, %d malformed, %d devices, %d sensor reports\n",
           path, pkts, c.reports, bad, c.nd, c.known);
    for (int i = 0; i < c.nd; i++) {
        char s[18];
        printf("  %s  %4d x  RSSI %4d..%4d  %-10s %-20s %s\n", ble_addr_str(c.d[i].addr, s), c.d[i].n,
               c.d[i].rmin, c.d[i].rmax, c.d[i].kind ? ble_kind_name(c.d[i].kind) : "-",
               c.d[i].vendor[0] ? c.d[i].vendor : "?", c.d[i].name);
    }
    CHECK(bad == 0);
    CHECK(c.reports > 0);
    return 0;
}

int main(int argc, char ** argv) {
    test_bthome();
    test_atc_pvvx();
    test_govee_switchbot();
    test_real_unknown();
    test_hci_parser();
    test_events();
    test_fuzz();
    if (argc > 1) run_capture(argv[1]);
    printf("ble_decode_test: %s (%d failures)\n", fails ? "FAILED" : "ALL OK", fails);
    return fails ? 1 : 0;
}
