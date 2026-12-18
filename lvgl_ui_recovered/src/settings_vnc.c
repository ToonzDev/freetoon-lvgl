/*
 * settings_vnc.c - Settings window "VNC schermovername": look at and control this screen from a computer
 * or phone (x11vnc on the Toon, started by toonvnc.sh; vnc_apply_state() in settings.c).
 *
 * The header switch is the enable switch of the whole function. "Vereis wachtwoord" works like "Inloggen vereist"
 * of Web access: off = x11vnc runs without a password (orange warning), the stored password is kept.
 * Nothing but the header switch is applied before "Opslaan": that button stores the choice and, when VNC is on,
 * restarts x11vnc with it.
 */
#include "screens.h"
#include "settings.h"
#include "display.h"
#include "theme.h"
#include "i18n.h"
#include "ui_form.h"
#include "ui_style.h"
#include "settings_internal.h"
#include <stdio.h>
#include <string.h>

#ifdef SIM
#define SV_STATIC          /* the sim test reaches these through settings_vnc_sim_obj() */
#else
#define SV_STATIC static
#endif
SV_STATIC lv_obj_t * sw_vnc_pw = NULL;      /* "Vereis wachtwoord" */
SV_STATIC lv_obj_t * ta_vnc_pw = NULL;      /* the password field */
SV_STATIC lv_obj_t * lbl_vnc_note = NULL;   /* what the switch means, in grey or orange */
SV_STATIC lv_obj_t * btn_vnc_save = NULL;

#define VNC_PASS_MAX 8                      /* VNC authentication only reads the first 8 characters */

static int vnc_pw_required(void) { return sw_vnc_pw && lv_obj_has_state(sw_vnc_pw, LV_STATE_CHECKED); }

/* The note under the field follows the switch: grey when a password is asked, orange when anyone can connect. */
static void vnc_refresh(int missing) {
    int req = vnc_pw_required();
    if (ta_vnc_pw) ui_form_enable(ta_vnc_pw, req);
    if (!lbl_vnc_note) return;
    if (!req) {
        lv_label_set_text(lbl_vnc_note, tr("Iedereen op je netwerk kan deze Toon zien en bedienen.",
                                           "Anyone on your network can see and control this Toon."));
        lv_obj_set_style_text_color(lbl_vnc_note, lv_color_hex(UI_AMBER), 0);
    } else if (missing) {
        lv_label_set_text(lbl_vnc_note, tr("Vul een wachtwoord in, of zet Vereis wachtwoord uit.",
                                           "Enter a password, or switch Require password off."));
        lv_obj_set_style_text_color(lbl_vnc_note, lv_color_hex(UI_AMBER), 0);
    } else {
        lv_label_set_text(lbl_vnc_note, tr("Je VNC-programma vraagt hierom als je verbindt.",
                                           "Your VNC app asks for this when you connect."));
        lv_obj_set_style_text_color(lbl_vnc_note, lv_color_hex(THEME_TEXT_DIM), 0);
    }
}

static void on_vnc_enable(lv_event_t * e) {
    settings.vnc_enabled = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings_save();
    vnc_apply_state(settings.vnc_enabled);
}

static void on_vnc_pw_change(lv_event_t * e) {
    (void)e;
    vnc_refresh(0);
}

static void on_vnc_save(lv_event_t * e) {
    (void)e;
    int req = vnc_pw_required();
    const char * v = ta_vnc_pw ? lv_textarea_get_text(ta_vnc_pw) : "";
    if (req && (!v || !*v)) { vnc_refresh(1); return; }       /* a password is asked but none is given: nothing saved */
    if (req) snprintf(settings.vnc_pass, sizeof settings.vnc_pass, "%.*s", VNC_PASS_MAX, v);   /* VNC reads 8 characters */
    settings.vnc_pass_off = req ? 0 : 1;                      /* off keeps the stored password */
    settings_save();
    if (settings.vnc_enabled) vnc_apply_state(1);             /* x11vnc restarts with the new password */
    vnc_refresh(0);
}

void open_vnc_modal(lv_event_t * e) {
    (void)e;
    g_modal_wide = 1;                    /* the form uses the whole width (STYLEGUIDE section 9) */
    lv_obj_t * p = modal_open(tr("VNC schermovername", "VNC screen sharing"), 480);
    const int W = modal_form_w();
    lv_obj_add_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(p, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(p, LV_SCROLLBAR_MODE_AUTO);

    modal_add_enable(tr("Inschakelen", "Enable"), settings.vnc_enabled, on_vnc_enable, NULL);
    modal_set_subtitle(tr("Dit scherm op afstand bekijken en bedienen", "View and control this screen remotely"));

    char ip[40]; ft_lan_ip(ip, sizeof ip);
    char addr[64];
    if (ip[0]) snprintf(addr, sizeof addr, "%s:5900", ip);
    else       snprintf(addr, sizeof addr, "<toon-ip>:5900");

    ui_form_t f = ui_form_begin(p, 4, 70, W);
    ui_form_cols(&f, 2);
    ui_form_t gc = ui_form_group_begin(&f, 1, tr("ZO MAAK JE VERBINDING", "HOW TO CONNECT"));
    ui_form_note(&gc, tr("Open op een computer, tablet of telefoon in hetzelfde netwerk een VNC-programma, "
                         "bijvoorbeeld RealVNC Viewer.",
                         "On a computer, tablet or phone in the same network, open a VNC app, for example RealVNC Viewer."));
    ui_form_url(&gc, 1, tr("Adres in je VNC-programma:", "Address in your VNC app:"), addr);
    ui_form_group_end(&gc);

    ui_form_t gw = ui_form_group_begin(&f, 1, tr("WACHTWOORD", "PASSWORD"));
    sw_vnc_pw = ui_form_toggle(&gw, 1, tr("Vereis wachtwoord", "Require password"), !settings.vnc_pass_off,
                               on_vnc_pw_change, NULL, 0);
    ta_vnc_pw = ui_form_field(&gw, 1, tr("Wachtwoord", "Password"), 0);
    lv_textarea_set_password_mode(ta_vnc_pw, true);
    lv_textarea_set_max_length(ta_vnc_pw, VNC_PASS_MAX);
    lv_textarea_set_text(ta_vnc_pw, settings.vnc_pass);
    lbl_vnc_note = ui_form_note(&gw, tr("Iedereen op je netwerk kan deze Toon zien en bedienen.",
                                         "Anyone on your network can see and control this Toon."));   /* two lines: the block is high enough for any note */
    ui_form_group_end(&gw);

    ui_form_cols(&f, 1);
    ui_form_btn_t bt[1] = { { tr("Opslaan", "Save"), 200, on_vnc_save, NULL, 0 } };
    lv_obj_t * out[1];
    ui_form_buttons(&f, bt, 1, out);
    btn_vnc_save = out[0];
    ui_form_end(&f);
    vnc_refresh(0);
}

#ifdef SIM
/* The sim test (sim.c, `formstest`) reaches the controls of the VNC window. */
lv_obj_t * settings_vnc_sim_obj(int which) {
    switch (which) {
    case 0: return sw_vnc_pw;  case 1: return ta_vnc_pw;  case 2: return lbl_vnc_note;  case 3: return btn_vnc_save;
    }
    return NULL;
}
void settings_vnc_sim_click(int which) {
    lv_obj_t * o = settings_vnc_sim_obj(which);
    if (!o || (lv_obj_has_state(o, LV_STATE_DISABLED) || ui_form_is_off(o))) return;
    if (which == 0) {
        if (lv_obj_has_state(o, LV_STATE_CHECKED)) lv_obj_clear_state(o, LV_STATE_CHECKED);
        else lv_obj_add_state(o, LV_STATE_CHECKED);
        lv_event_send(o, LV_EVENT_VALUE_CHANGED, NULL);
    } else lv_event_send(o, LV_EVENT_CLICKED, NULL);
}
#endif
