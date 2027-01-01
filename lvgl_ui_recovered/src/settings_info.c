/*
 * settings_info.c - Settings > Systeem > Info: what this Toon is, and three ways on.
 *
 * The Info window shows the versions of FreeToon and ReToon (with a waiting update in the same line), the Toon model, since when
 * it runs, the network (WiFi, IP and MAC address), the time zone and the clock, and the free space. Below: three tiles,
 * Updates (the Update screen), Logs (full screen, with a tab per log) and Ontwikkelaar (numbers on every screen, devoverlay.c).
 * The window asks for an update check when it opens, so the line and the tile are up to date.
 */
#include "screens.h"
#include "settings.h"
#include "display.h"
#include "theme.h"
#include "i18n.h"
#include "ui_form.h"
#include "ui_style.h"
#include "ui_state.h"
#include "settings_internal.h"
#include "platform.h"
#include "update_modal.h"
#include "app_updates.h"
#include "wifi.h"
#include "sysinfo.h"
#include "devoverlay.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/statvfs.h>

#ifndef BUILD_VERSION
#define BUILD_VERSION "dev"
#endif

#ifdef SIM
#define SI_STATIC
#else
#define SI_STATIC static
#endif

#define ROW_H 26        /* design px of one line in a block */

/* ---------------------------------------------------------------- small readers */

static int read_text(const char * path, char * buf, size_t n) {
    buf[0] = 0;
    FILE * f = fopen(path, "r");
    if (!f) return 0;
    size_t r = fread(buf, 1, n - 1, f);
    fclose(f);
    buf[r] = 0;
    while (r > 0 && (buf[r - 1] == '\n' || buf[r - 1] == '\r' || buf[r - 1] == ' ')) buf[--r] = 0;
    return 1;
}

/* The interface the default route goes through ("wlan0", "eth0"); "" when none. */
static void default_iface(char * out, size_t n) {
    out[0] = 0;
    FILE * f = fopen("/proc/net/route", "r");
    if (!f) return;
    char line[160];
    if (!fgets(line, sizeof line, f)) { fclose(f); return; }          /* the header */
    while (fgets(line, sizeof line, f)) {
        char ifc[32], dst[16];
        if (sscanf(line, "%31s %15s", ifc, dst) == 2 && !strcmp(dst, "00000000")) { snprintf(out, n, "%s", ifc); break; }
    }
    fclose(f);
}

static int iface_is_wifi(const char * ifc) {
    char p[96];
    snprintf(p, sizeof p, "/sys/class/net/%s/wireless", ifc);
    return access(p, F_OK) == 0 || !strncmp(ifc, "wlan", 4);
}

/* The signal of a WiFi interface in dBm from /proc/net/wireless; 0 when not known. */
static int wifi_dbm(const char * ifc) {
    FILE * f = fopen("/proc/net/wireless", "r");
    if (!f) return 0;
    char line[200];
    int dbm = 0;
    while (fgets(line, sizeof line, f)) {
        char * c = strchr(line, ':');
        if (!c) continue;
        char name[32];
        if (sscanf(line, " %31[^:]", name) != 1 || strcmp(name, ifc)) continue;
        float link, level;
        if (sscanf(c + 1, " %*x %f %f", &link, &level) == 2) dbm = (int)level;
        break;
    }
    fclose(f);
    if (dbm > 0) dbm -= 256;           /* some drivers report 0..255 */
    return dbm;
}

static int eth_up(void) {
    char b[16];
    return read_text("/sys/class/net/eth0/carrier", b, sizeof b) && b[0] == '1';
}

static int eth_exists(void) { return access("/sys/class/net/eth0", F_OK) == 0; }

static void tz_name(char * out, size_t n) {
    out[0] = 0;
    const char * tz = getenv("TZ");
    if (tz && *tz) { snprintf(out, n, "%s", tz[0] == ':' ? tz + 1 : tz); return; }
    /* /etc/timezone names the zone on a Toon ("Europe/Amsterdam"); /etc/localtime is a plain copy there, not a link,
     * so readlink() would find nothing (and it is not in the device's ABI baseline). */
    if (read_text("/etc/timezone", out, n) && out[0]) return;
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    snprintf(out, n, "%s", tm.tm_zone ? tm.tm_zone : "-");
}

/* "12 dec 2026, 07:41" (the language of the Toon). */
static void fmt_when(time_t t, char * out, size_t n) {
    struct tm tm;
    localtime_r(&t, &tm);
    snprintf(out, n, "%d %s %d, %02d:%02d", tm.tm_mday, i18n_month_short(tm.tm_mon), tm.tm_year + 1900, tm.tm_hour, tm.tm_min);
}

/* The data partition (where the settings and the logs live); the root when the Toon has none (the sim). */
static int disk_space(unsigned long long * total, unsigned long long * avail) {
    struct statvfs sv;
    if (statvfs("/mnt/data", &sv) != 0 && statvfs("/", &sv) != 0) return 0;
    *total = (unsigned long long)sv.f_blocks * sv.f_frsize;
    *avail = (unsigned long long)sv.f_bavail * sv.f_frsize;
    return *total > 0;
}

/* ---------------------------------------------------------------- the Info window */

typedef struct {
    lv_obj_t * ft, * rt, * toon, * since;          /* values of "Deze Toon" */
    lv_obj_t * wifi, * eth, * ip, * mac, * tz, * clock;   /* values of "Netwerk en tijd" */
    lv_obj_t * disk_free, * disk_of, * disk_bar;
    lv_obj_t * tile_upd_cap, * tile_upd_badge;
} info_w_t;
SI_STATIC info_w_t W_info;
static wifi_link_t s_link;
static int s_link_known = 0;
static int s_wifi_ask = 0;
static lv_obj_t * s_info_win = NULL;
static lv_timer_t * s_info_tick = NULL;      /* our own, not modal_timer: closing Logs or Ontwikkelaar on top of Info would stop that one */

static void set_value(lv_obj_t * v, const char * t) {
    if (v && strcmp(lv_label_get_text(v), t)) lv_label_set_text(v, t);
}

/* "1.0.49  1.0.50 beschikbaar": the new version in amber behind the running one (the label recolours). */
static void version_text(char * out, size_t n, const char * cur, const char * latest) {
    if (latest && latest[0]) snprintf(out, n, "%s  #%06x %s %s#", cur, (unsigned)UI_AMBER, latest, tr("beschikbaar", "available"));
    else snprintf(out, n, "%s", cur);
}

static void info_refresh(void) {
    if (!W_info.ft) return;
    char t[160], a[40], b[40];

    char fver[32];
    int ft_new = update_modal_offered(fver, sizeof fver);
    version_text(t, sizeof t, BUILD_VERSION, ft_new ? fver : NULL);
    set_value(W_info.ft, t);
    char rcur[32], rlat[32];
    int rt_new = 0;
    if (W_info.rt) {
        rt_new = update_modal_retoon_info(rcur, sizeof rcur, rlat, sizeof rlat);
        version_text(t, sizeof t, rcur[0] ? rcur : "-", rt_new ? rlat : NULL);
        set_value(W_info.rt, t);
    }
    long up = sysinfo_parse_uptime((read_text("/proc/uptime", t, sizeof t), t));
    if (up >= 0) {
        fmt_when(time(NULL) - up, a, sizeof a);
        sysinfo_fmt_duration(up, settings.language != LANG_EN, b, sizeof b);
        snprintf(t, sizeof t, "%s (%s)", a, b);
    } else snprintf(t, sizeof t, "-");
    set_value(W_info.since, t);

    char ifc[32], ip[40];
    default_iface(ifc, sizeof ifc);
    ft_lan_ip(ip, sizeof ip);
    int wifi = ifc[0] && iface_is_wifi(ifc);
    if (s_link_known && s_link.ssid[0]) {
        int dbm = wifi_dbm(ifc[0] ? ifc : "wlan0");
        if (dbm) snprintf(t, sizeof t, "%s, %d dBm", s_link.ssid, dbm);
        else snprintf(t, sizeof t, "%s, %d%%", s_link.ssid, s_link.quality < 0 ? 0 : s_link.quality);
    } else if (wifi && ip[0]) snprintf(t, sizeof t, "%s", tr("verbonden", "connected"));
    else snprintf(t, sizeof t, "%s", tr("niet verbonden", "not connected"));
    set_value(W_info.wifi, t);
    if (W_info.eth) set_value(W_info.eth, eth_up() ? tr("aangesloten", "connected") : tr("niet aangesloten", "not connected"));
    set_value(W_info.ip, ip[0] ? ip : "-");
    char mac[40] = "-";
    if (ifc[0]) {
        char p[96];
        snprintf(p, sizeof p, "/sys/class/net/%s/address", ifc);
        if (!read_text(p, mac, sizeof mac) || !mac[0]) snprintf(mac, sizeof mac, "-");
    }
    set_value(W_info.mac, mac);
    tz_name(t, sizeof t);
    set_value(W_info.tz, t);
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    if (tm.tm_year + 1900 < 2020) { snprintf(t, sizeof t, "%s", tr("niet ingesteld", "not set")); lv_obj_set_style_text_color(W_info.clock, lv_color_hex(UI_AMBER), 0); }
    else {
        snprintf(t, sizeof t, "%02d:%02d:%02d", tm.tm_hour, tm.tm_min, tm.tm_sec);
        lv_obj_set_style_text_color(W_info.clock, lv_color_hex(THEME_TEXT_HI), 0);
    }
    set_value(W_info.clock, t);

    /* the tile Updates */
    int apps = app_updates_get(NULL, 0);
    if (ft_new) snprintf(t, sizeof t, tr("%s beschikbaar", "%s available"), fver);
    else if (rt_new) snprintf(t, sizeof t, tr("%s beschikbaar", "%s available"), rlat);
    else snprintf(t, sizeof t, "%s", tr("Versie en updates", "Version and updates"));
    set_value(W_info.tile_upd_cap, t);
    ui_count_badge_set(W_info.tile_upd_badge, (ft_new ? 1 : 0) + (rt_new ? 1 : 0) + (apps > 0 ? apps : 0));
}

static void info_tick(void) {
    if (!W_info.ft) return;
    /* The WiFi status is taken in by the WiFi tile's reader (screen_wifi.c) and read from there: a wifi_poll() of our own
     * would take the answer away from the WiFi tile of the Settings screen under this window. */
    if (s_wifi_ask) { wifi_request_status(); s_wifi_ask = 0; }
    wifi_tile_refresh();
    s_link_known = wifi_current_link(s_link.ssid, sizeof s_link.ssid, &s_link.quality);
    info_refresh();
}

static void on_info_tick(lv_timer_t * t) { (void)t; info_tick(); }

static void on_info_delete(lv_event_t * e) {
    if (lv_event_get_target(e) != s_info_win) return;      /* an older window that goes after a new one came */
    s_info_win = NULL;
    if (s_info_tick) { lv_timer_del(s_info_tick); s_info_tick = NULL; }
    memset(&W_info, 0, sizeof W_info);
}

/* A row inside a block: grey name at the left, the value at the right. Returns the value label. The two boxes never meet:
 * the name is at most 120 design px wide, the value takes the rest minus 10. */
static lv_obj_t * kv_row(lv_obj_t * par, int x, int y, int w, const char * key, const char * val) {
    lv_obj_t * k = lv_label_create(par);
    lv_obj_set_style_text_font(k, SF(14), 0);
    lv_obj_set_style_text_color(k, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_label_set_long_mode(k, LV_LABEL_LONG_DOT);
    lv_obj_set_size(k, SX(140), lv_font_get_line_height(SF(14)));
    lv_label_set_text(k, key);
    lv_obj_align(k, LV_ALIGN_TOP_LEFT, SX(x), SY(y));
    lv_obj_t * v = lv_label_create(par);
    lv_obj_set_style_text_font(v, SF(14), 0);
    lv_obj_set_style_text_color(v, lv_color_hex(THEME_TEXT_HI), 0);
    lv_label_set_recolor(v, true);
    lv_label_set_long_mode(v, LV_LABEL_LONG_DOT);
    lv_obj_set_size(v, SX(w - 150), lv_font_get_line_height(SF(14)));
    lv_obj_set_style_text_align(v, LV_TEXT_ALIGN_RIGHT, 0);
    lv_label_set_text(v, val);
    lv_obj_align(v, LV_ALIGN_TOP_LEFT, SX(x + 150), SY(y));
    return v;
}

/* One of the three tiles at the bottom: the look of a tile of the Settings screen (title, small grey line under it). */
static lv_obj_t * info_tile(lv_obj_t * par, int x, int y, int w, int h, const char * title, const char * cap, lv_event_cb_t cb, lv_obj_t ** cap_out) {
    lv_obj_t * t = lv_btn_create(par);
    lv_obj_set_size(t, SX(w), SY(h));
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, SX(x), SY(y));
    lv_obj_set_style_bg_color(t, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_bg_color(t, lv_color_hex(THEME_BTN_BG), LV_STATE_PRESSED);
    lv_obj_set_style_radius(t, 12, 0);
    lv_obj_set_style_pad_all(t, 4, 0);
    lv_obj_add_event_cb(t, cb, LV_EVENT_CLICKED, NULL);
    const lv_font_t * ft = SF(22), * fc = SF(12);
    lv_coord_t th = lv_font_get_line_height(ft), ch = lv_font_get_line_height(fc), gap = SY(4);
    lv_coord_t y0 = (SY(h) - 8 - (th + gap + ch)) / 2;
    lv_obj_t * l = lv_label_create(t);
    lv_obj_set_style_text_font(l, ft, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_size(l, SX(w) - 8, th);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(l, title);
    lv_obj_align(l, LV_ALIGN_TOP_MID, 0, y0);
    lv_obj_t * c = lv_label_create(t);
    lv_obj_set_style_text_font(c, fc, 0);
    lv_obj_set_style_text_color(c, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_size(c, SX(w) - 8, ch);
    lv_label_set_long_mode(c, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(c, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(c, cap);
    lv_obj_align(c, LV_ALIGN_TOP_MID, 0, y0 + th + gap);
    if (cap_out) *cap_out = c;
    return t;
}

static void open_updates(lv_event_t * e) { (void)e; update_modal_open(NULL); }
static void open_logs(lv_event_t * e);
static void open_dev(lv_event_t * e);

void open_info_modal(lv_event_t * e) {
    (void)e;
    g_modal_wide = 1;
    lv_obj_t * p = modal_open(tr("Info en updates", "Info and updates"), 480);
    const int W = modal_form_w();
    memset(&W_info, 0, sizeof W_info);
    s_info_win = p;
    lv_obj_add_event_cb(p, on_info_delete, LV_EVENT_DELETE, NULL);

    int retoon = platform_is_retoon();
    ui_form_t f = ui_form_begin(p, 4, 70, W);
    ui_form_cols(&f, 2);

    ui_form_t g1 = ui_form_group_begin(&f, 1, tr("DEZE TOON", "THIS TOON"));
    int n1 = retoon ? 4 : 3, x, w;
    lv_obj_t * par = ui_form_custom(&g1, 1, n1 * ROW_H, &x, &w);
    int y = g1.y, r = 0;
    W_info.ft = kv_row(par, x, y + r++ * ROW_H, w, "FreeToon", BUILD_VERSION);
    if (retoon) W_info.rt = kv_row(par, x, y + r++ * ROW_H, w, "ReToon", "-");
    char model[64];
#ifdef TOON1
    snprintf(model, sizeof model, "Toon 1, %s", retoon ? tr("systeem ReToon", "system ReToon") : tr("systeem Eneco", "system Eneco"));
#else
    snprintf(model, sizeof model, "Toon 2, %s", retoon ? tr("systeem ReToon", "system ReToon") : tr("systeem Eneco", "system Eneco"));
#endif
    W_info.toon = kv_row(par, x, y + r++ * ROW_H, w, "Toon", model);
    W_info.since = kv_row(par, x, y + r++ * ROW_H, w, tr("Aan sinds", "On since"), "-");
    ui_form_group_end(&g1);

    ui_form_t g2 = ui_form_group_begin(&f, 1, tr("NETWERK EN TIJD", "NETWORK AND TIME"));
    int eth = eth_exists();
    int n2 = eth ? 6 : 5;
    par = ui_form_custom(&g2, 1, n2 * ROW_H, &x, &w);
    y = g2.y; r = 0;
    W_info.wifi = kv_row(par, x, y + r++ * ROW_H, w, "WiFi", "-");
    if (eth) W_info.eth = kv_row(par, x, y + r++ * ROW_H, w, "Ethernet", "-");
    W_info.ip = kv_row(par, x, y + r++ * ROW_H, w, tr("IP-adres", "IP address"), "-");
    W_info.mac = kv_row(par, x, y + r++ * ROW_H, w, tr("MAC-adres", "MAC address"), "-");
    W_info.tz = kv_row(par, x, y + r++ * ROW_H, w, tr("Tijdzone", "Time zone"), "-");
    W_info.clock = kv_row(par, x, y + r++ * ROW_H, w, tr("Klok", "Clock"), "-");
    ui_form_group_end(&g2);

    ui_form_cols(&f, 1);
    ui_form_t g3 = ui_form_group_begin(&f, 1, tr("OPSLAG", "STORAGE"));
    par = ui_form_custom(&g3, 1, 30, &x, &w);
    y = g3.y;
    unsigned long long tot = 0, av = 0;
    char s1[40] = "-", s2[64] = "";
    int dutch = settings.language != LANG_EN;
    if (disk_space(&tot, &av)) {
        char a[24], b[24];
        sysinfo_fmt_size(av, dutch, a, sizeof a);
        sysinfo_fmt_size(tot, dutch, b, sizeof b);
        snprintf(s1, sizeof s1, tr("%s vrij", "%s free"), a);
        snprintf(s2, sizeof s2, tr("van %s (%d%% vrij)", "of %s (%d%% free)"), b, sysinfo_free_pct(av, tot));
    }
    W_info.disk_free = lv_label_create(par);
    lv_obj_set_style_text_font(W_info.disk_free, SF(18), 0);
    lv_obj_set_style_text_color(W_info.disk_free, lv_color_hex(THEME_TEXT_HI), 0);
    lv_label_set_text(W_info.disk_free, s1);
    lv_obj_align(W_info.disk_free, LV_ALIGN_TOP_LEFT, SX(x), SY(y));
    W_info.disk_of = lv_label_create(par);
    lv_obj_set_style_text_font(W_info.disk_of, SF(14), 0);
    lv_obj_set_style_text_color(W_info.disk_of, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_label_set_text(W_info.disk_of, s2);
    lv_obj_align(W_info.disk_of, LV_ALIGN_TOP_LEFT, SX(x + w) - lv_obj_get_width(W_info.disk_of) - 1, SY(y + 2));
    lv_obj_update_layout(W_info.disk_of);
    lv_obj_align(W_info.disk_of, LV_ALIGN_TOP_LEFT, SX(x + w) - lv_obj_get_width(W_info.disk_of), SY(y + 2));
    W_info.disk_bar = lv_bar_create(par);
    lv_obj_set_size(W_info.disk_bar, SX(w - 380), SY(10));
    lv_obj_align(W_info.disk_bar, LV_ALIGN_TOP_LEFT, SX(x + 150), SY(y + 8));
    lv_bar_set_range(W_info.disk_bar, 0, 100);
    lv_bar_set_value(W_info.disk_bar, tot ? 100 - sysinfo_free_pct(av, tot) : 0, LV_ANIM_OFF);   /* the bar shows what is used */
    lv_obj_set_style_bg_color(W_info.disk_bar, lv_color_hex(THEME_ROW_BG_ALT), 0);
    lv_obj_set_style_bg_color(W_info.disk_bar, lv_color_hex(THEME_ACCENT_BLUE), LV_PART_INDICATOR);
    ui_form_group_end(&g3);

    /* the three tiles */
    ui_form_cols(&f, 3);
    const int th = 88;                 /* the height of a tile of the Settings screen (screen_settings.c: SY(88)) */
    par = ui_form_custom(&f, 1, th, &x, &w);
    lv_obj_t * t = info_tile(par, x, f.y, w, th, tr("Updates", "Updates"), tr("Versie en updates", "Version and updates"), open_updates, &W_info.tile_upd_cap);
    W_info.tile_upd_badge = ui_count_badge(t);
    lv_obj_align(W_info.tile_upd_badge, LV_ALIGN_TOP_RIGHT, 0, 0);
    par = ui_form_custom(&f, 1, th, &x, &w);
    info_tile(par, x, f.y, w, th, "Logs", tr("bekijken", "view"), open_logs, NULL);
    par = ui_form_custom(&f, 1, th, &x, &w);
    info_tile(par, x, f.y, w, th, tr("Ontwikkelaar", "Developer"), tr("CPU, geheugen op scherm", "CPU, memory on screen"), open_dev, NULL);
    ui_form_end(&f);

    s_wifi_ask = 1;
    s_link_known = 0;
    update_modal_check_now();          /* the check when this window opens: the line and the tile are up to date at once */
    if (!s_info_tick) s_info_tick = lv_timer_create(on_info_tick, 1000, NULL);
    info_tick();
}

/* ---------------------------------------------------------------- Logs, full screen */

#define LOG_TABS 3
#define LOG_TAIL_BYTES 24000       /* the end of a log: enough for a screen of lines, small enough for a Toon 1 */
#define LOG_LINES_MAX 400

typedef struct {
    ui_tabs_t tabs;
    lv_obj_t * box[LOG_TABS];
    lv_obj_t * txt[LOG_TABS];
    lv_obj_t * b_err;
    int only_errors;
    char names[LOG_TABS][24];
    const char * name_ptr[LOG_TABS];
} logs_w_t;
SI_STATIC logs_w_t W_logs;

/* Where a log lives. TOONUI_LOG_FREETOON / _START / _SYSTEM move them (the simulator and the tests write their own). */
static const char * log_path(int i) {
    static const char * const env[LOG_TABS] = { "TOONUI_LOG_FREETOON", "TOONUI_LOG_START", "TOONUI_LOG_SYSTEM" };
    static const char * const dflt[LOG_TABS] = { "/var/volatile/tmp/toonui.log", "/var/volatile/tmp/ui_launcher.log", "/var/log/messages" };
    const char * e = getenv(env[i]);
    return (e && *e) ? e : dflt[i];
}

/* Is `key` (lower case) in these n bytes? Case does not matter. */
static int line_has(const char * s, size_t n, const char * key) {
    size_t kl = strlen(key);
    for (size_t i = 0; i + kl <= n; i++) {
        size_t j = 0;
        while (j < kl && (s[i + j] | 0x20) == key[j]) j++;
        if (j == kl) return 1;
    }
    return 0;
}

/* Does this line talk about a problem? (error, fail, warn, crash, in English and Dutch.) */
static int line_is_problem(const char * s, size_t n) {
    /* Normal lines that have such a word in them: the launcher after a restart on purpose, and the thermostat's "no error". */
    static const char * const normal[] = { "crash counter reset", "<otcommerror>0<", "<errorfound>255<" };
    for (size_t k = 0; k < sizeof normal / sizeof normal[0]; k++) if (line_has(s, n, normal[k])) return 0;
    static const char * const key[] = { "error", "fail", "warn", "crash", "fatal", "fout", "mislukt", "segv", "timeout", "lost", "refused", "unreachable", "verbroken", "denied", "geen antwoord", "niet bereikbaar" };
    for (size_t k = 0; k < sizeof key / sizeof key[0]; k++) if (line_has(s, n, key[k])) return 1;
    return 0;
}

/* The end of the log file as one text: whole lines, at most LOG_LINES_MAX, only the problem lines when asked. */
static void load_log(int i, char * out, size_t cap, int only_problems) {
    out[0] = 0;
    FILE * f = fopen(log_path(i), "r");
    if (!f) { snprintf(out, cap, "%s", tr("(geen log gevonden)", "(no log found)")); return; }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f), from = sz > LOG_TAIL_BYTES ? sz - LOG_TAIL_BYTES : 0;
    fseek(f, from, SEEK_SET);
    static char raw[LOG_TAIL_BYTES + 1];
    size_t r = fread(raw, 1, LOG_TAIL_BYTES, f);
    fclose(f);
    raw[r] = 0;
    char * p = raw;
    if (from > 0) { char * nl = strchr(p, '\n'); p = nl ? nl + 1 : p; }      /* the first line was cut: drop it */
    size_t o = 0;
    int lines = 0;
    while (*p) {
        char * nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        if (len && p[len - 1] == '\r') len--;
        if (len && (!only_problems || line_is_problem(p, len))) {
            if (o + len + 2 >= cap) break;
            memcpy(out + o, p, len);
            o += len;
            out[o++] = '\n';
            lines++;
        }
        if (!nl) break;
        p = nl + 1;
    }
    out[o] = 0;
    if (!lines) { snprintf(out, cap, "%s", only_problems ? tr("(geen fouten in deze log)", "(no errors in this log)") : tr("(de log is leeg)", "(the log is empty)")); return; }
    /* keep the last LOG_LINES_MAX lines */
    int skip = lines - LOG_LINES_MAX;
    if (skip > 0) { char * q = out; while (skip-- > 0 && (q = strchr(q, '\n'))) q++; if (q) memmove(out, q, strlen(q) + 1); }
}

/* Keep the newest lines that fit under LOG_MAX_H design px once wrapped at `w`: a label taller than LVGL's coordinate limit
 * (8191 px) is laid out wrong. The oldest lines go. */
#define LOG_MAX_H 6000
static void log_fit_height(char * buf, const lv_font_t * f, lv_coord_t w) {
    const lv_coord_t lh = lv_font_get_line_height(f) + lv_obj_get_style_text_line_space(lv_scr_act(), 0);
    lv_coord_t h = 0;
    char * end = buf + strlen(buf);
    char * p = end;
    while (p > buf) {
        char * ls = p - 1;                                   /* the start of the line that ends at p */
        if (ls > buf && *ls == '\n') ls--;
        while (ls > buf && ls[-1] != '\n') ls--;
        size_t len = (size_t)(p - ls);
        if (len && ls[len - 1] == '\n') len--;
        lv_coord_t lw = len ? lv_txt_get_width(ls, (uint32_t)len, f, 0, LV_TEXT_FLAG_NONE) : 0;
        int rows = (w > 0 && lw > w) ? (int)((lw + w - 1) / w) + 1 : 1;   /* +1: wrapping at words wastes some */
        if (h + rows * lh > SY(LOG_MAX_H)) { memmove(buf, p, strlen(p) + 1); return; }
        h += rows * lh;
        p = ls;
    }
}

static void logs_reload(void) {
    static char buf[LOG_TAIL_BYTES + 64];
    for (int i = 0; i < LOG_TABS; i++) {
        if (!W_logs.txt[i]) continue;
        load_log(i, buf, sizeof buf, W_logs.only_errors);
        ui_text_known(buf, lv_obj_get_style_text_font(W_logs.txt[i], 0));   /* else drawing the log fills the log with warnings */
        log_fit_height(buf, lv_obj_get_style_text_font(W_logs.txt[i], 0), lv_obj_get_width(W_logs.txt[i]));
        lv_label_set_text(W_logs.txt[i], buf);
        lv_obj_update_layout(W_logs.box[i]);
        lv_obj_scroll_to_y(W_logs.box[i], LV_COORD_MAX, LV_ANIM_OFF);     /* the end of the log: the newest line */
    }
}

static void on_logs_refresh(lv_event_t * e) { (void)e; logs_reload(); }
static void on_logs_end(lv_event_t * e) {
    (void)e;
    lv_obj_t * b = W_logs.box[W_logs.tabs.sel];
    if (b) lv_obj_scroll_to_y(b, LV_COORD_MAX, LV_ANIM_OFF);
}
static void on_logs_errors(lv_event_t * e) {
    (void)e;
    W_logs.only_errors = !W_logs.only_errors;
    if (W_logs.b_err) lv_obj_set_style_bg_color(W_logs.b_err, lv_color_hex(W_logs.only_errors ? THEME_ACCENT_BLUE : UI_FORM_BTN_SEC), 0);
    logs_reload();
}
static void on_logs_clear_yes(lv_event_t * e) {
    (void)e;
    FILE * f = fopen(log_path(W_logs.tabs.sel), "w");     /* in place: the writer holds the file open (append) and goes on at the new end */
    if (f) fclose(f);
    logs_reload();
}
static void on_logs_clear(lv_event_t * e) {
    (void)e;
    char body[200];
    snprintf(body, sizeof body, tr("De log '%s' wordt verwijderd. Dit kan niet ongedaan worden gemaakt. Nieuwe logregels verschijnen daarna weer vanzelf.",
                                  "The log '%s' is deleted. This cannot be undone. New log lines appear again by themselves."), W_logs.name_ptr[W_logs.tabs.sel]);
    ui_form_dialog(cur_modal ? cur_modal : lv_scr_act(), tr("Log verwijderen?", "Delete the log?"), body,
                   tr("Behoud log", "Keep the log"), tr("Verwijder log", "Delete the log"), UI_BAD_BG, on_logs_clear_yes, NULL);
}
static void on_logs_delete(lv_event_t * e) { (void)e; memset(&W_logs, 0, sizeof W_logs); }

static void open_logs(lv_event_t * e) {
    (void)e;
    g_modal_wide = 1;
    lv_obj_t * p = modal_open("Logs", 480);
    const int W = modal_form_w();
    memset(&W_logs, 0, sizeof W_logs);
    lv_obj_add_event_cb(p, on_logs_delete, LV_EVENT_DELETE, NULL);
    modal_set_subtitle(tr("Handig als iets niet werkt", "Handy when something does not work"));
    snprintf(W_logs.names[0], sizeof W_logs.names[0], "FreeToon");
    snprintf(W_logs.names[1], sizeof W_logs.names[1], "%s", tr("Opstarten", "Start-up"));
    snprintf(W_logs.names[2], sizeof W_logs.names[2], "%s", tr("Systeem", "System"));
    for (int i = 0; i < LOG_TABS; i++) W_logs.name_ptr[i] = W_logs.names[i];
    const int top = 70, btn_y = DESIGN_VER - UI_FORM_BTN_H - 14;     /* the buttons as low as they go, without the window scrolling */
    int ph = btn_y - 8 - top - UI_TABS_OVER;
    ui_tabs_create(&W_logs.tabs, p, 4, top, W, ph, W_logs.name_ptr, LOG_TABS);
    for (int i = 0; i < LOG_TABS; i++) {
        lv_obj_t * box = lv_obj_create(W_logs.tabs.page[i]);
        lv_obj_set_size(box, SX(W), SY(ph));
        lv_obj_set_pos(box, 0, 0);
        lv_obj_set_style_bg_color(box, lv_color_hex(THEME_ROW_BG_ALT), 0);
        lv_obj_set_style_border_width(box, 0, 0);
        lv_obj_set_style_radius(box, 12, 0);
        lv_obj_set_style_pad_all(box, SX(10), 0);
        lv_obj_add_flag(box, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_scroll_dir(box, LV_DIR_VER);
        lv_obj_set_scrollbar_mode(box, LV_SCROLLBAR_MODE_AUTO);
        lv_obj_t * t = lv_label_create(box);
        lv_obj_set_style_text_font(t, SF(12), 0);
        lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_HI), 0);
        lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(t, SX(W) - 2 * SX(10) - SX(10));
        lv_label_set_text(t, "");
        W_logs.box[i] = box;
        W_logs.txt[i] = t;
    }
    /* the buttons under the log: the safe ones at the left, the one that deletes at the right */
    ui_form_t f = ui_form_begin(p, 4, btn_y, W);
    ui_form_btn_t bt[4] = {
        { tr("Verwijder log...", "Delete log..."), 190, on_logs_clear, NULL, UI_BAD_BG },
        { tr("Ververs", "Refresh"), 120, on_logs_refresh, NULL, UI_FORM_BTN_SEC },
        { tr("Alleen fouten", "Errors only"), 160, on_logs_errors, NULL, UI_FORM_BTN_SEC },
        { tr("Naar einde", "To the end"), 140, on_logs_end, NULL, UI_FORM_BTN_SEC },
    };
    lv_obj_t * out[4];
    ui_form_buttons_left(&f, bt, 4, out);
    W_logs.b_err = out[2];
    ui_form_end(&f);
    logs_reload();
}

/* ---------------------------------------------------------------- Ontwikkelaar */

#ifdef SIM
#define DV_STATIC
#else
#define DV_STATIC static
#endif
DV_STATIC lv_obj_t * sw_dev[4];       /* cpu, mem, fps, touch */

static void on_dev_toggle(lv_event_t * e) {
    int which = (int)(intptr_t)lv_event_get_user_data(e);
    int on = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    switch (which) {
    case 0: settings.dev_cpu = on; break;
    case 1: settings.dev_mem = on; break;
    case 2: settings.dev_fps = on; break;
    case 3: settings.dev_touch = on; break;
    }
    settings_save();
    devoverlay_apply();
}

DV_STATIC lv_obj_t * sw_dev_on = NULL;    /* the switch in the header */
DV_STATIC lv_obj_t * dev_box = NULL;      /* the options; hidden while the switch is off */
DV_STATIC lv_obj_t * dev_note = NULL;     /* what the window is, shown while the switch is off */

static void dev_show(int on) {
    if (dev_box) { if (on) lv_obj_clear_flag(dev_box, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(dev_box, LV_OBJ_FLAG_HIDDEN); }
    if (dev_note) { if (on) lv_obj_add_flag(dev_note, LV_OBJ_FLAG_HIDDEN); else lv_obj_clear_flag(dev_note, LV_OBJ_FLAG_HIDDEN); }
}

/* The switch of the window: on shows the options; off switches every option off and hides them. */
static void on_dev_enable(lv_event_t * e) {
    int on = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings.dev_enabled = on;
    if (!on) {
        settings.dev_cpu = settings.dev_mem = settings.dev_fps = settings.dev_touch = 0;
        for (int i = 0; i < 4; i++) if (sw_dev[i]) lv_obj_clear_state(sw_dev[i], LV_STATE_CHECKED);
    }
    settings_save();
    devoverlay_apply();
    dev_show(on);
}

static void on_dev_delete(lv_event_t * e) {
    (void)e;
    sw_dev_on = dev_box = dev_note = NULL;
    for (int i = 0; i < 4; i++) sw_dev[i] = NULL;
}

static void open_dev(lv_event_t * e) {
    (void)e;
    g_modal_wide = 1;
    lv_obj_t * p = modal_open(tr("Ontwikkelaar", "Developer"), 480);
    const int W = modal_form_w();
    lv_obj_add_event_cb(p, on_dev_delete, LV_EVENT_DELETE, NULL);
    modal_set_subtitle(tr("Opties voor ontwikkelaars", "Options for developers"));
    sw_dev_on = modal_add_switch_plain(tr("Inschakelen", "Enable"), settings.dev_enabled, on_dev_enable, NULL);

    /* off: one line on what this is */
    dev_note = lv_label_create(p);
    lv_obj_set_style_text_font(dev_note, SF(16), 0);
    lv_obj_set_style_text_color(dev_note, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_label_set_long_mode(dev_note, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(dev_note, SX(W - 8));
    lv_label_set_text(dev_note, tr("Opties om te zien wat de Toon doet: de processor, het geheugen, hoe vloeiend het scherm tekent en "
                                   "waar je het scherm raakt. Zet Inschakelen aan om ze te tonen.",
                                   "Options to see what the Toon does: the processor, the memory, how smoothly the screen draws and "
                                   "where you touch the screen. Switch Enable on to show them."));
    lv_obj_align(dev_note, LV_ALIGN_TOP_LEFT, SX(8), SY(74));

    /* on: the options, in a box of their own so they show and hide together */
    dev_box = lv_obj_create(p);
    lv_obj_remove_style_all(dev_box);
    lv_obj_set_size(dev_box, SX(W + 8), SY(360));
    lv_obj_align(dev_box, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_obj_clear_flag(dev_box, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    ui_form_t f = ui_form_begin(dev_box, 4, 70, W);
    ui_form_cols(&f, 2);
    struct { const char * nl, * en, * snl, * sen; int on; } it[4] = {
        { "CPU-belasting tonen", "Show processor load", "In procenten, elke seconde bijgewerkt.", "In percent, updated every second.", settings.dev_cpu },
        { "Geheugengebruik tonen", "Show memory use", "Werkgeheugen in gebruik.", "Working memory in use.", settings.dev_mem },
        { "Beeldjes per seconde tonen", "Show frames per second", "Alleen bij beweging. Stil scherm: 0.", "Only while something moves. Still screen: 0.", settings.dev_fps },
        { "Aanrakingen tonen", "Show touches", "Een stip waar je het scherm raakt.", "A dot where you touch the screen.", settings.dev_touch },
    };
    for (int i = 0; i < 4; i++)
        sw_dev[i] = ui_form_toggle_sub(&f, 1, tr(it[i].nl, it[i].en), tr(it[i].snl, it[i].sen), it[i].on, on_dev_toggle, (void *)(intptr_t)i);
    ui_form_end(&f);
    dev_show(settings.dev_enabled);
}

#ifdef SIM
/* The sim test (sim.c, `formstest`) reaches the controls of these windows. */
lv_obj_t * settings_info_sim_obj(int which) {
    switch (which) {
    case 0: return W_info.ft;     case 1: return W_info.rt;       case 2: return W_info.toon;   case 3: return W_info.since;
    case 4: return W_info.wifi;   case 5: return W_info.ip;       case 6: return W_info.mac;    case 7: return W_info.tz;
    case 8: return W_info.clock;  case 9: return W_info.disk_free; case 10: return W_info.disk_of; case 11: return W_info.tile_upd_cap;
    case 12: return W_info.tile_upd_badge;
    case 20: return W_logs.txt[0]; case 21: return W_logs.txt[1]; case 22: return W_logs.txt[2]; case 23: return W_logs.b_err;
    case 30: case 31: case 32: case 33: return sw_dev[which - 30];
    case 35: return sw_dev_on;    case 36: return dev_box;        case 37: return dev_note;
    }
    return NULL;
}
void settings_info_sim_click(int which) {      /* 100 Updates, 101 Logs, 102 Ontwikkelaar, 110.. the log buttons, 120 yes of Wissen */
    switch (which) {
    case 100: open_updates(NULL); break;
    case 101: open_logs(NULL); break;
    case 102: open_dev(NULL); break;
    case 110: on_logs_refresh(NULL); break;
    case 111: on_logs_errors(NULL); break;
    case 112: on_logs_end(NULL); break;
    case 113: on_logs_clear(NULL); break;
    case 120: on_logs_clear_yes(NULL); break;
    case 130: ui_tabs_select(&W_logs.tabs, 1); break;
    case 131: ui_tabs_select(&W_logs.tabs, 2); break;
    }
}
void settings_info_sim_toggle(int which) {       /* 0..3 the options, 5 the switch of the window */
    lv_obj_t * o = which == 5 ? sw_dev_on : sw_dev[which];
    if (!o) return;
    if (lv_obj_has_state(o, LV_STATE_CHECKED)) lv_obj_clear_state(o, LV_STATE_CHECKED);
    else lv_obj_add_state(o, LV_STATE_CHECKED);
    lv_event_send(o, LV_EVENT_VALUE_CHANGED, NULL);
}
#endif
