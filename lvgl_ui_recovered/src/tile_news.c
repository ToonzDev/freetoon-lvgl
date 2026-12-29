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
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>

/* The news page in the colour theme (backlog #133). Blauw and Licht keep
 * about their old fixed colours; Donker and Kleurrijk follow their palette. */
static uint32_t news_pane_bg(void)   { return settings.home_light_mode ? THEME_ROW_BG : THEME_BG; }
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
static lv_obj_t * news_modal     = NULL;
static lv_obj_t * news_pane      = NULL;   /* scrollable right reading pane */
static lv_obj_t * news_body_lbl  = NULL;   /* reading pane article text */
static lv_obj_t * news_body_title = NULL;
static lv_obj_t * news_list      = NULL;   /* collapsible per-feed headline list */
static bool       news_collapsed[NEWS_MAX_FEEDS];  /* per-feed collapse state */
static int        news_modal_seq = -1;     /* last news_seq() rendered in news_modal */
static int        news_had_items = 0;      /* whether news_modal had items on last render */
static void news_list_rebuild(void);
static void news_show_body(int i);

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
    if (!news_had_items && news_count() > 0) {
        news_had_items = 1;
        news_show_body(0);
    }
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
    if (news_modal) {
        lv_obj_del_async(news_modal);
        news_modal = NULL;
    }
}

static void news_modal_close(lv_event_t * e) {
    if (e) lv_event_stop_bubbling(e);
    if (news_modal) {
        lv_obj_del_async(news_modal);
        news_modal = NULL;
        news_pane = NULL;
        news_body_lbl = NULL;
        news_body_title = NULL;
        news_list = NULL;
    }
}
/* The page's X: close it our way (clears the statics) and tell ui_page we did (1). */
static int news_close_hook(void * ud) {
    (void)ud;
    news_modal_close(NULL);
    return 1;
}
/* Show the i-th article's title + summary in the reading pane. */
static void news_show_body(int i) {
    if (news_pane) lv_obj_scroll_to_y(news_pane, 0, LV_ANIM_OFF);
    if (news_count() == 0) {
        if (news_body_title) ui_label_set_text(news_body_title, tr("Geen artikelen geladen", "No articles loaded"));
        if (news_body_lbl)   ui_label_set_text(news_body_lbl,
            tr("Er zijn nog geen nieuwsberichten opgehaald.\n\nControleer of de Toon verbinding heeft met internet en of de RSS-feed URL klopt in Instellingen -> Nieuwslezer.",
               "No news articles loaded yet.\n\nCheck if Toon is connected to the internet and verify the RSS feed URL in Settings -> Newsreader."));
        return;
    }
    char title[NEWS_TITLE_MAX] = "", body[NEWS_BODY_MAX] = "";
    news_item(i, title, sizeof title, NULL, 0);
    news_body(i, body, sizeof body);
    if (news_body_title) ui_label_set_text(news_body_title, title);
    if (news_body_lbl)   ui_label_set_text(news_body_lbl,
                             body[0] ? body : tr("(geen samenvatting beschikbaar)", "(no summary available)"));
}
static void on_news_item(lv_event_t * e) {
    news_show_body((int)(intptr_t)lv_event_get_user_data(e));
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

/* Tap a feed header → toggle that feed's section collapsed/expanded. */
static void on_news_feed_toggle(lv_event_t * e) {
    int f = (int)(intptr_t)lv_event_get_user_data(e);
    if (f >= 0 && f < NEWS_MAX_FEEDS) news_collapsed[f] = !news_collapsed[f];
    news_list_rebuild();
}

/* Add one tappable headline row (article i) to the list. */
static void news_add_item_row(int i) {
    char ti[NEWS_TITLE_MAX];
    if (news_item(i, ti, sizeof ti, NULL, 0) != 0) return;
    lv_obj_t * b = lv_list_add_btn(news_list, NULL, ti);
    ui_obj_set_style_border_color(b, lv_color_hex(THEME_BORDER), 0);
    ui_obj_set_style_text_font(b, SF(16), 0);
    ui_obj_set_style_bg_color(b, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_add_event_cb(b, on_news_item, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    lv_obj_t * bl = lv_obj_get_child(b, lv_obj_get_child_cnt(b) - 1);
    if (bl) {
        lv_label_set_long_mode(bl, LV_LABEL_LONG_DOT);
        lv_obj_set_width(bl, lv_pct(100));
        ui_obj_set_style_text_color(bl, lv_color_hex(THEME_TEXT_HI), 0);
    }
}

/* Rebuild the headline list grouped by feed, honouring per-feed collapse. */
static void news_list_rebuild(void) {
    if (!news_list) return;
    lv_obj_clean(news_list);
    int nf = news_feed_count();
    int n  = news_count();
    if (n == 0) {
        lv_obj_t * empty = lv_list_add_text(news_list, tr("Geen artikelen geladen", "No articles loaded"));
        ui_obj_set_style_text_font(empty, SF(16), 0);
        ui_obj_set_style_text_color(empty, lv_color_hex(THEME_TEXT_DIM), 0);
        ui_obj_set_style_bg_opa(empty, LV_OPA_TRANSP, 0);
        return;
    }
    for (int f = 0; f < nf; f++) {
        char fname[64]; news_feed_name(f, fname, sizeof fname);
        int cnt = 0;
        for (int i = 0; i < n; i++) if (news_item_feed(i) == f) cnt++;
        char hdr[128];
        snprintf(hdr, sizeof hdr, "%s  %s  (%d)",
                 news_collapsed[f] ? LV_SYMBOL_RIGHT : LV_SYMBOL_DOWN, fname, cnt);
        lv_obj_t * h = lv_list_add_btn(news_list, NULL, hdr);
        ui_obj_set_style_border_color(h, lv_color_hex(THEME_BORDER), 0);
        ui_obj_set_style_text_font(h, SF(16), 0);
        ui_obj_set_style_bg_color(h, lv_color_hex(THEME_BTN_BG), 0);
        ui_obj_set_style_bg_opa(h, LV_OPA_COVER, 0);
        ui_obj_set_style_text_color(h, lv_color_hex(news_head_text()), 0);
        lv_obj_add_event_cb(h, on_news_feed_toggle, LV_EVENT_CLICKED, (void *)(intptr_t)f);
        if (news_collapsed[f]) continue;
        for (int i = 0; i < n; i++)
            if (news_item_feed(i) == f) news_add_item_row(i);
    }
    /* No feed grouping (e.g. pre-upgrade data) → flat list. */
    if (nf == 0)
        for (int i = 0; i < n; i++) news_add_item_row(i);
}

void nw_tap(lv_event_t * e) {
    (void)e;
    if (news_modal) return;
    if (news_count() == 0) news_wake_fetch();
    news_modal_seq = news_seq();
    news_had_items = (news_count() > 0);
    /* The frame (title, X top right) is a ui_page overlay on lv_layer_top(), like the other
     * full pages; the X runs news_close_hook() so our statics are cleared too. */
    ui_page_t pg = ui_page_create(tr("Nieuws", "News"), UI_PAGE_OVERLAY);
    ui_page_set_on_close(&pg, news_close_hook, NULL);
    news_modal = pg.root;
    lv_obj_t * card = pg.root;

    int margin_x = SX(12);
    int top_y    = SY(70);   /* under the page header */
    int bot_pad  = SY(12);
    int avail_w  = LV_HOR_RES - (margin_x * 3);
    int list_w   = (avail_w * 44) / 100;
    int pane_w   = avail_w - list_w;
    int content_h = LV_VER_RES - top_y - bot_pad;

    news_list = lv_list_create(card);
    lv_obj_set_size(news_list, list_w, content_h);
    lv_obj_set_pos(news_list, margin_x, top_y);
    ui_obj_set_style_bg_color(news_list, lv_color_hex(news_pane_bg()), 0);
    ui_obj_set_style_border_color(news_list, lv_color_hex(THEME_BORDER), 0);
    /* Start with every feed expanded; headers collapse/expand on tap. */
    for (int f = 0; f < NEWS_MAX_FEEDS; f++) news_collapsed[f] = false;
    news_list_rebuild();

    /* Reading pane (right) — full-height vertically scrollable column holding
       both the selected article's title and full body text. */
    news_pane = lv_obj_create(card);
    lv_obj_set_size(news_pane, pane_w, content_h);
    lv_obj_set_pos(news_pane, margin_x + list_w + margin_x, top_y);
    ui_obj_set_style_bg_color(news_pane, lv_color_hex(news_pane_bg()), 0);
    ui_obj_set_style_border_width(news_pane, 0, 0);
    lv_obj_set_style_radius(news_pane, 10, 0);
    lv_obj_set_style_pad_all(news_pane, SX(12), 0);
    lv_obj_set_style_pad_row(news_pane, SY(10), 0);
    lv_obj_set_flex_flow(news_pane, LV_FLEX_FLOW_COLUMN);
    ui_obj_add_flag(news_pane, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(news_pane, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(news_pane, LV_SCROLLBAR_MODE_AUTO);

    news_body_title = lv_label_create(news_pane);
    ui_obj_set_style_text_font(news_body_title, SF(20), 0);
    ui_obj_set_style_text_color(news_body_title, lv_color_hex(THEME_TEXT_HI), 0);
    lv_label_set_long_mode(news_body_title, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(news_body_title, lv_pct(100));

    news_body_lbl = lv_label_create(news_pane);
    ui_obj_set_style_text_font(news_body_lbl, SF(16), 0);
    ui_obj_set_style_text_color(news_body_lbl, lv_color_hex(news_body_text()), 0);
    lv_obj_set_style_text_line_space(news_body_lbl, SY(4), 0);
    lv_label_set_long_mode(news_body_lbl, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(news_body_lbl, lv_pct(100));

    news_show_body(0);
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
