/*
 * Devices hub ("Apparaten", BACKLOG #53 stage 1) — one screen listing the
 * switchable devices of every enabled backend: Hue lamps, Home Assistant
 * devices, Domoticz switches/dimmers/blinds, Homey devices and manual flows,
 * Z-Wave plugs, HomeWizard Energy Sockets and the efanlamp. Grouped by room:
 * Hue rooms, HA areas and Homey zones are merged by name; devices without a
 * room are grouped under their source. Homey locks are left out on purpose
 * (no one-tap unlock on a wall panel).
 * Each row has a name, a state line with a small source badge, and the
 * control (on/off, open/stop/close, run). The per-backend screens stay
 * reachable through the chips at the top (dimming, groups, scenes, pairing).
 *
 * Opened from home by swipe-right, the devices button next to the envelope,
 * and the Verlichting / Slimme stekker tiles. Built fresh per open
 * (ui_push_owned) so it costs no memory while closed; rows are capped at
 * HUB_MAX_ITEMS for the Toon 1.
 */
#include "screens.h"
#include "display.h"
#include "i18n.h"
#include "settings.h"
#include "theme.h"
#include "ui_page.h"
#include "ui_lazy.h"
#include "hue.h"
#include "homeassistant.h"
#include "domoticz.h"
#include "homey.h"
#include "homewizard.h"
#include "efanlamp.h"
#include "screen_zwave.h"
#include "layout.h"
#include "tile_lights.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include <stdint.h>


enum { SRC_HUE, SRC_HA, SRC_DZ, SRC_HY, SRC_HYFLOW, SRC_ZW, SRC_HWS, SRC_EFAN, SRC_COUNT };
enum { CTL_TOGGLE, CTL_COVER, CTL_RUN };

#define HUB_MAX_ITEMS 160   /* a Homey install alone can bring ~100 switchables */

typedef struct {
    uint8_t    src, ctl;
    int        idx;          /* index in the backend's table when built (HA, Homey: a hint, checked
                              * against key); HWS: socket slot, EFAN: 0 light / 1 fan */
    char       key[64];      /* stable id: Hue light id / HA entity / Domoticz idx / Homey id /
                              * Z-Wave uuid */
    char       name[48];
    char       room[48];     /* "" = no room (grouped under its source) */
    lv_obj_t * lbl_state;
    lv_obj_t * btn;
    lv_obj_t * btn_lbl;
    char       ref[TL_REF_LEN + 4];  /* its place reference on the Apparaten tile (tile_lights.h), "" = none */
    lv_obj_t * pin;          /* "+" or the place number on the tile; NULL without a tile */
    lv_obj_t * pin_lbl;
} hub_item_t;

static lv_obj_t   * scr_root   = NULL;
static lv_obj_t   * list       = NULL;
static lv_obj_t   * empty_hint = NULL;
static lv_timer_t * refresh_timer = NULL;
static hub_item_t   items[HUB_MAX_ITEMS];
static int          item_count = 0;
static unsigned long built_sig = 0;
static int          zw_ticks = 0;

static const char * src_badge(int s) {
    switch (s) {
    case SRC_HUE:  return "Hue";
    case SRC_HA:   return "HA";
    case SRC_DZ:   return "Domoticz";
    case SRC_HY:
    case SRC_HYFLOW: return "Homey";
    case SRC_ZW:   return "Z-Wave";
    case SRC_HWS:  return "HomeWizard";
    default:       return tr("Ventilator", "Fan");
    }
}
static const char * src_group(int s) {
    switch (s) {
    case SRC_HUE:  return "Philips Hue";
    case SRC_HA:   return "Home Assistant";
    case SRC_DZ:   return "Domoticz";
    case SRC_HY:   return "Homey";
    case SRC_HYFLOW: return tr("Homey flows", "Homey flows");
    case SRC_ZW:   return tr("Z-Wave stekkers", "Z-Wave plugs");
    case SRC_HWS:  return tr("HomeWizard stekkers", "HomeWizard sockets");
    default:       return tr("Ventilatorlamp", "Fan lamp");
    }
}

/* ---- which backends are live (same conditions the old routing used) ---- */
static int hue_on(void) { return settings.hue_enabled || hue_state.count > 0; }
static int ha_on(void)  { return settings.enable_ha && ha_device_count > 0; }
static int dz_on(void)  { return settings.enable_domoticz || (settings.client_mode && domoticz_state.count > 0); }
static int efan_on(void){ return settings.efanlamp_host[0] != 0; }
static int homey_on(void) {
    return settings.enable_homey && (homey_state.ndev > 0 || homey_state.nflow > 0);
}

/* Fingerprint of everything that changes the row set or the grouping. When
 * it moves (a backend finished loading, HA areas arrived, a device was added
 * on a sub-screen) the list is rebuilt. */
static unsigned long hub_sig(void) {
    unsigned long h = 5381u;
#define MIX(v) (h = h * 33u + (unsigned long)(v))
    MIX(hue_on() ? hue_state.count : -1);
    MIX(hue_on() ? hue_state.group_count : -1);
    MIX(settings.enable_ha ? ha_device_count : -1);
    MIX(ha_device_area_gen);
    MIX(dz_on() ? domoticz_state.count : -1);
    MIX(homey_on() ? homey_state.ndev : -1);
    MIX(homey_on() ? homey_state.nflow : -1);
    MIX(homey_on() ? homey_state.nzone : -1);
    MIX(zwave_switch_count_cached());
    for (int i = 0; i < HW_SOCKET_MAX; i++) MIX(homewizard_socket_present(i));
    MIX(efan_on());
#undef MIX
    return h;
}

/* ---- resolving an item back to its backend entry ---- */
/* Hue: a locked copy (hue_light_get), not a pointer into hue_state, which
 * the Hue poll thread rewrites while the UI reads it. */
static ha_device_t * find_ha(const hub_item_t * it) {
    if (it->idx >= 0 && it->idx < ha_device_count &&
        strcmp(ha_devices[it->idx].entity_id, it->key) == 0) return &ha_devices[it->idx];
    return NULL;
}
static domoticz_dev_t * find_dz(const hub_item_t * it) {
    int dz_idx = atoi(it->key);
    for (int i = 0; i < domoticz_state.count; i++)
        if (domoticz_state.dev[i].idx == dz_idx) return &domoticz_state.dev[i];
    return NULL;
}
/* Homey: the device in homey_state for this item, NULL if gone. it->idx is a
 * hint (the table is replaced wholesale on each poll). Caller holds
 * homey_lock(). */
static const hy_dev_t * find_hy_id(const char * id, int hint) {
    if (hint >= 0 && hint < homey_state.ndev &&
        strcmp(homey_state.dev[hint].id, id) == 0) return &homey_state.dev[hint];
    for (int i = 0; i < homey_state.ndev; i++)
        if (strcmp(homey_state.dev[i].id, id) == 0) return &homey_state.dev[i];
    return NULL;
}
static const hy_dev_t * find_hy(const hub_item_t * it) { return find_hy_id(it->key, it->idx); }
static int hy_setable(const hy_dev_t * d, const char * cap) {
    const hy_cap_t * c = hy_dev_cap(d, cap);
    return c && c->setable;
}
/* What the hub does with a Homey device: CTL_*, or -1 to leave it out. */
static int hy_ctl(const hy_dev_t * d) {
    if (homey_read_only(d)) return -1;   /* no one-tap unlock/open; state is on the Homey screen */
    if (d->kind == HY_K_COVER &&
        (hy_setable(d, "windowcoverings_state") || hy_setable(d, "windowcoverings_set"))) return CTL_COVER;
    if (hy_setable(d, "onoff")) return CTL_TOGGLE;
    if (hy_setable(d, "play_scene") || hy_setable(d, "button")) return CTL_RUN;
    return -1;
}
/* Cover command: windowcoverings_state up/idle/down, or position 1/0 for
 * covers that only have windowcoverings_set (no stop there). */
static void hy_cover(const char * id, const char * state) {
    homey_lock();
    const hy_dev_t * d = find_hy_id(id, -1);
    int has_state = d && hy_setable(d, "windowcoverings_state");
    homey_unlock();
    if (has_state) homey_cover(id, state);
    else if (!strcmp(state, "up"))   homey_set_num(id, "windowcoverings_set", 1.0);
    else if (!strcmp(state, "down")) homey_set_num(id, "windowcoverings_set", 0.0);
}

/* Z-Wave: returns the switch ordinal (what zwave_toggle_switch takes), -1 if gone. */
static int find_zw(const hub_item_t * it, zwave_dev_t * out) {
    for (int i = 0; zwave_get_switch(i, out); i++)
        if (strcmp(out->uuid, it->key) == 0) return i;
    return -1;
}

/* ---- actions ---- */
static void refresh_rows(void);

static hub_item_t * ev_item(lv_event_t * e) {
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    return (i >= 0 && i < item_count) ? &items[i] : NULL;
}

static void on_toggle(lv_event_t * e) {
    hub_item_t * it = ev_item(e);
    if (!it) return;
    switch (it->src) {
    case SRC_HUE: hue_light_toggle_async(it->key); break;
    case SRC_HA: {
        ha_device_t * D = find_ha(it);
        if (!D) break;
        if (it->ctl == CTL_RUN) ha_device_run_async(D->type, D->entity_id);
        else                    ha_device_toggle_async(D->type, D->entity_id);
        break;
    }
    case SRC_DZ: {
        domoticz_dev_t * d = find_dz(it);
        if (d) domoticz_switch_async(d->idx, "Toggle");
        break;
    }
    case SRC_HY: {
        /* The homey_* setters take the lock themselves: read, unlock, act. */
        if (it->ctl == CTL_RUN) { homey_press(it->key); break; }
        int on = -1;
        homey_lock();
        const hy_dev_t * d = find_hy(it);
        const hy_cap_t * c = d ? hy_dev_cap(d, "onoff") : NULL;
        if (c) on = c->num != 0;
        homey_unlock();
        if (on >= 0 && homey_onoff(it->key, !on) == 0) refresh_rows();   /* optimistic */
        break;
    }
    case SRC_HYFLOW:
        homey_start_flow(it->key);
        break;
    case SRC_ZW: {
        zwave_dev_t zd;
        int n = find_zw(it, &zd);
        if (n >= 0) zwave_toggle_switch(n);
        break;
    }
    case SRC_HWS:
        if (homewizard_socket_present(it->idx))
            homewizard_socket_set_async(it->idx, !hw_sockets[it->idx].on);
        break;
    case SRC_EFAN:
        if (it->idx == 0)
            efanlamp_light_set(!efanlamp.light_on,
                               efanlamp.light_brightness > 0 ? efanlamp.light_brightness : 100);
        else
            efanlamp_fan_toggle();
        break;
    }
}

/* Cover buttons: user_data = item index, the command sits in the button's
 * own user field via a tiny lookup on the label text would be fragile — so
 * three separate callbacks. */
static void cover_cmd(lv_event_t * e, const char * ha_cmd, const char * dz_cmd, const char * hy_cmd) {
    hub_item_t * it = ev_item(e);
    if (!it) return;
    if (it->src == SRC_HA) {
        ha_device_t * D = find_ha(it);
        if (D) ha_device_cover_async(D->entity_id, ha_cmd);
    } else if (it->src == SRC_DZ) {
        domoticz_dev_t * d = find_dz(it);
        if (d) domoticz_switch_async(d->idx, dz_cmd);
    } else if (it->src == SRC_HY) {
        hy_cover(it->key, hy_cmd);
        refresh_rows();
    }
}
static void on_cover_open (lv_event_t * e) { cover_cmd(e, "open",  "Open",  "up");   }
static void on_cover_stop (lv_event_t * e) { cover_cmd(e, "stop",  "Stop",  "idle"); }
static void on_cover_close(lv_event_t * e) { cover_cmd(e, "close", "Close", "down"); }

/* ---- navigation ---- */

#define CHIP_SCHEDULE 1000   /* not a source: the Schakelschema screen */
static void on_chip(lv_event_t * e) {
    switch ((int)(intptr_t)lv_event_get_user_data(e)) {
    case SRC_HUE:  ui_push_owned(screen_hue_create());      break;
    case SRC_HA:   ui_push(screen_lights_create());         break;
    case SRC_DZ:   ui_push(screen_domoticz_create());       break;
    case SRC_HY:   ui_push_owned(screen_homey_create());    break;
    case SRC_ZW:   ui_push(screen_zwave_create());          break;
    case SRC_EFAN: ui_push_owned(screen_efanlamp_create()); break;
    case CHIP_SCHEDULE: ui_push_owned(screen_switch_schedule_create()); break;
    default: break;
    }
}

/* ---- collecting the items ---- */
static hub_item_t * add_item(int src, int ctl, int idx, const char * key,
                             const char * name, const char * room) {
    if (item_count >= HUB_MAX_ITEMS) return NULL;
    hub_item_t * it = &items[item_count++];
    memset(it, 0, sizeof *it);
    it->src = (uint8_t)src;
    it->ctl = (uint8_t)ctl;
    it->idx = idx;
    snprintf(it->key,  sizeof it->key,  "%s", key  ? key  : "");
    snprintf(it->name, sizeof it->name, "%s", name ? name : "");
    snprintf(it->room, sizeof it->room, "%s", room ? room : "");
    /* Its reference as a place on the Apparaten tile. Covers are not on the tile (open / stop / close
     * does not fit a row), nor the fan lamp. */
    const char * k = it->key;
    if (ctl != CTL_COVER)
        switch (src) {
        case SRC_HUE:    snprintf(it->ref, sizeof it->ref, "hu:%s", k); break;
        case SRC_HA:     snprintf(it->ref, sizeof it->ref, "ha:%s", k); break;
        case SRC_DZ:     snprintf(it->ref, sizeof it->ref, "dz:%s", k); break;
        case SRC_HY:     snprintf(it->ref, sizeof it->ref, "hy:%s", k); break;
        case SRC_HYFLOW: snprintf(it->ref, sizeof it->ref, "hf:%s", k); break;
        case SRC_ZW:     snprintf(it->ref, sizeof it->ref, "zw:%s", k); break;
        case SRC_HWS:
            if (idx >= 0 && idx < HW_SOCKET_MAX && settings.hw_socket_host[idx][0])
                snprintf(it->ref, sizeof it->ref, "hs:%s", settings.hw_socket_host[idx]);
            break;
        default: break;
        }
    return it;
}

static void collect_items(void) {
    item_count = 0;
    char buf[64];
    if (hue_on()) {
        static hue_state_t hs;           /* locked copy, ~10 KB: not on the stack */
        hue_snapshot(&hs);
        for (int i = 0; i < hs.count && i < HUE_MAX_LIGHTS; i++) {
            const hue_light_t * L = &hs.lights[i];
            add_item(SRC_HUE, CTL_TOGGLE, i, L->id, L->name, hue_light_room(L->id));
        }
    }
    if (ha_on())
        for (int i = 0; i < ha_device_count; i++) {
            const ha_device_t * D = &ha_devices[i];
            int ctl = D->type == HADEV_COVER ? CTL_COVER
                    : (D->type == HADEV_SCRIPT || D->type == HADEV_SCENE) ? CTL_RUN : CTL_TOGGLE;
            ha_device_get_area(i, buf, sizeof buf);
            add_item(SRC_HA, ctl, i, D->entity_id, D->name, buf);
        }
    if (dz_on())
        for (int i = 0; i < domoticz_state.count; i++) {
            const domoticz_dev_t * d = &domoticz_state.dev[i];
            snprintf(buf, sizeof buf, "%d", d->idx);
            add_item(SRC_DZ, d->kind == DZ_BLIND ? CTL_COVER : CTL_TOGGLE, i, buf, d->name, "");
        }
    if (homey_on()) {
        homey_lock();
        for (int i = 0; i < homey_state.ndev; i++) {
            const hy_dev_t * d = &homey_state.dev[i];
            int ctl = hy_ctl(d);
            if (ctl < 0) continue;
            add_item(SRC_HY, ctl, i, d->id, d->name, homey_zone_name(d->zone));
        }
        for (int i = 0; i < homey_state.nflow; i++)
            add_item(SRC_HYFLOW, CTL_RUN, i, homey_state.flow[i].id, homey_state.flow[i].name, "");
        homey_unlock();
    }
    {
        zwave_dev_t zd;
        for (int i = 0; zwave_get_switch(i, &zd); i++) {
            char nm[64];
            if (!zwave_get_custom_name(zd.uuid, zd.node_id, nm, sizeof nm) || !nm[0])
                snprintf(nm, sizeof nm, "%s", zd.name[0] ? zd.name : "Z-Wave");
            add_item(SRC_ZW, CTL_TOGGLE, i, zd.uuid, nm, "");
        }
    }
    for (int i = 0; i < HW_SOCKET_MAX; i++)
        if (homewizard_socket_present(i))
            add_item(SRC_HWS, CTL_TOGGLE, i, "", homewizard_socket_name(i), "");
    if (efan_on()) {
        add_item(SRC_EFAN, CTL_TOGGLE, 0, "", tr("Lamp", "Light"), "");
        add_item(SRC_EFAN, CTL_TOGGLE, 1, "", tr("Ventilator", "Fan"), "");
    }
}

/* ---- the place button: a device on the Apparaten tile (tile_lights.h) ---- */
static int          s_have_tile = 0;     /* an Apparaten tile is in the layout: rows get a place button */
static lv_obj_t   * s_toast = NULL;      /* "the tile is full" for a few seconds */
static lv_timer_t * s_toast_tmr = NULL;

static void toast_hide(lv_timer_t * t) {
    (void)t;
    if (s_toast) lv_obj_add_flag(s_toast, LV_OBJ_FLAG_HIDDEN);
    s_toast_tmr = NULL;                  /* a one-shot timer deletes itself */
}
static void toast_show(const char * txt) {
    if (!s_toast) return;
    lv_label_set_text(s_toast, txt);
    lv_obj_clear_flag(s_toast, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_toast);
    if (s_toast_tmr) lv_timer_reset(s_toast_tmr);
    else { s_toast_tmr = lv_timer_create(toast_hide, 3500, NULL); lv_timer_set_repeat_count(s_toast_tmr, 1); }
}

/* A tap on "+" puts the device on the tile (the first free place it shows); a tap on its place
 * number takes it off. A full tile is not changed: the user chooses what to remove. */
static void on_pin(lv_event_t * e) {
    hub_item_t * it = ev_item(e);
    if (!it || !it->ref[0]) return;
    int on_tile = tl_slot_of(it->ref) >= 0;
    if (on_tile) tl_pin(it->ref, 0, 0);
    else if (tl_pin(it->ref, 1, 0) < 0)
        toast_show(tr("De Apparaten-tegel is vol: haal er eerst iets af, of maak hem groter in de indeling.",
                      "The Devices tile is full: take something off first, or make it bigger in the layout."));
    refresh_rows();
}

/* ---- widgets ---- */
static lv_obj_t * mk_btn(lv_obj_t * parent, const char * txt, int w, int h,
                         lv_event_cb_t cb, int item) {
    lv_obj_t * b = lv_btn_create(parent);
    lv_obj_set_size(b, w, h);
    lv_obj_set_style_bg_color(b, lv_color_hex(THEME_OFF), 0);
    lv_obj_set_style_radius(b, 8, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_ext_click_area(b, 8);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, (void *)(intptr_t)item);
    lv_obj_t * l = lv_label_create(b);
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(l, SF(14), 0);
    lv_label_set_text(l, txt);
    lv_obj_center(l);
    return b;
}

static void add_header(const char * txt) {
    lv_obj_t * h = lv_label_create(list);
    lv_obj_set_width(h, lv_pct(100));           /* full width: starts a new flex line */
    lv_obj_set_style_text_color(h, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(h, SF(16), 0);
    lv_obj_set_style_pad_top(h, 6, 0);
    lv_label_set_text(h, txt);
}

static void build_row(int i) {
    hub_item_t * it = &items[i];
    lv_obj_t * c = lv_obj_create(list);
    lv_obj_set_size(c, lv_pct(49), SY(64));
    lv_obj_set_style_bg_color(c, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_border_color(c, lv_color_hex(THEME_BORDER), 0);
    lv_obj_set_style_border_width(c, 1, 0);
    lv_obj_set_style_radius(c, 12, 0);
    lv_obj_set_style_pad_all(c, 8, 0);
    lv_obj_clear_flag(c, LV_OBJ_FLAG_SCROLLABLE);

    /* room for the controls on the right: cover = 3 buttons of 58 with 4 px between
     * (see below; it said 3 * 52 after the buttons grew, so long names ran under "Open") */
    int ctl_w = it->ctl == CTL_COVER ? 3 * 58 + 2 * 4 : (it->ctl == CTL_RUN ? 84 : 64);
    int has_pin = s_have_tile && it->ref[0];
    if (has_pin) ctl_w += 44 + 6;                /* the place button left of the control */

    lv_obj_t * nm = lv_label_create(c);
    lv_obj_set_width(nm, lv_pct(100));
    /* One line, cut with "...": DOT only cuts when the height is fixed. With the default
     * content height a long name wrapped to a second line, over the state line under it. */
    lv_obj_set_height(nm, lv_font_get_line_height(SF(18)));
    lv_label_set_long_mode(nm, LV_LABEL_LONG_DOT);
    lv_obj_set_style_pad_right(nm, ctl_w + 4, 0);
    lv_obj_set_style_text_color(nm, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(nm, SF(18), 0);
    lv_label_set_text(nm, it->name);
    lv_obj_align(nm, LV_ALIGN_TOP_LEFT, 0, -2);

    it->lbl_state = lv_label_create(c);
    lv_obj_set_style_text_color(it->lbl_state, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(it->lbl_state, SF(14), 0);
    lv_label_set_text(it->lbl_state, src_badge(it->src));
    lv_obj_align(it->lbl_state, LV_ALIGN_BOTTOM_LEFT, 0, 2);

    if (it->ctl == CTL_COVER) {
        lv_obj_t * b;
        /* 58 wide: "Open" in the 14 px font on Toon 1 needs the room */
        b = mk_btn(c, tr("Dicht", "Close"), 58, 36, on_cover_close, i);
        lv_obj_align(b, LV_ALIGN_RIGHT_MID, 0, 0);
        b = mk_btn(c, "Stop", 58, 36, on_cover_stop, i);
        lv_obj_align(b, LV_ALIGN_RIGHT_MID, -62, 0);
        b = mk_btn(c, "Open", 58, 36, on_cover_open, i);
        lv_obj_align(b, LV_ALIGN_RIGHT_MID, -124, 0);
    } else if (it->ctl == CTL_RUN) {
        int scene = it->src == SRC_HA && find_ha(it) && find_ha(it)->type == HADEV_SCENE;
        it->btn = mk_btn(c, scene ? tr("Activeer", "Activate") : tr("Start", "Run"), 84, 38, on_toggle, i);
        lv_obj_set_style_bg_color(it->btn, lv_color_hex(0x2e5e8a), 0);
        lv_obj_set_style_text_color(lv_obj_get_child(it->btn, 0), lv_color_hex(0xffffff), 0);
        lv_obj_align(it->btn, LV_ALIGN_RIGHT_MID, 0, 0);
        it->btn = NULL;                         /* stateless: refresh leaves it alone */
    } else {
        it->btn = mk_btn(c, "--", 64, 38, on_toggle, i);
        it->btn_lbl = lv_obj_get_child(it->btn, 0);
        lv_obj_align(it->btn, LV_ALIGN_RIGHT_MID, 0, 0);
    }
    it->pin = it->pin_lbl = NULL;
    if (has_pin) {                               /* "+" or its place number on the Apparaten tile */
        int cw = it->ctl == CTL_RUN ? 84 : 64;
        it->pin = mk_btn(c, LV_SYMBOL_PLUS, 44, 38, on_pin, i);
        it->pin_lbl = lv_obj_get_child(it->pin, 0);
        lv_obj_align(it->pin, LV_ALIGN_RIGHT_MID, -(cw + 6), 0);
        for (uint32_t k = 0; k < lv_obj_get_child_cnt(c); k++)   /* margins: half the 6 px gap, never the neighbour */
            if (lv_obj_check_type(lv_obj_get_child(c, (int32_t)k), &lv_btn_class))
                lv_obj_set_ext_click_area(lv_obj_get_child(c, (int32_t)k), 3);
    }
}

static int cmp_room(const void * a, const void * b) {
    return strcasecmp(*(const char * const *)a, *(const char * const *)b);
}

static void build_chips(void) {
    static const int order[] = { SRC_HUE, SRC_HA, SRC_DZ, SRC_HY, SRC_ZW, SRC_EFAN };
    int live[] = { hue_on(), settings.enable_ha, dz_on(), settings.enable_homey,
                   zwave_switch_count_cached() > 0, efan_on() };
    enum { NCHIP = sizeof order / sizeof order[0] };
    int any = 0;
    for (int k = 0; k < NCHIP; k++) any |= live[k];
    if (!any) return;
    lv_obj_t * row = lv_obj_create(list);
    lv_obj_set_size(row, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(row, 0, 0);
    lv_obj_set_style_border_width(row, 0, 0);
    lv_obj_set_style_pad_all(row, 0, 0);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_column(row, 8, 0);
    lv_obj_set_style_pad_row(row, 8, 0);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    for (int k = 0; k < NCHIP; k++) {
        if (!live[k]) continue;
        lv_obj_t * b = lv_btn_create(row);
        lv_obj_set_height(b, SY(40));
        lv_obj_set_width(b, LV_SIZE_CONTENT);
        lv_obj_set_style_pad_hor(b, 14, 0);
        lv_obj_set_style_bg_color(b, lv_color_hex(THEME_BTN_ACCENT), 0);
        lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_shadow_width(b, 0, 0);
        lv_obj_add_event_cb(b, on_chip, LV_EVENT_CLICKED, (void *)(intptr_t)order[k]);
        lv_obj_t * l = lv_label_create(b);
        lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
        lv_obj_set_style_text_font(l, SF(16), 0);
        lv_label_set_text_fmt(l, LV_SYMBOL_SETTINGS "  %s", src_group(order[k]));
        lv_obj_center(l);
    }
    /* Schakelschema: plugs and lights on / off at set times */
    lv_obj_t * b = lv_btn_create(row);
    lv_obj_set_height(b, SY(40));
    lv_obj_set_width(b, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_hor(b, 14, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x7a5c1e), 0);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_add_event_cb(b, on_chip, LV_EVENT_CLICKED, (void *)(intptr_t)CHIP_SCHEDULE);
    lv_obj_t * l = lv_label_create(b);
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(l, SF(16), 0);
    lv_label_set_text_fmt(l, LV_SYMBOL_LIST "  %s", tr("Schakelschema", "Switch schedule"));
    lv_obj_center(l);
}

static void refresh_rows(void);

static void rebuild(void) {
    if (!list) return;
    lv_obj_clean(list);
    built_sig = hub_sig();
    {   /* an Apparaten tile in the layout (any page): rows get a place button */
        const layout_tile_t * lt = layout_find(LT_LIGHTS);
        s_have_tile = lt && lt->visible;
    }
    collect_items();
    build_chips();

    if (empty_hint) {
        if (item_count) lv_obj_add_flag(empty_hint, LV_OBJ_FLAG_HIDDEN);
        else            lv_obj_clear_flag(empty_hint, LV_OBJ_FLAG_HIDDEN);
    }

    /* Rooms: distinct names (case-insensitive), alphabetical. */
    const char * rooms[HUB_MAX_ITEMS];
    int nrooms = 0;
    for (int i = 0; i < item_count; i++) {
        if (!items[i].room[0]) continue;
        int dup = 0;
        for (int r = 0; r < nrooms && !dup; r++) dup = !strcasecmp(rooms[r], items[i].room);
        if (!dup) rooms[nrooms++] = items[i].room;
    }
    qsort(rooms, (size_t)nrooms, sizeof rooms[0], cmp_room);
    for (int r = 0; r < nrooms; r++) {
        add_header(rooms[r]);
        for (int i = 0; i < item_count; i++)
            if (items[i].room[0] && !strcasecmp(items[i].room, rooms[r])) build_row(i);
    }
    /* No room: per source. */
    for (int s = 0; s < SRC_COUNT; s++) {
        int any = 0;
        for (int i = 0; i < item_count; i++) {
            if (items[i].room[0] || items[i].src != s) continue;
            if (!any) {
                add_header(nrooms ? (s == SRC_HUE || s == SRC_HA
                                     ? (s == SRC_HUE ? tr("Hue - zonder ruimte", "Hue - no room")
                                                     : tr("Home Assistant - zonder ruimte", "Home Assistant - no area"))
                                     : src_group(s))
                                  : src_group(s));
                any = 1;
            }
            build_row(i);
        }
    }
    refresh_rows();
}

/* ---- live state ---- */
typedef struct { char txt[48]; int state; } row_state_t;   /* state: 1 on, 0 off, -1 offline/unknown */

/* HA cover state (HA's English key) in the UI language, as the Domoticz and
 * Homey covers below; an unknown state is shown as HA sends it. */
static const char * ha_cover_state_text(const char * st) {
    if (!strcmp(st, "closed"))  return tr("dicht", "closed");
    if (!strcmp(st, "opening")) return tr("gaat open", "opening");
    if (!strcmp(st, "closing")) return tr("gaat dicht", "closing");
    if (!strcmp(st, "stopped")) return tr("gestopt", "stopped");
    return st;     /* "open" is the same in both */
}

static void item_state(const hub_item_t * it, row_state_t * o) {
    const char * badge = src_badge(it->src);
    o->state = -1;
    snprintf(o->txt, sizeof o->txt, "%s - --", badge);
    switch (it->src) {
    case SRC_HUE: {
        hue_light_t L;
        if (hue_light_get(it->key, &L) < 0) break;
        if (!L.reachable) { snprintf(o->txt, sizeof o->txt, "%s - %s", badge, tr("onbereikbaar", "unreachable")); break; }
        o->state = L.on ? 1 : 0;
        if (L.on && L.is_dimmable) snprintf(o->txt, sizeof o->txt, "%s - %s %d%%", badge, tr("aan", "on"), L.bri_pct);
        else snprintf(o->txt, sizeof o->txt, "%s - %s", badge, L.on ? tr("aan", "on") : tr("uit", "off"));
        break;
    }
    case SRC_HA: {
        const ha_device_t * D = find_ha(it);
        if (!D) break;
        if (it->ctl == CTL_RUN) {
            snprintf(o->txt, sizeof o->txt, "%s - %s", badge,
                     D->type == HADEV_SCENE ? tr("scene", "scene") : "script");
            o->state = 0;
            break;
        }
        if (!D->available) { snprintf(o->txt, sizeof o->txt, "%s - offline", badge); break; }
        if (it->ctl == CTL_COVER) {
            char st[16];
            ha_device_get_state(it->idx, st, sizeof st);
            const char * stt = ha_cover_state_text(st);
            if (D->position >= 0) snprintf(o->txt, sizeof o->txt, "%s - %s %d%%", badge, stt, D->position);
            else snprintf(o->txt, sizeof o->txt, "%s - %s", badge, stt[0] ? stt : "--");
            o->state = 0;
            break;
        }
        o->state = D->on ? 1 : 0;
        if (D->on && D->type == HADEV_LIGHT && D->brightness > 0)
            snprintf(o->txt, sizeof o->txt, "%s - %s %d%%", badge, tr("aan", "on"), D->brightness * 100 / 255);
        else snprintf(o->txt, sizeof o->txt, "%s - %s", badge, D->on ? tr("aan", "on") : tr("uit", "off"));
        break;
    }
    case SRC_DZ: {
        const domoticz_dev_t * d = find_dz(it);
        if (!d) break;
        if (d->kind == DZ_BLIND) {
            o->state = 0;
            if (d->level >= 0) snprintf(o->txt, sizeof o->txt, "%s - %s %d%%", badge, d->on ? "open" : tr("dicht", "closed"), d->level);
            else snprintf(o->txt, sizeof o->txt, "%s - %s", badge, d->on ? "open" : tr("dicht", "closed"));
            break;
        }
        o->state = d->on ? 1 : 0;
        if (d->on && d->kind == DZ_DIMMER && d->level > 0)
            snprintf(o->txt, sizeof o->txt, "%s - %s %d%%", badge, tr("aan", "on"), d->level);
        else snprintf(o->txt, sizeof o->txt, "%s - %s", badge, d->on ? tr("aan", "on") : tr("uit", "off"));
        break;
    }
    case SRC_HY: {
        homey_lock();
        const hy_dev_t * d = find_hy(it);
        if (!d) { homey_unlock(); break; }
        if (!d->available) {
            snprintf(o->txt, sizeof o->txt, "%s - offline", badge);
        } else if (it->ctl == CTL_RUN) {
            snprintf(o->txt, sizeof o->txt, "%s - %s", badge,
                     hy_dev_cap(d, "play_scene") ? tr("scene", "scene") : tr("knop", "button"));
            o->state = 0;
        } else if (it->ctl == CTL_COVER) {
            const hy_cap_t * s = hy_dev_cap(d, "windowcoverings_state");
            const hy_cap_t * p = hy_dev_cap(d, "windowcoverings_set");
            const char * st = "";
            if (s && s->type == HY_V_STR)
                st = !strcmp(s->str, "up") ? "open" : !strcmp(s->str, "down") ? tr("dicht", "closed")
                   : !strcmp(s->str, "idle") ? tr("gestopt", "stopped") : "";
            if (p && p->type == HY_V_NUM)
                snprintf(o->txt, sizeof o->txt, "%s - %s%s%d%%", badge, st, st[0] ? " " : "",
                         (int)(p->num * 100 + 0.5));
            else
                snprintf(o->txt, sizeof o->txt, "%s - %s", badge, st[0] ? st : "--");
            o->state = 0;
        } else {
            const hy_cap_t * on  = hy_dev_cap(d, "onoff");
            const hy_cap_t * dim = hy_dev_cap(d, "dim");
            const hy_cap_t * pw  = hy_dev_cap(d, "measure_power");
            o->state = (on && on->num != 0) ? 1 : 0;
            if (o->state && dim && dim->type == HY_V_NUM)
                snprintf(o->txt, sizeof o->txt, "%s - %s %d%%", badge, tr("aan", "on"), (int)(dim->num * 100 + 0.5));
            else if (o->state && pw && pw->type == HY_V_NUM && pw->num > 0.5)
                snprintf(o->txt, sizeof o->txt, "%s - %s %.0f W", badge, tr("aan", "on"), pw->num);
            else
                snprintf(o->txt, sizeof o->txt, "%s - %s", badge, o->state ? tr("aan", "on") : tr("uit", "off"));
        }
        homey_unlock();
        break;
    }
    case SRC_HYFLOW:
        snprintf(o->txt, sizeof o->txt, "%s - flow", badge);
        o->state = 0;
        break;
    case SRC_ZW: {
        zwave_dev_t zd;
        if (find_zw(it, &zd) < 0 || zd.state < 0) break;
        o->state = zd.state ? 1 : 0;
        if (zd.state && zd.power_w > 0.5f) snprintf(o->txt, sizeof o->txt, "%s - %s %.0f W", badge, tr("aan", "on"), zd.power_w);
        else snprintf(o->txt, sizeof o->txt, "%s - %s", badge, zd.state ? tr("aan", "on") : tr("uit", "off"));
        break;
    }
    case SRC_HWS: {
        const hw_socket_t * S = &hw_sockets[it->idx];
        if (!settings.client_mode && !S->connected) {
            snprintf(o->txt, sizeof o->txt, "%s - %s", badge, S->polled ? "offline" : "--");
            break;
        }
        o->state = S->on ? 1 : 0;
        if (S->on) snprintf(o->txt, sizeof o->txt, "%s - %s %.0f W", badge, tr("aan", "on"), S->power_w);
        else snprintf(o->txt, sizeof o->txt, "%s - %s", badge, tr("uit", "off"));
        break;
    }
    case SRC_EFAN:
        if (!efanlamp.connected) { snprintf(o->txt, sizeof o->txt, "%s - offline", badge); break; }
        if (it->idx == 0) {
            o->state = efanlamp.light_on ? 1 : 0;
            if (efanlamp.light_on) snprintf(o->txt, sizeof o->txt, "%s - %s %d%%", badge, tr("aan", "on"), efanlamp.light_brightness);
            else snprintf(o->txt, sizeof o->txt, "%s - %s", badge, tr("uit", "off"));
        } else {
            o->state = efanlamp.fan_on ? 1 : 0;
            if (efanlamp.fan_on) snprintf(o->txt, sizeof o->txt, "%s - %s %d", badge, tr("stand", "speed"), efanlamp.fan_speed);
            else snprintf(o->txt, sizeof o->txt, "%s - %s", badge, tr("uit", "off"));
        }
        break;
    }
}

static void refresh_rows(void) {
    /* what the tile's places hold, once per refresh (tl_slot_of per row would resolve all eight
     * places for each of up to HUB_MAX_ITEMS rows) */
    char places[TL_SLOTS][TL_REF_LEN + 4];
    int nplaces = 0;
    if (s_have_tile)
        for (int k = 0; k < TL_SLOTS; k++, nplaces++) {
            tl_src_t s = tl_resolve(k);
            tl_ref(&s, places[k], sizeof places[k]);
        }
    for (int i = 0; i < item_count; i++) {
        hub_item_t * it = &items[i];
        if (it->pin) {
            int at = -1;
            for (int k = 0; k < nplaces && at < 0; k++) if (!strcmp(places[k], it->ref)) at = k;
            char t[12];
            snprintf(t, sizeof t, "%d", at + 1);   /* at < TL_SLOTS */
            ui_label_set_text(it->pin_lbl, at >= 0 ? t : LV_SYMBOL_PLUS);
            ui_obj_set_style_bg_color(it->pin, lv_color_hex(at >= 0 ? UI_TILE_LIGHTS : THEME_OFF), 0);
            ui_obj_set_style_text_color(it->pin_lbl, lv_color_hex(at >= 0 ? 0x101820 : THEME_TEXT_HI), 0);
        }
        if (!it->lbl_state) continue;
        row_state_t st;
        item_state(it, &st);
        ui_label_set_text(it->lbl_state, st.txt);
        ui_obj_set_style_text_color(it->lbl_state,
            lv_color_hex(st.state == 1 ? THEME_ACCENT_BLUE : st.state == 0 ? THEME_TEXT_DIM : UI_OFFLINE), 0);
        if (!it->btn) continue;
        const char * bl = st.state == 1 ? tr("Aan", "On") : st.state == 0 ? tr("Uit", "Off") : "--";
        ui_label_set_text(it->btn_lbl, bl);
        ui_obj_set_style_bg_color(it->btn, lv_color_hex(st.state == 1 ? THEME_ACCENT_BLUE : THEME_OFF), 0);
        ui_obj_set_style_text_color(it->btn_lbl,
            lv_color_hex(st.state == 1 ? 0xffffff : THEME_TEXT_HI), 0);
    }
}

static void refresh_cb(lv_timer_t * t) {
    (void)t;
    if (!scr_root || lv_scr_act() != scr_root) return;
    if (++zw_ticks >= 4) { zw_ticks = 0; zwave_poll(); }   /* Z-Wave state is pulled, not pushed: every 4 s */
    if (hub_sig() != built_sig) rebuild();
    else refresh_rows();
}

static void on_scr_event(lv_event_t * e) {
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_SCREEN_LOADED) {
        /* Back from a backend screen: devices may have been added/renamed. */
        rebuild();
        if (refresh_timer) lv_timer_resume(refresh_timer);
    } else if (c == LV_EVENT_SCREEN_UNLOADED) {
        if (refresh_timer) lv_timer_pause(refresh_timer);
    } else if (c == LV_EVENT_DELETE) {
        if (refresh_timer) { lv_timer_del(refresh_timer); refresh_timer = NULL; }
        if (s_toast_tmr) { lv_timer_del(s_toast_tmr); s_toast_tmr = NULL; }
        scr_root = list = empty_hint = s_toast = NULL;
        item_count = 0;
    }
}

lv_obj_t * screen_devices_create(void) {
    ui_page_t pg = ui_page_create(tr("Apparaten", "Devices"), 0);
    scr_root = pg.root;
    lv_obj_add_event_cb(scr_root, on_scr_event, LV_EVENT_SCREEN_LOADED,   NULL);
    lv_obj_add_event_cb(scr_root, on_scr_event, LV_EVENT_SCREEN_UNLOADED, NULL);
    lv_obj_add_event_cb(scr_root, on_scr_event, LV_EVENT_DELETE,          NULL);
    item_count = 0;

    /* With an Apparaten tile on the home screen: how to put devices on it (the + in each row,
     * or a long press on the tile: screen_tile_lights.c). */
    const layout_tile_t * lt = layout_find(LT_LIGHTS);
    if (lt && lt->visible) {
        lv_obj_t * tip = lv_label_create(scr_root);
        lv_obj_set_style_text_color(tip, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_obj_set_style_text_font(tip, SF(16), 0);
        lv_label_set_long_mode(tip, LV_LABEL_LONG_DOT);
        lv_obj_update_layout(pg.title);
        /* one line between the title and the close button (~100 px + margin) */
        lv_obj_set_width(tip, DISP_HOR - 24 - lv_obj_get_width(pg.title) - 16 - SX(110));
        lv_obj_set_height(tip, lv_font_get_line_height(SF(16)));
        lv_label_set_text(tip, tr("Tik op + om een apparaat op de Apparaten-tegel te zetten.",
                                  "Tap + to put a device on the Devices tile."));
        lv_obj_align_to(tip, pg.title, LV_ALIGN_OUT_RIGHT_BOTTOM, 16, -4);
    }

    list = lv_obj_create(scr_root);
    lv_obj_set_size(list, DISP_HOR - 24, DISP_VER - SY(78));
    lv_obj_align(list, LV_ALIGN_TOP_MID, 0, SY(70));
    lv_obj_set_style_bg_opa(list, 0, 0);
    lv_obj_set_style_border_width(list, 0, 0);
    lv_obj_set_style_pad_all(list, 4, 0);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(list, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(list, 8, 0);
    lv_obj_set_style_pad_column(list, 8, 0);

    empty_hint = lv_label_create(scr_root);
    lv_obj_set_style_text_color(empty_hint, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(empty_hint, SF(22), 0);
    lv_obj_set_width(empty_hint, DISP_HOR - 120);
    lv_label_set_long_mode(empty_hint, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(empty_hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(empty_hint,
        tr("Nog geen apparaten.\nKoppel Philips Hue, Home Assistant, Domoticz, Homey,\nZ-Wave stekkers of HomeWizard stekkers via Instellingen.",
           "No devices yet.\nConnect Philips Hue, Home Assistant, Domoticz, Homey,\nZ-Wave plugs or HomeWizard sockets in Settings."));
    lv_obj_align(empty_hint, LV_ALIGN_CENTER, 0, SY(30));
    lv_obj_add_flag(empty_hint, LV_OBJ_FLAG_HIDDEN);

    /* "the tile is full", over the bottom of the list for a few seconds */
    s_toast = lv_label_create(scr_root);
    lv_obj_set_width(s_toast, DISP_HOR - SX(80));
    lv_label_set_long_mode(s_toast, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(s_toast, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(s_toast, SF(16), 0);
    lv_obj_set_style_text_color(s_toast, lv_color_hex(0xffffff), 0);
    lv_obj_set_style_bg_color(s_toast, lv_color_hex(0x8a5a1e), 0);
    lv_obj_set_style_bg_opa(s_toast, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_toast, 10, 0);
    lv_obj_set_style_pad_all(s_toast, 10, 0);
    lv_label_set_text(s_toast, "");
    lv_obj_align(s_toast, LV_ALIGN_BOTTOM_MID, 0, -SY(12));
    lv_obj_add_flag(s_toast, LV_OBJ_FLAG_HIDDEN);

    refresh_timer = lv_timer_create(refresh_cb, 1000, NULL);
    rebuild();
    return scr_root;
}

/* Home shows its devices button only when there is something to control.
 * Cheap (no polling): called from the home refresh tick. */
int devices_hub_available(void) {
    if (hue_on() || settings.enable_ha || dz_on() || efan_on() || homey_on()) return 1;
    if (zwave_switch_count_cached() > 0) return 1;
    return homewizard_socket_count() > 0;
}
