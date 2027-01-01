#ifndef SETTINGS_INTERNAL_H
#define SETTINGS_INTERNAL_H
/*
 * settings_internal.h - shared between screen_settings.c (the Settings grid and the window
 * helpers) and the settings_*.c files that hold groups of Settings windows (#104).
 * Not for use outside the Settings screen.
 */
#include "lvgl/lvgl.h"
#include "ui_page.h"     /* modal_add_enable() users call ui_page_switch_set() */
#include <stddef.h>
#include <stdint.h>

/* ---- window helpers (screen_settings.c) ---- */
/* A full-screen Settings window (a ui_page overlay: title left, X top right); returns the
 * scrolling body to fill (content starts at y = 70, below the header). panel_h is no longer used. */
lv_obj_t * modal_open(const char * title, int panel_h);
lv_obj_t * modal_add_enable(const char * label, int on, lv_event_cb_t cb, void * user_data);   /* header enable switch of the window just opened */
lv_obj_t * modal_add_switch_plain(const char * label, int on, lv_event_cb_t cb, void * user_data);   /* the same, the body is not dimmed when off */
void modal_set_subtitle(const char * text);
void modal_set_close_ask(int (*ask)(void));   /* the X of the window just opened asks first (1 = asked); a second X closes */
lv_obj_t * modal_add_button(const char * text, lv_event_cb_t cb, void * user_data);   /* a header button of the window just opened */
lv_obj_t * modal_add_button_ex(const char * text, lv_event_cb_t cb, void * user_data, ui_page_btn_style_t style, int min_w);   /* the same with a style and a minimum width */
lv_obj_t * modal_status_create(void);   /* the status text at the top right of the window just opened (ui_page_status_set) */
void modal_close(lv_event_t * e);      /* close the topmost window (e may be NULL) and save */
extern int g_modal_wide;     /* set just before modal_open(): a near screen-wide content column */
int modal_form_w(void);       /* design px a form gets in the window opened last (ui_form_begin(p, 4, y, modal_form_w())) */
/* A card row at y with a title (and a value label on the right when out_val_lbl is set). */
lv_obj_t * panel_row(lv_obj_t * parent, int y, const char * title, lv_obj_t ** out_val_lbl);
lv_obj_t * row_slider(lv_obj_t * row, int lo, int hi, int val, lv_event_cb_t cb);
lv_obj_t * row_switch(lv_obj_t * row, int checked, lv_event_cb_t cb);
void ft_lan_ip(char * out, size_t n);   /* the LAN address, for "open in a browser" hints (settings_access.c) */
void ta_make_numeric(lv_obj_t * ta);    /* this text field gets the numeric on-screen keyboard */
void kb_hide(void);                     /* close the on-screen keyboard */
void modal_attach_kb(lv_obj_t * tree);  /* text fields made after the window opened get the keyboard */

/* The open window and its live refresh: set modal_tick_fn and create modal_timer
 * (lv_timer_create(modal_timer_cb, ms, NULL)) for a window that updates itself; modal_close()
 * stops both. */
extern lv_obj_t * scr_root;                 /* the Settings screen (grid) itself */
extern lv_obj_t * scr_tiles_cont;           /* the pane with the open group's tiles */
void settings_grid_retheme(void);           /* recolour the Settings screen (sidebar, headings, tiles) */
extern int scr_light_mode;                  /* light mode the grid was built for (-1 = not built) */
void on_clockstudio_open(lv_event_t * e);   /* the Klok Studio settings */
extern lv_obj_t * cur_modal;                /* backdrop of the topmost open window */
extern lv_obj_t * confirm_box;              /* the boiler-type confirm (settings_heating.c); modal_close() removes it */
extern lv_timer_t * modal_timer;
extern void (*modal_tick_fn)(void);
void modal_timer_cb(lv_timer_t * t);

/* ---- settings_info.c: Info (versions, network, space) with Updates, Logs and Ontwikkelaar ---- */
void open_info_modal(lv_event_t * e);
#ifdef SIM
lv_obj_t * settings_info_sim_obj(int which);
void settings_info_sim_click(int which);
void settings_info_sim_toggle(int which);
#endif

/* ---- settings_notify.c: Meldingen (#102) and Geluid (ReToon) ---- */
void open_notify_modal(lv_event_t * e);
void open_sound_modal(lv_event_t * e);
void on_snd_test(lv_event_t * e);

/* ---- settings_wallpaper.c: the photo behind the dim screen ---- */
void open_wallpaper_modal(int slot, void (*closed)(void));      /* slot: WALL_DAY, WALL_EVE (wallpaper.h) */
const char * settings_wallpaper_name(int slot);
#ifdef SIM
lv_obj_t * settings_wallpaper_sim_obj(int which);
#endif

/* ---- settings_telegram.c: Telegram bot ---- */
void open_telegram_modal(lv_event_t * e);

/* ---- settings_ketel.c: Ketel (tabs Verbinding, Regeling, Comfort) ---- */
void open_ketel_modal(lv_event_t * e);
void open_ketel_modal_tab(int tab);                /* 0 Verbinding, 1 Regeling, 2 Comfort */
int  settings_ketel_otgw_running(void);            /* 1 while the Toon talks to the boiler through an OTGW box */
#ifdef SIM
lv_obj_t * settings_ketel_sim_obj(int which);      /* the controls of tab Verbinding, for the sim tests */
void settings_ketel_sim_tab(int i);
lv_obj_t * settings_heat_sim_obj(int which);       /* the controls of Regeling and Comfort */
#endif

/* ---- settings_calendar.c: Agenda ---- */
void open_calendar_modal(lv_event_t * e);
void open_cal_add_modal(lv_event_t * e);   /* "Agenda toevoegen" (also a sim hook) */
void open_cal_edit_modal(int feed);
#ifdef SIM
lv_obj_t * settings_calendar_sim_obj(int which);        /* the controls of the Agenda windows, for formstest */
void settings_calendar_sim_add_ok(void);
void settings_calendar_sim_edit_apply(void);
void settings_calendar_sim_confirm_remove(int feed);
void settings_calendar_sim_remove(int feed);
void settings_calendar_sim_tab(int i);
#endif        /* "Agenda aanpassen" for feed 0 (Home Assistant) or 1.. (iCal link) */

/* ---- settings_integrations.c: Stekkers, Ventilatie, Home Assistant and their sub-windows ---- */
void open_stekkers_modal(lv_event_t * e);       /* settings_integ.c */
void open_ventilatie_modal(lv_event_t * e);
void integ_vent_homey_changed(void);            /* ventilation via Homey went on or off: the window Ventilatie shows it */
void open_ha_entities_modal(lv_event_t * e);
void open_vent_homey_modal(lv_event_t * e);
struct ui_form;
/* a text field for a Home Assistant entity, with the button that picks one of `domain` ("sensor", "camera", "a,b") */
lv_obj_t * ha_entity_field(struct ui_form * f, int span, const char * label, const char * domain,
                           const char * value, const char * placeholder);
void open_energy_stats(lv_event_t * e);

/* ---- settings_camera.c: Camera's (open_cameras_tab() is in screens.h) ---- */
void open_cameras_modal(lv_event_t * e);

/* ---- settings_meters.c: Stroom en gas ---- */
void open_meters_modal(lv_event_t * e);
void open_water_modal(lv_event_t * e);       /* settings_zonwater.c: Water */
void open_zon_modal(lv_event_t * e);         /* settings_zonwater.c: Zon */
const char * settings_water_caption(void);
const char * settings_zon_caption(void);
const char * settings_meters_caption(int * warn);              /* the tile's caption; *warn = 1: show it in orange */
int  settings_meters_adapter_offer(const char ** other);       /* after Ingangen instellen: may the adapter take over? */
int  settings_meters_adopt(void);                              /* a meter was added: it gets the values of a meter that is not there */
void settings_meters_adapter_removed(void);                    /* the last Toon meter adapter was removed: its values move */
void settings_meters_use_for_all(int meter, lv_obj_t * popup_parent);   /* "<meter> voor alles" (ENERGY_SRC_*) */

/* ---- settings_uimode.c: UI-modus ---- */
enum { UIM_QTGUI, UIM_TO_RETOON, UIM_BACK_TO_RETOON, UIM_START_RETOON };   /* the confirm dialog's kind */
void open_uimode_modal(lv_event_t * e);
void uimode_dialog_open(int kind);        /* also sim hooks */
void on_uimode_confirm_yes(lv_event_t * e);
void uimode_retoon_info_open(void);       /* "Naar FreeToon op ReToon": the information screen */

/* ---- settings_devices.c: device sources and tiles that open other screens ---- */
void open_marketplace(lv_event_t * e);
void open_crypto_picker(lv_event_t * e);
void open_templogger(lv_event_t * e);
void open_program_screen(lv_event_t * e);
void open_thermostat_screen(lv_event_t * e);
void open_zwave(lv_event_t * e);
void open_restart_confirm(lv_event_t * e);
void open_restart_after_change(lv_event_t * e);   /* the same window; its first line says that the change is saved */
void open_adapters(lv_event_t * e);
void open_domoticz(lv_event_t * e);
void open_homey(lv_event_t * e);
void open_hue(lv_event_t * e);
void open_ble(lv_event_t * e);
void open_wifi(lv_event_t * e);

/* ---- settings_clients.c: Ketel via Toon and Clientmodus ---- */
void open_boiler_remote_modal(lv_event_t * e);
void open_client_modal(lv_event_t * e);
void on_client_apply(lv_event_t * e);

/* ---- settings_news.c: Nieuwslezer ---- */
void open_news_modal(lv_event_t * e);

/* ---- settings_anim.c: Animaties ---- */
void open_anim_modal(lv_event_t * e);

/* ---- settings_mqtt.c: MQTT ---- */
void open_mqtt_modal(lv_event_t * e);

/* ---- settings_access.c: Webtoegang and Pincode ---- */
void open_web_modal(lv_event_t * e);
void open_pin_settings_modal(lv_event_t * e);

/* ---- settings_vnc.c: VNC schermovername ---- */
void open_vnc_modal(lv_event_t * e);

/* ---- settings_display.c: Scherm, Weer, WiFi QR tile (public in screens.h), Afval ---- */
void open_display_modal(lv_event_t * e);
void open_weather_modal(lv_event_t * e);
void open_waste_modal(lv_event_t * e);
#ifdef SIM
lv_obj_t * settings_waste_sim_obj(int which);
void settings_waste_sim_tab(int i);
void settings_waste_sim_picker(void);
void settings_waste_sim_demo_list(void);
#endif

/* ---- settings_heating.c: the tabs Regeling and Comfort of the window Ketel ---- */
void ketel_regeling_build(lv_obj_t * page, int W);
void ketel_comfort_build(lv_obj_t * page, int W);
void ketel_heating_tick(void);           /* called by the window's timer (500 ms) */

#endif
