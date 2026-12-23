/*
 * settings_calendar.c - Settings window "Agenda": two tabs (Agenda, Meldingen), a header switch for the whole
 * function and "Open agenda" at the bottom right. Built on ui_form (STYLEGUIDE section 9, "Agenda").
 *
 * Tab Agenda: a list with one row per calendar (the Home Assistant one first, then the iCal links), each with
 * a colour bar, "Aanpassen" and a bin. "Agenda toevoegen" opens its own window (a link, a name, a colour, or
 * a calendar from Home Assistant, or the links of the ToonStore Agenda app). "Aanpassen" opens a window with
 * name, link and colour and "Verwijderen" / "Toepassen". The bin asks first. Tab Meldingen: the notification
 * a little before an appointment.
 *
 * Nothing in the tab Agenda needs a Save button: every window applies with its own "Toevoegen" / "Toepassen".
 * A calendar's colour lives in settings.calendar_feed_style (calendar.c): a palette colour, Automatisch or
 * Geen ("000000": no bar). Choosing a palette colour (not Automatisch or Geen) switches settings.calendar_colors on, so the bars show with two
 * or more calendars.
 */
#include "screens.h"
#include "strutil.h"
#include "settings.h"
#include "display.h"
#include "theme.h"
#include "i18n.h"
#include "calendar.h"
#include "ui_form.h"
#include "ui_style.h"
#include "ui_page.h"
#include "ui_lazy.h"
#include "settings_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <unistd.h>

#define TOONSTORE_CAL "/mnt/data/tsc/calendar.userSettings.json"   /* the ToonStore Agenda app's settings */

#ifdef SIM
#define SC_STATIC          /* the sim test reaches these through settings_calendar_sim_obj() */
#else
#define SC_STATIC static
#endif

/* ---- the Agenda window ---- */
static lv_obj_t * sw_cal = NULL;           /* the header switch */
static ui_tabs_t  g_cal_tabs;
SC_STATIC lv_obj_t * cal_list = NULL;      /* the list of calendars */
SC_STATIC lv_obj_t * cal_lead = NULL;      /* "Hoe lang van tevoren" */
SC_STATIC lv_obj_t * cal_sw_notify = NULL;
static lv_obj_t * cal_prev_box = NULL, * cal_prev_cap = NULL, * cal_prev_lbl = NULL;

/* ---- the Add and Edit windows ---- */
SC_STATIC lv_obj_t * ad_name = NULL, * ad_url = NULL, * ad_colors = NULL, * ad_msg = NULL, * ad_pick = NULL;
SC_STATIC lv_obj_t * ad_btn_ha = NULL, * ad_btn_app = NULL;
SC_STATIC lv_obj_t * ed_name = NULL, * ed_url = NULL, * ed_ha = NULL, * ed_colors = NULL, * ed_msg = NULL;
static int ed_feed = 0;
static char ed_start[3][320];               /* name, link / HA entity as the Edit window opened them */
static int  ed_start_color;
SC_STATIC lv_obj_t * ask_dlg = NULL;        /* "Stoppen met toevoegen?" / "... aanpassen?" while it is up */
static lv_obj_t * g_cal_page0 = NULL;       /* the Agenda tab, built again when the list grows or shrinks */
static int g_cal_w = 0, g_cal_rows = 0;
#define CAL_LIST_MIN_ROWS 3

static const int k_lead_vals[5] = { 5, 10, 15, 30, 60 };

static void nullify_on_delete(lv_event_t * e) {
    lv_obj_t ** slot = (lv_obj_t **)lv_event_get_user_data(e);
    if (slot) *slot = NULL;
}
static void forget_on_delete(lv_obj_t * o, lv_obj_t ** slot) {
    if (o) lv_obj_add_event_cb(o, nullify_on_delete, LV_EVENT_DELETE, slot);
}

/* ---- the calendars ---- */

/* The host of an iCal link ("calendar.google.com"), for a calendar that has no name. */
static void host_of(const char * url, char * out, size_t n) {
    const char * h = url;
    if (!strncmp(h, "https://", 8)) h += 8;
    else if (!strncmp(h, "http://", 7)) h += 7;
    else if (!strncmp(h, "webcal://", 9)) h += 9;
    size_t j = 0;
    while (h[j] && h[j] != '/' && h[j] != '?' && j + 1 < n) { out[j] = h[j]; j++; }
    out[j] = 0;
}

/* What a calendar is called in the list: its name, else the HA entity or the host of its link. */
static void feed_label(int feed, char * out, size_t n) {
    calendar_feed_name(feed, out, n);
    if (out[0]) return;
    if (feed == 0) { snprintf(out, n, "%s", settings.calendar_ha_entity); return; }
    char url[320];
    if (calendar_ics_get(feed, url, sizeof url) == 0) host_of(url, out, n);
}

/* The colour of a row: 0 = no bar (Geen). */
static uint32_t feed_rgb(int feed) {
    return calendar_feed_none(feed) ? 0 : calendar_feed_color(feed);
}

/* 1 = the calendar has a colour of its own in the style (a palette colour, or Geen). */
static int feed_has_own_color(int feed) {
    char key[8];
    snprintf(key, sizeof key, "%d=", feed);
    const char * s = strstr(settings.calendar_feed_style, key);
    if (!s || !(s == settings.calendar_feed_style || s[-1] == ';')) return 0;
    return isxdigit((unsigned char)s[strlen(key)]) != 0;
}

/* The choice shown in a colour block for a calendar: swatch index, -1 Automatisch, -2 Geen. */
static int feed_color_choice(int feed) {
    if (calendar_feed_none(feed)) return CAL_COLOR_NONE;
    return feed_has_own_color(feed) ? calendar_feed_color_index(feed) : -1;
}

static int cal_count(void) { return (settings.calendar_ha_entity[0] ? 1 : 0) + calendar_ics_count(); }
static void page_agenda(lv_obj_t * page, int W);

static void cal_list_refresh(void) {
    if (!cal_list) return;
    int want = cal_count() > CAL_LIST_MIN_ROWS ? cal_count() : CAL_LIST_MIN_ROWS;
    if (want != g_cal_rows && g_cal_page0) {            /* the list grows downwards: build the tab again */
        lv_obj_clean(g_cal_page0);
        page_agenda(g_cal_page0, g_cal_w);              /* calls this again with the right number of rows */
        return;
    }
    ui_form_list_clear(cal_list);
    char nm[64];
    if (settings.calendar_ha_entity[0]) {
        feed_label(0, nm, sizeof nm);
        ui_form_list_add(cal_list, feed_rgb(0), nm, "HA", 0);
    }
    int n = calendar_ics_count();
    for (int f = 1; f <= n; f++) {
        feed_label(f, nm, sizeof nm);
        ui_form_list_add(cal_list, feed_rgb(f), nm, NULL, f);
    }
}

/* A change was made: save, fetch again, show it in the list, and make sure the function is on. */
static void cal_changed(int chose_colour) {
    if (chose_colour) settings.calendar_colors = 1;           /* a colour was chosen: the bars show (2+ calendars) */
    settings.calendar_enabled = 1;
    if (sw_cal && !lv_obj_has_state(sw_cal, LV_STATE_CHECKED)) ui_page_switch_set(sw_cal, 1);
    settings_save();
    calendar_refresh_async();
    cal_list_refresh();
}

static void cal_remove_feed(int feed) {
    if (feed == 0) {
        settings.calendar_ha_entity[0] = 0;
        calendar_set_feed_color(0, -1);      /* a next HA calendar starts without this one's colour and name */
        calendar_set_feed_name(0, "");
    }
    else calendar_ics_remove(feed);
    settings_save();
    calendar_refresh_async();
    cal_list_refresh();
}

static void set_msg(lv_obj_t * lbl, const char * text) {
    if (!lbl) return;
    lv_label_set_text(lbl, text);
    lv_obj_set_style_text_color(lbl, lv_color_hex(UI_AMBER), 0);
}

static const char * ics_error_text(int r) {
    switch (r) {
    case CAL_ICS_EMPTY: return tr("Vul de link naar de agenda in.", "Enter the link to the calendar.");
    case CAL_ICS_DUP:   return tr("Deze agenda staat al in de lijst.", "This calendar is already in the list.");
    case CAL_ICS_FULL:  return tr("Er passen maximaal 8 agenda's met een link.", "At most 8 calendars with a link fit.");
    default:            return tr("Dat is geen geldige link. Begin met http://, https:// of webcal://.",
                                  "That is not a valid link. Start with http://, https:// or webcal://.");
    }
}

/* "Verwijderen?" over the window on top; `yes` gets the feed number as user data. */
static void confirm_remove(int feed, lv_event_cb_t yes) {
    char nm[64], body[200];
    feed_label(feed, nm, sizeof nm);
    snprintf(body, sizeof body, tr("De agenda \"%s\" verdwijnt van deze Toon. De agenda zelf blijft bestaan.",
                                   "The calendar \"%s\" is removed from this Toon. The calendar itself stays as it is."), nm);
    /* the "stay" button says what happens (STYLEGUIDE 9.2): keep it, with its name when that is short */
    static char keep[48];
    if (strlen(nm) <= 14) snprintf(keep, sizeof keep, tr("Behoud \"%s\"", "Keep \"%s\""), nm);
    else snprintf(keep, sizeof keep, "%s", tr("Behoud agenda", "Keep calendar"));
    ui_form_dialog(cur_modal, tr("Agenda verwijderen?", "Remove calendar?"), body,
                   keep, tr("Verwijderen", "Remove"), UI_BAD_BG, yes, (void *)(intptr_t)feed);
}

static void on_remove_yes_list(lv_event_t * e) { cal_remove_feed((int)(intptr_t)lv_event_get_user_data(e)); }
static void on_remove_yes_edit(lv_event_t * e) {
    cal_remove_feed((int)(intptr_t)lv_event_get_user_data(e));
    modal_close(NULL);                                          /* the Edit window */
}
static void on_cal_del(lv_event_t * e) { confirm_remove((int)(intptr_t)lv_event_get_user_data(e), on_remove_yes_list); }

/* ---- Agenda toevoegen ---- */

/* 1 when Home Assistant is set up (an address is filled in): then its calendars can be listed. */
static int ha_linked(void) { return settings.ha_host[0] != 0; }

static void on_ad_ha_picked(lv_event_t * e) {                   /* the picker wrote an entity into the hidden field */
    (void)e;
    const char * v = ad_pick ? lv_textarea_get_text(ad_pick) : NULL;
    if (!v || !v[0]) return;
    snprintf(settings.calendar_ha_entity, sizeof settings.calendar_ha_entity, "%s", v);
    int c = ad_colors ? ui_form_colors_get(ad_colors) : -1;
    calendar_set_feed_color(0, c);
    cal_changed(c >= 0);                 /* only a palette colour switches the bars on; Automatisch and Geen do not */
    modal_close(NULL);                                          /* the Add window */
}
static void on_ad_pick_ha(lv_event_t * e) {
    (void)e;
    if (ad_pick) screen_ha_picker_open("calendar", ad_pick);
}
static void on_ad_link_ha(lv_event_t * e) { open_ha_entities_modal(e); }   /* Home Assistant is not set up yet */

/* The links of the ToonStore Agenda app on this Toon (its settings file holds "Calendar_URL": [...]). */
static int toonstore_has_calendar(void) { return access(TOONSTORE_CAL, R_OK) == 0; }

static void on_ad_import(lv_event_t * e) {
    (void)e;
    FILE * cf = fopen(TOONSTORE_CAL, "r");
    if (!cf) { set_msg(ad_msg, tr("De Agenda-app is niet gevonden.", "The Agenda app was not found.")); return; }
    char cbuf[8192];
    size_t n = fread(cbuf, 1, sizeof(cbuf) - 1, cf);
    fclose(cf);
    cbuf[n] = 0;
    int added = 0;
    const char * cu = strstr(cbuf, "\"Calendar_URL\"");
    const char * p = cu ? strchr(cu, '[') : NULL;
    if (p) {
        p++;
        while (*p && *p != ']') {
            while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == ',') p++;
            if (*p != '"') { p++; continue; }
            p++;
            const char * q = strchr(p, '"');
            if (!q) break;
            char u[300];
            size_t ulen = (size_t)(q - p);
            if (ulen >= sizeof u) ulen = sizeof u - 1;
            memcpy(u, p, ulen);
            u[ulen] = 0;
            if (calendar_ics_add(u) > 0) added++;                /* webcal:// becomes https://; known links are skipped */
            p = q + 1;
        }
    }
    if (added > 0) { cal_changed(0); modal_close(NULL); }   /* imported with the automatic colour: the bars setting stays */
    else set_msg(ad_msg, tr("Alle agenda's uit de Agenda-app staan er al.", "All calendars of the Agenda app are already here."));
}

static void on_ad_cancel(lv_event_t * e) { modal_close(e); }

/* ---- the X of the Add and Edit windows: ask when something was typed or chosen (STYLEGUIDE, "Closing with
 * input that is not applied"). A second X while the question is up closes: the X always closes. ---- */
static void on_ask_leave(lv_event_t * e) { (void)e; modal_close(NULL); }
static void show_ask(const char * title, const char * body, const char * stay, const char * leave) {
    ask_dlg = ui_form_dialog(cur_modal, title, body, stay, leave, UI_BAD_BG, on_ask_leave, NULL);
    forget_on_delete(ask_dlg, &ask_dlg);
}
static int ad_ask_close(void) {
    if (ask_dlg) return 0;                                      /* the X again: close */
    int typed = (ad_name && lv_textarea_get_text(ad_name)[0]) || (ad_url && lv_textarea_get_text(ad_url)[0]);
    int coloured = ad_colors && ui_form_colors_get(ad_colors) != -1;
    if (!typed && !coloured) return 0;
    show_ask(tr("Stoppen met toevoegen?", "Stop adding?"),
             tr("De agenda is nog niet toegevoegd. Wat je hebt ingevuld, gaat verloren.",
                "The calendar has not been added yet. What you filled in is lost."),
             tr("Verder met toevoegen", "Keep adding"), tr("Sluiten zonder toevoegen", "Close without adding"));
    return 1;
}
static int ed_ask_close(void) {
    if (ask_dlg) return 0;
    int changed = (ed_name && strcmp(lv_textarea_get_text(ed_name), ed_start[0])) ||
                  (ed_url && strcmp(lv_textarea_get_text(ed_url), ed_start[1])) ||
                  (ed_ha && strcmp(lv_textarea_get_text(ed_ha), ed_start[2])) ||
                  (ed_colors && ui_form_colors_get(ed_colors) != ed_start_color);
    if (!changed) return 0;
    show_ask(tr("Stoppen met aanpassen?", "Stop editing?"),
             tr("Je wijzigingen zijn nog niet toegepast. Ze gaan verloren.",
                "Your changes have not been applied yet. They are lost."),
             tr("Verder met aanpassen", "Keep editing"), tr("Sluiten zonder toepassen", "Close without applying"));
    return 1;
}

static void on_ad_ok(lv_event_t * e) {
    (void)e;
    const char * url = ad_url ? lv_textarea_get_text(ad_url) : "";
    int r = calendar_ics_add(url);
    if (r <= 0) { set_msg(ad_msg, ics_error_text(r)); return; }
    const char * nm = ad_name ? lv_textarea_get_text(ad_name) : "";
    if (nm && nm[0]) calendar_set_feed_name(r, nm);
    int c = ad_colors ? ui_form_colors_get(ad_colors) : -1;
    calendar_set_feed_color(r, c);
    cal_changed(c >= 0);                 /* only a palette colour switches the bars on; Automatisch and Geen do not */
    modal_close(NULL);
}

void open_cal_add_modal(lv_event_t * e) {
    (void)e;
    g_modal_wide = 1;
    lv_obj_t * p = modal_open(tr("Agenda toevoegen", "Add calendar"), 480);
    const int W = modal_form_w();
    lv_obj_add_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(p, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(p, LV_SCROLLBAR_MODE_AUTO);
    modal_set_subtitle(tr("Een nieuwe agenda op deze Toon", "A new calendar on this Toon"));

    ui_form_t f = ui_form_begin(p, 4, 70, W);
    ui_form_cols(&f, 2);
    ui_form_t gl = ui_form_group_begin(&f, 1, tr("AGENDA VIA EEN LINK", "CALENDAR VIA A LINK"));
    ad_name = ui_form_field(&gl, 1, tr("Naam", "Name"), 0);
    lv_textarea_set_placeholder_text(ad_name, tr("bijvoorbeeld Werk", "for example Work"));
    lv_textarea_set_max_length(ad_name, 24);
    ad_url = ui_form_field(&gl, 1, tr("Link naar de agenda (.ics)", "Link to the calendar (.ics)"), 0);
    lv_textarea_set_placeholder_text(ad_url, "https://... .ics");
    lv_textarea_set_max_length(ad_url, 290);
    ui_form_group_end(&gl);
    ui_form_t gc = ui_form_group_begin(&f, 1, tr("KLEUR", "COLOUR"));
    uint32_t pal[CAL_PALETTE_N];
    for (int i = 0; i < CAL_PALETTE_N; i++) pal[i] = cal_palette[i];
    ad_colors = ui_form_colors(&gc, 1, pal, CAL_PALETTE_N, -1, tr("Automatisch", "Automatic"), tr("Geen", "None"), NULL, NULL);
    ui_form_group_end(&gc);

    ui_form_cols(&f, 1);
    int app = toonstore_has_calendar();
    ui_form_t go = ui_form_group_begin(&f, 1, tr("OF KIES EEN ANDERE BRON", "OR PICK ANOTHER SOURCE"));
    ad_btn_ha = ad_btn_app = NULL;
    ui_form_btn_t bt[2];
    int nb = 0;
    if (ha_linked()) {
        bt[nb++] = (ui_form_btn_t){ tr("Uit Home Assistant kiezen", "Pick from Home Assistant"), 300, on_ad_pick_ha, NULL, 0 };
    } else {
        lv_obj_t * w = ui_form_note(&go, tr("Home Assistant is niet gekoppeld.", "Home Assistant is not linked."));
        lv_obj_set_style_text_color(w, lv_color_hex(UI_AMBER), 0);
        bt[nb++] = (ui_form_btn_t){ tr("Home Assistant koppelen", "Link Home Assistant"), 300, on_ad_link_ha, NULL, 0 };
    }
    if (app) bt[nb++] = (ui_form_btn_t){ tr("Overnemen uit de Agenda-app", "Take over from the Agenda app"), 320, on_ad_import, NULL, 0 };
    lv_obj_t * out[2] = { NULL, NULL };
    ui_form_buttons_left(&go, bt, nb, out);
    ad_btn_ha = out[0];
    ad_btn_app = app ? out[1] : NULL;
    if (ha_linked() && settings.calendar_ha_entity[0]) ui_form_enable(ad_btn_ha, 0);   /* one Home Assistant calendar fits */
    if (app)
        ui_form_note(&go, tr("De Agenda-app uit de ToonStore staat op deze Toon. Je kunt de agenda's daaruit overnemen.",
                             "The Agenda app from the ToonStore is on this Toon. You can take over its calendars."));
    ui_form_group_end(&go);

    ui_form_btn_t bb[2] = { { tr("Terug", "Back"), 160, on_ad_cancel, NULL, 0 },
                            { tr("Toevoegen", "Add"), 180, on_ad_ok, NULL, 0 } };
    ad_msg = ui_form_buttons_msg(&f, bb, 2, NULL);              /* right under the blocks, an error beside Toevoegen */
    ui_form_end(&f);
    modal_set_close_ask(ad_ask_close);

    ad_pick = lv_textarea_create(p);                            /* the Home Assistant picker writes the choice here */
    lv_obj_add_flag(ad_pick, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(ad_pick, on_ad_ha_picked, LV_EVENT_VALUE_CHANGED, NULL);
    forget_on_delete(ad_pick, &ad_pick);
    forget_on_delete(ad_name, &ad_name); forget_on_delete(ad_url, &ad_url);
    forget_on_delete(ad_colors, &ad_colors); forget_on_delete(ad_msg, &ad_msg);
}

/* ---- Agenda aanpassen ---- */

static void on_ed_cancel_del(lv_event_t * e) { (void)e; confirm_remove(ed_feed, on_remove_yes_edit); }
static void on_ed_pick_ha(lv_event_t * e) { (void)e; if (ed_ha) screen_ha_picker_open("calendar", ed_ha); }

static void on_ed_apply(lv_event_t * e) {
    (void)e;
    if (ed_feed == 0) {
        const char * v = ed_ha ? lv_textarea_get_text(ed_ha) : "";
        if (!v || !v[0]) { set_msg(ed_msg, tr("Kies een agenda, of verwijder deze.", "Pick a calendar, or remove this one.")); return; }
        snprintf(settings.calendar_ha_entity, sizeof settings.calendar_ha_entity, "%s", v);
    } else {
        const char * u = ed_url ? lv_textarea_get_text(ed_url) : "";
        int r = calendar_ics_set(ed_feed, u);
        if (r != CAL_ICS_OK) { set_msg(ed_msg, ics_error_text(r)); return; }
        calendar_set_feed_name(ed_feed, ed_name ? lv_textarea_get_text(ed_name) : "");
    }
    int c = ed_colors ? ui_form_colors_get(ed_colors) : -1;
    calendar_set_feed_color(ed_feed, c);
    cal_changed(c >= 0);                 /* only a palette colour switches the bars on; Automatisch and Geen do not */
    modal_close(NULL);
}

void open_cal_edit_modal(int feed) {
    ed_feed = feed;
    g_modal_wide = 1;
    lv_obj_t * p = modal_open(tr("Agenda aanpassen", "Edit calendar"), 480);
    const int W = modal_form_w();
    lv_obj_add_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(p, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(p, LV_SCROLLBAR_MODE_AUTO);
    char nm[64];
    feed_label(feed, nm, sizeof nm);
    modal_set_subtitle(feed == 0 ? "Home Assistant" : nm);

    ui_form_t f = ui_form_begin(p, 4, 70, W);
    ui_form_cols(&f, 2);
    ed_name = ed_url = ed_ha = NULL;
    if (feed == 0) {
        ui_form_t gl = ui_form_group_begin(&f, 1, tr("AGENDA IN HOME ASSISTANT", "CALENDAR IN HOME ASSISTANT"));
        ed_ha = ui_form_field_btn(&gl, 1, tr("Naam in Home Assistant", "Name in Home Assistant"), tr("Kiezen", "Pick"),
                                  on_ed_pick_ha, NULL, NULL);
        lv_textarea_set_max_length(ed_ha, 63);
        lv_textarea_set_text(ed_ha, settings.calendar_ha_entity);
        ui_form_note(&gl, tr("Kiezen opent de lijst met agenda's uit Home Assistant.",
                             "Pick opens the list of calendars from Home Assistant."));
        ui_form_group_end(&gl);
    } else {
        ui_form_t gl = ui_form_group_begin(&f, 1, tr("AGENDA", "CALENDAR"));
        ed_name = ui_form_field(&gl, 1, tr("Naam", "Name"), 0);
        lv_textarea_set_max_length(ed_name, 24);
        lv_textarea_set_text(ed_name, nm);
        ed_url = ui_form_field(&gl, 1, tr("Link naar de agenda (.ics)", "Link to the calendar (.ics)"), 0);
        lv_textarea_set_max_length(ed_url, 290);
        char url[320] = "";
        calendar_ics_get(feed, url, sizeof url);
        lv_textarea_set_text(ed_url, url);
        ui_form_group_end(&gl);
    }
    ui_form_t gc = ui_form_group_begin(&f, 1, tr("KLEUR", "COLOUR"));
    uint32_t pal[CAL_PALETTE_N];
    for (int i = 0; i < CAL_PALETTE_N; i++) pal[i] = cal_palette[i];
    ed_colors = ui_form_colors(&gc, 1, pal, CAL_PALETTE_N, feed_color_choice(feed),
                               tr("Automatisch", "Automatic"), tr("Geen", "None"), NULL, NULL);
    ui_form_group_end(&gc);

    ui_form_cols(&f, 1);
    ui_form_btn_t bb[2] = { { tr("Verwijderen", "Remove"), 170, on_ed_cancel_del, NULL, UI_BAD_BG },
                            { tr("Toepassen", "Apply"), 180, on_ed_apply, NULL, 0 } };
    ed_msg = ui_form_buttons_msg(&f, bb, 2, NULL);              /* right under the blocks, an error beside Toepassen */
    ui_form_end(&f);
    snprintf(ed_start[0], sizeof ed_start[0], "%s", ed_name ? lv_textarea_get_text(ed_name) : "");
    snprintf(ed_start[1], sizeof ed_start[1], "%s", ed_url ? lv_textarea_get_text(ed_url) : "");
    snprintf(ed_start[2], sizeof ed_start[2], "%s", ed_ha ? lv_textarea_get_text(ed_ha) : "");
    ed_start_color = ui_form_colors_get(ed_colors);
    modal_set_close_ask(ed_ask_close);
    forget_on_delete(ed_name, &ed_name); forget_on_delete(ed_url, &ed_url); forget_on_delete(ed_ha, &ed_ha);
    forget_on_delete(ed_colors, &ed_colors); forget_on_delete(ed_msg, &ed_msg);
}

static void on_cal_edit(lv_event_t * e) { open_cal_edit_modal((int)(intptr_t)lv_event_get_user_data(e)); }

/* ---- the window itself ---- */

static void on_cal_enabled_change(lv_event_t * e) {
    settings.calendar_enabled = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    /* starts the calendar thread when switched on after boot, or re-fetches;
     * saved when the window closes (modal_close) */
    if (settings.calendar_enabled) calendar_refresh_async();
}
static void on_cal_open_click(lv_event_t * e) { (void)e; screen_calendar_show(); }

/* "Tandarts over 15 min (14:30)": what the notification will look like with the chosen time. */
static void cal_prev_update(void) {
    if (!cal_prev_lbl) return;
    int lead = settings.calendar_notify_lead_min > 0 ? settings.calendar_notify_lead_min : 15;
    lv_label_set_text_fmt(cal_prev_lbl, tr("Tandarts over %d min (14:30)", "Dentist in %d min (14:30)"), lead);
}

static void cal_notify_refresh(void) {
    int on = settings.calendar_notify_enabled;
    if (cal_lead) ui_form_enable(lv_obj_get_parent(cal_lead), on);
    if (cal_prev_cap) ui_form_enable(cal_prev_cap, on);
    if (cal_prev_box) ui_form_enable(cal_prev_box, on);
}

static void on_cal_notify_change(lv_event_t * e) {
    settings.calendar_notify_enabled = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    cal_notify_refresh();
}

static void on_cal_lead_change(lv_event_t * e) {
    int sel = ui_form_modes_get(lv_event_get_target(e));
    if (sel < 0 || sel >= 5) return;
    settings.calendar_notify_lead_min = k_lead_vals[sel];
    cal_prev_update();
}

static void page_agenda(lv_obj_t * page, int W) {
    ui_form_t f = ui_form_begin(page, 0, 0, W);
    ui_form_cols(&f, 2);
    ui_form_t gl = ui_form_group_begin(&f, 1, tr("AGENDA'S", "CALENDARS"));
    g_cal_rows = cal_count() > CAL_LIST_MIN_ROWS ? cal_count() : CAL_LIST_MIN_ROWS;   /* grows downwards, no inner scroll */
    cal_list = ui_form_list(&gl, 1, g_cal_rows, tr("Nog geen agenda toegevoegd", "No calendar added yet"),
                            NULL, on_cal_edit, on_cal_del);                       /* NULL: a pencil, not "Aanpassen" */
    forget_on_delete(cal_list, &cal_list);
    ui_form_btn_t ab[1] = { { tr("Agenda toevoegen", "Add calendar"), 220, open_cal_add_modal, NULL, 0 } };
    ui_form_buttons(&gl, ab, 1, NULL);
    ui_form_group_end(&gl);

    char ip[40]; ft_lan_ip(ip, sizeof ip);
    char url[80];
    snprintf(url, sizeof url, "http://%s:10081/agenda", ip[0] ? ip : "<toon-ip>");
    ui_form_t gr = ui_form_group_begin(&f, 1, tr("MAKKELIJKER INVOEREN", "EASIER TO ENTER"));
    ui_form_url_qr(&gr, 1, 0,
                   tr("Scan: daar kun je ook agenda's toevoegen en een naam geven.",
                      "Scan: you can also add calendars there and give them a name."),
                   tr("Of typ dit adres in een browser:", "Or type this address in a browser:"), url);
    ui_form_group_end(&gr);
    ui_form_end(&f);
    cal_list_refresh();
}

static void page_notify(lv_obj_t * page, int W) {
    ui_form_t f = ui_form_begin(page, 0, 0, W);
    ui_form_t g = ui_form_group_begin(&f, 1, tr("MELDING VOOR EEN AFSPRAAK", "NOTIFICATION BEFORE AN APPOINTMENT"));
    cal_sw_notify = ui_form_toggle_sub(&g, 1, tr("Melding op de Toon", "Notification on the Toon"),
                                       tr("Voor elke afspraak met een tijd", "For every appointment with a time"),
                                       settings.calendar_notify_enabled, on_cal_notify_change, NULL);
    ui_form_note(&g, tr("De melding staat in je Inbox (de envelop op het startscherm) en als balk op het dimscherm. "
                        "Het scherm wordt niet vol. Afspraken van een hele dag krijgen geen melding.",
                        "The notification appears in your Inbox (the envelope on the home screen) and as a bar on the dim "
                        "screen. It does not fill the screen. All-day appointments get no notification."));
    static const char * names[5];
    names[0] = tr("5 min", "5 min"); names[1] = tr("10 min", "10 min"); names[2] = tr("15 min", "15 min");
    names[3] = tr("30 min", "30 min"); names[4] = tr("1 uur", "1 hour");
    int sel = -1;                                   /* a stored value that is not a button is kept until one is tapped */
    for (int i = 0; i < 5; i++) if (settings.calendar_notify_lead_min == k_lead_vals[i]) sel = i;
    cal_lead = ui_form_choice(&g, 1, tr("Hoe lang van tevoren", "How long before"), names, 5, sel, on_cal_lead_change, NULL);
    cal_prev_cap = ui_form_note(&g, tr("Zo ziet de melding eruit:", "This is what the notification looks like:"));
    int bx, bw;
    lv_obj_t * bp = ui_form_custom(&g, 1, 34, &bx, &bw);
    cal_prev_box = lv_obj_create(bp);
    lv_obj_remove_style_all(cal_prev_box);
    lv_obj_set_size(cal_prev_box, SX(bw), SY(32));
    lv_obj_align(cal_prev_box, LV_ALIGN_TOP_LEFT, SX(bx), SY(g.y));
    lv_obj_set_style_bg_color(cal_prev_box, lv_color_hex(THEME_BG), 0);
    lv_obj_set_style_bg_opa(cal_prev_box, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(cal_prev_box, 8, 0);
    lv_obj_clear_flag(cal_prev_box, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    cal_prev_lbl = lv_label_create(cal_prev_box);
    lv_obj_set_style_text_color(cal_prev_lbl, lv_color_hex(UI_AMBER), 0);
    lv_obj_set_style_text_font(cal_prev_lbl, SF(16), 0);
    lv_obj_align(cal_prev_lbl, LV_ALIGN_LEFT_MID, SX(12), 0);
    forget_on_delete(cal_prev_box, &cal_prev_box);
    forget_on_delete(cal_prev_lbl, &cal_prev_lbl);
    forget_on_delete(cal_prev_cap, &cal_prev_cap);
    forget_on_delete(cal_lead, &cal_lead);
    forget_on_delete(cal_sw_notify, &cal_sw_notify);
    cal_prev_update();
    ui_form_group_end(&g);
    ui_form_end(&f);
    cal_notify_refresh();
}

void open_calendar_modal(lv_event_t * e) {
    (void)e;
    g_modal_wide = 1;                    /* the form uses the whole width (STYLEGUIDE section 9) */
    lv_obj_t * p = modal_open(tr("Agenda", "Calendar"), 560);
    const int W = modal_form_w();
    lv_obj_add_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(p, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(p, LV_SCROLLBAR_MODE_AUTO);

    sw_cal = modal_add_enable(tr("Inschakelen", "Enable"), settings.calendar_enabled, on_cal_enabled_change, NULL);
    forget_on_delete(sw_cal, &sw_cal);
    modal_set_subtitle(tr("Afspraken op het startscherm en de dimschermen", "Appointments on the home screen and the dim screens"));

    static const char * names[2];
    names[0] = tr("Agenda", "Calendar"); names[1] = tr("Meldingen", "Notifications");
    cal_list = cal_lead = cal_sw_notify = NULL;
    cal_prev_box = cal_prev_cap = cal_prev_lbl = NULL;
    ui_tabs_create(&g_cal_tabs, p, 4, 70, W, DESIGN_VER - 70 - UI_TABS_OVER - 6 - 78, names, 2);   /* the "Open agenda" row fits under the tabs */
    g_cal_page0 = g_cal_tabs.page[0];
    g_cal_w = W;
    forget_on_delete(g_cal_page0, &g_cal_page0);
    lv_obj_add_flag(g_cal_page0, LV_OBJ_FLAG_SCROLLABLE);   /* only with more calendars than fit: the list grows downwards */
    lv_obj_set_scroll_dir(g_cal_page0, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(g_cal_page0, LV_SCROLLBAR_MODE_AUTO);
    page_agenda(g_cal_page0, W);
    page_notify(g_cal_tabs.page[1], W);

    ui_form_t fb = ui_form_begin(p, 4, DESIGN_VER - 74, W);     /* bottom right, under both tabs, in view on a Toon 1 */
    ui_form_btn_t ob[1] = { { tr("Open agenda", "Open calendar"), 200, on_cal_open_click, NULL, UI_FORM_BTN_SEC } };
    ui_form_buttons(&fb, ob, 1, NULL);
    ui_form_end(&fb);
}

#ifdef SIM
/* The sim test (sim.c, `formstest`) reaches the controls of the Agenda windows. which: 0 list, 1 lead choice,
 * 2 notify switch, 3 add: name, 4 add: link, 5 add: colours, 6 add: message, 7 edit: name, 8 edit: link,
 * 9 edit: colours, 10 edit: message, 11 add: Home Assistant button, 12 add: Agenda-app button, 13 tabs bar, 14 edit: Home Assistant field */
lv_obj_t * settings_calendar_sim_obj(int which) {
    switch (which) {
    case 0: return cal_list;   case 1: return cal_lead;   case 2: return cal_sw_notify;
    case 3: return ad_name;    case 4: return ad_url;     case 5: return ad_colors;    case 6: return ad_msg;
    case 7: return ed_name;    case 8: return ed_url;     case 9: return ed_colors;    case 10: return ed_msg;
    case 11: return ad_btn_ha; case 12: return ad_btn_app; case 13: return g_cal_tabs.bar;  case 14: return ed_ha;
    }
    return NULL;
}
void settings_calendar_sim_add_ok(void) { on_ad_ok(NULL); }
void settings_calendar_sim_edit_apply(void) { on_ed_apply(NULL); }
void settings_calendar_sim_confirm_remove(int feed) { confirm_remove(feed, on_remove_yes_list); }
void settings_calendar_sim_remove(int feed) { cal_remove_feed(feed); }
void settings_calendar_sim_tab(int i) { ui_tabs_select(&g_cal_tabs, i); }
#endif
