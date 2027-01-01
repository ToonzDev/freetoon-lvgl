/* settings_wallpaper.c - Settings > Weergave > Scherm > Dimscherm > Achtergrond: the window that chooses the photo behind
 * the dim screen (#165). A grid of previews: none, the own photo, and the gallery (wallpaper.h). */
#include "settings_internal.h"
#include "wallpaper.h"
#include "settings.h"
#include "display.h"
#include "i18n.h"
#include "theme.h"
#include "ui_form.h"
#include "ui_lazy.h"
#include "ui_style.h"
#include <stdio.h>
#include <string.h>

#define COLS   4
#define GAP    12
#define NAME_H 28           /* the name under a preview, design px */
#define PIC_IN 5            /* px between the edge of a cell and its preview */
enum { CELL_NONE = -2, CELL_OWN = -1 };

static lv_obj_t * w_body, * w_grid, * w_status, * w_popup, * w_every;
static int w_tidy;                  /* the lists were compared with this gallery */
static lv_obj_t * w_cell[WALL_MAX + 2], * w_tick[WALL_MAX + 2];
static lv_img_dsc_t w_dsc[WALL_MAX + 1];
static lv_timer_t * w_timer;
static int w_slot, w_n, w_gal, w_state, w_pic_w, w_pic_h, w_cell_w, w_W;
static unsigned w_own_ver;
static void (*w_closed)(void);

static const char * cell_id(int k) {
    if (k == CELL_NONE) return "";
    if (k == CELL_OWN) return WALL_OWN;
    const wall_photo_t * p = wallpaper_gallery_get(k);
    return p ? p->id : "";
}

const char * settings_wallpaper_name(int slot) {
    const char * id = slot == WALL_EVE ? settings.dim_wall_eve : settings.dim_wall;
    const char * name = slot == WALL_EVE ? settings.dim_wall_eve_name : settings.dim_wall_name;
    if (settings.dim_wall_rot[slot] && wallpaper_any(slot)) {
        static char t[2][40];
        int k = wallpaper_rot_count(slot);
        if (k == 1) return tr("1 foto", "1 photo");
        snprintf(t[slot], sizeof t[slot], tr("%d foto's om de beurt", "%d photos in turn"), k);
        return t[slot];
    }
    if (settings.dim_wall_rot[slot] || !id[0]) return tr("Geen", "None");
    if (!strcmp(id, WALL_OWN)) return tr("Eigen foto", "Your own photo");
    return name[0] ? name : id;
}

/* The choice has a green frame and a tick; all of them when they take turns. */
static void marks(void) {
    const char * id = wallpaper_shown_id(w_slot);
    for (int i = 0; i < w_n; i++) {
        const char * c = cell_id(i - 2);
        int on = !settings.dim_wall_rot[w_slot] ? strcmp(c, id) == 0 : c[0] ? wallpaper_rot_has(w_slot, c) : !wallpaper_any(w_slot);
        lv_obj_set_style_border_color(w_cell[i], lv_color_hex(on ? UI_OK : THEME_ROW_BG), 0);
        if (on) ui_obj_clear_flag(w_tick[i], LV_OBJ_FLAG_HIDDEN); else ui_obj_add_flag(w_tick[i], LV_OBJ_FLAG_HIDDEN);
    }
}

static void popup_close(void) {
    if (w_popup) { lv_obj_t * p = w_popup; w_popup = NULL; ui_form_popup_close(p); }
}
static void on_popup_close(lv_event_t * e) { (void)e; popup_close(); }
static void on_popup_gone(lv_event_t * e) { if (lv_event_get_target(e) == w_popup) w_popup = NULL; }
/* A tap on a photo: the choice, or in or out of the list. */
static void pick(const char * id, const char * name) {
    if (!settings.dim_wall_rot[w_slot]) wallpaper_choose(w_slot, id, name);
    else if (!wallpaper_rot_tap(w_slot, id))
        ui_page_toast(lv_obj_get_parent(w_body), tr("Je hebt al 10 foto's gekozen. Tik er eerst een weg.", "You have chosen 10 photos already. Tap one off first."));
    marks();
}
static void on_own_use(lv_event_t * e) { (void)e; popup_close(); pick(WALL_OWN, ""); }

static void on_rot(lv_event_t * e) {
    int on = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    wallpaper_rot_set(w_slot, on);
    ui_form_enable(w_every, on);
    marks();
}
static const int EVERY[3] = { 15, 60, 1440 };
static void on_every(lv_event_t * e) {
    int i = ui_form_modes_get(lv_event_get_target(e));
    if (i >= 0 && i < 3) { settings.dim_wall_every = EVERY[i]; settings_save(); }
}

/* The own photo comes from a phone or computer: the QR code of /foto. */
static void own_popup(void) {
    char ip[40], url[80];
    int have = wallpaper_own_path(NULL, 0), d = 0;
    lv_obj_t * p = NULL;
    popup_close();
    ft_lan_ip(ip, sizeof ip);
    snprintf(url, sizeof url, "http://%s:10081/foto", ip[0] ? ip : "<toon-ip>");
    w_popup = ui_form_popup(cur_modal, tr("Eigen foto", "Your own photo"), 700, 330, &p);
    lv_obj_add_event_cb(w_popup, on_popup_gone, LV_EVENT_DELETE, NULL);
    ui_form_qr(p, 24, 74, url, &d);
    ui_form_t f = ui_form_begin(p, 24 + d + 20, 74, 700 - 48 - d - 20 - 24);
    lv_obj_t * n = ui_form_note(&f, tr("Scan de code met je telefoon en kies daar een foto. Je kunt hem verschuiven en vergroten.",
                                       "Scan the code with your phone and choose a photo there. You can move and enlarge it."));
    lv_obj_set_style_text_font(n, SF(18), 0);
    lv_obj_set_style_text_color(n, lv_color_hex(THEME_TEXT_HI), 0);
    n = ui_form_note(&f, tr("De foto gaat rechtstreeks naar deze Toon en blijft daar.", "The photo goes straight to this Toon and stays there."));
    lv_obj_set_style_text_font(n, UI_FONT_BODY, 0);
    n = ui_form_note(&f, url);
    lv_obj_set_style_text_font(n, UI_FONT_BODY, 0);
    lv_obj_set_style_text_color(n, lv_color_hex(THEME_ACCENT_BLUE), 0);
    ui_form_end(&f);
    lv_obj_t * b = ui_form_button(p, tr("Sluiten", "Close"), 200, 0, on_popup_close, NULL);
    lv_obj_align(b, LV_ALIGN_BOTTOM_LEFT, SX(24), -SY(20));
    if (have) {
        b = ui_form_button(p, settings.dim_wall_rot[w_slot] && wallpaper_rot_has(w_slot, WALL_OWN) ? tr("Niet meer gebruiken", "Stop using it")
                                                                                             : tr("Mijn foto gebruiken", "Use my photo"), 280, UI_FORM_BTN_DO, on_own_use, NULL);
        lv_obj_align(b, LV_ALIGN_BOTTOM_RIGHT, -SX(24), -SY(20));
    }
}

static void on_cell(lv_event_t * e) {
    int k = (int)(intptr_t)lv_event_get_user_data(e);
    if (k == CELL_OWN) { own_popup(); return; }
    const wall_photo_t * p = wallpaper_gallery_get(k);
    pick(cell_id(k), p ? tr(p->nl, p->en) : "");
}

static void cell(int k, const char * name, const cam_pic_t * pic) {
    int i = w_n++, row = i / COLS, col = i % COLS;
    const int px_h = w_pic_h + 2 * PIC_IN + SY(NAME_H);
    lv_obj_t * c = lv_obj_create(w_grid);
    lv_obj_remove_style_all(c);
    lv_obj_set_pos(c, SX(col * (w_cell_w + GAP)), row * (px_h + SY(GAP)));
    lv_obj_set_size(c, w_pic_w + 2 * PIC_IN, px_h);
    lv_obj_set_style_bg_color(c, lv_color_hex(THEME_ROW_BG), 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(c, 12, 0);
    lv_obj_set_style_border_width(c, 3, 0);
    lv_obj_clear_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(c, on_cell, LV_EVENT_CLICKED, (void *)(intptr_t)k);
    const int in = PIC_IN - 3;                       /* children count from inside the border */
    if (pic && pic->px) {
        lv_img_dsc_t * s = &w_dsc[k + 1];
        memset(s, 0, sizeof *s);
        s->header.cf = LV_IMG_CF_TRUE_COLOR;
        s->header.w = (uint32_t)pic->w;
        s->header.h = (uint32_t)pic->h;
        s->data_size = (uint32_t)(pic->w * pic->h) * sizeof(lv_color_t);
        s->data = (const uint8_t *)pic->px;
        lv_obj_t * im = lv_img_create(c);
        lv_img_set_src(im, s);
        lv_obj_set_pos(im, in, in);
    } else {
        lv_obj_t * b = lv_obj_create(c);
        lv_obj_remove_style_all(b);
        lv_obj_set_pos(b, in, in);
        lv_obj_set_size(b, w_pic_w, w_pic_h);
        lv_obj_set_style_radius(b, 8, 0);
        lv_obj_set_style_bg_color(b, lv_color_hex(0x000000), 0);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
        lv_obj_clear_flag(b, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        if (k != CELL_NONE) {
            lv_obj_t * l = lv_label_create(b);
            lv_obj_set_style_text_font(l, SF(28), 0);
            lv_obj_set_style_text_color(l, lv_color_hex(0x8899aa), 0);
            lv_label_set_text(l, k == CELL_OWN ? LV_SYMBOL_UPLOAD : LV_SYMBOL_IMAGE);
            lv_obj_center(l);
        }
    }
    lv_obj_t * t = lv_label_create(c);
    lv_obj_set_style_text_font(t, SF(16), 0);
    lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_HI), 0);
    lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    lv_obj_set_size(t, w_pic_w - 8, lv_font_get_line_height(SF(16)));
    lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(t, name);
    lv_obj_align(t, LV_ALIGN_BOTTOM_MID, 0, -SY(2));
    lv_obj_t * k_ = lv_label_create(c);
    lv_obj_set_style_text_font(k_, SF(16), 0);
    lv_obj_set_style_text_color(k_, lv_color_hex(0xffffff), 0);
    lv_obj_set_style_bg_color(k_, lv_color_hex(UI_OK_BG), 0);
    lv_obj_set_style_bg_opa(k_, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(k_, 8, 0);
    lv_obj_set_style_pad_hor(k_, 6, 0);
    lv_obj_set_style_pad_ver(k_, 3, 0);
    lv_label_set_text(k_, LV_SYMBOL_OK);
    lv_obj_align(k_, LV_ALIGN_TOP_RIGHT, -in - 4, in + 4);
    w_cell[i] = c;
    w_tick[i] = k_;
}

static void on_again(lv_event_t * e);

static void build(void) {
    const cam_pic_t * own = wallpaper_gallery_own();
    lv_obj_clean(w_grid);
    w_n = 0;
    cell(CELL_NONE, tr("Geen", "None"), NULL);
    cell(CELL_OWN, tr("Eigen foto...", "Your own photo..."), own);
    for (int i = 0; i < wallpaper_gallery_count(); i++) {
        const wall_photo_t * p = wallpaper_gallery_get(i);
        cell(i, tr(p->nl, p->en), &p->thumb);
    }
    marks();
    const int px_h = w_pic_h + 2 * PIC_IN + SY(NAME_H) + SY(GAP);
    int y = (w_n + COLS - 1) / COLS * px_h;
    if (w_gal != WALL_BUSY) {
        lv_obj_t * n = lv_label_create(w_grid);
        lv_obj_set_style_text_font(n, UI_FONT_BODY, 0);
        lv_obj_set_style_text_color(n, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_label_set_long_mode(n, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(n, SX(w_W));
        lv_obj_set_pos(n, 0, y);
        if (w_gal == WALL_FAILED) {
            lv_label_set_text(n, tr("De voorbeelden konden niet worden opgehaald. Controleer de internetverbinding van de Toon.",
                                    "The previews could not be fetched. Check the internet connection of the Toon."));
            lv_obj_t * b = ui_form_button(w_grid, tr("Opnieuw", "Again"), 200, 0, on_again, NULL);
            lv_obj_set_pos(b, 0, y + SY(34));
            y += SY(34 + UI_FORM_BTN_H + 8);
        } else {
            lv_label_set_text(n, tr("Foto's van onder andere NASA en NOAA, vrij te gebruiken.", "Photos by NASA, NOAA and others, free to use."));
            y += SY(30);
        }
    }
    lv_obj_set_height(w_grid, y);
}

static void status(void) {
    if (wallpaper_state(w_slot) == WALL_BUSY) ui_page_status_set(w_status, tr("Foto ophalen...", "Fetching the photo..."), THEME_TEXT_DIM, 1);
    else if (w_gal == WALL_BUSY)        ui_page_status_set(w_status, tr("Voorbeelden ophalen...", "Fetching the previews..."), THEME_TEXT_DIM, 1);
    else if (w_gal == WALL_FAILED)      ui_page_status_set(w_status, tr("Geen verbinding", "No connection"), UI_BAD, 0);
    else                                ui_page_status_set(w_status, "", THEME_TEXT_DIM, 0);
}

static void tick(lv_timer_t * t) {
    (void)t;
    wallpaper_poll();
    int gal = wallpaper_gallery_state(), st = wallpaper_state(w_slot);
    if (wallpaper_own_ver() != w_own_ver) {          /* it came in on the web page, or was removed there */
        w_own_ver = wallpaper_own_ver();
        popup_close();
        if (gal != WALL_BUSY) { lv_obj_clean(w_grid); wallpaper_gallery_own_again(); build(); }
    }
    if (gal != w_gal) { w_gal = gal; build(); }
    if (wallpaper_gallery_newer()) { lv_obj_clean(w_grid); w_n = 0; wallpaper_gallery_take_newer(); build(); }
    if (gal == WALL_IDLE && !w_tidy) { w_tidy = 1; wallpaper_rot_tidy(); }
    if (st != w_state) {
        if (st == WALL_FAILED)
            ui_page_toast(lv_obj_get_parent(w_body), settings.dim_wall_rot[w_slot]
                ? tr("Een foto kon niet worden opgehaald. De Toon probeert het later opnieuw.", "A photo could not be fetched. The Toon tries again later.")
                : tr("De foto kon niet worden opgehaald. De vorige keuze blijft staan.", "The photo could not be fetched. The previous choice stays."));
        w_state = st;
    }
    marks();
    status();
}

static void fetch(void) {
    lv_obj_clean(w_grid);                            /* no picture on the screen may use the old previews */
    w_n = 0;
    wallpaper_gallery_open(w_pic_w, w_pic_h, 8, THEME_ROW_BG);
    w_gal = WALL_BUSY;
    w_tidy = 0;
    build();
    status();
}
static void again_async(void * u) { (void)u; if (w_grid) fetch(); }
static void on_again(lv_event_t * e) { (void)e; lv_async_call(again_async, NULL); }   /* not inside a click of a button it deletes */

static void on_gone(lv_event_t * e) {
    if (lv_event_get_target(e) != w_grid) return;
    if (w_timer) lv_timer_del(w_timer);
    w_timer = NULL;
    w_body = w_grid = w_status = w_popup = w_every = NULL;
    w_n = 0;
    wallpaper_gallery_close();
    wallpaper_own_for(WALL_DAY);
    if (w_closed) w_closed();
}

/* `closed` runs when the window goes: the window under it shows the new choice. */
void open_wallpaper_modal(int slot, void (*closed)(void)) {
    w_slot = slot;
    wallpaper_own_for(slot);
    g_modal_wide = 1;
    w_closed = closed;
    w_body = modal_open(slot == WALL_EVE ? tr("Achtergrond na zonsondergang", "Background after sunset")
                                         : tr("Achtergrond van het dimscherm", "Background of the dim screen"), 560);
    w_status = modal_status_create();
    w_W = modal_form_w();
    w_cell_w = (w_W - (COLS - 1) * GAP) / COLS;
    w_pic_w = SX(w_cell_w) - 2 * PIC_IN;
    w_pic_h = w_pic_w * DISP_VER / DISP_HOR;
    static const char * en[3];
    en[0] = tr("15 minuten", "15 minutes"); en[1] = tr("1 uur", "1 hour"); en[2] = tr("1 dag", "1 day");
    ui_form_t f = ui_form_begin(w_body, 4, 74, w_W);
    ui_form_cols(&f, 2);
    ui_form_toggle_sub(&f, 1, tr("Foto's wisselen", "Photos in turn"), tr("Tik op alle foto's die je wilt zien (hoogstens 10).", "Tap the photos you want (up to 10)."),
                       settings.dim_wall_rot[slot], on_rot, NULL);
    int ev = settings.dim_wall_every == 15 ? 0 : settings.dim_wall_every == 1440 ? 2 : 1;
    w_every = lv_obj_get_parent(ui_form_choice(&f, 1, "", en, 3, ev, on_every, NULL));
    ui_form_enable(w_every, settings.dim_wall_rot[slot]);
    ui_form_cols(&f, 1);
    w_grid = lv_obj_create(w_body);
    lv_obj_remove_style_all(w_grid);
    lv_obj_clear_flag(w_grid, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(w_grid, SX(4), SY(f.y));
    lv_obj_set_width(w_grid, SX(w_W));
    lv_obj_add_event_cb(w_grid, on_gone, LV_EVENT_DELETE, NULL);
    w_own_ver = wallpaper_own_ver();
    w_state = wallpaper_state(w_slot);
    fetch();
    w_timer = lv_timer_create(tick, 300, NULL);
}

#ifdef SIM
/* 0 the grid, 1 the popup of the own photo, 10+i the i'th cell (10 none, 11 own, 12.. the gallery) */
lv_obj_t * settings_wallpaper_sim_obj(int which) {
    if (which == 0) return w_grid;
    if (which == 1) return w_popup;
    if (which == 2) return w_every;                                  /* its parent also holds the switch */
    return which >= 10 && which - 10 < w_n ? w_cell[which - 10] : NULL;
}
#endif
