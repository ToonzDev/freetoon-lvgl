/*
 * wifi_eneco.c: wifi.h on Eneco's hcb_netcon (the Toon's network manager,
 * serviceId NetworkInformation), over BoxTalk (boxtalk.c):
 *   GetWirelessNetworkInformation  -> the current link (SSID, quality, IP)
 *   GetWirelessNetworks            -> scan results
 *   SetWirelessNetworkInformation  -> connect (essid, enc, auth, bssid, key;
 *                                     see wifi_connect)
 *   ResetWirelessNetwork           -> disconnect
 * boxtalk.c puts a scan answer in netcon_scan_buf and the other answers in
 * netcon_response_buf; wifi_poll() parses them.
 * hcb_netcon has no WPS. On ReToon (platform_is_retoon) the requests go
 * to its toon-wifi (retoon_wifi.c), which answers in the same XML.
 */
#include "wifi.h"
#include "boxtalk.h"
#include "platform.h"
#include "retoon_bridge.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int wifi_request_status(void) { return platform_is_retoon() ? retoon_wifi_get_status() : boxtalk_wifi_get_status(); }
int wifi_request_scan(void)   { return platform_is_retoon() ? retoon_wifi_scan() : boxtalk_wifi_scan(); }
/* text into XML: & < > " ' escaped; 0 when it does not fit */
static int xml_esc(char * out, size_t n, const char * s) {
    size_t o = 0;
    for (; s && *s; s++) {
        const char * r = NULL;
        switch (*s) {
            case '&': r = "&amp;"; break;
            case '<': r = "&lt;"; break;
            case '>': r = "&gt;"; break;
            case '"': r = "&quot;"; break;
            case '\'': r = "&apos;"; break;
        }
        size_t l = r ? strlen(r) : 1;
        if (o + l + 1 > n) { out[0] = 0; return 0; }
        if (r) memcpy(out + o, r, l); else out[o] = *s;
        o += l;
    }
    out[o] = 0;
    return 1;
}

/* As the stock InternetSettingsApp (connectToWifi): type dhcp, iface
 * wlan0, essid, enc and auth from the scan, bssid = the router picked,
 * key unless the network is open. hcb_netcon ignored FreeToon's old
 * <SSID> / <EncryptionKey>, so connecting never worked. */
int wifi_connect(const wifi_ap_t * ap, const char * key) {
    if (!ap || !ap->ssid[0]) return -1;
    if (platform_is_retoon()) return retoon_wifi_connect(ap->ssid, key ? key : "");   /* ReToon: toon-wifi */
    const char * auth = ap->auth[0] ? ap->auth : (ap->secured ? "WPA2-PSK" : "OPEN");
    const char * enc  = ap->enc[0] ? ap->enc : "autodetect";
    int open = !strcmp(auth, "OPEN");
    char essid[200], k[400], au[64], en[64], args[900];
    if (!xml_esc(essid, sizeof essid, ap->ssid) || !xml_esc(au, sizeof au, auth) ||
        !xml_esc(en, sizeof en, enc) || !xml_esc(k, sizeof k, open ? "" : (key ? key : "")))
        return -1;
    int n = snprintf(args, sizeof args,
        "<type>dhcp</type><iface>wlan0</iface><essid>%s</essid><enc>%s</enc><auth>%s</auth>",
        essid, en, au);
    if (ap->bssid[0])
        n += snprintf(args + n, sizeof args - (size_t)n, "<bssid>%s</bssid>", ap->bssid);
    if (!open)
        n += snprintf(args + n, sizeof args - (size_t)n, "<key>%s</key>", k);
    if (n <= 0 || (size_t)n >= sizeof args) return -1;
    fprintf(stderr, "[wifi] connect to \"%s\" (auth %s, enc %s, router %s, %s)\n",
            ap->ssid, auth, enc, ap->bssid[0] ? ap->bssid : "any", open ? "open" : "with password");
    return boxtalk_wifi_set(args);
}
int wifi_disconnect(void)     { return platform_is_retoon() ? -1 /* toon-wifi has no disconnect */ : boxtalk_wifi_disconnect(); }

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
    if (out && outsz) {
        /* copy, decoding the five XML entities ("Cafe &amp; Co" -> "Cafe & Co") */
        static const struct { const char * e; char c; } ENT[] = {
            { "&amp;", '&' }, { "&lt;", '<' }, { "&gt;", '>' }, { "&quot;", '"' }, { "&apos;", '\'' } };
        size_t o = 0;
        while (p < q && o + 1 < outsz) {
            size_t k = 0;
            for (; k < sizeof ENT / sizeof ENT[0]; k++) {
                size_t l = strlen(ENT[k].e);
                if ((size_t)(q - p) >= l && !strncmp(p, ENT[k].e, l)) { out[o++] = ENT[k].c; p += l; break; }
            }
            if (k == sizeof ENT / sizeof ENT[0]) out[o++] = *p++;
        }
        out[o] = 0;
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
            xml_elem(a, z, "Enc", ap->enc, sizeof ap->enc);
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
    } else if (strstr(netcon_response_buf, "SetWirelessNetworkInformationResponse")) {
        /* the connect answer: log hcb_netcon's verdict, never the request */
        const char * end = netcon_response_buf + strlen(netcon_response_buf);
        char err[160] = "", res[80] = "";
        xml_elem(netcon_response_buf, end, "error", err, sizeof err);
        xml_elem(netcon_response_buf, end, "result", res, sizeof res);
        fprintf(stderr, "[wifi] connect answer: %s%s%s\n", res[0] ? res : "received",
                err[0] ? ", error: " : "", err);
    }
    netcon_response_ready = 0;
    return ev;
}
