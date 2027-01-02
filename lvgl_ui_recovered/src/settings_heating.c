/*
 * settings_heating.c - the tabs Regeling and Comfort of the Settings window "Ketel" (settings_ketel.c).
 *
 *   Regeling  how the Toon drives the boiler (OpenTherm or Aan/Uit; a tap asks first, in a popup that
 *             explains both) and the heating installation (Verwarmingsinstallatie): Standaard, or
 *             Aangepast with a maximum water temperature and a maximum heating rate.
 *   Comfort   pre-heating (Voorverwarmen) and the correction of the room temperature the Toon measures
 *             ("Door Toon gemeten temperatuur corrigeren"). On ReToon the thermostat switch is here too.
 *
 * happ_thermstat owns all of these values (shared with qt-gui); nothing is stored here. A change is sent
 * at once (the boiler type, and what replaces own values of the installation, after a question), or 1 s after
 * the last tap on a - or +; a window that closes within that second sends it then (on_regeling_gone).
 * What the values do, read from happ_thermstat on a Toon 1 (docs/BACKLOG.md): the maximum water
 * temperature is a scale in the heating output and in the pre-heating time, not a hard limit; the heating
 * rate is stored and handed on, a calculation that uses it was not found. Moved out of screen_settings.c
 * (#104); the shared window helpers are in settings_internal.h.
 */
#include "screens.h"
#include "platform.h"
#include "display.h"
#include "settings.h"
#include "theme.h"
#include "i18n.h"
#include "boxtalk.h"
#include "thermostat.h"
#include "retoon_bridge.h"   /* retoon_hvac, retoon_ch_curve_text */
#include "retoon_hvac_ui.h"
#include "ui_lazy.h"        /* ui_label_set_text */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "settings_internal.h"
#include "ui_form.h"

#define DEG "\xC2\xB0"

/* ---- what can be changed here ---- */

/* Heating settings that can't be changed here, so they show read-only:
 *   - a client whose master doesn't take them (a stock master, or FreeToon before /api/heating); a client
 *     with a FreeToon master changes the master's, through boxtalk.c (heat_readonly);
 *   - ReToon: the correction, pre-heating and the installation are written into its thermostat.json
 *     (thermostat.c). */
static int heat_readonly(void) {
    return settings.client_mode && !boxtalk_heating_remote();
}
static const char * heat_readonly_text(void) {
    return (platform_is_retoon() && !settings.client_mode) ? tr("Geregeld door ReToon", "Managed by ReToon")
                                                           : tr("Beheerd door Master", "Managed by Master");
}
/* this Toon's own ReToon: thermostat.json, 20..80 C (thermostat.c) */
static int ch_retoon(void) { return platform_is_retoon() && !settings.client_mode; }
static int ch_tmin(void) { return ch_retoon() ? 20 : 6; }
static int ch_tmax(void) { return ch_retoon() ? 80 : 90; }
/* ReToon takes -5.0 .. 5.0, happ_thermstat (qt-gui's range) -6.0 .. 6.0; in tenths */
static int offset_range(void) { return ch_retoon() ? 50 : 60; }

/* ==================================================================== Regeling ===== */

static lv_obj_t * r_mode, * r_status, * r_water, * r_std_note, * r_st_temp, * r_st_rate, * r_adv_note, * r_otgw_note;
static lv_obj_t * r_dlg;                  /* the question of the boiler type (while it is open) */
static int  r_y_std, r_y_adv;             /* where the amber OTGW note goes: under the Standaard / Aangepast text */
static int  r_ch_want;                    /* the installation waiting for the answer: CH_INST_STANDARD / _MANUAL */
static int  r_pending = -1;               /* the boiler type waiting for the answer: 0 OpenTherm, 1 Aan/Uit */
static int  r_ot_check = -1;              /* seconds left of the check after a switch to OpenTherm */
static int  r_ot_err_show;                /* seconds the "put back to Aan/Uit" message stays */
static int  ch_type = CH_INST_STANDARD, ch_temp = 90, ch_rate = 3;
static int  ch_dirty;                     /* ticks (500 ms) until the stepper values are sent */
static int  ch_shown = -2;                /* what the controls show, to repaint only on a change */

static int boiler_now(void) { return toon_state.boiler_type == 1 ? 1 : 0; }

/* The explaining question before the boiler type changes. "Behoud X" leaves it, the red button changes it. */
static void mode_paint(void);
static void on_mode_yes(lv_event_t * e) {
    (void)e;
    if (r_pending != 0 && r_pending != 1) return;
    thermostat_set_boiler_type(r_pending);
    if (r_pending == 0) {
        /* A switch to OpenTherm: check for 35 s that the boiler answers; happ_thermstat takes up to ~30 s to give up
         * when no OpenTherm boiler is there. Without an answer the Toon goes back to Aan/Uit (below, in the tick). */
        r_ot_check = 35;
        r_ot_err_show = 0;
        toon_state.ot_comm_error = 0;
    } else {
        r_ot_check = -1;
        r_ot_err_show = 0;
    }
    r_pending = -1;
    r_dlg = NULL;
    mode_paint();
}

static void on_mode(lv_event_t * e) {
    (void)e;
    int want = ui_form_modes_get(r_mode);                 /* 0 OpenTherm, 1 Aan/Uit */
    int now = boiler_now();
    ui_form_modes_set(r_mode, now);                       /* it stays as it is until the question is answered */
    if (want == now || heat_readonly() || !cur_modal) return;
    if (want == 1 && settings_ketel_otgw_running()) return;   /* an OTGW always speaks OpenTherm */
    r_pending = want;
    const char * terms[2] = { "OpenTherm", tr("Aan/Uit", "On/Off") };
    const char * tx[2];
    tx[0] = tr("de Toon vraagt de ketel om een temperatuur en leest zijn status.",
               "the Toon asks the boiler for a temperature and reads its state.");
    if (want == 1) {
        tx[1] = tr("de Toon schakelt de ketel alleen Aan/Uit. Kies dit als je ketel geen OpenTherm heeft.",
                   "the Toon only switches the boiler on and off. Pick this if your boiler has no OpenTherm.");
        r_dlg = ui_form_dialog_terms(cur_modal, tr("Ketel aansturen met Aan/Uit?", "Drive the boiler with On/Off?"), terms, tx, 2,
                  tr("Werkt de verwarming hierna niet meer goed, zet de instelling dan terug op OpenTherm.",
                     "If the heating does not work well after this, set it back to OpenTherm."),
                  tr("Behoud OpenTherm", "Keep OpenTherm"), tr("Gebruik Aan/Uit", "Use On/Off"), UI_BAD_BG, on_mode_yes, NULL);
    } else {
        tx[1] = tr("de Toon schakelt de ketel alleen Aan/Uit.", "the Toon only switches the boiler on and off.");
        r_dlg = ui_form_dialog_terms(cur_modal, tr("Ketel aansturen met OpenTherm?", "Drive the boiler with OpenTherm?"), terms, tx, 2,
                  tr("Kies OpenTherm als de Toon-keteladapter op de OpenTherm-aansluiting van je ketel zit. Werkt de verwarming hierna "
                     "niet meer goed, zet de instelling dan terug op Aan/Uit.",
                     "Pick OpenTherm if the Toon boiler adapter is on the OpenTherm connection of your boiler. If the heating does not "
                     "work well after this, set it back to On/Off."),
                  tr("Behoud Aan/Uit", "Keep On/Off"), tr("Gebruik OpenTherm", "Use OpenTherm"), UI_BAD_BG, on_mode_yes, NULL);
    }
}

/* Light the running way: 0 Standaard, 1 Aangepast, -1 neither (ReToon's heating curve, or not known yet). */
static void water_show(int sel) {
    if (sel < 0) ui_form_modes_none(r_water); else ui_form_modes_set(r_water, sel);
}

/* The Verwarmingsinstallatie: send what the choice and the steppers say. */
static void ch_send(void) {
    if (heat_readonly()) return;
    thermostat_set_ch_settings(ch_type, ch_temp, ch_rate);
    ch_dirty = 0;
    ch_shown = -2;                                        /* repaint from the read-back */
}

static void ch_change(int type) {
    ch_type = type;
    ch_temp = type == CH_INST_MANUAL || ch_retoon() ? 80 : 90;   /* 80: qt-gui's starting point for Handmatig */
    ch_rate = 3;
    ui_form_stepper_set(r_st_temp, ch_temp);
    ui_form_stepper_set(r_st_rate, ch_rate);
    ch_send();
}
static void on_ch_yes(lv_event_t * e) { (void)e; r_dlg = NULL; ch_change(r_ch_want); }

/* Standaard to Aangepast is sent at once. What would lose something asks first: Aangepast to Standaard forgets the own
 * values (a low maximum for floor heating becomes 90 degrees), and either of them replaces ReToon's heating curve. */
static void on_ch_type(lv_event_t * e) {
    (void)e;
    int sel = ui_form_modes_get(r_water);                 /* 0 Standaard, 1 Aangepast */
    int ok = toon_state.ch_inst_valid;
    int curve = ok && toon_state.ch_heating_type == CH_INST_CURVE;
    int now = !ok || curve ? -1 : toon_state.ch_heating_type == CH_INST_MANUAL ? 1 : 0;
    if (sel == now) return;
    water_show(now);                                      /* it stays as it is until it is sent */
    if (heat_readonly() || !cur_modal) return;
    if (!ok) { thermostat_get_ch_settings(); return; }    /* not known yet what would be replaced */
    r_ch_want = sel == 1 ? CH_INST_MANUAL : CH_INST_STANDARD;
    if (now == 0) { water_show(sel); ch_change(r_ch_want); return; }
    char b[320];
    const char * yes = sel == 1 ? tr("Gebruik Aangepast", "Use Custom") : tr("Gebruik Standaard", "Use Default");
    if (curve) {
        char c[48];
        retoon_ch_curve_text(c, sizeof c);
        snprintf(b, sizeof b, tr("Nu bepaalt de stooklijn van ReToon (%s) hoe warm het water wordt. Met %s vervalt die.",
                                 "Now ReToon's heating curve (%s) sets how warm the water gets. %s replaces it."),
                 c, sel == 1 ? tr("Aangepast", "Custom") : tr("Standaard", "Default"));
        r_dlg = ui_form_dialog(cur_modal, tr("Stooklijn van ReToon vervangen?", "Replace ReToon's heating curve?"), b,
                               tr("Behoud stooklijn", "Keep the curve"), yes, UI_BAD_BG, on_ch_yes, NULL);
        return;
    }
    int n = snprintf(b, sizeof b, tr("Nu: water maximaal %d" DEG ", opwarmen maximaal %d" DEG " per uur.\n",
                                     "Now: water at most %d" DEG ", heating at most %d" DEG " per hour.\n"), ch_temp, ch_rate);
    snprintf(b + n, sizeof b - (size_t)n, "%s", ch_retoon()
        ? tr("Met Standaard geldt het maximum van de ketel zelf, en opwarmen met maximaal 3" DEG " per uur. "
             "Je eigen waarden worden niet bewaard.",
             "With Default the boiler's own maximum counts, and heating at most 3" DEG " per hour. Your own values are not kept.")
        : tr("Met Standaard mag het water maximaal 90" DEG " worden, en opwarmen met maximaal 3" DEG " per uur. "
             "Je eigen waarden worden niet bewaard.",
             "With Default the water may reach 90" DEG " at most, heating at most 3" DEG " per hour. Your own values are not kept."));
    r_dlg = ui_form_dialog(cur_modal, tr("Je eigen waarden vervangen?", "Replace your own values?"), b,
                           tr("Behoud Aangepast", "Keep Custom"), yes, UI_BAD_BG, on_ch_yes, NULL);
}

static void on_ch_step(lv_event_t * e) {
    (void)e;
    ch_temp = ui_form_stepper_get(r_st_temp);
    ch_rate = ui_form_stepper_get(r_st_rate);
    ch_type = CH_INST_MANUAL;
    ch_dirty = 2;                                         /* 1 s after the last tap */
}

/* Show what the state says: the choice, the steppers, which texts are visible. */
static void regeling_paint(void) {
    int ok = toon_state.ch_inst_valid;
    int man = ok && toon_state.ch_heating_type == CH_INST_MANUAL;
    int curve = ok && toon_state.ch_heating_type == CH_INST_CURVE;
    int key = ok ? toon_state.ch_heating_type * 10000 + (int)(toon_state.ch_max_temp + 0.5f) * 100 + (int)(toon_state.ch_max_rate + 0.5f) : -1;
    int otgw = settings_ketel_otgw_running();
    int ro = heat_readonly();
    if (ch_dirty == 0 && key != ch_shown) {
        ch_shown = key;
        if (ok) {
            ch_type = toon_state.ch_heating_type == CH_INST_MANUAL ? CH_INST_MANUAL : CH_INST_STANDARD;
            ch_temp = (int)(toon_state.ch_max_temp + 0.5f);
            ch_rate = (int)(toon_state.ch_max_rate + 0.5f);
            if (ch_temp < ch_tmin()) ch_temp = ch_tmin();
            if (ch_temp > ch_tmax()) ch_temp = ch_tmax();
            if (ch_rate < 1) ch_rate = 1;
            if (ch_rate > 8) ch_rate = 8;
            ui_form_stepper_set(r_st_temp, ch_temp);
            ui_form_stepper_set(r_st_rate, ch_rate);
        }
        water_show(!ok || curve ? -1 : man ? 1 : 0);
    }
    /* texts of the two ways */
    if (man) { lv_obj_add_flag(r_std_note, LV_OBJ_FLAG_HIDDEN);   lv_obj_clear_flag(r_st_temp, LV_OBJ_FLAG_HIDDEN);
               lv_obj_clear_flag(r_st_rate, LV_OBJ_FLAG_HIDDEN);  lv_obj_clear_flag(r_adv_note, LV_OBJ_FLAG_HIDDEN); }
    else     { lv_obj_clear_flag(r_std_note, LV_OBJ_FLAG_HIDDEN); lv_obj_add_flag(r_st_temp, LV_OBJ_FLAG_HIDDEN);
               lv_obj_add_flag(r_st_rate, LV_OBJ_FLAG_HIDDEN);    lv_obj_add_flag(r_adv_note, LV_OBJ_FLAG_HIDDEN); }
    char b[200];
    if (ro)          snprintf(b, sizeof b, "%s", heat_readonly_text());
    else if (!ok)    snprintf(b, sizeof b, "%s", tr("Gegevens ophalen...", "Fetching the settings..."));
    else if (curve) {
        char c[48];
        retoon_ch_curve_text(c, sizeof c);
        snprintf(b, sizeof b, tr("Nu: de stooklijn van ReToon (%s). Standaard of Aangepast kiezen vervangt die.",
                                 "Now: ReToon's heating curve (%s). Choosing Default or Custom replaces it."), c);
    } else if (ch_retoon())
        snprintf(b, sizeof b, "%s", tr("Standaard: het maximum van de ketel zelf, opwarmen maximaal 3" DEG " per uur.",
                                      "Default: the boiler's own maximum, heating at most 3" DEG " per hour."));
    else
        snprintf(b, sizeof b, "%s", tr("Standaard: het water mag maximaal 90" DEG " worden, opwarmen maximaal 3" DEG " per uur.",
                                      "Default: the water may reach 90" DEG " at most, heating at most 3" DEG " per hour."));
    ui_label_set_text(r_std_note, b);
    ui_form_enable(r_water, !ro);
    ui_form_enable(r_st_temp, !ro);
    ui_form_enable(r_st_rate, !ro);
    /* the amber note for an OTGW sits under the text of the way that is shown */
    if (otgw) { lv_obj_clear_flag(r_otgw_note, LV_OBJ_FLAG_HIDDEN); lv_obj_set_y(r_otgw_note, SY(man ? r_y_adv : r_y_std)); }
    else        lv_obj_add_flag(r_otgw_note, LV_OBJ_FLAG_HIDDEN);
}

/* The line under the boiler choice and the choice itself. */
static void mode_paint(void) {
    int otgw = settings_ketel_otgw_running();
    int now = boiler_now();
    if (ui_form_modes_get(r_mode) != now) ui_form_modes_set(r_mode, now);
    /* with an OTGW only OpenTherm: the other button is dim and takes no tap */
    lv_obj_t * off = lv_obj_get_child(r_mode, 1);
    if (off) {
        lv_obj_set_style_opa(off, otgw ? LV_OPA_40 : LV_OPA_COVER, 0);
        if (otgw) lv_obj_clear_flag(off, LV_OBJ_FLAG_CLICKABLE); else lv_obj_add_flag(off, LV_OBJ_FLAG_CLICKABLE);
    }
    char b[160];
    uint32_t col = THEME_TEXT_DIM;
    if (otgw && r_ot_err_show == 0)
        snprintf(b, sizeof b, "%s", tr("Met een OTGW-kastje is dit altijd OpenTherm. Aan/Uit kan alleen met de Toon-keteladapter.",
                                      "With an OTGW box this is always OpenTherm. On/Off only works with the Toon boiler adapter."));
    else if (r_ot_err_show > 0) {
        snprintf(b, sizeof b, "%s", tr("Geen antwoord van de ketel: teruggezet naar Aan/Uit.", "No answer from the boiler: set back to On/Off."));
        col = UI_AMBER;
    } else if (r_ot_check > 0)
        snprintf(b, sizeof b, tr("OpenTherm-ketel zoeken... (%d s)", "Looking for an OpenTherm boiler... (%d s)"), r_ot_check);
    else if (toon_state.boiler_type == 0)
        snprintf(b, sizeof b, tr("Nu: OpenTherm, modulatie %d%%, verbinding met de ketel %s.", "Now: OpenTherm, modulation %d%%, link to the boiler %s."),
                 (int)toon_state.modulation_level, toon_state.ot_comm_error ? tr("storing", "fault") : tr("goed", "good"));
    else if (toon_state.boiler_type == 1)
        snprintf(b, sizeof b, "%s", tr("Nu: Aan/Uit.", "Now: On/Off."));
    else
        snprintf(b, sizeof b, "%s", tr("Nu: nog onbekend.", "Now: not known yet."));
    ui_label_set_text(r_status, b);
    lv_obj_set_style_text_color(r_status, lv_color_hex(col), 0);
}

static void regeling_tick(void) {
    /* One second of the check per two ticks of 500 ms. */
    static int half;
    if (++half % 2 == 0) {
        if (r_ot_err_show > 0) r_ot_err_show--;
        else if (r_ot_check > 0) r_ot_check--;
        else if (r_ot_check == 0) {
            r_ot_check = -1;
            /* The automatic move back to Aan/Uit only happens at the end of the check that follows the user's own switch to
             * OpenTherm. Any other OpenTherm error is only shown, the setting is left alone: it used to switch an OpenTherm
             * boiler off for good at a short hiccup (field report). */
            if (toon_state.ot_comm_error != 0) {
                r_ot_err_show = 6;
                thermostat_set_boiler_type(1);
                toon_state.boiler_type = 1;                /* show it now, before happ_thermstat's read-back */
            }
        }
    }
    if (ch_dirty > 0 && --ch_dirty == 0) ch_send();
    mode_paint();
    regeling_paint();
}

/* The window closes (or a new one opens) within the second after a tap: send it now, it would be lost. */
static void regeling_flush(void) { if (ch_dirty > 0) ch_send(); }
static void on_regeling_gone(lv_event_t * e) { (void)e; regeling_flush(); }

void ketel_regeling_build(lv_obj_t * page, int W) {
    regeling_flush();
    lv_obj_add_event_cb(page, on_regeling_gone, LV_EVENT_DELETE, NULL);
    r_pending = -1; r_ot_check = -1; r_ot_err_show = 0; r_dlg = NULL;
    ch_dirty = 0; ch_shown = -2;
    ui_form_t f = ui_form_begin(page, 0, 0, W);
    static const char * mnames[2];
    mnames[0] = "OpenTherm";
    mnames[1] = tr("Aan/Uit", "On/Off");
    r_mode = ui_form_choice(&f, 1, tr("Hoe stuurt de Toon de ketel aan?", "How does the Toon drive the boiler?"),
                            mnames, 2, boiler_now(), on_mode, NULL);
    r_status = ui_form_note(&f, "");
    int y = ui_form_end(&f);
    ui_form_t w = ui_form_begin(page, 0, y, W);
    static const char * wnames[2];
    wnames[0] = tr("Standaard", "Default");
    wnames[1] = tr("Aangepast", "Custom");
    r_water = ui_form_choice(&w, 1, tr("Maximale watertemperatuur", "Maximum water temperature"), wnames, 2, 0, on_ch_type, NULL);
    y = ui_form_end(&w);
    /* "Standaard": one line of text; "Aangepast": the two steppers and a text; one of them is shown */
    ui_form_t s = ui_form_begin(page, 0, y, W);
    r_std_note = ui_form_note(&s, "x");
    r_y_std = ui_form_end(&s) - 6;
    ui_form_t a = ui_form_begin(page, 0, y, W);
    ui_form_cols(&a, 2);
    r_st_temp = ui_form_stepper(&a, 1, tr("Water maximaal", "Water at most"), ch_tmin(), ch_tmax(), 60, 0,
                                "%d" DEG, on_ch_step, NULL);
    r_st_rate = ui_form_stepper(&a, 1, tr("Opwarmen maximaal", "Heating at most"), 1, 8, 3, 0,
                                tr("%d" DEG " per uur", "%d" DEG " per hour"), on_ch_step, NULL);
    ui_form_cols(&a, 1);
    r_adv_note = ui_form_note(&a, tr("Een lager maximum kan gas besparen, bijvoorbeeld bij vloerverwarming (40 tot 55" DEG ").",
                                     "A lower maximum can save gas, for example with floor heating (40 to 55" DEG ")."));
    r_y_adv = ui_form_end(&a) - 6;
    ui_form_t o = ui_form_begin(page, 0, r_y_std, W);
    r_otgw_note = ui_form_note(&o, tr("Via OTGW nog niet getest: het kastje geeft dit maximum niet apart door aan de ketel.",
                                      "Not tested through an OTGW yet: the box does not pass this maximum on to the boiler separately."));
    lv_obj_set_style_text_color(r_otgw_note, lv_color_hex(UI_AMBER), 0);
    ui_form_end(&o);
    if (!heat_readonly()) thermostat_get_ch_settings();
    boxtalk_get_boiler_type();
    mode_paint();
    regeling_paint();
}

/* ===================================================================== Comfort ===== */

static lv_obj_t * c_sw_pre, * c_pre_label, * c_sw_hvac;
static lv_obj_t * c_corr_sw, * c_corr_step, * c_res_meet, * c_res_show, * c_res_arrow, * c_res_note;
static lv_obj_t * c_res_cap1, * c_res_cap2;
static int  c_on;                       /* the correction switch: on while the value is not 0 or the user switched it on */
static int  c_last = 0;                 /* the last value that was not 0 (tenths), for switching on again */
static int  c_corr_dirty;               /* ticks until the stepper value is sent */
/* After a send the window shows what was sent, not what comes in: the sensor value follows later, and ReToon still reports
 * the old correction for about 10 s (retoon/climate). In ticks of 500 ms; 0 after a failed send: then the real value shows. */
#define CORR_HOLD 60
static int  c_hold;
static int  c_sent;                     /* the correction that was sent last (tenths) */
static int  c_raw_x100 = -99999;        /* what the Toon measures, without the correction */
static int  c_pre_shown = -1;

static int offset_tenths_now(void) {
    float o = toon_state.temp_offset;
    return (int)(o * 10.0f + (o < 0 ? -0.5f : 0.5f));
}

static void hvac_sync(void) {
    if (!c_sw_hvac || !lv_obj_is_valid(c_sw_hvac)) return;
    int hv = retoon_hvac();
    if ((hv != 0) != lv_obj_has_state(c_sw_hvac, LV_STATE_CHECKED)) {
        if (hv != 0) lv_obj_add_state(c_sw_hvac, LV_STATE_CHECKED);
        else         lv_obj_clear_state(c_sw_hvac, LV_STATE_CHECKED);
    }
    ui_form_enable(lv_obj_get_parent(c_sw_hvac), retoon_bridge_connected());
}
/* The switch shows what ReToon reports; a tap only asks (confirm dialog). */
static void on_hvac_switch(lv_event_t * e) {
    int want = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    hvac_sync();                              /* back to the real state until confirmed */
    rt_hvac_confirm_open(want, hvac_sync);
}

static void on_pre(lv_event_t * e) {
    (void)e;
    if (!c_sw_pre) return;
    thermostat_set_preheating(lv_obj_has_state(c_sw_pre, LV_STATE_CHECKED));
    c_pre_shown = -1;                         /* if the send failed, toon_state is unchanged and this flips it back */
}

/* One tap on - or + of the thermostat, in tenths of a degree. */
static const int STEP_T[3] = { 1, 5, 10 };
static void on_sp_step(lv_event_t * e) {
    int i = ui_form_modes_get(lv_event_get_target(e));
    if (i < 0 || i > 2 || settings.setpoint_step == STEP_T[i]) return;
    settings.setpoint_step = STEP_T[i];
    settings_save();
}

/* The two numbers of the result: what the Toon measures and what the screen shows. */
static void corr_result(void) {
    char b[24];
    if (!toon_state.temp_offset_valid || c_raw_x100 == -99999) {
        ui_label_set_text(c_res_meet, "-");
        ui_label_set_text(c_res_show, "-");
        return;
    }
    int val = c_on ? ui_form_stepper_get(c_corr_step) : 0;        /* tenths */
    int shown = c_raw_x100 / 10 + val;                            /* tenths */
    snprintf(b, sizeof b, "%d.%d" DEG, c_raw_x100 / 100, abs((c_raw_x100 / 10) % 10));
    ui_label_set_text(c_res_meet, b);
    snprintf(b, sizeof b, "%d.%d" DEG, shown / 10, abs(shown % 10));
    ui_label_set_text(c_res_show, b);
}

static void corr_enable(void) {
    int ro = heat_readonly();
    int ok = toon_state.temp_offset_valid && !ro;
    ui_form_enable(c_corr_step, c_on && ok);
    ui_form_enable(c_res_meet, c_on && ok);
    ui_form_enable(c_res_show, c_on && ok);
    ui_form_enable(c_res_arrow, c_on && ok);
    ui_form_enable(c_res_cap1, c_on && ok);
    ui_form_enable(c_res_cap2, c_on && ok);
    ui_form_enable(c_res_note, c_on && ok);
    if (c_corr_sw) {
        if (ro || !toon_state.temp_offset_valid) lv_obj_add_state(c_corr_sw, LV_STATE_DISABLED);
        else                                     lv_obj_clear_state(c_corr_sw, LV_STATE_DISABLED);
        if (c_on) lv_obj_add_state(c_corr_sw, LV_STATE_CHECKED); else lv_obj_clear_state(c_corr_sw, LV_STATE_CHECKED);
    }
}

static void corr_send(void) {
    c_corr_dirty = 0;
    if (heat_readonly()) return;
    int v = c_on ? ui_form_stepper_get(c_corr_step) : 0;
    if (v == (c_hold > 0 ? c_sent : offset_tenths_now())) return;
    c_sent = v;
    c_hold = thermostat_set_temp_offset(v / 10.0f) == 0 ? CORR_HOLD : 0;
}

static void on_corr_switch(lv_event_t * e) {
    (void)e;
    c_on = lv_obj_has_state(c_corr_sw, LV_STATE_CHECKED) ? 1 : 0;
    if (c_on) {
        ui_form_stepper_set(c_corr_step, c_last);
    } else {
        int v = ui_form_stepper_get(c_corr_step);
        if (v != 0) c_last = v;
        ui_form_stepper_set(c_corr_step, 0);
    }
    corr_enable();
    corr_result();
    corr_send();                              /* off = 0.0 at once; on = the remembered value */
}

static void on_corr_step(lv_event_t * e) {
    (void)e;
    int v = ui_form_stepper_get(c_corr_step);
    if (v != 0) c_last = v;
    corr_result();
    c_corr_dirty = 2;                         /* 1 s after the last tap */
}

static void comfort_tick(void) {
    hvac_sync();
    /* pre-heating: the switch shows happ_thermstat's value; the label says when it is heating ahead right now */
    if (c_sw_pre) {
        int en = toon_state.preheating_enabled ? 1 : 0;
        int st = (en && boxtalk_preheat_shown()) ? 2 : en;
        if (heat_readonly()) {
            lv_obj_add_state(c_sw_pre, LV_STATE_DISABLED);
        } else if (st != c_pre_shown) {
            c_pre_shown = st;
            if (en) lv_obj_add_state(c_sw_pre, LV_STATE_CHECKED); else lv_obj_clear_state(c_sw_pre, LV_STATE_CHECKED);
            if (c_pre_label)
                lv_label_set_text(c_pre_label, st == 2 ? tr("Voorverwarmen (nu actief)", "Pre-heating (active now)")
                                                       : tr("Voorverwarmen", "Pre-heating"));
        }
    }
    /* the correction */
    if (c_corr_dirty > 0 && --c_corr_dirty == 0) corr_send();
    if (c_hold > 0) c_hold--;
    if (c_corr_dirty == 0 && c_hold == 0 && toon_state.temp_offset_valid) {
        int t = offset_tenths_now();
        if (t != 0) c_on = 1;
        if (c_on && ui_form_stepper_get(c_corr_step) != t) {
            ui_form_stepper_set(c_corr_step, t);
            if (t != 0) c_last = t;
        }
        /* what the Toon measures: the screen value minus the correction that is in it */
        c_raw_x100 = (int)(toon_state.indoor_temp * 100.0f + (toon_state.indoor_temp < 0 ? -0.5f : 0.5f)) - t * 10;
    }
    corr_enable();
    corr_result();
}

/* As regeling_flush(). The page tells it before its children go, so the stepper can still be read. */
static void comfort_flush(void) { if (c_corr_dirty > 0) corr_send(); }
static void on_comfort_gone(lv_event_t * e) { (void)e; comfort_flush(); }

void ketel_comfort_build(lv_obj_t * page, int W) {
    comfort_flush();
    lv_obj_add_event_cb(page, on_comfort_gone, LV_EVENT_DELETE, NULL);
    c_pre_shown = -1; c_corr_dirty = 0; c_hold = 0; c_raw_x100 = -99999; c_sw_hvac = NULL; c_pre_label = NULL;
    c_on = toon_state.temp_offset_valid && offset_tenths_now() != 0;
    ui_form_t f = ui_form_begin(page, 0, 0, W);
    if (rt_hvac_ui_active()) {                /* ReToon: its thermostat switch first */
        c_sw_hvac = ui_form_switch(&f, 1, tr("Verwarming (ReToon)", "Heating (ReToon)"), retoon_hvac() != 0, on_hvac_switch, NULL);
        hvac_sync();
    }
    c_sw_pre = ui_form_switch(&f, 1, tr("Voorverwarmen", "Pre-heating"), toon_state.preheating_enabled, on_pre, NULL);
    lv_obj_t * lab = lv_obj_get_child(lv_obj_get_parent(c_sw_pre), 0);
    if (lab && lv_obj_check_type(lab, &lv_label_class)) c_pre_label = lab;
    if (heat_readonly()) lv_obj_add_state(c_sw_pre, LV_STATE_DISABLED);
    ui_form_note(&f, heat_readonly()
        ? heat_readonly_text()
        : tr("Als bij het weekschema om 7:00 een temperatuur van 19.0" DEG " ingesteld is:\n"
             "Met Voorverwarmen zorgt Toon dat om 7:00 de temperatuur 19.0" DEG " is. Zonder Voorverwarmen start de ketel pas om 7:00 met stoken.",
             "If the schedule sets a temperature of 19.0" DEG " at 7:00:\n"
             "With Pre-heating the Toon makes sure it is 19.0" DEG " at 7:00. Without Pre-heating the boiler only starts heating at 7:00."));
    int y = ui_form_end(&f);

    /* the correction: one block; the switch and its line on top, the - value + at the left, what it does at the right */
    ui_form_t g0 = ui_form_begin(page, 0, y, W);
    ui_form_t g = ui_form_group_begin(&g0, 1, "");
    c_corr_sw = ui_form_toggle_sub(&g, 1, tr("Door Toon gemeten temperatuur corrigeren", "Correct the temperature the Toon measures"),
                                   tr("Zet de gemeten temperatuur hoger of lager.", "Set the measured temperature higher or lower."),
                                   c_on, on_corr_switch, NULL);
    ui_form_cols(&g, 2);
    int r = offset_range();
    c_corr_step = ui_form_stepper_big(&g, 1, NULL, -r, r, offset_tenths_now(), 0, "+%d.%d" DEG, on_corr_step, NULL);
    ui_form_stepper_cfg(c_corr_step, 1, 1);
    if (offset_tenths_now() != 0) c_last = offset_tenths_now();
    int cx, cw;
    lv_obj_t * par = ui_form_custom(&g, 1, UI_FORM_STEPPER_BIG_H, &cx, &cw);
    int cy = g.y;
    c_res_cap1 = lv_label_create(par);
    lv_label_set_text(c_res_cap1, tr("De Toon meet", "The Toon measures"));
    c_res_cap2 = lv_label_create(par);
    lv_label_set_text(c_res_cap2, tr("Scherm toont", "Screen shows"));
    c_res_arrow = lv_label_create(par);
    lv_label_set_text(c_res_arrow, ">");
    c_res_meet = lv_label_create(par);
    c_res_show = lv_label_create(par);
    lv_obj_t * cap[2] = { c_res_cap1, c_res_cap2 };
    for (int i = 0; i < 2; i++) {
        lv_obj_set_style_text_color(cap[i], lv_color_hex(THEME_TEXT_DIM), 0);
        lv_obj_set_style_text_font(cap[i], SF(14), 0);
    }
    lv_obj_t * val[3] = { c_res_meet, c_res_show, c_res_arrow };
    for (int i = 0; i < 3; i++) {
        lv_obj_set_style_text_color(val[i], lv_color_hex(i == 1 ? UI_OK : THEME_TEXT_HI), 0);
        lv_obj_set_style_text_font(val[i], SF(28), 0);
    }
    const int c2 = cx + cw * 55 / 100;
    lv_obj_align(c_res_cap1, LV_ALIGN_TOP_LEFT, SX(cx + 8), SY(cy));
    lv_obj_align(c_res_meet, LV_ALIGN_TOP_LEFT, SX(cx + 8), SY(cy + 20));
    lv_obj_align(c_res_arrow, LV_ALIGN_TOP_LEFT, SX(cx + cw * 36 / 100), SY(cy + 20));
    lv_obj_align(c_res_cap2, LV_ALIGN_TOP_LEFT, SX(c2), SY(cy));
    lv_obj_align(c_res_show, LV_ALIGN_TOP_LEFT, SX(c2), SY(cy + 20));
    ui_form_cols(&g, 1);
    c_res_note = ui_form_note(&g, tr("Toon gaat regelen op de temperatuur die het scherm toont.",
                                     "The Toon will control on the temperature the screen shows."));
    ui_form_group_end(&g);
    y = ui_form_end(&g0);

    static const char * const STEP_N[3] = { "0,1" DEG, "0,5" DEG, "1" DEG }, * const STEP_E[3] = { "0.1" DEG, "0.5" DEG, "1" DEG };
    ui_form_t h = ui_form_begin(page, 0, y, W);
    int st = thermostat_step();
    ui_form_choice(&h, 1, tr("Thermostaat: stap van - en +", "Thermostat: step of - and +"),
                   settings.language == LANG_EN ? STEP_E : STEP_N, 3, st == 1 ? 0 : st == 10 ? 2 : 1, on_sp_step, NULL);
    ui_form_end(&h);
    if (!heat_readonly() && (!platform_is_retoon() || settings.client_mode)) boxtalk_get_temp_offset();
    comfort_tick();
}

/* ======================================================================== tick ===== */

void ketel_heating_tick(void) {
    regeling_tick();
    comfort_tick();
}

#ifdef SIM
/* The sim tests reach the controls. Regeling: 0 boiler choice, 1 its line, 2 water choice, 3 water stepper, 4 rate stepper,
 * 5 Standaard text, 6 Aangepast text, 7 OTGW note, 8 the question (NULL when closed), 9 its "stay" button, 10 its red button.
 * Comfort: 20 pre-heating switch, 21 correction switch, 22 correction stepper, 23 measured, 24 shown, 25 last line. */
lv_obj_t * settings_heat_sim_obj(int which) {
    switch (which) {
    case 0: return r_mode;     case 1: return r_status;   case 2: return r_water;     case 3: return r_st_temp;
    case 4: return r_st_rate;  case 5: return r_std_note; case 6: return r_adv_note;  case 7: return r_otgw_note;
    case 8: return r_dlg && lv_obj_is_valid(r_dlg) ? r_dlg : NULL;
    case 9:  case 10: {
        lv_obj_t * d = r_dlg && lv_obj_is_valid(r_dlg) ? lv_obj_get_child(r_dlg, 0) : NULL;
        uint32_t n = d ? lv_obj_get_child_cnt(d) : 0;
        if (n < 3) return NULL;
        return which == 9 ? lv_obj_get_child(d, n - 2) : lv_obj_get_child(d, n - 1);
    }
    case 20: return c_sw_pre;  case 21: return c_corr_sw; case 22: return c_corr_step; case 23: return c_res_meet;
    case 24: return c_res_show; case 25: return c_res_note;
    }
    return NULL;
}
#endif
