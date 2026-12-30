/* tile_news.c - see tile_news.h. Moved unchanged out of screen_home.c (#104, step 2). */
#include "tile_news.h"
#include "screens.h"
#include "news.h"
#include "settings.h"
#include "layout.h"
#include "display.h"
#include "theme.h"
#include "ui_lazy.h"
#include "ui_page.h"
#include "i18n.h"
#include "ui_form.h"
#include "ui_style.h"
#include <time.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>

/* The news page in the colour theme (backlog #133). Blauw and Licht keep
 * about their old fixed colours; Donker and Kleurrijk follow their palette. */
/* article text: between the bright and the dim text */
static uint32_t news_body_text(void) { return theme_mix(THEME_TEXT_HI, THEME_TEXT_DIM, 60); }
/* feed headers: the theme's accent, lightened on the dark themes */
static uint32_t news_head_text(void) {
    return settings.home_light_mode ? THEME_TEXT_HI : theme_mix(THEME_ACCENT_BLUE, 0xffffff, 110);
}

/* Custom-layout news summary tile (LT_NEWS_SUMMARY): its content label; NULL unless created. */
static lv_obj_t * tile_news_sum_lbl = NULL;

/* RSS news ticker (above the forecast). Tap → headline list; tapping a headline
 * shows its article summary (from the RSS body) in the reading pane. */
static lv_obj_t * news_ticker    = NULL;
static char       news_last_first[NEWS_TITLE_MAX] = "";
static int        news_last_nn   = 0;
static lv_obj_t * news_box       = NULL;
static lv_obj_t * news_modal     = NULL;   /* the list page */
static lv_obj_t * news_list      = NULL;   /* the headlines of one source (news_src) */
static ui_page_t  news_pg;                 /* the frame of the list page */
static int        news_src       = 0;      /* the feed the list page shows */
/* The header of both pages: the source's name as the title, and right of it a button with the next source. */
typedef struct { lv_obj_t * settings; lv_obj_t * next; lv_obj_t * next_lbl; } news_hdr_t;
static news_hdr_t news_hdr, news_art_hdr;
static lv_obj_t * news_art       = NULL;   /* the article page (on top of the list page) */
static ui_page_t  news_art_pg;
static lv_obj_t * news_art_title = NULL, * news_art_body = NULL, * news_art_prev = NULL, * news_art_next = NULL, * news_art_qr = NULL;
static lv_obj_t * news_card      = NULL;   /* the scrolling card of the article */
static lv_obj_t * news_qr_pop    = NULL;   /* the QR popup of the article page */
static int        news_art_i     = 0;
static char       news_art_link[NEWS_LINK_MAX] = "";
static char       news_art_head[NEWS_TITLE_MAX] = "";
static int        news_modal_seq = -1;     /* last news_seq() rendered in news_modal */
static void news_list_rebuild(void);
static void news_art_fill(int i);
static void news_art_close(void);
static void news_header_set(ui_page_t * pg, news_hdr_t * h, int f, const char * sub, const char * wide_sub);
void open_news_modal(lv_event_t * e);   /* settings_news.c: the Nieuwslezer window */

/* The news ticker scrolls only while it can be seen. A covered (dim screen,
 * sub-screen) or hidden (page 2) ticker kept LVGL's animation timer at its
 * 20 ms rate for nothing; under a dim screen with "animations also when
 * dimmed" on, that was 50 of the ~115 wake-ups a second (2026-12-10).
 * When the ticker shows again its text starts from the beginning. */
static int news_ticker_stopped;
void nw_ticker_anim_sync(lv_obj_t * home_root) {
    if (!news_ticker) return;
    int seen = home_root && lv_scr_act() == home_root
               && !lv_obj_has_flag(news_ticker, LV_OBJ_FLAG_HIDDEN)
               && !(news_box && lv_obj_has_flag(news_box, LV_OBJ_FLAG_HIDDEN));
    if (!seen) {
        /* also after a new text, which restarts the scroll by itself */
        if (lv_anim_get(news_ticker, NULL)) lv_anim_del(news_ticker, NULL);
        news_ticker_stopped = 1;
    } else if (news_ticker_stopped) {
        news_ticker_stopped = 0;
        lv_label_set_long_mode(news_ticker, LV_LABEL_LONG_SCROLL_CIRCULAR);   /* restarts the scroll */
    }
}

void nw_sum_update(void) {
    if (!tile_news_sum_lbl) return;
    lv_coord_t th = lv_obj_get_height(lv_obj_get_parent(tile_news_sum_lbl));
    if (th <= 0) th = SY(150);
    int avail_h = th - SY(45);
    int line_h = SY(20);
    if (line_h < 14) line_h = 14;
    int max_lines = avail_h / line_h;
    if (max_lines < 3) max_lines = 3;
    if (max_lines > 20) max_lines = 20;

    char buf[1500] = ""; int nn = news_count(); if (nn > max_lines) nn = max_lines;
    for (int i = 0; i < nn; i++) {
        char ti[120];
        if (news_item(i, ti, sizeof ti, NULL, 0) != 0) continue;
        strncat(buf, "\xE2\x80\xA2 ", sizeof buf - strlen(buf) - 1);   /* bullet */
        strncat(buf, ti, sizeof buf - strlen(buf) - 1);
        strncat(buf, "\n", sizeof buf - strlen(buf) - 1);
    }
    ui_label_set_text(tile_news_sum_lbl, buf[0] ? buf : tr("Geen nieuws", "No news"));
}

void nw_ticker_update(int home_page) {
    /* News ticker text — rebuild only when the lead headline changes (every
     * ~15 min) so the scroll animation isn't reset each second. */
    if (!news_ticker) return;
    /* The ticker can be hidden via the layout — don't let the text refresh
     * re-show it. */
    const layout_tile_t * Lnt = layout_find(LT_NEWS_TICKER);
    int layout_hides_ticker = (!Lnt || !Lnt->visible);
    if (settings.news_enabled && news_count() > 0 && home_page == 0 && !layout_hides_ticker) {
        if (news_box) ui_obj_clear_flag(news_box, LV_OBJ_FLAG_HIDDEN);
        ui_obj_clear_flag(news_ticker, LV_OBJ_FLAG_HIDDEN);
        char t0[NEWS_TITLE_MAX], l0[NEWS_LINK_MAX];
        news_item(0, t0, sizeof t0, l0, sizeof l0);
        int nn = news_count();
        const char * cur_txt = news_ticker ? lv_label_get_text(news_ticker) : "";
        if (strcmp(t0, news_last_first) != 0 || nn != news_last_nn || !cur_txt || cur_txt[0] == '\0') {
            snprintf(news_last_first, sizeof news_last_first, "%s", t0);
            news_last_nn = nn;
            char buf[1400]; buf[0] = 0;
            /* At most 12 headlines, shared fairly over the feeds so one busy
             * feed does not fill the whole ticker. */
            int nf = news_feed_count();
            int per_feed = nf > 0 ? (12 + nf - 1) / nf : 12;
            int feed_cnt[NEWS_MAX_FEEDS] = {0};
            int added = 0;
            for (int i = 0; i < nn && added < 12; i++) {
                int f = news_item_feed(i);
                if (f >= 0 && f < NEWS_MAX_FEEDS) {
                    if (feed_cnt[f] >= per_feed) continue;
                    feed_cnt[f]++;
                }
                char ti[NEWS_TITLE_MAX], li[NEWS_LINK_MAX];
                if (news_item(i, ti, sizeof ti, li, sizeof li) != 0) continue;
                if (added > 0) strncat(buf, "    -    ", sizeof buf - strlen(buf) - 1);
                strncat(buf, ti, sizeof buf - strlen(buf) - 1);
                added++;
            }
            ui_label_set_text(news_ticker, buf);
        }
    } else {
        if (news_box) ui_obj_add_flag(news_box, LV_OBJ_FLAG_HIDDEN);
        ui_obj_add_flag(news_ticker, LV_OBJ_FLAG_HIDDEN);
    }
}

void nw_modal_update(void) {
    if (!(news_modal && news_seq() != news_modal_seq)) return;
    news_modal_seq = news_seq();
    news_list_rebuild();
}

void nw_ticker_page0(void) {
    /* ticker belongs to page 0 — show it again (if news is on, and the
     * custom layout hasn't hidden it). */
    if (!(news_ticker && settings.news_enabled)) return;
    const layout_tile_t * L = layout_find(LT_NEWS_TICKER);
    if (L && L->visible) {
        if (news_box) ui_obj_clear_flag(news_box, LV_OBJ_FLAG_HIDDEN);
        ui_obj_clear_flag(news_ticker, LV_OBJ_FLAG_HIDDEN);
    } else {
        if (news_box) ui_obj_add_flag(news_box, LV_OBJ_FLAG_HIDDEN);
        ui_obj_add_flag(news_ticker, LV_OBJ_FLAG_HIDDEN);
    }
}

void nw_ticker_hide(void) {
    /* hide the page-0 ticker so it doesn't draw over the page-2 slots */
    if (news_box) ui_obj_add_flag(news_box, LV_OBJ_FLAG_HIDDEN);
    if (news_ticker) ui_obj_add_flag(news_ticker, LV_OBJ_FLAG_HIDDEN);
}

void nw_modal_dismiss(void) {
    news_art_close();
    if (news_modal) {
        lv_obj_del_async(news_modal);
        news_modal = NULL;
        news_list = NULL;
        memset(&news_hdr, 0, sizeof news_hdr);
    }
}

static void news_modal_close(lv_event_t * e) {
    if (e) lv_event_stop_bubbling(e);
    nw_modal_dismiss();
}
/* The page's X: close it our way (clears the statics) and tell ui_page we did (1). */
static int news_close_hook(void * ud) {
    (void)ud;
    news_modal_close(NULL);
    return 1;
}

/* Live ticker scroll-speed change from Settings (px/sec). */
void screen_home_set_ticker_speed(int spd) {
    if (!news_ticker) return;
    /* Below ~33 px/s the offset moves <1px per 30ms refresh, so the integer
       scroll position steps once a second instead of gliding — looks broken
       and choppy. Floor it to a smooth value. */
    if (spd < 30) spd = 30;
    lv_obj_set_style_anim_speed(news_ticker, spd, 0);
    /* lv_label only reads anim_speed when it (re)builds the scroll animation
       inside lv_label_refr_text — setting the style alone leaves the running
       anim at its old speed. Re-apply the long mode to rebuild it now so the
       change is visible immediately rather than at the next headline rotation. */
    lv_label_set_long_mode(news_ticker, LV_LABEL_LONG_SCROLL_CIRCULAR);
}

/* ---- the news screen: the headlines of one source, a button to the next one; a tap opens the article on its own page ---- */
#define NEWS_ROW_H  UI_FORM_BTN_H        /* a standard button high: a row is a button */

static void on_news_settings(lv_event_t * e) {
    (void)e;
    news_modal_close(NULL);
    open_news_modal(NULL);
}

/* The first article of feed f, or -1 */
static int news_first_of(int f) {
    int n = news_count();
    for (int i = 0; i < n; i++) if (news_item_feed(i) == f) return i;
    return -1;
}
/* The source after f that has articles, the first one again after the last; -1 = there is no other */
static int news_next_source(int f) {
    int nf = news_feed_count();
    for (int k = 1; k < nf; k++) {
        int g = ((f < 0 ? 0 : f) + k) % nf;
        if (g != f && news_first_of(g) >= 0) return g;
    }
    return -1;
}
static void news_source_name(int f, char * out, size_t n) {
    out[0] = 0;
    if (f >= 0) news_feed_name(f, out, n);
    if (!out[0]) snprintf(out, n, "%s", tr("Nieuws", "News"));
}
static lv_coord_t text_w(const lv_font_t * font, const char * s) {
    lv_point_t p;
    lv_txt_get_size(&p, s, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return p.x;
}

static void on_next_source(lv_event_t * e) {
    (void)e;
    int f = news_next_source(news_src);
    if (f < 0) return;
    news_src = f;
    news_list_rebuild();
    if (news_list) lv_obj_scroll_to_y(news_list, 0, LV_ANIM_OFF);
}
static void on_art_next_source(lv_event_t * e) {
    (void)e;
    int f = news_next_source(news_item_feed(news_art_i));
    if (f >= 0) news_art_fill(news_first_of(f));
}

static void news_header_build(ui_page_t * pg, news_hdr_t * h, lv_event_cb_t on_next) {
    h->settings = ui_page_add_button_ex(pg, tr("Instellen...", "Settings..."), on_news_settings, NULL, UI_PAGE_BTN_NEUTRAL, 0);
    h->next = lv_btn_create(pg->header);
    lv_obj_set_height(h->next, lv_obj_get_style_height(pg->close, 0));
    lv_obj_set_style_bg_color(h->next, lv_color_hex(THEME_BTN_BG), 0);
    lv_obj_set_style_radius(h->next, 12, 0);
    lv_obj_set_style_pad_hor(h->next, SX(14), 0);
    lv_obj_add_event_cb(h->next, on_next, LV_EVENT_CLICKED, NULL);
    lv_obj_add_flag(h->next, LV_OBJ_FLAG_HIDDEN);
    h->next_lbl = lv_label_create(h->next);
    lv_obj_set_style_text_font(h->next_lbl, SF(18), 0);
    lv_obj_set_style_text_color(h->next_lbl, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_center(h->next_lbl);
}

/* Title, subtitle and the button for source f. The button has the same place and width for every source, so a second
 * tap on the same spot goes on to the one after it: the title takes the room of the longest name. `wide_sub`: the
 * subtitle at its longest. */
static void news_header_set(ui_page_t * pg, news_hdr_t * h, int f, const char * sub, const char * wide_sub) {
    char name[64];
    news_source_name(f, name, sizeof name);
    ui_page_set_title(pg, name);
    ui_page_set_subtitle(pg, sub);
    int g = news_next_source(f);
    if (g < 0) { lv_obj_add_flag(h->next, LV_OBJ_FLAG_HIDDEN); return; }
    lv_obj_update_layout(pg->header);
    const lv_font_t * big = SF(28), * small = SF(12), * bf = SF(18);
    lv_coord_t x0 = lv_obj_get_x(pg->title), gap = SX(16);
    lv_coord_t room = (h->settings ? lv_obj_get_x(h->settings) : lv_obj_get_x(pg->close)) - gap - x0;
    lv_coord_t arrow = text_w(bf, "  " LV_SYMBOL_RIGHT), pad = 2 * SX(14);
    lv_coord_t tw = text_w(small, wide_sub), nw = 0;
    int nf = news_feed_count();
    for (int k = 0; k < nf; k++) {
        if (news_first_of(k) < 0) continue;
        char s[64];
        news_source_name(k, s, sizeof s);
        if (text_w(big, s) > tw) tw = text_w(big, s);
        if (text_w(bf, s) > nw) nw = text_w(bf, s);
    }
    tw += 2;
    lv_coord_t bw = nw + arrow + pad + 2;
    if (tw + gap + bw > room) {                    /* long names: the button gets up to 45 %, the title the rest */
        lv_coord_t most = room * 45 / 100;
        if (bw > most) bw = most;
        if (tw > room - gap - bw) tw = room - gap - bw;
    }
    if (lv_obj_get_width(pg->title) > tw) lv_obj_set_width(pg->title, tw);
    if (pg->subtitle) lv_obj_set_width(pg->subtitle, tw);
    char next[64], fit[80];
    news_source_name(g, next, sizeof next);
    ui_text_fit(bf, bw - pad - arrow, next, fit, sizeof fit);
    lv_label_set_text_fmt(h->next_lbl, "%s  " LV_SYMBOL_RIGHT, fit);
    lv_obj_set_width(h->next, bw);
    lv_obj_align(h->next, LV_ALIGN_TOP_LEFT, x0 + tw + gap, lv_obj_get_y(pg->close));
    lv_obj_clear_flag(h->next, LV_OBJ_FLAG_HIDDEN);
}

/* ---- the article page ---- */
static void news_art_close(void) {
    if (news_art) {
        lv_obj_del_async(news_art);
        news_art = NULL;
        memset(&news_art_hdr, 0, sizeof news_art_hdr);
        news_art_title = news_art_body = news_art_prev = news_art_next = news_art_qr = news_card = NULL;
        news_qr_pop = NULL;
    }
}
static int news_art_close_hook(void * ud) {
    (void)ud;
    news_art_close();
    return 1;
}

static void on_qr_close(lv_event_t * e) {
    (void)e;
    ui_form_popup_close(news_qr_pop);
    news_qr_pop = NULL;
}
static void news_qr_open(void);
static void on_qr_open(lv_event_t * e) { (void)e; if (!news_qr_pop) news_qr_open(); }

static void on_art_step(lv_event_t * e) {
    int d = (int)(intptr_t)lv_event_get_user_data(e);
    int i = news_art_i + d;
    if (i >= 0 && i < news_count()) news_art_fill(i);
}

static void news_art_build(lv_obj_t * root) {
    int mx = SX(12), top = SY(70), bh = SY(UI_FORM_BTN_H), gap = SY(12);
    news_header_build(&news_art_pg, &news_art_hdr, on_art_next_source);
    news_card = lv_obj_create(root);
    lv_obj_set_size(news_card, LV_HOR_RES - 2 * mx, LV_VER_RES - top - gap - bh - gap);
    lv_obj_set_pos(news_card, mx, top);
    lv_obj_set_style_bg_color(news_card, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_bg_opa(news_card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(news_card, 0, 0);
    lv_obj_set_style_radius(news_card, 12, 0);
    lv_obj_set_style_pad_all(news_card, SX(14), 0);
    lv_obj_set_style_pad_row(news_card, SY(10), 0);
    lv_obj_set_flex_flow(news_card, LV_FLEX_FLOW_COLUMN);
    lv_obj_add_flag(news_card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(news_card, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(news_card, LV_SCROLLBAR_MODE_AUTO);
    news_art_title = lv_label_create(news_card);
    lv_obj_set_style_text_font(news_art_title, SF(22), 0);
    lv_obj_set_style_text_color(news_art_title, lv_color_hex(THEME_TEXT_HI), 0);
    lv_label_set_long_mode(news_art_title, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(news_art_title, lv_pct(100));
    news_art_body = lv_label_create(news_card);
    lv_obj_set_style_text_font(news_art_body, SF(16), 0);
    lv_obj_set_style_text_color(news_art_body, lv_color_hex(news_body_text()), 0);
    lv_obj_set_style_text_line_space(news_art_body, SY(4), 0);
    lv_label_set_long_mode(news_art_body, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(news_art_body, lv_pct(100));

    news_art_prev = ui_form_button(root, tr("Vorige", "Previous"), 150, UI_FORM_BTN_SEC, on_art_step, (void *)(intptr_t)-1);
    lv_obj_align(news_art_prev, LV_ALIGN_BOTTOM_LEFT, mx, -gap);
    news_art_next = ui_form_button(root, tr("Volgende", "Next"), 150, UI_FORM_BTN_SEC, on_art_step, (void *)(intptr_t)1);
    lv_obj_align(news_art_next, LV_ALIGN_BOTTOM_RIGHT, -mx, -gap);
    news_art_qr = ui_form_button(root, tr("Lees op je telefoon...", "Read on your phone..."), 330, UI_FORM_BTN_SEC, on_qr_open, NULL);
    lv_obj_align(news_art_qr, LV_ALIGN_BOTTOM_MID, 0, -gap);
}

static void news_art_fill(int i) {
    int n = news_count();
    if (!news_art || i < 0 || i >= n) return;
    news_art_i = i;
    static char body[NEWS_BODY_MAX];
    char title[NEWS_TITLE_MAX] = "";
    news_art_link[0] = 0; body[0] = 0;
    news_item(i, title, sizeof title, news_art_link, sizeof news_art_link);
    news_body(i, body, sizeof body);
    int f = news_item_feed(i);
    snprintf(news_art_head, sizeof news_art_head, "%s", title);
    char sub[64], wide[64];
    snprintf(sub, sizeof sub, tr("artikel %d van %d", "article %d of %d"), i + 1, n);
    snprintf(wide, sizeof wide, tr("artikel %d van %d", "article %d of %d"), 888, n);
    news_header_set(&news_art_pg, &news_art_hdr, f, sub, wide);
    if (f >= 0 && f != news_src) {                 /* the list behind it follows: the X leads back to this source */
        news_src = f;
        news_list_rebuild();
        if (news_list) lv_obj_scroll_to_y(news_list, 0, LV_ANIM_OFF);
    }
    ui_label_set_text(news_art_title, title);
    ui_label_set_text(news_art_body, body[0] ? body : tr("(geen samenvatting beschikbaar)", "(no summary available)"));
    lv_obj_scroll_to_y(news_card, 0, LV_ANIM_OFF);
    ui_form_button_usable(news_art_prev, i > 0);
    ui_form_button_usable(news_art_next, i < n - 1);
    ui_form_button_usable(news_art_qr, news_art_link[0] != 0);
}

/* The QR popup: the link of the article as a QR code, so it opens on the phone. */
static void news_qr_open(void) {
    lv_obj_t * panel;
    news_qr_pop = ui_form_popup(news_art, tr("Lees op je telefoon", "Read on your phone"), 640, 330, &panel);
    const int qd = 190;                                          /* the white box, design px */
    lv_obj_t * box = lv_obj_create(panel);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, SX(qd), SX(qd));
    lv_obj_align(box, LV_ALIGN_TOP_LEFT, SX(24), SY(66));
    lv_obj_set_style_bg_color(box, lv_color_hex(0xffffff), 0);
    lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(box, 8, 0);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t * q = lv_qrcode_create(box, SX(qd) - SX(20), lv_color_hex(0x000000), lv_color_hex(0xffffff));
    lv_qrcode_update(q, news_art_link, (uint32_t)strlen(news_art_link));
    lv_obj_center(q);
    lv_obj_clear_flag(q, LV_OBJ_FLAG_CLICKABLE);

    const int tx = 24 + qd + 28, tw = 640 - tx - 24;
    lv_obj_t * col = lv_obj_create(panel);
    lv_obj_remove_style_all(col);
    lv_obj_set_size(col, SX(tw), SY(190));
    lv_obj_align(col, LV_ALIGN_TOP_LEFT, SX(tx), SY(66));
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(col, SY(6), 0);
    lv_obj_clear_flag(col, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t * h = lv_label_create(col);
    lv_obj_set_style_text_font(h, SF(22), 0);
    lv_obj_set_style_text_color(h, lv_color_hex(THEME_TEXT_HI), 0);
    lv_label_set_long_mode(h, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(h, lv_pct(100));
    lv_label_set_text(h, tr("Scan de QR-code met je telefoon", "Scan the QR code with your phone"));
    lv_obj_t * cap = lv_label_create(col);
    lv_obj_set_style_text_font(cap, SF(12), 0);
    lv_obj_set_style_text_color(cap, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_label_set_text(cap, tr("Artikel", "Article"));
    lv_obj_t * t = lv_label_create(col);
    lv_obj_set_style_text_font(t, SF(16), 0);
    lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_HI), 0);
    lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    lv_obj_set_size(t, SX(tw), 2 * lv_font_get_line_height(SF(16)));
    lv_label_set_text(t, news_art_head);
    lv_obj_t * u = lv_label_create(col);
    lv_obj_set_style_text_font(u, SF(14), 0);
    lv_obj_set_style_text_color(u, lv_color_hex(THEME_ACCENT_BLUE), 0);
    lv_label_set_long_mode(u, LV_LABEL_LONG_CLIP);
    lv_obj_set_size(u, SX(tw), lv_font_get_line_height(SF(14)));
    const char * shown = news_art_link;
    if (!strncmp(shown, "https://", 8)) shown += 8; else if (!strncmp(shown, "http://", 7)) shown += 7;
    char fitu[NEWS_LINK_MAX];
    ui_text_fit(SF(14), SX(tw), shown, fitu, sizeof fitu);
    lv_label_set_text(u, fitu);

    lv_obj_t * b = ui_form_button(panel, tr("Sluiten", "Close"), 200, UI_FORM_BTN_SEC, on_qr_close, NULL);
    lv_obj_align(b, LV_ALIGN_BOTTOM_RIGHT, -SX(24), -SY(20));
}

/* ---- the list page ---- */
static void on_news_item(lv_event_t * e) {
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (!news_art) {
        ui_page_t pg = ui_page_create("", UI_PAGE_OVERLAY);
        news_art_pg = pg;
        news_art = pg.root;
        ui_page_set_on_close(&news_art_pg, news_art_close_hook, NULL);
        news_art_build(pg.root);
        lv_obj_move_foreground(news_art);
    }
    news_art_fill(i);
}

static void news_add_item_row(int i) {
    char ti[NEWS_TITLE_MAX];
    if (news_item(i, ti, sizeof ti, NULL, 0) != 0) return;
    lv_obj_t * b = lv_obj_create(news_list);
    lv_obj_remove_style_all(b);
    lv_obj_set_size(b, lv_pct(100), SY(NEWS_ROW_H));
    lv_obj_set_style_bg_color(b, lv_color_hex(THEME_ROW_BG), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(b, 8, 0);
    lv_obj_clear_flag(b, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_add_event_cb(b, on_news_item, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    lv_obj_t * l = lv_label_create(b);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_width(l, lv_pct(94));
    lv_obj_set_style_text_font(l, SF(16), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
    lv_label_set_text(l, ti);
    lv_obj_align(l, LV_ALIGN_LEFT_MID, SX(14), 0);
}

static void news_list_rebuild(void) {
    if (!news_list) return;
    lv_obj_clean(news_list);
    int nf = news_feed_count();
    int n  = news_count();
    if (n == 0) {
        news_header_set(&news_pg, &news_hdr, -1, "", "");
        lv_obj_t * empty = lv_label_create(news_list);
        lv_obj_set_style_text_font(empty, SF(16), 0);
        lv_obj_set_style_text_color(empty, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_label_set_long_mode(empty, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(empty, lv_pct(100));
        lv_label_set_text(empty, tr("Geen artikelen geladen. Controleer de verbinding en de feeds in Instellen...",
                                    "No articles loaded. Check the connection and the feeds in Settings..."));
        return;
    }
    if (nf > 0 && news_first_of(news_src) < 0) {   /* the feeds changed, or this one is empty now */
        int f = news_next_source(news_src < nf ? news_src : 0);
        news_src = f >= 0 ? f : 0;
    }
    int shown = 0, one = nf > 0 && news_first_of(news_src) >= 0;
    for (int i = 0; i < n; i++)                    /* no feed grouping (pre-upgrade data): all of them */
        if (!one || news_item_feed(i) == news_src) { news_add_item_row(i); shown++; }
    char sub[64], wide[64], upd[32] = "";
    time_t u = news_last_update();
    if (u) {
        struct tm tm; localtime_r(&u, &tm);
        snprintf(upd, sizeof upd, tr(", bijgewerkt %02d:%02d", ", updated %02d:%02d"), tm.tm_hour, tm.tm_min);
    }
    snprintf(sub, sizeof sub, tr("%d artikelen%s", "%d articles%s"), shown, upd);
    snprintf(wide, sizeof wide, tr("%d artikelen%s", "%d articles%s"), 88, upd);
    news_header_set(&news_pg, &news_hdr, one ? news_src : -1, sub, wide);
}

void nw_tap(lv_event_t * e) {
    (void)e;
    if (news_modal) return;
    if (news_count() == 0) news_wake_fetch();
    news_modal_seq = news_seq();
    /* The frame (title, X top right) is a ui_page overlay on lv_layer_top(), like the other
     * full pages; the X runs news_close_hook() so our statics are cleared too. */
    news_pg = ui_page_create(tr("Nieuws", "News"), UI_PAGE_OVERLAY);
    ui_page_set_on_close(&news_pg, news_close_hook, NULL);
    news_modal = news_pg.root;
    news_header_build(&news_pg, &news_hdr, on_next_source);

    int mx = SX(12), top = SY(70), bot = SY(12);
    news_list = lv_obj_create(news_modal);
    lv_obj_remove_style_all(news_list);
    lv_obj_set_size(news_list, LV_HOR_RES - 2 * mx, LV_VER_RES - top - bot);
    lv_obj_set_pos(news_list, mx, top);
    lv_obj_set_flex_flow(news_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(news_list, SY(6), 0);
    lv_obj_set_style_pad_right(news_list, SX(8), 0);
    lv_obj_add_flag(news_list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(news_list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(news_list, LV_SCROLLBAR_MODE_AUTO);
    news_src = 0;                                  /* always from the first source */
    news_list_rebuild();
    lv_obj_move_foreground(news_modal);
}

/* Open the news reader from elsewhere (e.g. Settings → News) so it's reachable
   even when the home-screen ticker is turned off. */
void screen_home_open_news(void) { nw_tap(NULL); }

void nw_sum_build(lv_obj_t * tile) {
    tile_news_sum_lbl = lv_label_create(tile);
    ui_obj_set_style_text_color(tile_news_sum_lbl, lv_color_hex(THEME_TEXT_HI), 0);
    ui_obj_set_style_text_font(tile_news_sum_lbl, SF(14), 0);
    lv_label_set_long_mode(tile_news_sum_lbl, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(tile_news_sum_lbl, LV_PCT(94));
    ui_obj_align(tile_news_sum_lbl, LV_ALIGN_TOP_LEFT, 0, 38);
    ui_label_set_text(tile_news_sum_lbl, "...");
}

void nw_ticker_build(lv_obj_t * root) {
    /* News ticker — in custom layout, rendered inside its own tile box adhering
     * to the grid cell bounds (width & height); in default layout, full-width strip
     * at the top of the bottom band. Tap opens the news reader (headline list +
     * article pane, nw_tap). */
    int ntx = SX(12), nty = SY(432), ntw = SX(1000), nth = SY(36);
    int custom_nt = 0;
    int nt_show = settings.news_enabled;
    const layout_tile_t * Lt = layout_find(LT_NEWS_TICKER);
    if (!Lt || !Lt->visible) {
        nt_show = 0;
    } else {
        layout_cell_px(Lt->col, Lt->row, Lt->w, Lt->h, &ntx, &nty, &ntw, &nth);
        ntx += 4; nty += 4; ntw -= 8; nth -= 8;     /* inter-tile margin */
        custom_nt = 1;
    }

    if (custom_nt) {
        news_box = lv_obj_create(root);
        lv_obj_set_pos(news_box, ntx, nty);
        lv_obj_set_size(news_box, ntw, nth);
        ui_obj_set_style_bg_color(news_box, lv_color_hex(THEME_CARD_BG), 0);
        lv_obj_set_style_radius(news_box, 14, 0);
        ui_obj_set_style_border_width(news_box, 0, 0);
        lv_obj_set_style_pad_all(news_box, 0, 0);
        ui_obj_clear_flag(news_box, LV_OBJ_FLAG_SCROLLABLE);
        ui_obj_add_flag(news_box, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(news_box, nw_tap, LV_EVENT_CLICKED, NULL);

        /* Accent bar on top */
        lv_obj_t * bar = lv_obj_create(news_box);
        lv_obj_set_size(bar, ntw > 20 ? ntw - 20 : ntw, 4);
        ui_obj_align(bar, LV_ALIGN_TOP_MID, 0, 0);
        ui_obj_set_style_bg_color(bar, lv_color_hex(0x666688), 0);
        ui_obj_set_style_border_width(bar, 0, 0);
        lv_obj_set_style_radius(bar, 2, 0);
        ui_obj_add_flag(bar, LV_OBJ_FLAG_HIDDEN);   /* accent bars are no longer shown */

        /* Title */
        lv_obj_t * tlbl = lv_label_create(news_box);
        ui_obj_set_style_text_color(tlbl, lv_color_hex(THEME_TEXT_DIM), 0);
        ui_obj_set_style_text_font(tlbl, SF(15), 0);
        ui_label_set_text(tlbl, tr("Nieuws", "News"));

        /* News ticker text scrolling within tile width */
        news_ticker = lv_label_create(news_box);
        lv_label_set_long_mode(news_ticker, LV_LABEL_LONG_SCROLL_CIRCULAR);
        lv_obj_set_style_anim_speed(news_ticker,
            settings.news_scroll_speed >= 30 ? settings.news_scroll_speed : 30, 0);
        ui_obj_set_style_text_color(news_ticker, lv_color_hex(THEME_TEXT_HI), 0);
        ui_label_set_text(news_ticker, "");
        ui_obj_add_flag(news_ticker, LV_OBJ_FLAG_EVENT_BUBBLE);

        if (nth < 56) {
            ui_obj_align(tlbl, LV_ALIGN_LEFT_MID, 10, 0);
            ui_obj_align(news_ticker, LV_ALIGN_LEFT_MID, 75, 0);
            lv_obj_set_width(news_ticker, ntw > 85 ? ntw - 85 : ntw);
            ui_obj_set_style_text_font(news_ticker, SF(16), 0);
        } else {
            ui_obj_align(tlbl, LV_ALIGN_TOP_LEFT, 10, 8);
            ui_obj_align(news_ticker, LV_ALIGN_TOP_LEFT, 10, nth >= 80 ? 38 : 28);
            lv_obj_set_width(news_ticker, ntw > 20 ? ntw - 20 : ntw);
            ui_obj_set_style_text_font(news_ticker, nth >= 80 ? SF(20) : SF(16), 0);
        }

        if (!nt_show) ui_obj_add_flag(news_box, LV_OBJ_FLAG_HIDDEN);
    } else {
        news_box = NULL;
        news_ticker = lv_label_create(root);
        lv_label_set_long_mode(news_ticker, LV_LABEL_LONG_SCROLL_CIRCULAR);
        lv_obj_set_style_anim_speed(news_ticker,
            settings.news_scroll_speed >= 30 ? settings.news_scroll_speed : 30, 0);
        lv_obj_set_width(news_ticker, SX(1000));
        ui_obj_align(news_ticker, LV_ALIGN_TOP_LEFT, SX(12), SY(432));
        ui_obj_set_style_text_color(news_ticker, lv_color_hex(news_body_text()), 0);
        ui_obj_set_style_text_font(news_ticker, SF(18), 0);
        ui_label_set_text(news_ticker, "");
        ui_obj_add_flag(news_ticker, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_ext_click_area(news_ticker, 12);
        lv_obj_add_event_cb(news_ticker, nw_tap, LV_EVENT_CLICKED, NULL);
        if (!nt_show) ui_obj_add_flag(news_ticker, LV_OBJ_FLAG_HIDDEN);
    }
}

/* A preview of the ticker tile (LT_NEWS_TICKER) for the "Tegel toevoegen" window (tile_preview.c): the card at w x h px
 * with the title and the first headline, still (the home ticker scrolls). */
lv_obj_t * nw_ticker_preview(lv_obj_t * parent, int w, int h) {
    lv_obj_t * box = lv_obj_create(parent);
    lv_obj_set_size(box, w, h);
    ui_obj_set_style_bg_color(box, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_radius(box, 14, 0);
    ui_obj_set_style_border_width(box, 0, 0);
    lv_obj_set_style_pad_all(box, 0, 0);
    ui_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t * tlbl = lv_label_create(box);
    ui_obj_set_style_text_color(tlbl, lv_color_hex(THEME_TEXT_DIM), 0);
    ui_obj_set_style_text_font(tlbl, SF(15), 0);
    ui_label_set_text(tlbl, tr("Nieuws", "News"));
    lv_obj_t * tk = lv_label_create(box);
    lv_label_set_long_mode(tk, LV_LABEL_LONG_DOT);
    ui_obj_set_style_text_color(tk, lv_color_hex(THEME_TEXT_HI), 0);
    char ti[160] = "";
    if (news_count() > 0) news_item(0, ti, sizeof ti, NULL, 0);
    ui_label_set_text(tk, ti[0] ? ti : tr("Geen nieuws", "No news"));
    if (h < 56) {
        ui_obj_align(tlbl, LV_ALIGN_LEFT_MID, 10, 0);
        ui_obj_align(tk, LV_ALIGN_LEFT_MID, 75, 0);
        lv_obj_set_width(tk, w > 85 ? w - 85 : w);
        ui_obj_set_style_text_font(tk, SF(16), 0);
    } else {
        ui_obj_align(tlbl, LV_ALIGN_TOP_LEFT, 10, 8);
        ui_obj_align(tk, LV_ALIGN_TOP_LEFT, 10, h >= 80 ? 38 : 28);
        lv_obj_set_width(tk, w > 20 ? w - 20 : w);
        ui_obj_set_style_text_font(tk, h >= 80 ? SF(20) : SF(16), 0);
    }
    return box;
}

/* A preview of the summary tile for the "Tegel toevoegen" window (tile_preview.c); leaves the home tile alone. */
void nw_sum_preview(lv_obj_t * tile) {
    lv_obj_t * s_lbl = tile_news_sum_lbl;
    nw_sum_build(tile);
    nw_sum_update();
    tile_news_sum_lbl = s_lbl;
}

void nw_forget(void) {
    tile_news_sum_lbl = NULL;
    news_box = NULL;
    news_ticker = NULL;
    news_last_first[0] = '\0';
    news_last_nn = 0;
}

#ifdef SIM
/* which: 0 Vorige, 1 Volgende, 2 "Lees op je telefoon...", 3 the QR popup, 4 the article's title label;
 * the list page: 5 the next-source button, 6 its text, 7 the page's title, 8 the list; the article page: 9 the
 * next-source button, 10 the page's title */
lv_obj_t * nw_sim_obj(int which) {
    switch (which) { case 0: return news_art_prev; case 1: return news_art_next; case 2: return news_art_qr;
                     case 3: return news_qr_pop; case 4: return news_art_title;
                     case 5: return news_hdr.next; case 6: return news_hdr.next_lbl; case 7: return news_modal ? news_pg.title : NULL;
                     case 8: return news_list; case 9: return news_art_hdr.next; case 10: return news_art ? news_art_pg.title : NULL; }
    return NULL;
}
/* The sim shows the article page (and its QR popup) without taps. */
void nw_sim_article(int i, int qr) {
    ui_page_t pg = ui_page_create("", UI_PAGE_OVERLAY);
    news_art_pg = pg;
    news_art = pg.root;
    ui_page_set_on_close(&news_art_pg, news_art_close_hook, NULL);
    news_art_build(pg.root);
    news_art_fill(i);
    lv_obj_move_foreground(news_art);
    if (qr) news_qr_open();
}
#endif
