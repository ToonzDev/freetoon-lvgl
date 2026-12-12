#ifndef SETTINGS_INTERNAL_H
#define SETTINGS_INTERNAL_H
/*
 * settings_internal.h - shared between screen_settings.c (the Settings grid and the window
 * helpers) and the settings_*.c files that hold groups of Settings windows (#104).
 * Not for use outside the Settings screen.
 */
#include "lvgl/lvgl.h"
#include <stddef.h>
#include <stdint.h>

/* ---- window helpers (screen_settings.c) ---- */
/* A full-screen Settings window with a title and an X; returns the body to fill (content
 * starts below y ~64). panel_h is no longer used. */
lv_obj_t * modal_open(const char * title, int panel_h);
extern int g_modal_wide;     /* set just before modal_open(): a near screen-wide content column */
/* A card row at y with a title (and a value label on the right when out_val_lbl is set). */
lv_obj_t * panel_row(lv_obj_t * parent, int y, const char * title, lv_obj_t ** out_val_lbl);
lv_obj_t * row_slider(lv_obj_t * row, int lo, int hi, int val, lv_event_cb_t cb);
lv_obj_t * row_switch(lv_obj_t * row, int checked, lv_event_cb_t cb);
lv_obj_t * modal_small_btn(lv_obj_t * parent, int w, const char * txt, uint32_t col,
                           lv_event_cb_t cb, int ud);
void ft_lan_ip(char * out, size_t n);   /* this Toon's LAN address, for "open in a browser" hints */

/* ---- settings_notify.c: Meldingen (#102) and Geluid (ReToon) ---- */
void open_notify_modal(lv_event_t * e);
void open_sound_modal(lv_event_t * e);
void on_snd_test(lv_event_t * e);

#endif
