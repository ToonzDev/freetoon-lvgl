/*
 * Instellingen -> Bluetooth-sensoren (blesens.h; ReToon on a Toon 2).
 *
 * The switch turns listening on/off. The list shows what was heard in the
 * last 10 minutes: picked sensors first, then sensors FreeToon can read,
 * then everything else (address, maker, signal, age). "Gebruiken" picks a
 * sensor and asks for its name (the room); a picked sensor can go on a tile
 * (Instellingen -> Tegels, or the tile picker). A picked BTHome sensor with
 * buttons, motion or a window / door contact gets an "Acties" window: an
 * action per press / double / long, motion wakes the screen, an open window
 * pauses the heating.
 *
 * Built per open and deleted by the stack when it leaves (ui_push_owned).
 * Rows are updated in place every 2 s; rebuilt only when the list's order
 * or membership changes (keeping the scroll position).
 */
#include "screens.h"
#include "display.h"
#include "i18n.h"
#include "settings.h"
#include "theme.h"
#include "blesens.h"
#include "ui_page.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_ROWS 40

typedef struct {
    uint8_t    addr[6];
    int        pick, kind;
    lv_obj_t * title, * values, * rssi, * age, * sw;
} row_t;

static lv_obj_t *   g_root;
static lv_obj_t *   g_list;
static lv_obj_t *   g_status;
static lv_obj_t *   g_sw_on;
static lv_timer_t * g_timer;
static row_t        g_rows[MAX_ROWS];
static int          g_nrows;
static char         g_sig[MAX_ROWS * 8 + 8];   /* what the rows were built from */
static blesens_dev_t g_devs[MAX_ROWS];
static lv_obj_t *   g_modal;                   /* rename / buttons window, on lv_layer_top */
static lv_obj_t *   g_rename_ta;
static int          g_modal_pick = -1;

static void rebuild(void);

/* ------------------------------------------------------------ helpers */

static lv_obj_t * label(lv_obj_t * p, const char * txt, int size, uint32_t col) {
    lv_obj_t * l = lv_label_create(p);
    lv_obj_set_style_text_font(l, SF(size), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(col), 0);
    lv_label_set_text(l, txt ? txt : "");
    return l;
}

static lv_obj_t * small_btn(lv_obj_t * p, const char * txt, lv_event_cb_t cb, void * ud) {
    lv_obj_t * b = lv_btn_create(p);
    lv_obj_set_size(b, SX(118), SY(42));
    lv_obj_set_style_bg_color(b, lv_color_hex(THEME_BTN_ACCENT), 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_radius(b, 8, 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    lv_obj_t * l = label(b, txt, 16, THEME_TEXT_HI);
    lv_obj_center(l);
    return b;
}

/* ble_decode.c names a few device kinds in Dutch (it is built without settings/i18n for its own
 * test, so it cannot use tr()); the English names are chosen here, where they are shown. */
static const char * ble_name_ui(const char * nl) {
    static const struct { const char * nl, * en; } M[] = {
        { "BTHome (versleuteld)", "BTHome (encrypted)" },
        { "Xiaomi (versleuteld)", "Xiaomi (encrypted)" },
        { "Corona-melder",        "Exposure notification" },
        { "Omgevingssensor",      "Environmental sensor" },
    };
    if (!nl || settings.language != LANG_EN) return nl;
    for (size_t i = 0; i < sizeof M / sizeof M[0]; i++)
        if (!strcmp(nl, M[i].nl)) return M[i].en;
    return nl;
}

static void dev_title(const blesens_dev_t * d, char * buf, size_t n) {
    blesens_pick_t p;
    char a[18];
    if (d->pick >= 0 && blesens_pick_get(d->pick, &p) && p.name[0]) snprintf(buf, n, "%s", p.name);
    else if (d->adv_name[0]) snprintf(buf, n, "%s", d->adv_name);
    else snprintf(buf, n, "%s", ble_addr_str(d->addr, a));
}

/* ------------------------------------------------------------ modals */

static void modal_close(void) {
    if (g_modal) { lv_obj_del_async(g_modal); g_modal = NULL; }   /* may be inside its own event */
    g_rename_ta = NULL;
    g_modal_pick = -1;
}
static void on_modal_close(lv_event_t * e) {
    if (lv_event_get_target(e) != lv_event_get_current_target(e)) return;   /* not a click inside the card */
    modal_close();
}

static lv_obj_t * modal_card(int w, int h) {
    modal_close();
    g_modal = lv_obj_create(lv_layer_top());
    lv_obj_set_size(g_modal, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_pos(g_modal, 0, 0);
    lv_obj_set_style_bg_color(g_modal, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(g_modal, LV_OPA_70, 0);
    lv_obj_set_style_border_width(g_modal, 0, 0);
    lv_obj_set_style_radius(g_modal, 0, 0);
    lv_obj_clear_flag(g_modal, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_modal, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(g_modal, on_modal_close, LV_EVENT_CLICKED, NULL);
    lv_obj_t * card = lv_obj_create(g_modal);
    lv_obj_set_size(card, SX(w), SY(h));
    lv_obj_set_style_bg_color(card, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_border_width(card, 0, 0);
    lv_obj_set_style_radius(card, 14, 0);
    lv_obj_set_style_pad_all(card, SX(16), 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);
    return card;
}

static void on_rename_save(lv_event_t * e) {
    (void)e;
    if (g_rename_ta && g_modal_pick >= 0) blesens_pick_set_name(g_modal_pick, lv_textarea_get_text(g_rename_ta));
    modal_close();
    g_sig[0] = 0;
    rebuild();
}
static void on_rename_cancel(lv_event_t * e) { (void)e; modal_close(); }
static void on_rename_kb(lv_event_t * e) {
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_READY) on_rename_save(NULL);
    else if (c == LV_EVENT_CANCEL) modal_close();
}

static void open_rename(int pick) {
    blesens_pick_t p;
    if (!blesens_pick_get(pick, &p)) return;
    lv_obj_t * card = modal_card(640, 200);
    lv_obj_align(card, LV_ALIGN_TOP_MID, 0, SY(24));
    g_modal_pick = pick;
    char a[18], t[64];
    snprintf(t, sizeof t, tr("Naam of kamer  (%s)", "Name or room  (%s)"), ble_addr_str(p.addr, a));
    lv_obj_t * tl = label(card, t, 20, THEME_TEXT_HI);
    lv_obj_align(tl, LV_ALIGN_TOP_LEFT, 0, 0);
    g_rename_ta = lv_textarea_create(card);
    lv_textarea_set_one_line(g_rename_ta, true);
    lv_textarea_set_max_length(g_rename_ta, BLESENS_NAME_MAX - 1);
    lv_textarea_set_text(g_rename_ta, p.name);
    lv_obj_set_size(g_rename_ta, SX(608), SY(46));
    lv_obj_align(g_rename_ta, LV_ALIGN_TOP_MID, 0, SY(38));
    lv_obj_set_style_text_font(g_rename_ta, SF(20), 0);
    lv_obj_t * cancel = small_btn(card, tr("Annuleer", "Cancel"), on_rename_cancel, NULL);
    lv_obj_set_style_bg_color(cancel, lv_color_hex(THEME_OFF), 0);
    lv_obj_align(cancel, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_t * save = small_btn(card, tr("Opslaan", "Save"), on_rename_save, NULL);
    lv_obj_set_style_bg_color(save, lv_color_hex(UI_OK_BG), 0);
    lv_obj_align(save, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    lv_obj_t * kb = lv_keyboard_create(g_modal);
    lv_obj_set_size(kb, LV_HOR_RES, (DISP_VER < 600) ? 220 : 260);
    lv_obj_align(kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_keyboard_set_textarea(kb, g_rename_ta);
    lv_obj_add_event_cb(kb, on_rename_kb, LV_EVENT_ALL, NULL);
}

/* ---- the Acties window: buttons, motion, window */
/* minutes a window must be open before the heating pauses; the order of the dropdown */
static const int WINMINS[] = { 2, 5, 10, 15, 30 };
#define N_WINMINS ((int)(sizeof WINMINS / sizeof WINMINS[0]))
static lv_obj_t * g_win_sw, * g_win_dd;

static void on_action_dd(lv_event_t * e) {
    lv_obj_t * dd = lv_event_get_target(e);
    int k = (int)(intptr_t)lv_event_get_user_data(e);
    if (g_modal_pick >= 0)
        blesens_pick_set_action(g_modal_pick, k / BLESENS_BTN_N, k % BLESENS_BTN_N, (int)lv_dropdown_get_selected(dd));
}
static void on_wake_sw(lv_event_t * e) {
    if (g_modal_pick >= 0) blesens_pick_set_wake(g_modal_pick, lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED));
}
static void win_apply(void) {
    if (g_modal_pick < 0 || !g_win_sw || !g_win_dd) return;
    int on = lv_obj_has_state(g_win_sw, LV_STATE_CHECKED);
    int k = (int)lv_dropdown_get_selected(g_win_dd);
    blesens_pick_set_winmin(g_modal_pick, on ? WINMINS[k < N_WINMINS ? k : 1] : 0);
}
static void on_win_change(lv_event_t * e) { (void)e; win_apply(); }

/* what the device can do, from what was heard (the merged values) */
static void dev_caps(int pick, int * nbtn, int * motion, int * window) {
    *nbtn = 0; *motion = 0; *window = 0;
    blesens_dev_t d;
    if (blesens_pick_values(pick, &d)) {
        *nbtn = d.nbtn;
        *motion = (d.v.have & BV_MOTION) != 0;
        *window = (d.v.have & (BV_WINDOW | BV_DOOR | BV_OPENING)) != 0;
    }
    blesens_pick_t p;
    if (blesens_pick_get(pick, &p)) {              /* actions set earlier stay visible */
        for (int b = 0; b < BLE_MAX_BUTTONS; b++)
            for (int w = 0; w < BLESENS_BTN_N; w++)
                if (p.act[b][w] && *nbtn < b + 1) *nbtn = b + 1;
        if (p.wake) *motion = 1;
        if (p.winmin) *window = 1;
    }
}

static lv_obj_t * wrap_label(lv_obj_t * p, const char * t, int size, uint32_t col, int w) {
    lv_obj_t * l = label(p, t, size, col);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(l, SX(w));
    return l;
}

static void open_actions(int pick) {
    blesens_pick_t p;
    if (!blesens_pick_get(pick, &p)) return;
    int nbtn, motion, window;
    dev_caps(pick, &nbtn, &motion, &window);
    lv_obj_t * card = modal_card(900, 560);
    lv_obj_center(card);
    lv_obj_add_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(card, LV_DIR_VER);
    g_modal_pick = pick;
    g_win_sw = g_win_dd = NULL;
    char t[80];
    snprintf(t, sizeof t, tr("Acties van %s", "Actions of %s"), p.name[0] ? p.name : "sensor");
    lv_obj_t * tl = label(card, t, 22, THEME_TEXT_HI);
    lv_obj_align(tl, LV_ALIGN_TOP_LEFT, 0, 0);
    int y = 44;
    if (settings.client_mode) {
        lv_obj_t * n = wrap_label(card, tr("Clientmodus: acties op de thermostaat worden niet uitgevoerd "
                                           "(de master beslist); 'Scherm aan' werkt wel.",
                                           "Client mode: thermostat actions are not carried out (the master "
                                           "decides); 'Wake screen' does work."), 15, THEME_WARN_ORANGE, 860);
        lv_obj_set_pos(n, 0, SY(y));
        y += 48;
    }
    if (nbtn > 0) {
        char opts[256];
        size_t o = 0;
        for (int a = 0; a < BLESENS_ACT_COUNT && o < sizeof opts; a++)
            o += (size_t)snprintf(opts + o, sizeof opts - o, "%s%s", a ? "\n" : "", blesens_action_name(a));
        const char * cols[BLESENS_BTN_N] = { tr("Drukken", "Press"), tr("Dubbel", "Double"), tr("Lang", "Long") };
        for (int w = 0; w < BLESENS_BTN_N; w++) {
            lv_obj_t * h = label(card, cols[w], 16, THEME_TEXT_DIM);
            lv_obj_set_pos(h, SX(130 + w * 240), SY(y));
        }
        y += 28;
        for (int b = 0; b < nbtn && b < BLE_MAX_BUTTONS; b++) {
            char bl[24];
            if (nbtn > 1) snprintf(bl, sizeof bl, tr("Knop %d", "Button %d"), b + 1);
            else snprintf(bl, sizeof bl, "%s", tr("Knop", "Button"));
            lv_obj_t * l = label(card, bl, 18, THEME_TEXT_HI);
            lv_obj_set_pos(l, 0, SY(y + 10));
            for (int w = 0; w < BLESENS_BTN_N; w++) {
                lv_obj_t * dd = lv_dropdown_create(card);
                lv_dropdown_set_options(dd, opts);
                lv_dropdown_set_selected(dd, p.act[b][w]);
                lv_obj_set_width(dd, SX(226));
                lv_obj_set_style_text_font(dd, SF(16), 0);
                lv_obj_set_pos(dd, SX(130 + w * 240), SY(y));
                lv_obj_add_event_cb(dd, on_action_dd, LV_EVENT_VALUE_CHANGED,
                                    (void *)(intptr_t)(b * BLESENS_BTN_N + w));
            }
            y += 56;
        }
        lv_obj_t * n = wrap_label(card, tr("Boost en Programma schakelen aan en uit; een voorkeur werkt als de knop "
                                           "op het startscherm.",
                                           "Boost and Program toggle; a preset works like the button on the home "
                                           "screen."), 14, THEME_TEXT_DIM, 860);
        lv_obj_set_pos(n, 0, SY(y));
        y += 34;
    }
    if (motion) {
        lv_obj_t * sw = lv_switch_create(card);
        lv_obj_set_size(sw, SX(64), SY(32));
        lv_obj_set_pos(sw, 0, SY(y));
        if (p.wake) lv_obj_add_state(sw, LV_STATE_CHECKED);
        lv_obj_add_event_cb(sw, on_wake_sw, LV_EVENT_VALUE_CHANGED, NULL);
        lv_obj_t * l = label(card, tr("Beweging maakt het scherm wakker", "Motion wakes the screen"), 18, THEME_TEXT_HI);
        lv_obj_set_pos(l, SX(80), SY(y + 4));
        y += 50;
    }
    if (window) {
        g_win_sw = lv_switch_create(card);
        lv_obj_set_size(g_win_sw, SX(64), SY(32));
        lv_obj_set_pos(g_win_sw, 0, SY(y));
        if (p.winmin) lv_obj_add_state(g_win_sw, LV_STATE_CHECKED);
        lv_obj_add_event_cb(g_win_sw, on_win_change, LV_EVENT_VALUE_CHANGED, NULL);
        lv_obj_t * l = label(card, tr("Verwarming pauzeren als het raam open staat, na",
                                      "Pause the heating while the window is open, after"), 18, THEME_TEXT_HI);
        lv_obj_set_pos(l, SX(80), SY(y + 4));
        g_win_dd = lv_dropdown_create(card);
        lv_dropdown_set_options(g_win_dd, tr("2 minuten\n5 minuten\n10 minuten\n15 minuten\n30 minuten",
                                             "2 minutes\n5 minutes\n10 minutes\n15 minutes\n30 minutes"));
        int sel = 1;                                   /* default 5 minutes */
        for (int k = 0; k < N_WINMINS; k++) if (p.winmin == WINMINS[k]) sel = k;
        lv_dropdown_set_selected(g_win_dd, (uint16_t)sel);
        lv_obj_set_width(g_win_dd, SX(170));
        lv_obj_set_style_text_font(g_win_dd, SF(16), 0);
        lv_obj_set_pos(g_win_dd, SX(690), SY(y - 4));
        lv_obj_add_event_cb(g_win_dd, on_win_change, LV_EVENT_VALUE_CHANGED, NULL);
        y += 48;
        lv_obj_t * n = wrap_label(card, tr("Staat het raam zo lang open, dan gaat de thermostaat op Weg (vastgehouden). "
                                           "Is het weer dicht, dan loopt het programma weer, of komt de vorige "
                                           "temperatuur terug als het programma uit stond. Je krijgt er een bericht "
                                           "over in de Inbox. Standaard uit.",
                                           "When the window is open that long, the thermostat goes to Away (held). "
                                           "When it closes, the program runs again, or the previous temperature "
                                           "returns if the program was off. A message goes to the Inbox. Off by "
                                           "default."), 14, THEME_TEXT_DIM, 860);
        lv_obj_set_pos(n, 0, SY(y));
        y += 72;
    }
    if (!nbtn && !motion && !window) {
        lv_obj_t * n = wrap_label(card, tr("Nog geen knop, beweging of raam/deur gezien van deze sensor. Druk een "
                                           "keer op de knop en open dit venster opnieuw.",
                                           "No button, motion or window/door seen from this sensor yet. Press "
                                           "the button once and open this window again."), 16, THEME_TEXT_HI, 860);
        lv_obj_set_pos(n, 0, SY(y));
        y += 60;
    }
    lv_obj_t * w = wrap_label(card, tr("Let op: een onversleutelde BTHome-sensor kan door iemand binnen bereik "
                                       "worden nagedaan; koppel er daarom geen actie aan die kwaad kan.",
                                       "Note: an unencrypted BTHome sensor can be imitated by anyone in range; "
                                       "do not give it an action that can do harm."), 14, THEME_TEXT_DIM, 700);
    lv_obj_set_pos(w, 0, SY(y + 6));
    lv_obj_t * ok = small_btn(card, tr("Klaar", "Done"), on_rename_cancel, NULL);
    lv_obj_set_style_bg_color(ok, lv_color_hex(UI_OK_BG), 0);
    lv_obj_set_pos(ok, SX(740), SY(y));
    int h = y + 84;                                  /* as high as its content (scrolls beyond) */
    lv_obj_set_height(card, SY(h < 560 ? h : 560));
    lv_obj_center(card);
}

/* ------------------------------------------------------------ rows */

/* after a switch in a row: the rows are rebuilt (that switch included), so
 * not from inside its own event */
static void after_use_async(void * u) {
    if (!g_root) return;                     /* the screen closed meanwhile */
    int k = (int)(intptr_t)u;
    g_sig[0] = 0;
    rebuild();
    if (k >= 0) open_rename(k);
}

static void on_use(lv_event_t * e) {
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= g_nrows) return;
    int on = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    if (on) {
        const blesens_dev_t * d = &g_devs[i];
        char name[BLESENS_NAME_MAX];
        if (d->adv_name[0]) snprintf(name, sizeof name, "%s", d->adv_name);
        else snprintf(name, sizeof name, "Sensor %d", blesens_pick_count() + 1);
        int k = blesens_pick_add(g_rows[i].addr, name);
        if (k < 0) {
            lv_obj_clear_state(lv_event_get_target(e), LV_STATE_CHECKED);
            lv_label_set_text(g_status, tr("Er kunnen maximaal 8 sensoren gekozen worden.",
                                           "At most 8 sensors can be picked."));
            return;
        }
        lv_async_call(after_use_async, (void *)(intptr_t)k);
    } else {
        int k = blesens_pick_find(g_rows[i].addr);
        if (k >= 0) blesens_pick_remove(k);
        lv_async_call(after_use_async, (void *)(intptr_t)-1);
    }
}
static void on_name(lv_event_t * e) {
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i >= 0 && i < g_nrows && g_rows[i].pick >= 0) open_rename(g_rows[i].pick);
}
static void on_actions(lv_event_t * e) {
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i >= 0 && i < g_nrows && g_rows[i].pick >= 0) open_actions(g_rows[i].pick);
}

static void fill_row(int i) {
    const blesens_dev_t * d = &g_devs[i];
    row_t * r = &g_rows[i];
    char t[64], v[160], a[18], age[16];
    blesens_age_text(d->seen, age, sizeof age);
    if (d->kind != BLE_K_NONE || d->pick >= 0) {
        dev_title(d, t, sizeof t);
        char tt[96];
        snprintf(tt, sizeof tt, "%s   #%06X %s#", t, (unsigned)THEME_TEXT_DIM, ble_name_ui(ble_kind_name(d->kind)));
        lv_label_set_text(r->title, tt);
        blesens_values_text(d, v, sizeof v);
        if (d->kind == BLE_K_BTHOME_ENC) snprintf(v, sizeof v, "%s", tr("versleuteld: niet te lezen zonder sleutel",
                                                                      "encrypted: cannot be read without its key"));
        else if (!d->seen) snprintf(v, sizeof v, "%s", tr("nog niet ontvangen sinds de start", "not received since the start"));
        else if (!v[0]) snprintf(v, sizeof v, "%s", tr("nog geen waarden", "no values yet"));
        if (d->pick >= 0 || d->adv_name[0]) {
            size_t o = strlen(v);
            snprintf(v + o, sizeof v - o, "   (%s)", ble_addr_str(d->addr, a));
        }
        lv_label_set_text(r->values, v);
    } else {
        snprintf(t, sizeof t, "%s   %s%s%s", ble_addr_str(d->addr, a),
                 d->vendor[0] ? ble_name_ui(d->vendor) : tr("onbekend", "unknown"),
                 d->adv_name[0] ? "  |  " : "", d->adv_name);
        lv_label_set_text(r->title, t);
    }
    if (d->seen) lv_label_set_text_fmt(r->rssi, "%d dBm", d->rssi);
    else         lv_label_set_text(r->rssi, "");
    lv_label_set_text(r->age, age);
}

static void build_row(int i) {
    const blesens_dev_t * d = &g_devs[i];
    row_t * r = &g_rows[i];
    memset(r, 0, sizeof *r);
    memcpy(r->addr, d->addr, 6);
    r->pick = d->pick;
    r->kind = d->kind;
    int sensor = d->kind != BLE_K_NONE || d->pick >= 0;
    lv_obj_t * c = lv_obj_create(g_list);
    lv_obj_set_size(c, lv_pct(100), sensor ? SY(78) : SY(40));
    lv_obj_set_style_bg_color(c, lv_color_hex(d->pick >= 0 ? THEME_ROW_BG : THEME_CARD_BG), 0);
    lv_obj_set_style_border_width(c, d->pick >= 0 ? 2 : 0, 0);
    lv_obj_set_style_border_color(c, lv_color_hex(UI_OK_BG), 0);
    lv_obj_set_style_radius(c, 10, 0);
    lv_obj_set_style_pad_all(c, 0, 0);
    lv_obj_clear_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    int x0 = SX(14);
    if (sensor && d->kind != BLE_K_BTHOME_ENC) {
        r->sw = lv_switch_create(c);
        lv_obj_set_size(r->sw, SX(64), SY(32));
        lv_obj_align(r->sw, LV_ALIGN_LEFT_MID, SX(14), 0);
        lv_obj_set_ext_click_area(r->sw, SX(12));
        if (d->pick >= 0) lv_obj_add_state(r->sw, LV_STATE_CHECKED);
        lv_obj_add_event_cb(r->sw, on_use, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)i);
        x0 = SX(96);
    } else if (sensor) {
        x0 = SX(96);
    }
    r->title = label(c, "", sensor ? 20 : 15, sensor ? THEME_TEXT_HI : THEME_TEXT_DIM);
    lv_label_set_recolor(r->title, true);
    lv_label_set_long_mode(r->title, LV_LABEL_LONG_DOT);
    lv_obj_set_width(r->title, SX(sensor ? 560 : 760));
    if (sensor) {
        lv_obj_align(r->title, LV_ALIGN_TOP_LEFT, x0, SY(10));
        r->values = label(c, "", 16, THEME_TEXT_DIM);
        lv_label_set_long_mode(r->values, LV_LABEL_LONG_DOT);
        lv_obj_set_width(r->values, SX(d->pick >= 0 ? 560 : 700));
        lv_obj_align(r->values, LV_ALIGN_TOP_LEFT, x0, SY(44));
    } else {
        lv_obj_align(r->title, LV_ALIGN_LEFT_MID, x0, 0);
    }
    r->rssi = label(c, "", sensor ? 16 : 14, THEME_TEXT_DIM);
    r->age  = label(c, "", sensor ? 16 : 14, THEME_TEXT_DIM);
    if (sensor) {
        lv_obj_align(r->rssi, LV_ALIGN_TOP_RIGHT, SX(-14), SY(12));
        lv_obj_align(r->age, LV_ALIGN_TOP_RIGHT, SX(-14), SY(44));
    } else {
        lv_obj_align(r->rssi, LV_ALIGN_RIGHT_MID, SX(-90), 0);
        lv_obj_align(r->age, LV_ALIGN_RIGHT_MID, SX(-14), 0);
    }
    if (d->pick >= 0) {
        lv_obj_t * bn = small_btn(c, tr("Naam", "Name"), on_name, (void *)(intptr_t)i);
        lv_obj_align(bn, LV_ALIGN_RIGHT_MID, SX(-110), 0);
        blesens_pick_t pk;
        int has_act = 0;
        if (blesens_pick_get(d->pick, &pk)) {
            has_act = pk.wake || pk.winmin;
            for (int b = 0; b < BLE_MAX_BUTTONS; b++)
                for (int w = 0; w < BLESENS_BTN_N; w++) has_act |= pk.act[b][w];
        }
        if (d->kind == BLE_K_BTHOME &&       /* buttons, motion, window/door: an Acties window */
            (d->nbtn || has_act || (d->v.have & (BV_MOTION | BV_WINDOW | BV_DOOR | BV_OPENING)))) {
            lv_obj_t * bb = small_btn(c, tr("Acties", "Actions"), on_actions, (void *)(intptr_t)i);
            lv_obj_align(bb, LV_ALIGN_RIGHT_MID, SX(-236), 0);
        }
    }
    fill_row(i);
}

/* A short text per list (pick, kind and the last 3 address bytes per row):
 * the same text again means the rows can be refilled in place. */
static void signature(const blesens_dev_t * d, int n, char * sig, size_t cap) {
    size_t o = 0;
    for (int i = 0; i < n && o + 10 < cap; i++) {
        sig[o++] = (char)('A' + (d[i].pick + 1));
        sig[o++] = (char)('a' + d[i].kind);
        for (int k = 3; k < 6; k++) { sig[o++] = (char)('0' + (d[i].addr[k] >> 4)); sig[o++] = (char)('0' + (d[i].addr[k] & 15)); }
    }
    sig[o] = 0;
}

static void rebuild(void) {
    if (!g_list) return;
    int n = settings.ble_enabled ? blesens_list(g_devs, MAX_ROWS) : 0;
    char sig[sizeof g_sig];
    signature(g_devs, n, sig, sizeof sig);
    char st[160];
    blesens_status(st, sizeof st);
    lv_label_set_text(g_status, st);
    if (g_sig[0] && !strcmp(sig, g_sig) && n == g_nrows) {
        for (int i = 0; i < n; i++) fill_row(i);
        return;
    }
    snprintf(g_sig, sizeof g_sig, "%s", sig[0] ? sig : "-");
    lv_coord_t sy = lv_obj_get_scroll_y(g_list);
    lv_obj_clean(g_list);
    g_nrows = n;
    int unknown_hdr = 0, sensors = 0;
    for (int i = 0; i < n; i++) {
        if (g_devs[i].kind != BLE_K_NONE) sensors++;
        if (g_devs[i].kind == BLE_K_NONE && g_devs[i].pick < 0 && !unknown_hdr) {
            unknown_hdr = 1;
            lv_obj_t * h = label(g_list, tr("Andere apparaten in de buurt (geen sensor die FreeToon kan lezen)",
                                            "Other devices nearby (not a sensor FreeToon can read)"), 16, THEME_TEXT_DIM);
            lv_obj_set_style_pad_top(h, SY(8), 0);
        }
        build_row(i);
    }
    if (settings.ble_enabled && !sensors) {
        lv_obj_t * h = label(g_list, tr("Nog geen sensor gezien. FreeToon leest BTHome (Shelly BLU, ...), "
                                        "Xiaomi LYWSD03MMC met ATC- of PVVX-firmware, Govee H5075/H5179 en "
                                        "SwitchBot Meter.",
                                        "No sensor seen yet. FreeToon reads BTHome (Shelly BLU, ...), Xiaomi "
                                        "LYWSD03MMC with ATC or PVVX firmware, Govee H5075/H5179 and SwitchBot Meter."),
                             16, THEME_TEXT_HI);
        lv_label_set_long_mode(h, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(h, lv_pct(100));
        lv_obj_move_to_index(h, 0);
    }
    lv_obj_update_layout(g_list);
    lv_obj_scroll_to_y(g_list, sy, LV_ANIM_OFF);
}

/* ------------------------------------------------------------ screen */

static void on_timer(lv_timer_t * t) { (void)t; if (!g_modal) rebuild(); }

static void on_switch(lv_event_t * e) {
    int on = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    blesens_set_enabled(on);
    g_sig[0] = 0;
    rebuild();
}

/* The X: a rename / Acties window sits on lv_layer_top, so it must go first; the page then closes as usual. */
static int on_close_hook(void * u) { (void)u; modal_close(); return 0; }

static void on_delete(lv_event_t * e) {
    (void)e;
    if (g_timer) { lv_timer_del(g_timer); g_timer = NULL; }
    modal_close();
    g_root = g_list = g_status = g_sw_on = NULL;
    g_nrows = 0;
    g_sig[0] = 0;
}

lv_obj_t * screen_ble_create(void) {
    g_sig[0] = 0;
    g_nrows = 0;
    ui_page_t pg = ui_page_create(tr("Bluetooth-sensoren", "Bluetooth sensors"), 0);
    g_root = pg.root;
    ui_page_set_on_close(&pg, on_close_hook, NULL);
    lv_obj_add_event_cb(g_root, on_delete, LV_EVENT_DELETE, NULL);

    /* The Listen switch is a toggle with state, so it stays an own widget on the header row, left
     * of the X (x_w = the X button's width in ui_page.c). */
    int x_w = (DISP_VER < 600) ? 60 : 70;

    g_sw_on = lv_switch_create(g_root);
    lv_obj_set_size(g_sw_on, SX(64), SY(32));
    lv_obj_align(g_sw_on, LV_ALIGN_TOP_RIGHT, SX(-12) - x_w - SX(16), SY(20));
    lv_obj_set_ext_click_area(g_sw_on, SX(20));
    if (settings.ble_enabled) lv_obj_add_state(g_sw_on, LV_STATE_CHECKED);
    lv_obj_add_event_cb(g_sw_on, on_switch, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_t * sl = label(g_root, tr("Luisteren", "Listen"), 18, THEME_TEXT_HI);
    lv_obj_align_to(sl, g_sw_on, LV_ALIGN_OUT_LEFT_MID, SX(-14), 0);

    g_status = label(g_root, "", 16, THEME_TEXT_DIM);
    lv_obj_set_width(g_status, SX(980));
    lv_label_set_long_mode(g_status, LV_LABEL_LONG_DOT);
    lv_obj_align(g_status, LV_ALIGN_TOP_LEFT, SX(24), SY(72));

    lv_obj_t * info = label(g_root, tr("Alleen ontvangen: de Toon koppelt niet en zendt niets naar de sensoren. "
                                       "Kies een sensor met de schakelaar en geef hem een naam; zet hem daarna op "
                                       "een tegel (Instellingen > Tegels). Waarden worden alleen getoond.",
                                       "Receive only: the Toon does not pair or send anything to the sensors. "
                                       "Pick a sensor with its switch and name it; then put it on a tile "
                                       "(Settings > Tiles). Values are only shown."),
                            14, THEME_TEXT_DIM);
    lv_label_set_long_mode(info, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(info, SX(976));
    lv_obj_align(info, LV_ALIGN_TOP_LEFT, SX(24), SY(98));

    g_list = lv_obj_create(g_root);
    lv_obj_set_size(g_list, SX(990), SY(600 - 148 - 8));
    lv_obj_align(g_list, LV_ALIGN_TOP_LEFT, SX(17), SY(148));
    lv_obj_set_style_bg_opa(g_list, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(g_list, 0, 0);
    lv_obj_set_style_pad_all(g_list, 4, 0);
    lv_obj_set_style_pad_row(g_list, SY(8), 0);
    lv_obj_set_flex_flow(g_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(g_list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(g_list, LV_SCROLLBAR_MODE_AUTO);
    rebuild();
    g_timer = lv_timer_create(on_timer, 2000, NULL);
    return g_root;
}

#ifdef SIM
/* sim steps: "ble:rename" opens the name window of the first picked
 * sensor, "ble:actions:<n>" the Acties window of pick n (0-based) */
void screen_ble_sim(const char * what) {
    if (!strncmp(what, "actions:", 8)) { open_actions(atoi(what + 8)); return; }
    for (int i = 0; i < g_nrows; i++) {
        if (g_rows[i].pick < 0) continue;
        if (!strcmp(what, "rename")) { open_rename(g_rows[i].pick); return; }
    }
    fprintf(stderr, "[sim] ble:%s: no picked sensor for it\n", what);
}
#endif
