/* settings_wallpaper.c - Settings > Weergave > Scherm > Dimscherm > Achtergrond: the window that chooses the photo behind
 * the dim screen (#165). The first tab has none, the own photo and what is chosen now; then a tab per category of the gallery
 * (#185, wallpaper.h). Only the previews of the open tab are in memory. */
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

/* The tabs: TAB_MINE, the categories that have photos, and TAB_REST for photos without a category. */
enum { TAB_MINE = -2, TAB_REST = -1 };
static ui_tabs_t w_tabs;
static char w_last[16];                         /* the open category, "-" TAB_REST: the numbers can change with the list */
static int w_tab, w_tab_cat[UI_TABS_MAX];       /* the open tab; per tab: TAB_..., or the category */
static lv_obj_t * w_body, * w_view, * w_form, * w_grid, * w_status, * w_popup, * w_every;   /* the view scrolls: the form (first tab) and the grid */
static int w_tidy;                  /* the lists were compared with this gallery */
static lv_obj_t * w_cell[WALL_MAX + 2], * w_tick[WALL_MAX + 2];
static lv_img_dsc_t w_dsc[WALL_MAX + 2];        /* per cell */
static int w_k[WALL_MAX + 2];                   /* per cell: CELL_... or the photo */
static lv_timer_t * w_timer;
static int w_slot, w_n, w_gal, w_state, w_pic_w, w_pic_h, w_cell_w, w_W, w_form_h, w_wait;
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
        const char * c = cell_id(w_k[i]);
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

/* The preview in cell i, in place of the black box when it came later. */
static void cell_pic(int i, const cam_pic_t * pic) {
    const int in = PIC_IN - 3;                       /* children count from inside the border */
    lv_img_dsc_t * s = &w_dsc[i];
    lv_obj_t * was = lv_obj_get_child(w_cell[i], 0);
    if (was) lv_obj_del(was);
    memset(s, 0, sizeof *s);
    s->header.cf = LV_IMG_CF_TRUE_COLOR;
    s->header.w = (uint32_t)pic->w;
    s->header.h = (uint32_t)pic->h;
    s->data_size = (uint32_t)(pic->w * pic->h) * sizeof(lv_color_t);
    s->data = (const uint8_t *)pic->px;
    lv_obj_t * im = lv_img_create(w_cell[i]);
    lv_img_set_src(im, s);
    lv_obj_set_pos(im, in, in);
    lv_obj_move_to_index(im, 0);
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
    w_k[i] = k;
    w_cell[i] = c;
    w_dsc[i].data = NULL;                            /* thumbs() compares it: a new preview can have the address of a freed one */
    if (pic && pic->px) cell_pic(i, pic);
    else {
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
    w_tick[i] = k_;
}

static void on_again(lv_event_t * e);

static int chosen(int k) {
    const wall_photo_t * p = wallpaper_gallery_get(k);
    return p && (settings.dim_wall_rot[w_slot] ? wallpaper_rot_has(w_slot, p->id) : !strcmp(p->id, wallpaper_shown_id(w_slot)));
}
static int in_tab(int k, int cat) {
    const wall_photo_t * p = wallpaper_gallery_get(k);
    return cat == TAB_MINE ? chosen(k) : p && p->cat == cat;         /* TAB_REST is -1, as a photo without a category */
}

static int grid_text(int y, const char * t) {
    lv_obj_t * n = lv_label_create(w_grid);
    lv_obj_set_style_text_font(n, UI_FONT_BODY, 0);
    lv_obj_set_style_text_color(n, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_label_set_long_mode(n, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(n, SX(w_W));
    lv_obj_set_pos(n, 0, y);
    lv_label_set_text(n, t);
    lv_obj_update_layout(n);
    return y + lv_obj_get_height(n) + SY(8);
}

/* The cells of the open tab. Take them off the screen (lv_obj_clean) before previews are freed. */
static void build(void) {
    const int cat = w_tab_cat[w_tab];
    lv_obj_clean(w_grid);
    w_n = 0;
    if (cat == TAB_MINE) {
        ui_obj_clear_flag(w_form, LV_OBJ_FLAG_HIDDEN);
        cell(CELL_NONE, tr("Geen", "None"), NULL);
        cell(CELL_OWN, tr("Eigen foto...", "Your own photo..."), wallpaper_gallery_own());
    } else ui_obj_add_flag(w_form, LV_OBJ_FLAG_HIDDEN);
    for (int i = 0; i < wallpaper_gallery_count(); i++) {
        const wall_photo_t * p = wallpaper_gallery_get(i);
        if (in_tab(i, cat)) cell(i, tr(p->nl, p->en), &p->thumb);
    }
    marks();
    const int px_h = w_pic_h + 2 * PIC_IN + SY(NAME_H) + SY(GAP);
    int y = (w_n + COLS - 1) / COLS * px_h;
    if (w_gal == WALL_FAILED || wallpaper_thumbs_state() == WALL_FAILED) {
        y = grid_text(y, tr("De voorbeelden konden niet worden opgehaald. Controleer de internetverbinding van de Toon.",
                            "The previews could not be fetched. Check the internet connection of the Toon."));
        lv_obj_t * b = ui_form_button(w_grid, tr("Opnieuw", "Again"), 200, 0, on_again, NULL);
        lv_obj_set_pos(b, 0, y);
        y += SY(UI_FORM_BTN_H + 8);
    } else if (cat == TAB_MINE && w_gal == WALL_IDLE) {
        y = grid_text(y, tr("Meer foto's staan in de andere tabbladen: van onder andere NASA en NOAA, vrij te gebruiken.",
                            "More photos are in the other tabs: by NASA, NOAA and others, free to use."));
    }
    lv_obj_set_pos(w_grid, 0, cat == TAB_MINE ? w_form_h : 0);
    lv_obj_set_height(w_grid, y);
}

static void want(void) {
    static int idx[WALL_MAX];
    int n = 0;
    for (int i = 0; i < w_n; i++) if (w_k[i] >= 0) idx[n++] = w_k[i];
    w_wait = 0;
    wallpaper_thumbs_want(idx, n);
}

static void last_cat(void) {
    const wall_cat_t * c = wallpaper_gallery_cat(w_tab_cat[w_tab]);
    snprintf(w_last, sizeof w_last, "%s", c ? c->id : w_tab_cat[w_tab] == TAB_REST ? "-" : "");
}

static void tab_open(int t) {
    w_tab = t;
    last_cat();
    lv_obj_clean(w_grid);                            /* the previews of the last tab go */
    wallpaper_thumbs_want(NULL, 0);
    build();
    want();
    lv_obj_scroll_to_y(w_view, 0, LV_ANIM_OFF);
}
static void on_tab(lv_event_t * e) { (void)e; if (w_tabs.sel != w_tab) tab_open(w_tabs.sel); }   /* after the tab strip's own handler */

/* The tab strip for this list; the same category stays open. Before there is a list only the first tab is there, without a strip. */
static void tabs_make(void) {
    const char * names[UI_TABS_MAX];
    const char * had = w_last;                       /* stays what it was while there is no list: Opnieuw comes back in the same tab */
    int n = 0, sel = 0, rest = 0;
    if (w_tabs.bar) {
        for (int i = 0; i < w_tabs.n; i++) lv_obj_del(w_tabs.page[i]);
        lv_obj_del(w_tabs.bar);
        memset(&w_tabs, 0, sizeof w_tabs);
    }
    w_tab_cat[n] = TAB_MINE;
    names[n++] = tr("Mijn keuze", "My choice");
    for (int c = 0; c < wallpaper_gallery_cats() && n < UI_TABS_MAX - 1; c++) {
        const wall_cat_t * k = wallpaper_gallery_cat(c);
        int some = 0;
        for (int i = 0; i < wallpaper_gallery_count() && !some; i++) some = in_tab(i, c);
        if (!some) continue;
        if (had[0] && !strcmp(had, k->id)) sel = n;
        w_tab_cat[n] = c;
        names[n++] = tr(k->nl, k->en);
    }
    for (int i = 0; i < wallpaper_gallery_count() && !rest; i++) rest = in_tab(i, TAB_REST);
    if (rest) {
        if (had[0] == '-') sel = n;
        w_tab_cat[n] = TAB_REST;
        names[n] = n > 1 ? tr("Overig", "Other") : tr("Foto's", "Photos");
        n++;
    }
    const int y = n > 1 || w_gal == WALL_BUSY ? 70 + UI_TABS_OVER : 74;
    lv_obj_set_pos(w_view, SX(4), SY(y));
    lv_obj_set_height(w_view, SY(DESIGN_VER - y - 14));
    w_tab = sel;
    if (n > 1) {
        ui_tabs_create(&w_tabs, w_body, 4, 70, w_W, 0, names, n);
        for (int i = 0; i < n; i++) lv_obj_add_event_cb(lv_obj_get_child(w_tabs.bar, i), on_tab, LV_EVENT_CLICKED, NULL);
        ui_tabs_select(&w_tabs, sel);
    }
}

static void status(void) {
    if (wallpaper_state(w_slot) == WALL_BUSY) ui_page_status_set(w_status, tr("Foto ophalen...", "Fetching the photo..."), THEME_TEXT_DIM, 1);
    else if (w_gal == WALL_BUSY || (w_wait >= 7 && wallpaper_thumbs_state() == WALL_BUSY)) ui_page_status_set(w_status, tr("Voorbeelden ophalen...", "Fetching the previews..."), THEME_TEXT_DIM, 1);
    else if (w_gal == WALL_FAILED || wallpaper_thumbs_state() == WALL_FAILED) ui_page_status_set(w_status, tr("Geen verbinding", "No connection"), UI_BAD, 0);
    else                                ui_page_status_set(w_status, "", THEME_TEXT_DIM, 0);
}

/* The previews that came. Ten times a second while there are more to come: most come from RAM within a moment. */
static void thumbs(void) {
    static int was;
    int st = wallpaper_thumbs_state();
    if (wallpaper_thumbs_take() > 0)
        for (int i = 0; i < w_n; i++) {
            const wall_photo_t * p = w_k[i] >= 0 ? wallpaper_gallery_get(w_k[i]) : NULL;
            if (p && p->thumb.px && w_dsc[i].data != (const uint8_t *)p->thumb.px) cell_pic(i, &p->thumb);
        }
    w_wait = st == WALL_BUSY ? w_wait + 1 : 0;
    if (st == WALL_FAILED && was != st) build();                     /* says so, with Opnieuw */
    was = st;
    if (w_timer) lv_timer_set_period(w_timer, st == WALL_BUSY ? 100 : 300);
}

static void tick(lv_timer_t * t) {
    (void)t;
    wallpaper_poll();
    int gal = wallpaper_gallery_state(), st = wallpaper_state(w_slot);
    if (wallpaper_own_ver() != w_own_ver) {          /* it came in on the web page, or was removed there */
        w_own_ver = wallpaper_own_ver();
        popup_close();
        if (gal != WALL_BUSY) { lv_obj_clean(w_grid); wallpaper_gallery_own_again(); build(); want(); }
    }
    if (wallpaper_gallery_newer()) { lv_obj_clean(w_grid); w_n = 0; wallpaper_gallery_take_newer(); w_gal = WALL_BUSY; }
    if (gal != w_gal) { w_gal = gal; tabs_make(); build(); want(); }
    thumbs();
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
    tabs_make();
    build();
    status();
}
static void again_async(void * u) { (void)u; if (w_grid) fetch(); }
static void on_again(lv_event_t * e) { (void)e; lv_async_call(again_async, NULL); }   /* not inside a click of a button it deletes */

static void on_gone(lv_event_t * e) {
    if (lv_event_get_target(e) != w_grid) return;
    if (w_timer) lv_timer_del(w_timer);
    w_timer = NULL;
    w_body = w_view = w_form = w_grid = w_status = w_popup = w_every = NULL;
    memset(&w_tabs, 0, sizeof w_tabs);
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
    w_tab = 0;
    w_last[0] = 0;
    w_view = lv_obj_create(w_body);
    lv_obj_remove_style_all(w_view);
    lv_obj_clear_flag(w_view, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_scroll_dir(w_view, LV_DIR_VER);
    lv_obj_set_width(w_view, SX(w_W));
    w_form = lv_obj_create(w_view);
    lv_obj_remove_style_all(w_form);
    lv_obj_clear_flag(w_form, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(w_form, 0, 0);
    ui_form_t f = ui_form_begin(w_form, 0, 0, w_W);
    ui_form_cols(&f, 2);
    ui_form_toggle_sub(&f, 1, tr("Foto's wisselen", "Photos in turn"), tr("Tik in de tabbladen op hoogstens 10 foto's.", "Tap up to 10 photos in the tabs."),
                       settings.dim_wall_rot[slot], on_rot, NULL);
    int ev = settings.dim_wall_every == 15 ? 0 : settings.dim_wall_every == 1440 ? 2 : 1;
    w_every = lv_obj_get_parent(ui_form_choice(&f, 1, "", en, 3, ev, on_every, NULL));
    ui_form_enable(w_every, settings.dim_wall_rot[slot]);
    ui_form_cols(&f, 1);
    w_form_h = SY(f.y);
    lv_obj_set_size(w_form, SX(w_W), w_form_h);
    w_grid = lv_obj_create(w_view);
    lv_obj_remove_style_all(w_grid);
    lv_obj_clear_flag(w_grid, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_width(w_grid, SX(w_W));
    lv_obj_add_event_cb(w_grid, on_gone, LV_EVENT_DELETE, NULL);
    w_own_ver = wallpaper_own_ver();
    w_state = wallpaper_state(w_slot);
    fetch();
    w_timer = lv_timer_create(tick, 300, NULL);
}

#ifdef SIM
ui_tabs_t * settings_wallpaper_sim_tabs(void) { return &w_tabs; }
/* The preview of photo k is really in its cell, not only in memory */
int settings_wallpaper_sim_drawn(int k) {
    const wall_photo_t * p = wallpaper_gallery_get(k);
    for (int i = 0; p && p->thumb.px && i < w_n; i++) {
        lv_obj_t * im = w_k[i] == k ? lv_obj_get_child(w_cell[i], 0) : NULL;
        if (im && lv_obj_check_type(im, &lv_img_class)) return ((const lv_img_dsc_t *)lv_img_get_src(im))->data == (const uint8_t *)p->thumb.px;
    }
    return 0;
}
/* 0 the grid, 1 the popup of the own photo, 10 the cell none, 11 own, 12+k photo k of the gallery: it opens the tab the photo is in */
lv_obj_t * settings_wallpaper_sim_obj(int which) {
    if (which == 0) return w_grid;
    if (which == 1) return w_popup;
    if (which == 2) return w_every;                                  /* its parent also holds the switch */
    int k = which - 12;
    if (which < 10 || !w_grid || k >= wallpaper_gallery_count()) return NULL;
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < w_n; i++) if (w_k[i] == k) return w_cell[i];
        for (int t = k < 0 ? 0 : 1; t < w_tabs.n; t++)
            if (pass == 0 && (k < 0 || in_tab(k, w_tab_cat[t]))) { ui_tabs_select(&w_tabs, t); tab_open(t); break; }
    }
    return NULL;
}
#endif
