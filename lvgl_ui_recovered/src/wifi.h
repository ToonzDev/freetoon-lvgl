#ifndef TOON_WIFI_H
#define TOON_WIFI_H
/*
 * wifi.h: the Toon's WiFi, whatever manages it (backlog #121 step A).
 *
 * The screens ask for the current link, a scan, a connect or a disconnect
 * and get parsed results back; they no longer know who answers. The first
 * (and for now only) implementation is wifi_eneco.c on Eneco's hcb_netcon
 * over BoxTalk. Under ReToon its toon-wifi would be a second one.
 *
 * Requests are asynchronous: wifi_request_*() sends, wifi_poll() (from the
 * UI thread, e.g. once a second) returns what has arrived since.
 */

#define WIFI_MAX_AP 32

typedef struct {
    char ssid[48];
    int  quality;      /* 0..100 */
    int  signal_dbm;
    char auth[24];     /* as reported: "OPEN", "WEP", "WPA2-PSK", ... ("" = unknown) */
    char enc[24];      /* as reported, e.g. "autodetect" ("" = unknown) */
    char bssid[18];    /* the access point (router) address, lower case, "" = unknown */
    int  secured;      /* 0 = open, 1 = needs a key */
} wifi_ap_t;

typedef struct {
    char ssid[48];     /* "" = not connected */
    int  quality;      /* 0..100, -1 = unknown */
    char ip[24];
    char bssid[18];    /* the access point it is connected to, lower case, "" = unknown:
                        * with two routers on one SSID only this one is "connected" */
} wifi_link_t;

enum { WIFI_EV_NONE = 0, WIFI_EV_STATUS, WIFI_EV_SCAN };

/* The current link (no scan). */
int wifi_request_status(void);
/* Scan for networks. Note: hcb_netcon briefly re-inits the interface. */
int wifi_request_scan(void);
/* Connect to a network from the scan (its name, security and router
 * address are used, as the stock Toon software does); key is the password
 * as typed (any characters), ignored for an open network. */
int wifi_connect(const wifi_ap_t * ap, const char * key);
/* Forget the current network. On a WiFi-only Toon this drops it off the
 * network until it is connected again. */
int wifi_disconnect(void);

/* What arrived since the last call: WIFI_EV_STATUS (link filled in),
 * WIFI_EV_SCAN (aps[0..*n-1] filled in, at most max) or WIFI_EV_NONE.
 * link / aps may be NULL when the caller does not want that kind. */
int wifi_poll(wifi_link_t * link, wifi_ap_t * aps, int max, int * n);

#endif
