/*
 * settings_waste.c - Settings window "Afval" (Waste): three tabs, "Afvalkalender" (where the pickup days come from),
 * "Mijn bakken" (which kinds of waste are shown) and "Meldingen ophaaldag" (when the dim screen shows the next pickup). Built on ui_form (STYLEGUIDE section 9, "Afval").
 *
 * Tab Afvalkalender: a card with the chosen waste collector and a "Wijzigen" button that opens a chooser (search, filters,
 * the list of waste_providers.c, and a card for an own iCal / ICS link); under it only the fields that collector asks for
 * (postcode and house number, a calendar number with the steps to find it, place and street, or its own explanation).
 * "Opslaan" at the bottom right stores them and wakes the fetcher. A QR code to the web page /afval sits next to the
 * long inputs (a calendar number, an own link).
 * Tab Mijn bakken: every kind of waste in this Toon's calendar with its icon and a switch (waste_kinds.h). Off = not shown
 * anywhere, at once.
 * Tab Meldingen ophaaldag: Nooit / Altijd / Dagen vooraf, the days, and the hour the window starts and ends. These work
 * at once. Nooit is settings.show_dim_waste = 0, so there is no new setting.
 * The status at the top right (like the Update screen) shows "Ophalen...", "Bijgewerkt vandaag 13:42" or a failure.
 */
#include "screens.h"
#include "strutil.h"
#include "settings.h"
#include "display.h"
#include "theme.h"
#include "i18n.h"
#include "calendar.h"
#include "layout.h"
#include "wastecollection.h"
#include "waste_kinds.h"
#include "waste_providers.h"
#include "wasteicon.h"
#include "update_view.h"
#include "ui_form.h"
#include "ui_style.h"
#include "ui_page.h"
#include "ui_lazy.h"
#include "settings_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <time.h>

#ifdef SIM
#define SW_STATIC          /* the sim test reaches these through settings_waste_sim_obj() */
#else
#define SW_STATIC static
#endif

static ui_tabs_t g_w_tabs;
static int g_w_W = 0;                          /* the form width (design px) of the window */
static lv_obj_t * w_status = NULL;
static lv_timer_t * w_timer = NULL;
SW_STATIC lv_obj_t * w_card = NULL, * w_msg = NULL;
SW_STATIC lv_obj_t * w_ta_zip = NULL, * w_ta_nr = NULL, * w_ta_icsid = NULL, * w_ta_street = NULL, * w_ta_city = NULL, * w_ta_ics = NULL;
SW_STATIC lv_obj_t * w_ch_mode = NULL, * w_ch_days = NULL, * w_roller = NULL, * w_note = NULL;
static lv_obj_t * w_hour_box = NULL;
static int w_kinds_gen = -1;                   /* the calendar that tab Mijn bakken was built from */

/* what is chosen but not saved yet, and what was typed (kept while the chooser is open) */
static char w_sel[8];                          /* plugin id; "0" = an own iCal / ICS link */
static char t_zip[12], t_nr[8], t_icsid[48], t_street[48], t_city[48], t_ics[256];

/* the chooser window */
SW_STATIC lv_obj_t * p_search = NULL, * p_filter = NULL, * p_list = NULL, * p_note = NULL;
static int p_group = 0;                        /* 0 all, 1 postcode, 2 calendar number, 3 other */
static char p_names[5][40];

static void nullify_on_delete(lv_event_t * e) {
    lv_obj_t ** slot = (lv_obj_t **)lv_event_get_user_data(e);
    if (slot) *slot = NULL;
}
static void forget_on_delete(lv_obj_t * o, lv_obj_t ** slot) {
    if (o) lv_obj_add_event_cb(o, nullify_on_delete, LV_EVENT_DELETE, slot);
}

/* ---- the status at the top right ---- */

static void status_refresh(void) {
    if (!w_status) return;
    waste_fetch_status_t * st = &waste_fetch_status;
    char buf[80], when[48];
    if (waste_prov_count() == 0 && waste_prov_busy()) {
        ui_page_status_set(w_status, tr("Afvalverwerkers laden...", "Loading collectors..."), THEME_TEXT_DIM, 1);
    } else if (st->fetching) {
        ui_page_status_set(w_status, tr("Ophalen...", "Fetching..."), THEME_TEXT_DIM, 1);
    } else if (st->last_result == 2) {
        ui_page_status_set(w_status, tr("Ophalen mislukt - controleer de gegevens", "Fetch failed - check the details"), UI_BAD, 0);
    } else if (st->last_result == 1) {
        upd_fmt_when(st->last_ok_epoch, (long)time(NULL), settings.language == LANG_NL, when, sizeof when);
        snprintf(buf, sizeof buf, tr("Bijgewerkt %s", "Updated %s"), when);
        ui_page_status_set(w_status, buf, THEME_TEXT_DIM, 0);
    } else {
        ui_page_status_set(w_status, "", THEME_TEXT_DIM, 0);
    }
}
static void rebuild_tab1(void);
static void build_bins(void);
static void pick_fill(void);
static lv_obj_t * p_list_ref(void);
static lv_obj_t * p_status = NULL;
static void status_tick(lv_timer_t * t) {
    (void)t;
    status_refresh();
    if (p_status) {
        if (waste_prov_count() == 0 && waste_prov_busy()) ui_page_status_set(p_status, tr("Lijst laden...", "Loading the list..."), THEME_TEXT_DIM, 1);
        else ui_page_status_set(p_status, "", THEME_TEXT_DIM, 0);
    }
    if (w_kinds_gen != waste_kinds_gen()) build_bins();        /* the calendar came in while the window is open */
    if (waste_prov_poll()) {                                   /* the list arrived: show it where it is open */
        rebuild_tab1();
        if (p_list_ref()) pick_fill();
    }
}
static void status_gone(lv_event_t * e) {
    (void)e;
    if (w_timer) { lv_timer_del(w_timer); w_timer = NULL; }
    w_status = NULL;
}

/* ---- Tab Afvalkalender ---- */

static void set_msg(const char * text) {
    if (!w_msg) return;
    lv_label_set_text(w_msg, text);
    lv_obj_set_style_text_color(w_msg, lv_color_hex(UI_AMBER), 0);
}

/* remember what is typed, before the page is rebuilt or the chooser opens */
static void capture(void) {
    if (w_ta_zip)    snprintf(t_zip, sizeof t_zip, "%s", lv_textarea_get_text(w_ta_zip));
    if (w_ta_nr)     snprintf(t_nr, sizeof t_nr, "%s", lv_textarea_get_text(w_ta_nr));
    if (w_ta_icsid)  snprintf(t_icsid, sizeof t_icsid, "%s", lv_textarea_get_text(w_ta_icsid));
    if (w_ta_street) snprintf(t_street, sizeof t_street, "%s", lv_textarea_get_text(w_ta_street));
    if (w_ta_city)   snprintf(t_city, sizeof t_city, "%s", lv_textarea_get_text(w_ta_city));
    if (w_ta_ics)    snprintf(t_ics, sizeof t_ics, "%s", lv_textarea_get_text(w_ta_ics));
}

static void load_typed_from_settings(void) {
    snprintf(t_zip, sizeof t_zip, "%s", settings.waste_postcode);
    snprintf(t_nr, sizeof t_nr, "%s", settings.waste_housenr);
    snprintf(t_icsid, sizeof t_icsid, "%s", settings.waste_icsid);
    snprintf(t_street, sizeof t_street, "%s", settings.waste_street);
    snprintf(t_city, sizeof t_city, "%s", settings.waste_city);
    snprintf(t_ics, sizeof t_ics, "%s", settings.waste_ics_url);
}

static void waste_upper_nospace(char * dst, size_t dsz, const char * src) {
    size_t o = 0;
    for (const char * q = src; *q && o + 1 < dsz; q++) {
        unsigned char c = (unsigned char)*q;
        if (c == ' ') continue;
        if (c >= 'a' && c <= 'z') c -= 32;
        dst[o++] = (char)c;
    }
    dst[o] = 0;
}

static void on_apply(lv_event_t * e) {
    (void)e;
    capture();
    int own = !strcmp(w_sel, "0");
    const waste_prov_t * pv = own ? NULL : waste_prov_get(waste_prov_find(w_sel));
    unsigned flags = pv ? pv->flags : 0;
    if (own) {
        char u[sizeof settings.waste_ics_url];
        int r = calendar_ics_normalize(t_ics, u, sizeof u);
        if (r == CAL_ICS_EMPTY) { set_msg(tr("Vul de link naar de kalender in.", "Enter the link to the calendar.")); return; }
        if (r != CAL_ICS_OK) {
            set_msg(tr("Dat is geen geldige link. Begin met http://, https:// of webcal://.",
                       "That is not a valid link. Start with http://, https:// or webcal://."));
            return;
        }
        snprintf(settings.waste_ics_url, sizeof settings.waste_ics_url, "%s", u);
        snprintf(t_ics, sizeof t_ics, "%s", u);
    } else {
        if ((flags & WPF_ZIP) && (!t_zip[0] || !t_nr[0])) { set_msg(tr("Vul je postcode en huisnummer in.", "Enter your postcode and house number.")); return; }
        if ((flags & WPF_ICSID) && !t_icsid[0]) { set_msg(tr("Vul het kalendernummer in.", "Enter the calendar number.")); return; }
        if ((flags & WPF_CITY) && (!t_city[0] || !t_street[0])) { set_msg(tr("Vul de plaats en de straat in.", "Enter the place and the street.")); return; }
        if (flags & WPF_ZIP) {
            waste_upper_nospace(settings.waste_postcode, sizeof settings.waste_postcode, t_zip);
            snprintf(settings.waste_housenr, sizeof settings.waste_housenr, "%s", t_nr);
        }
        if (flags & WPF_ICSID) snprintf(settings.waste_icsid, sizeof settings.waste_icsid, "%s", t_icsid);
        if (flags & WPF_CITY) {
            snprintf(settings.waste_city, sizeof settings.waste_city, "%s", t_city);
            snprintf(settings.waste_street, sizeof settings.waste_street, "%s", t_street);
        }
    }
    snprintf(settings.waste_plugin, sizeof settings.waste_plugin, "%s", w_sel);
    settings_save();
    set_msg("");
    waste_ensure_started();               /* start or wake the fetcher; the status shows "Ophalen..." at once */
    status_refresh();
}

static void rebuild_async(void * u) { (void)u; rebuild_tab1(); }

static void on_retry(lv_event_t * e) {
    (void)e;
    waste_prov_refresh_async(1);
    lv_async_call(rebuild_async, NULL);      /* not inside the click of a button the rebuild deletes */
}

static void open_picker(lv_event_t * e);

/* the three steps to find a calendar number, with the collector's name in the first */
static char w_step1[96];
static const char * w_steps[3];

static void rebuild_tab1(void) {
    lv_obj_t * page = g_w_tabs.page[0];
    if (!page) return;
    capture();                                                 /* what was typed stays when the page is rebuilt */
    lv_obj_clean(page);
    w_card = w_msg = NULL;
    w_ta_zip = w_ta_nr = w_ta_icsid = w_ta_street = w_ta_city = w_ta_ics = NULL;
    const int W = g_w_W;

    int own = !strcmp(w_sel, "0");
    const waste_prov_t * pv = own ? NULL : waste_prov_get(waste_prov_find(w_sel));
    int listed = pv != NULL;
    unsigned flags = pv ? pv->flags : (!strcmp(w_sel, "33") || t_zip[0]) ? WPF_ZIP : t_icsid[0] ? WPF_ICSID : 0;   /* no list: what was stored */
    int qr = own || (pv && (pv->flags & WPF_ICSID));

    ui_form_t f = ui_form_begin(page, 0, 0, W);
    if (qr) ui_form_cols(&f, 2);
    ui_form_t g = ui_form_group_begin(&f, 1, tr("OPHAALDAGEN", "PICKUP DAYS"));
    if (own)
        w_card = ui_form_card_pick(&g, 1, tr("Afvalverwerker", "Waste collector"), tr("Eigen kalender-link", "Own calendar link"),
                                   tr("iCal / ICS-link", "iCal / ICS link"), "ICS",   /* the longer text was cut in the column next to the QR code */
                                   tr("Wijzigen", "Change"), open_picker, NULL);
    else
        w_card = ui_form_card_pick(&g, 1, tr("Afvalverwerker", "Waste collector"),
                                   pv ? pv->name : waste_prov_busy() ? tr("Lijst wordt geladen...", "Loading the list...") : w_sel,
                                   pv ? waste_prov_need(pv) : waste_prov_busy() ? "" : tr("Lijst niet beschikbaar", "List not available"), NULL,
                                   tr("Wijzigen", "Change"), open_picker, NULL);
    forget_on_delete(w_card, &w_card);
    if (!listed && !own) {
        if (waste_prov_busy()) {
            ui_form_note(&g, tr("De lijst met afvalverwerkers wordt geladen...", "Loading the list of waste collectors..."));
        } else {
            lv_obj_t * w = ui_form_note(&g, tr("De lijst met afvalverwerkers is niet beschikbaar. Controleer je internet.",
                                               "The list of waste collectors is not available. Check your internet."));
            lv_obj_set_style_text_color(w, lv_color_hex(UI_AMBER), 0);
            ui_form_btn_t rb[1] = { { tr("Opnieuw proberen", "Try again"), 220, on_retry, NULL, UI_FORM_BTN_SEC } };
            ui_form_buttons_left(&g, rb, 1, NULL);
        }
    }
    if (own) {
        w_ta_ics = ui_form_field(&g, 1, tr("Link naar de kalender (.ics)", "Link to the calendar (.ics)"), 0);
        lv_textarea_set_placeholder_text(w_ta_ics, "https://... .ics");
        lv_textarea_set_max_length(w_ta_ics, 250);
        lv_textarea_set_text(w_ta_ics, t_ics);
        ui_form_note(&g, tr("Je afvalbedrijf of gemeente geeft meestal een link om de kalender aan je agenda toe te voegen. Vul die hier in.",
                            "Your waste company or municipality usually gives a link to add the calendar to your agenda. Enter it here."));
    } else {
        if (flags & WPF_ZIP) {
            ui_form_ipport(&g, 1, tr("Postcode", "Postcode"), tr("Huisnr", "House no."), &w_ta_zip, &w_ta_nr);
            lv_textarea_set_placeholder_text(w_ta_zip, "1234AB");
            lv_textarea_set_text(w_ta_zip, t_zip);
            lv_textarea_set_text(w_ta_nr, t_nr);
            ta_make_numeric(w_ta_nr);
        }
        if (flags & WPF_ICSID) {
            int steps = pv != NULL;
            w_ta_icsid = ui_form_field(&g, 1, tr("Kalendernummer", "Calendar number"), 0);
            lv_textarea_set_text(w_ta_icsid, t_icsid);
            if (!pv || strcmp(pv->id, "35")) ta_make_numeric(w_ta_icsid);       /* reinis.nl takes the whole link */
            snprintf(w_step1, sizeof w_step1, tr("Log in op de website van %s.", "Log in on the website of %s."), pv ? pv->name : "...");
            w_steps[0] = w_step1;
            w_steps[1] = tr("Zoek de downloadlink van je kalender.", "Find the download link of your calendar.");
            w_steps[2] = tr("Het nummer aan het eind van de link is je kalendernummer (meestal 16 cijfers).",
                            "The number at the end of the link is your calendar number (usually 16 digits).");
            if (steps) ui_form_steps(&g, 1, w_steps, 3);
        }
        if (flags & WPF_CITY) {
            ui_form_cols(&g, 2);
            w_ta_city = ui_form_field(&g, 1, tr("Plaats", "Place"), 0);
            w_ta_street = ui_form_field(&g, 1, tr("Straat", "Street"), 0);
            lv_textarea_set_text(w_ta_city, t_city);
            lv_textarea_set_text(w_ta_street, t_street);
            ui_form_cols(&g, 1);
            ui_form_note(&g, tr("De eerste letters van de straat zijn genoeg.", "The first letters of the street are enough."));
        }
        if (pv && !flags) ui_form_note(&g, pv->info[0] ? pv->info : tr("Deze afvalverwerker heeft een eigen stap nodig.", "This collector needs a step of its own."));
    }
    forget_on_delete(w_ta_zip, &w_ta_zip); forget_on_delete(w_ta_nr, &w_ta_nr); forget_on_delete(w_ta_icsid, &w_ta_icsid);
    forget_on_delete(w_ta_street, &w_ta_street); forget_on_delete(w_ta_city, &w_ta_city); forget_on_delete(w_ta_ics, &w_ta_ics);
    int mx, mw;
    lv_obj_t * mp = ui_form_custom(&g, 1, 22, &mx, &mw);             /* the message line */
    w_msg = lv_label_create(mp);
    lv_obj_set_width(w_msg, SX(mw));
    lv_label_set_long_mode(w_msg, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_font(w_msg, SF(16), 0);
    lv_label_set_text(w_msg, "");
    lv_obj_align(w_msg, LV_ALIGN_TOP_LEFT, SX(mx), SY(g.y));
    forget_on_delete(w_msg, &w_msg);
    ui_form_group_end(&g);
    int loading = !listed && !own && waste_prov_busy();           /* no list yet: the page opens greyed, a spinner says why */
    if (loading) ui_form_enable(g.card, 0);

    if (qr) {
        char ip[40]; ft_lan_ip(ip, sizeof ip);
        char url[80];
        snprintf(url, sizeof url, "http://%s:10081/afval", ip[0] ? ip : "<toon-ip>");
        ui_form_t gr = ui_form_group_begin(&f, 1, tr("MAKKELIJKER INVOEREN", "EASIER TO ENTER"));
        ui_form_url_qr(&gr, 1, 0, tr("Scan: daar vul je de link of het nummer makkelijker in, op je telefoon of computer.",
                                     "Scan: enter the link or the number there more easily, on your phone or computer."),
                       tr("Of typ dit adres in een browser:", "Or type this address in a browser:"), url);
        ui_form_group_end(&gr);
    }
    ui_form_cols(&f, 1);
    ui_form_btn_t ob[1] = { { tr("Opslaan", "Save"), 200, on_apply, NULL, 0 } };
    lv_obj_t * okb[1];
    ui_form_buttons(&f, ob, 1, okb);
    if (loading) ui_form_enable(okb[0], 0);
    ui_form_end(&f);
}

/* ---- the chooser ---- */

static void on_pick_row(lv_event_t * e) {
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    const waste_prov_t * pv = waste_prov_get(idx);
    if (pv) snprintf(w_sel, sizeof w_sel, "%s", pv->id);
    modal_close(NULL);                              /* the chooser */
    lv_async_call(rebuild_async, NULL);
}
static void on_pick_own(lv_event_t * e) {
    (void)e;
    snprintf(w_sel, sizeof w_sel, "0");
    modal_close(NULL);
    lv_async_call(rebuild_async, NULL);
}

static int has_text(const char * hay, const char * needle) {
    if (!needle[0]) return 1;
    size_t n = strlen(needle);
    for (; *hay; hay++) {
        size_t k = 0;
        while (k < n && hay[k] && tolower((unsigned char)hay[k]) == tolower((unsigned char)needle[k])) k++;
        if (k == n) return 1;
    }
    return 0;
}

static lv_obj_t * p_list_ref(void) { return p_list; }

static void pick_fill(void) {
    if (!p_list) return;
    const char * q = p_search ? lv_textarea_get_text(p_search) : "";
    ui_form_picklist_clear(p_list);
    for (int i = 0; i < waste_prov_count(); i++) {
        const waste_prov_t * pv = waste_prov_get(i);
        if (!strcmp(pv->id, "0")) continue;                         /* "Alleen extra datums" is the own link */
        int g = waste_prov_group(pv) + 1;
        if (p_group && g != p_group) continue;
        if (!has_text(pv->name, q)) continue;
        const char * sub = !strcmp(pv->id, "33") ? tr("Werkt voor de meeste gemeentes", "Works for most municipalities") : NULL;
        ui_form_picklist_add(p_list, pv->name, sub, waste_prov_need(pv), !strcmp(pv->id, w_sel), !strcmp(pv->id, "33"), i);
    }
}

static const char * filter_note(int g) {
    switch (g) {
    case 1: return tr("Deze vragen je postcode en huisnummer.", "These ask for your postcode and house number.");
    case 2: return tr("Deze vragen het nummer van je kalender. Dat staat in de downloadlink van je kalender op hun website.",
                      "These ask for the number of your calendar. It is in the download link of your calendar on their website.");
    case 3: return tr("Deze vragen iets anders: een plaats en straat, een link of een bestand dat je zelf op de Toon zet.",
                      "These ask for something else: a place and street, a link, or a file you put on the Toon yourself.");
    default: return tr("Dit zijn websites van afvalbedrijven en gemeenten, geen namen van gemeenten. Staat die van jou er niet bij? Kies dan \"overige gemeentes\".",
                       "These are websites of waste companies and municipalities, not municipality names. Not yours? Pick \"overige gemeentes\".");
    }
}

static lv_obj_t * p_own_btn = NULL;

static void own_text_show(int own) {
    if (p_list) ui_form_picklist_show(p_list, !own);
    if (p_own_btn) { if (own) lv_obj_clear_flag(p_own_btn, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(p_own_btn, LV_OBJ_FLAG_HIDDEN); }
}

static void on_pick_filter(lv_event_t * e) {
    int sel = ui_form_modes_get(lv_event_get_target(e));        /* 0 all, 1 postcode, 2 calendar number, 3 other, 4 own link */
    if (sel == 4) {
        if (p_note) lv_label_set_text(p_note, tr("Staat jouw afvalverwerker er niet bij? Veel afvalbedrijven en gemeenten geven een iCal-link om de kalender aan je agenda toe te voegen. Die kun je gebruiken. Je vult de link daarna op de pagina Afvalkalender in.",
                                                 "Not in the list? Many waste companies and municipalities give an iCal link to add the calendar to your agenda. You can use it. You enter the link afterwards on the Waste calendar page."));
        own_text_show(1);
        return;
    }
    p_group = sel;
    if (p_note) lv_label_set_text(p_note, filter_note(p_group));
    own_text_show(0);
    pick_fill();
}
static void on_pick_search(lv_event_t * e) {
    (void)e;
    if (p_filter && ui_form_modes_get(p_filter) == 4) {          /* typing means looking in the list */
        ui_form_modes_set(p_filter, 0);
        p_group = 0;
        if (p_note) lv_label_set_text(p_note, filter_note(0));
        own_text_show(0);
    }
    pick_fill();
}

static void open_picker(lv_event_t * e) {
    (void)e;
    capture();
    g_modal_wide = 1;
    lv_obj_t * p = modal_open(tr("Afvalverwerker kiezen", "Pick a waste collector"), 560);
    const int W = modal_form_w();
    lv_obj_clear_flag(p, LV_OBJ_FLAG_SCROLLABLE);             /* only the list scrolls, not the whole page */
    lv_obj_set_scrollbar_mode(p, LV_SCROLLBAR_MODE_OFF);
    modal_set_subtitle(tr("Kies jouw afvalverwerker of gemeente", "Pick your waste collector or municipality"));
    p_status = modal_status_create();                             /* a spinner while the list is loaded */
    forget_on_delete(p_status, &p_status);
    if (p_status && waste_prov_count() == 0 && waste_prov_busy()) ui_page_status_set(p_status, tr("Lijst laden...", "Loading the list..."), THEME_TEXT_DIM, 1);
    int n_zip = 0, n_ics = 0, n_oth = 0, n_all = 0;
    for (int i = 0; i < waste_prov_count(); i++) {
        const waste_prov_t * pv = waste_prov_get(i);
        if (!strcmp(pv->id, "0")) continue;
        n_all++;
        int g = waste_prov_group(pv);
        if (g == 0) n_zip++; else if (g == 1) n_ics++; else n_oth++;
    }
    snprintf(p_names[0], sizeof p_names[0], "%s (%d)", tr("Alle", "All"), n_all);
    snprintf(p_names[1], sizeof p_names[1], "%s (%d)", tr("Postcode", "Postcode"), n_zip);
    snprintf(p_names[2], sizeof p_names[2], "%s (%d)", tr("Kalendernr", "Calendar no."), n_ics);
    snprintf(p_names[3], sizeof p_names[3], "%s (%d)", tr("Andere", "Other"), n_oth);
    snprintf(p_names[4], sizeof p_names[4], "%s", tr("Eigen link", "Own link"));
    static const char * names[5];
    for (int i = 0; i < 5; i++) names[i] = p_names[i];
    p_group = 0;

    ui_form_t f = ui_form_begin(p, 4, 70, W);
    int sx, sw;
    lv_obj_t * sp = ui_form_custom(&f, 1, 44, &sx, &sw);                 /* the search field, no label: its placeholder says it */
    p_search = lv_textarea_create(sp);
    lv_obj_set_size(p_search, SX(sw), SY(44));
    lv_obj_align(p_search, LV_ALIGN_TOP_LEFT, SX(sx), SY(f.y));
    lv_textarea_set_one_line(p_search, true);
    lv_textarea_set_placeholder_text(p_search, tr("Zoek op naam, bijvoorbeeld almere", "Search by name, for example almere"));
    lv_obj_add_event_cb(p_search, on_pick_search, LV_EVENT_VALUE_CHANGED, NULL);
    p_filter = ui_form_choice(&f, 1, "", names, 5, 0, on_pick_filter, NULL);
    p_note = ui_form_note(&f, filter_note(0));
    ui_form_newline(&f);                                          /* f.y is the top of the next row now */
    int list_y = f.y;
    int list_h = DESIGN_VER - f.y - 16 > 140 ? DESIGN_VER - f.y - 16 : 140;
    p_list = ui_form_picklist(&f, 1, list_h,
                              waste_prov_count() ? tr("Niets gevonden", "Nothing found")
                                                 : waste_prov_busy() ? tr("De lijst met afvalverwerkers wordt geladen...", "Loading the list of waste collectors...")
                                                                     : tr("De lijst met afvalverwerkers is niet beschikbaar. Controleer je internet.",
                                                                          "The list of waste collectors is not available. Check your internet."),
                              on_pick_row, "A|B-C|D-G|H-L|M-P|R-S|T-Z");
    ui_form_end(&f);
    p_own_btn = lv_btn_create(p);                                 /* with the filter "Eigen link": the way on, in place of the list */
    lv_obj_set_size(p_own_btn, SX(300), SY(52));
    lv_obj_align(p_own_btn, LV_ALIGN_TOP_LEFT, SX(4 + W - 300), SY(list_y + list_h - 56));
    lv_obj_set_style_bg_color(p_own_btn, lv_color_hex(UI_FORM_BTN_DO), 0);
    lv_obj_add_event_cb(p_own_btn, on_pick_own, LV_EVENT_CLICKED, NULL);
    lv_obj_add_flag(p_own_btn, LV_OBJ_FLAG_HIDDEN);
    lv_obj_t * ol = lv_label_create(p_own_btn);
    lv_obj_set_style_text_color(ol, lv_color_hex(THEME_TEXT_HI), 0);
    lv_label_set_text(ol, tr("Eigen link gebruiken", "Use an own link"));
    lv_obj_center(ol);
    forget_on_delete(p_own_btn, &p_own_btn);
    forget_on_delete(p_list, &p_list); forget_on_delete(p_search, &p_search);
    forget_on_delete(p_filter, &p_filter); forget_on_delete(p_note, &p_note);
    pick_fill();
}

/* ---- Tab Mijn bakken ---- */

#define BIN_ROW_H 56
#define BIN_ICON  48
static waste_kind_row_t w_kinds[WASTE_KINDS_MAX];
SW_STATIC lv_obj_t * w_bin_sw[WASTE_KINDS_MAX];
static int w_kinds_n = 0;

static void bin_look(int i) {                                  /* a bin that is off is greyed, its switch is not */
    lv_obj_t * row = lv_obj_get_parent(w_bin_sw[i]);
    lv_opa_t o = lv_obj_has_state(w_bin_sw[i], LV_STATE_CHECKED) ? LV_OPA_COVER : LV_OPA_40;
    for (uint32_t k = 0; k < lv_obj_get_child_cnt(row); k++)
        if (lv_obj_get_child(row, k) != w_bin_sw[i]) lv_obj_set_style_opa(lv_obj_get_child(row, k), o, 0);
}

static void on_bin(lv_event_t * e) {
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= w_kinds_n) return;
    waste_kind_set(w_kinds[i].label, lv_obj_has_state(w_bin_sw[i], LV_STATE_CHECKED));   /* saved when the window closes */
    bin_look(i);
}

static void bin_row(ui_form_t * f, int i) {
    int x, w;
    lv_obj_t * p = ui_form_custom(f, 1, BIN_ROW_H, &x, &w);
    lv_obj_t * row = lv_obj_create(p);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, SX(w), SY(BIN_ROW_H));
    lv_obj_align(row, LV_ALIGN_TOP_LEFT, SX(x), SY(f->y));
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t * ic = wasteicon_create(row, SY(BIN_ICON));
    wasteicon_set(ic, w_kinds[i].label, SY(BIN_ICON), 255);
    lv_obj_align(ic, LV_ALIGN_LEFT_MID, 0, 0);
    const int tx = BIN_ICON + 12, tw = w - tx - 80;
    char fit[60], when[48], sub[80];
    ui_text_fit(SF(18), SX(tw), w_kinds[i].label, fit, sizeof fit);
    waste_when_text(w_kinds[i].date, when, sizeof when);
    snprintf(sub, sizeof sub, tr("Volgende: %s", "Next: %s"), when);
    for (int k = 0; k < 2; k++) {
        lv_obj_t * l = lv_label_create(row);
        lv_obj_set_style_text_color(l, lv_color_hex(k ? THEME_TEXT_DIM : THEME_TEXT_HI), 0);
        lv_obj_set_style_text_font(l, k ? SF(14) : SF(18), 0);
        lv_label_set_text(l, k ? sub : fit);
        lv_obj_align(l, LV_ALIGN_LEFT_MID, SX(tx), k ? SY(12) : -SY(10));
    }
    lv_obj_t * sw = w_bin_sw[i] = lv_switch_create(row);
    if (waste_kind_on(w_kinds[i].label)) lv_obj_add_state(sw, LV_STATE_CHECKED);
    lv_obj_align(sw, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_add_event_cb(sw, on_bin, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)i);
    bin_look(i);
}

static void build_bins(void) {
    lv_obj_t * page = g_w_tabs.page[1];
    if (!page) return;
    lv_obj_clean(page);
    w_kinds_gen = waste_kinds_gen();
    w_kinds_n = waste_kinds(w_kinds, WASTE_KINDS_MAX);
    memset(w_bin_sw, 0, sizeof w_bin_sw);
    /* ten bins fit; a calendar with more (rare) makes this page scroll */
    if (w_kinds_n > 10) lv_obj_add_flag(page, LV_OBJ_FLAG_SCROLLABLE); else lv_obj_clear_flag(page, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(page, LV_DIR_VER);

    ui_form_t f = ui_form_begin(page, 0, 0, g_w_W);
    ui_form_t g = ui_form_group_begin(&f, 1, tr("WELKE BAKKEN HEB JE?", "WHICH BINS DO YOU HAVE?"));
    if (w_kinds_n) {
        ui_form_note(&g, tr("Een bak die je uitzet, zie je nergens meer op de Toon. Komt er iets nieuws in je kalender, dan staat dat vanzelf aan.",
                            "A bin you switch off is not shown anywhere on the Toon. Something new in your calendar is on by itself."));
        ui_form_cols(&g, 2);
        for (int i = 0; i < w_kinds_n; i++) bin_row(&g, i);
        ui_form_cols(&g, 1);
    } else if (settings.client_mode && !waste_has_source()) {
        ui_form_note(&g, tr("Deze Toon krijgt de ophaaldagen van je hoofd-Toon. Kies daar welke bakken je hebt.",
                            "This Toon gets the pickup days from your main Toon. Choose there which bins you have."));
    } else {
        ui_form_note(&g, tr("Er zijn nog geen ophaaldagen. Vul eerst je gegevens in bij Afvalkalender; daarna staan je bakken hier.",
                            "There are no pickup days yet. Fill in your details at Waste calendar first; your bins are listed here after that."));
    }
    ui_form_group_end(&g);
    ui_form_end(&f);
}

/* ---- Tab Meldingen ophaaldag ---- */

static int dim_block_on(void) { return g_dim_blocks[DB_WASTE].visible; }

static void on_open_dim_layout(lv_event_t * e) {
    (void)e;
    screen_settings_close_modals();                 /* the editor is a screen: leave the Settings windows first */
    screen_dim_layout_editor_show();
}

static int mode_of_settings(void) { return !settings.show_dim_waste ? 0 : settings.dim_waste_lead_days <= 0 ? 1 : 2; }

static void note_refresh(void) {
    if (!w_note) return;
    int mode = mode_of_settings(), h = settings.dim_waste_hour;
    char b[200];
    static const char * nl[7] = { "maandag", "dinsdag", "woensdag", "donderdag", "vrijdag", "zaterdag", "zondag" };
    static const char * en[7] = { "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday", "Sunday" };
    if (mode == 0) snprintf(b, sizeof b, "%s", tr("Het afval staat niet op het dimscherm.", "Waste is not shown on the dim screen."));
    else if (mode == 1) snprintf(b, sizeof b, tr("De eerstvolgende ophaaldag staat er steeds, tot %02d:00 op de ophaaldag zelf.",
                                                 "The next pickup is always shown, until %02d:00 on the pickup day itself."), h);
    else {
        int d = settings.dim_waste_lead_days;
        int start = ((1 - d) % 7 + 7) % 7;                          /* a pickup on Tuesday (index 1) */
        const char * const * dn = settings.language == LANG_NL ? nl : en;
        snprintf(b, sizeof b, tr("Zichtbaar van %s %02d:00 tot %s %02d:00, voor een ophaaldag op %s.",
                                 "Shown from %s %02d:00 until %s %02d:00, for a pickup on %s."), dn[start], h, dn[1], h, dn[1]);
    }
    lv_label_set_text(w_note, b);
}

static void dim_refresh(void) {
    int mode = mode_of_settings();
    int usable = dim_block_on();
    if (w_ch_mode) ui_form_enable(lv_obj_get_parent(w_ch_mode), usable);
    if (w_ch_days) ui_form_enable(lv_obj_get_parent(w_ch_days), usable && mode == 2);
    if (w_hour_box) ui_form_enable(w_hour_box, usable && mode != 0);
    note_refresh();
}

static void on_mode(lv_event_t * e) {
    int sel = ui_form_modes_get(lv_event_get_target(e));
    if (sel == 0) settings.show_dim_waste = 0;
    else if (sel == 1) { settings.show_dim_waste = 1; settings.dim_waste_lead_days = 0; }
    else {
        settings.show_dim_waste = 1;
        if (settings.dim_waste_lead_days <= 0) settings.dim_waste_lead_days = 2;
        if (w_ch_days) ui_form_modes_set(w_ch_days, settings.dim_waste_lead_days - 1);
    }
    if (settings.show_dim_waste) waste_ensure_started();
    dim_refresh();
}
static void on_days(lv_event_t * e) {
    int sel = ui_form_modes_get(lv_event_get_target(e));
    if (sel < 0 || sel > 6) return;
    settings.show_dim_waste = 1;
    settings.dim_waste_lead_days = sel + 1;
    dim_refresh();
}
static void on_hour(lv_event_t * e) {
    settings.dim_waste_hour = ui_form_stepper_get(lv_event_get_target(e));
    note_refresh();
}

static void build_alerts(lv_obj_t * page, int W) {
    ui_form_t f = ui_form_begin(page, 0, 0, W);
    ui_form_t g = ui_form_group_begin(&f, 1, tr("MELDINGEN OPHAALDAG", "PICKUP ALERTS"));
    if (!dim_block_on()) {
        lv_obj_t * w = ui_form_note(&g, tr("Blok Afval staat niet op het dimscherm.", "The Waste block is not on the dim screen."));
        lv_obj_set_style_text_color(w, lv_color_hex(UI_AMBER), 0);
        ui_form_btn_t db[1] = { { tr("Dim-indeling openen", "Open the dim layout"), 260, on_open_dim_layout, NULL, UI_FORM_BTN_SEC } };
        ui_form_buttons_left(&g, db, 1, NULL);
    }
    static const char * mn[3], * dn[7];
    mn[0] = tr("Nooit", "Never"); mn[1] = tr("Altijd", "Always"); mn[2] = tr("Dagen vooraf", "Days ahead");
    static const char * dig[7] = { "1", "2", "3", "4", "5", "6", "7" };
    for (int i = 0; i < 7; i++) dn[i] = dig[i];
    int mode = mode_of_settings();
    w_ch_mode = ui_form_choice(&g, 1, tr("Op het dimscherm tonen", "Show on the dim screen"), mn, 3, mode, on_mode, NULL);
    int dsel = settings.dim_waste_lead_days >= 1 && settings.dim_waste_lead_days <= 7 ? settings.dim_waste_lead_days - 1 : -1;
    w_ch_days = ui_form_choice(&g, 1, tr("Hoeveel dagen vooraf", "How many days ahead"), dn, 7, dsel, on_days, NULL);
    w_note = ui_form_note(&g, "");
    w_roller = ui_form_stepper(&g, 1, tr("Vanaf en tot hoe laat (op de ophaaldag)", "From and until what time (on the pickup day)"), 0, 23,
                               settings.dim_waste_hour >= 0 && settings.dim_waste_hour <= 23 ? settings.dim_waste_hour : 18, 1, "%02d:00",
                               on_hour, NULL);
    w_hour_box = w_roller;                                     /* label, - , value and + */
    forget_on_delete(w_ch_mode, &w_ch_mode); forget_on_delete(w_ch_days, &w_ch_days);
    forget_on_delete(w_roller, &w_roller); forget_on_delete(w_note, &w_note);
    forget_on_delete(w_hour_box, &w_hour_box);
    ui_form_group_end(&g);
    ui_form_end(&f);
    dim_refresh();
}

/* ---- the window ---- */

void open_waste_modal(lv_event_t * e) {
    (void)e;
    g_modal_wide = 1;
    lv_obj_t * p = modal_open(tr("Afval", "Waste"), 560);
    const int W = modal_form_w();
    g_w_W = W;
    lv_obj_clear_flag(p, LV_OBJ_FLAG_SCROLLABLE);             /* the page does not scroll: only the list in the chooser does */
    lv_obj_set_scrollbar_mode(p, LV_SCROLLBAR_MODE_OFF);
    modal_set_subtitle(tr("Wanneer de afvalbak aan de weg moet", "When the bins go out"));

    w_status = modal_status_create();
    if (w_status) lv_obj_add_event_cb(w_status, status_gone, LV_EVENT_DELETE, NULL);

    waste_prov_init();                                        /* the copy saved on the Toon: at once */
    waste_prov_refresh_async(0);                              /* and a fresh one on a thread of its own, at most once an hour */
    snprintf(w_sel, sizeof w_sel, "%s", settings.waste_plugin[0] ? settings.waste_plugin : "33");
    load_typed_from_settings();

    static const char * names[3];
    names[0] = tr("Afvalkalender", "Waste calendar"); names[1] = tr("Mijn bakken", "My bins"); names[2] = tr("Meldingen ophaaldag", "Pickup alerts");
    w_card = w_msg = w_ch_mode = w_ch_days = w_roller = w_note = NULL;
    ui_tabs_create(&g_w_tabs, p, 4, 70, W, DESIGN_VER - 70 - UI_TABS_OVER - 16, names, 3);   /* + the window's bottom room: no scrolling (as Scherm) */
    rebuild_tab1();
    build_bins();
    build_alerts(g_w_tabs.page[2], W);

    status_refresh();
    if (w_timer) lv_timer_del(w_timer);
    w_timer = lv_timer_create(status_tick, 1000, NULL);       /* not modal_timer: the chooser's close would stop that */
}

#ifdef SIM
/* The sim test (sim.c, `formstest`) reaches the controls of the Afval windows. which: 0 card, 1 message, 2 postcode,
 * 3 house number, 4 calendar number, 5 street, 6 city, 7 own link, 8 mode choice, 9 days choice, 10 roller, 11 note,
 * 12 chooser: search, 13 filter, 14 list, 15 note, 16 status label */
lv_obj_t * settings_waste_sim_obj(int which) {
    switch (which) {
    case 0: return w_card;      case 1: return w_msg;       case 2: return w_ta_zip;    case 3: return w_ta_nr;
    case 4: return w_ta_icsid;  case 5: return w_ta_street; case 6: return w_ta_city;   case 7: return w_ta_ics;
    case 8: return w_ch_mode;   case 9: return w_ch_days;   case 10: return w_roller;   case 11: return w_note;
    case 12: return p_search;   case 13: return p_filter;   case 14: return p_list;     case 15: return p_note;
    case 16: return w_status;   case 17: return p_own_btn;
    }
    return NULL;
}
lv_obj_t * settings_waste_sim_bin(int i) { return i >= 0 && i < w_kinds_n ? w_bin_sw[i] : NULL; }
void settings_waste_sim_tab(int i) { ui_tabs_select(&g_w_tabs, i); }
void settings_waste_sim_apply(void) { on_apply(NULL); }
void settings_waste_sim_picker(void) { open_picker(NULL); }
void settings_waste_sim_filter(int g) { if (p_filter) { ui_form_modes_set(p_filter, g); lv_event_send(p_filter, LV_EVENT_VALUE_CHANGED, NULL); } }
void settings_waste_sim_choose(int idx) { lv_obj_t * fake = NULL; (void)fake; snprintf(w_sel, sizeof w_sel, "%s", waste_prov_get(idx) ? waste_prov_get(idx)->id : w_sel); modal_close(NULL); rebuild_tab1(); }
void settings_waste_sim_choose_own(void) { snprintf(w_sel, sizeof w_sel, "0"); modal_close(NULL); rebuild_tab1(); }
const char * settings_waste_sim_sel(void) { return w_sel; }
void settings_waste_sim_status(void) { status_refresh(); }
void settings_waste_sim_hour_step(int d) { ui_form_stepper_step(w_roller, d); }
int settings_waste_sim_letter(char from, char to) { return ui_form_picklist_jump(p_list, from, to); }
void settings_waste_sim_poll(void) { status_tick(NULL); }
/* The simulator has no internet: a list of collectors as plugin_index.json has it (a selection), for screenshots. */
void settings_waste_sim_demo_list(void) {
    static const char * J =
        "{\"plugins\":[\n"
        "{\"friendlyName\":\"Alleen extra datums\", \"provider\":\"0\", \"data\": [], \"info\":\"Alleen extra datums\"},\n"
        "{\"friendlyName\":\"mijnafvalwijzer.nl\", \"provider\":\"1\", \"data\": [\"zipcode\",\"housenr\"], \"info\":\"Ophaaldata worden automatisch ingelezen na invoering postcode/huisnummer\"},\n"
        "{\"friendlyName\":\"deafvalapp.nl\", \"provider\":\"2\", \"data\": [\"zipcode\",\"housenr\"], \"info\":\"x\"},\n"
        "{\"friendlyName\":\"prezero.nl\", \"provider\":\"3\", \"data\": [\"ICSId\"], \"info\":\"x\"},\n"
        "{\"friendlyName\":\"cyclusnv.nl\", \"provider\":\"4\", \"data\": [\"ICSId\"], \"info\":\"x\"},\n"
        "{\"friendlyName\":\"katwijk.nl\", \"provider\":\"5\", \"data\": [], \"info\":\"Plugin voor katwijk.nl. Ophaaldata worden automatisch ingelezen na invoering van de volledige URL van de kalender achter de tag 'ICSUrl' in het bestand /mnt/data/tsc/wastecollection.userSettings.json)\"},\n"
        "{\"friendlyName\":\"hvcgroep.nl\", \"provider\":\"6\", \"data\": [\"ICSId\"], \"info\":\"x\"},\n"
        "{\"friendlyName\":\"iok.be\", \"provider\":\"9\", \"data\": [], \"info\":\"Plugin voor iok.be. De kalender moet handmatig worden gedownload van de website en gekopieerd naar de Toon als /root/waste/waste_calendar.ics Herhaal dit ieder jaar of zo vaak als nodig is.\"},\n"
        "{\"friendlyName\":\"limburg.net\", \"provider\":\"10\", \"data\": [\"city\",\"streetName\"], \"info\":\"Plugin voor limburg.net. De eerste letters van de straat voldoen\"},\n"
        "{\"friendlyName\":\"rova.nl\", \"provider\":\"14\", \"data\": [\"zipcode\",\"housenr\"], \"info\":\"x\"},\n"
        "{\"friendlyName\":\"afvalalert.nl\", \"provider\":\"15\", \"data\": [\"zipcode\",\"housenr\"], \"info\":\"x\"},\n"
        "{\"friendlyName\":\"almere.nl\", \"provider\":\"38\", \"data\": [\"zipcode\",\"housenr\"], \"info\":\"x\"},\n"
        "{\"friendlyName\":\"alphenaandenrijn.nl\", \"provider\":\"23\", \"data\": [\"ICSId\"], \"info\":\"x\"},\n"
        "{\"friendlyName\":\"altena.afvalstoffendienst.nl\", \"provider\":\"53\", \"data\": [\"zipcode\",\"housenr\"], \"info\":\"x\"},\n"
        "{\"friendlyName\":\"overige gemeentes\", \"provider\":\"33\", \"data\": [\"zipcode\",\"housenr\"], \"info\":\"Generiek\"},\n"
        "{\"friendlyName\":\"acv-afvalkalender.nl\", \"provider\":\"43\", \"data\": [\"zipcode\",\"housenr\"], \"info\":\"x\"}\n"
        "]}\n";
    waste_prov_parse(J);
}
#endif
