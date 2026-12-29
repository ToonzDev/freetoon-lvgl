#ifndef TOON_TILE_WIFIQR_H
#define TOON_TILE_WIFIQR_H
/* WiFi QR home tile (LT_WIFIQR), after the ToonStore app "wifiqr": a QR code
 * that phones scan to join a network - the Toon's own WiFi or a guest
 * network entered in its settings (settings.wifiqr_*). Tap = the QR code
 * full screen with the name and password; long press = settings. */
#include "lvgl/lvgl.h"
#include <stddef.h>

/* "WIFI:S:<ssid>;T:WPA;P:<pass>;;" for the current settings (T:WEP or
 * T:nopass without P: as configured, "H:true;" added for a hidden network),
 * and the network name / password shown next to it (password empty for an
 * open network). 0 = no network known. */
int  wifiqr_payload(char * qr, size_t qn, char * ssid, size_t sn, char * pass, size_t pn);

/* The Toon's own network as hcb_netcon stores it (name, security, router, key), to connect to it again.
 * 0 = not known, also on ReToon. */
#include "wifi.h"
int  wifiqr_own_ap(wifi_ap_t * ap, char * key, size_t kn);

void wq_tile_build(lv_obj_t * tile, lv_obj_t * title);   /* make_tile() result */
void wq_tile_update(void);                               /* from the home refresh */
void wq_tile_preview(lv_obj_t * tile, lv_obj_t * title);  /* a picture of the tile for the add window; leaves the home tile alone */
void wq_tile_forget(void);                               /* home screen torn down */

/* An Integratie tile bound to "local:wifiqr": a QR box over the tile's value
 * labels (mn = its value label, its parent is the tile). wq_slot_clear
 * removes it again when the tile is bound to something else. */
void wq_slot_render(lv_obj_t * title, lv_obj_t * mn, lv_obj_t * sb);
void wq_slot_clear(lv_obj_t * mn);

void wq_show_big(void);      /* full-screen QR (top layer) */
void wq_close_big(void);

#endif
