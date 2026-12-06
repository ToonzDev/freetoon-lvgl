/*
 * wifi_eneco.c: wifi.h on Eneco's hcb_netcon (the Toon's network manager,
 * serviceId NetworkInformation), over BoxTalk (boxtalk.c):
 *   GetWirelessNetworkInformation  -> the current link (SSID, quality, IP)
 *   GetWirelessNetworks            -> scan results
 *   SetWirelessNetworkInformation  -> connect (SSID + EncryptionKey)
 *   ResetWirelessNetwork           -> disconnect
 * boxtalk.c puts the answer in netcon_response_buf; wifi_poll() parses it.
 * hcb_netcon has no WPS.
 */
#include "wifi.h"
#include "boxtalk.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int wifi_request_status(void) { return boxtalk_wifi_get_status(); }
int wifi_request_scan(void)   { return boxtalk_wifi_scan(); }
int wifi_connect(const char * ssid, const char * key) { return boxtalk_wifi_connect(ssid, key); }
int wifi_disconnect(void)     { return boxtalk_wifi_disconnect(); }

/* <key>value</key> between src and end */
static int xml_elem(const char * src, const char * end, const char * key, char * out, size_t outsz) {
    char open[40], close[40];
    snprintf(open, sizeof open, "<%s>", key);
    snprintf(close, sizeof close, "</%s>", key);
    if (out && outsz) out[0] = 0;
    const char * p = strstr(src, open);
    if (!p || p >= end) return 0;
    p += strlen(open);
    const char * q = strstr(p, close);
    if (!q || q > end) return 0;
    size_t n = (size_t)(q - p);
    if (out && outsz) {
        if (n + 1 > outsz) n = outsz - 1;
        memcpy(out, p, n);
        out[n] = 0;
    }
    return 1;
}

/* "78/100" -> 78 ; "-61 dBm" -> -61 */
static int lead_int(const char * s) {
    while (*s == ' ' || *s == '\t') s++;
    return atoi(s);
}

static void lower(char * s) { for (; *s; s++) *s = (char)tolower((unsigned char)*s); }

/* hcb_netcon turns iw's "Connected to b0:ac:d2:61:9c:63 (on wlan0)" into
 * <Connected_to_b0>ac:d2:61:9c:63 (on wlan0)</Connected_to_b0>: the first
 * byte of the address ends up in the tag name. */
static void parse_bssid(const char * buf, char * out, size_t outsz) {
    out[0] = 0;
    const char * p = strstr(buf, "<Connected_to_");
    if (!p) return;
    p += strlen("<Connected_to_");
    char first[4] = "";
    size_t k = 0;
    while (*p && *p != '>' && k < 2) first[k++] = *p++;
    first[k] = 0;
    if (*p != '>') return;
    p++;
    char rest[20];
    k = 0;
    while (*p && *p != ' ' && *p != '<' && k + 1 < sizeof rest) rest[k++] = *p++;
    rest[k] = 0;
    if (strlen(first) != 2 || strlen(rest) != 14) return;   /* "ac:d2:61:9c:63" */
    snprintf(out, outsz, "%s:%s", first, rest);
    lower(out);
}

static void parse_status(const char * buf, wifi_link_t * l) {
    const char * end = buf + strlen(buf);
    char tmp[64];
    memset(l, 0, sizeof *l);
    l->quality = -1;
    if (!xml_elem(buf, end, "SSID", l->ssid, sizeof l->ssid))
        xml_elem(buf, end, "ESSID", l->ssid, sizeof l->ssid);
    if (xml_elem(buf, end, "Link_Quality", tmp, sizeof tmp)) l->quality = lead_int(tmp);
    xml_elem(buf, end, "ipAddress", l->ip, sizeof l->ip);
    parse_bssid(buf, l->bssid, sizeof l->bssid);
}

static int parse_scan(const char * buf, wifi_ap_t * aps, int max) {
    const char * end = buf + strlen(buf);
    int n = 0;
    for (const char * a = buf; n < max && (a = strstr(a, "<WirelessNetwork>")) != NULL; ) {
        const char * z = strstr(a, "</WirelessNetwork>");
        if (!z || z > end) break;
        wifi_ap_t * ap = &aps[n];
        memset(ap, 0, sizeof *ap);
        char tmp[64];
        if (xml_elem(a, z, "ESSID", ap->ssid, sizeof ap->ssid) && ap->ssid[0]) {
            if (xml_elem(a, z, "Quality", tmp, sizeof tmp)) ap->quality = lead_int(tmp);
            if (xml_elem(a, z, "Signal", tmp, sizeof tmp))  ap->signal_dbm = lead_int(tmp);
            if (xml_elem(a, z, "Address", ap->bssid, sizeof ap->bssid)) lower(ap->bssid);
            if (xml_elem(a, z, "Auth", ap->auth, sizeof ap->auth))
                ap->secured = ap->auth[0] && strcmp(ap->auth, "OPEN") != 0;
            else
                ap->secured = 1;
            n++;
        }
        a = z + strlen("</WirelessNetwork>");
    }
    return n;
}

int wifi_poll(wifi_link_t * link, wifi_ap_t * aps, int max, int * n) {
    if (n) *n = 0;
    if (netcon_scan_ready) {          /* a scan answer first: it is the one asked for */
        if (aps && max > 0) {
            int k = parse_scan(netcon_scan_buf, aps, max);
            if (n) *n = k;
        }
        netcon_scan_ready = 0;
        return WIFI_EV_SCAN;
    }
    if (!netcon_response_ready) return WIFI_EV_NONE;
    int ev = WIFI_EV_NONE;
    if (strstr(netcon_response_buf, "GetWirelessNetworkInformationResponse")) {
        if (link) parse_status(netcon_response_buf, link);
        ev = WIFI_EV_STATUS;
    }
    netcon_response_ready = 0;
    return ev;
}
