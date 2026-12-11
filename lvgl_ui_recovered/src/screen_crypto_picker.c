/*
 * screen_crypto_picker.c — live-search picker for the Crypto integration's
 * tracked coins. Opened from Settings. Searches the provider's coins.tsv cache
 * (~17k CoinGecko coins, id<TAB>symbol<TAB>name), lets the user pick up to 5
 * (the first = the home-tile primary), writes the COIN= lines into the
 * provider's crypto.conf and reloads the daemon.
 *
 * Persistence lives entirely in crypto.conf (the provider's own file), NOT
 * toonui.cfg — so it never touches the settings.c loader that truncated the
 * news feeds.
 */
#include "screens.h"
#include "strutil.h"
#include "display.h"   /* SX()/SY() scaling for Toon 1 (800x480) vs Toon 2 (1024x600) */
#include "i18n.h"
#include "settings.h"
#include "theme.h"
#include "shell_util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <signal.h>

#define COINS_TSV   "/mnt/data/integrations/crypto/coins.tsv"
#define CRYPTO_CONF "/mnt/data/integrations/crypto/crypto.conf"
#define MAX_PICK    5
#define MAX_RESULTS 40       /* cap the visible result list — searching narrows it */

static lv_obj_t * scr_root;
static lv_obj_t * ta_search;
static lv_obj_t * lst_results;
static lv_obj_t * lbl_picked;
static lv_obj_t * kb;

/* Selected coins, in order (first = tile primary). */
static char sel_id[MAX_PICK][64];
static char sel_sym[MAX_PICK][24];
static int  sel_n = 0;

/* Result buttons carry a malloc'd "id\tsym" as user data. */
static void on_btn_delete(lv_event_t * e) {
    lv_obj_t * btn = lv_event_get_target(e);
    free(lv_obj_get_user_data(btn));
    lv_obj_set_user_data(btn, NULL);
}

static int sel_index(const char * id) {
    for (int i = 0; i < sel_n; i++) if (strcmp(sel_id[i], id) == 0) return i;
    return -1;
}

static void update_picked_label(void) {
    char buf[256]; int o = 0;
    o += snprintf(buf + o, sizeof buf - o, tr("Gekozen %d/%d: ", "Selected %d/%d: "), sel_n, MAX_PICK);
    for (int i = 0; i < sel_n && o < (int)sizeof buf - 8; i++)
        o += snprintf(buf + o, sizeof buf - o, "%s%s%s",
                      i ? ", " : "", sel_sym[i], i == 0 ? tr(" (tegel)", " (tile)") : "");
    if (sel_n == 0) snprintf(buf, sizeof buf, tr("Gekozen 0/%d - tik op een munt", "Selected 0/%d - tap a coin"), MAX_PICK);
    lv_label_set_text(lbl_picked, buf);
}

/* lower-case copy for case-insensitive matching */
static void lc(const char * s, char * out, size_t osz) {
    size_t i = 0; for (; s[i] && i < osz - 1; i++) out[i] = (char)tolower((unsigned char)s[i]); out[i] = 0;
}

static void on_pick(lv_event_t * e);

/* Re-filter coins.tsv against the search box and rebuild the result list. */
static void refilter(void) {
    lv_obj_clean(lst_results);
    const char * q = lv_textarea_get_text(ta_search);
    char ql[64]; lc(q, ql, sizeof ql);
    if (!ql[0]) {
        lv_obj_t * b = lv_list_add_text(lst_results, tr("Typ om te zoeken (naam of symbool)...",
                                                        "Type to search (name or symbol)..."));
        if (b) lv_obj_set_style_text_color(b, lv_color_hex(THEME_TEXT_MUTED), 0);
        return;
    }
    FILE * f = fopen(COINS_TSV, "r");
    if (!f) {
        lv_obj_t * b = lv_list_add_text(lst_results, tr("coins.tsv ontbreekt - crypto-integratie nog niet geinstalleerd?",
                                                       "coins.tsv missing - crypto integration not installed yet?"));
        if (b) lv_obj_set_style_text_color(b, lv_color_hex(THEME_TEXT_MUTED), 0);
        return;
    }
    char line[256]; int shown = 0;
    while (fgets(line, sizeof line, f) && shown < MAX_RESULTS) {
        char * nl = strchr(line, '\n'); if (nl) *nl = 0;
        char * t1 = strchr(line, '\t'); if (!t1) continue; *t1 = 0;
        char * id = line; char * sym = t1 + 1;
        char * t2 = strchr(sym, '\t'); char * name = sym;
        if (t2) { *t2 = 0; name = t2 + 1; }
        char hay[256]; char idl[64], syml[24], naml[160];
        lc(id, idl, sizeof idl); lc(sym, syml, sizeof syml); lc(name, naml, sizeof naml);
        snprintf(hay, sizeof hay, "%s %s %s", idl, syml, naml);
        if (!strstr(hay, ql)) continue;
        char label[128];
        snprintf(label, sizeof label, "%s%s  (%s)%s",
                 sel_index(id) >= 0 ? LV_SYMBOL_OK " " : "", name, sym,
                 sel_index(id) >= 0 ? "" : "");
        lv_obj_t * btn = lv_list_add_btn(lst_results, NULL, label);
        lv_obj_set_style_bg_color(btn, lv_color_hex(THEME_ROW_BG), 0);
        lv_obj_set_style_text_color(btn, lv_color_hex(THEME_TEXT_HI), 0);
        /* stash the id+sym on the button via user_data (id\tsym, heap copy);
         * freed with the button (the list is rebuilt on every keystroke). */
        char * ud = malloc(96);
        if (!ud) continue;
        str_printf(ud, 96, "%s\t%s", id, sym);
        lv_obj_set_user_data(btn, ud);
        lv_obj_add_event_cb(btn, on_pick, LV_EVENT_CLICKED, NULL);
        lv_obj_add_event_cb(btn, on_btn_delete, LV_EVENT_DELETE, NULL);
        shown++;
    }
    fclose(f);
    if (shown == 0) {
        lv_obj_t * b = lv_list_add_text(lst_results, tr("Geen munten gevonden", "No coins found"));
        if (b) lv_obj_set_style_text_color(b, lv_color_hex(THEME_TEXT_MUTED), 0);
    } else if (shown >= MAX_RESULTS) {
        lv_obj_t * b = lv_list_add_text(lst_results, tr("... verfijn de zoekopdracht voor meer",
                                                        "... refine the search for more"));
        if (b) lv_obj_set_style_text_color(b, lv_color_hex(THEME_TEXT_MUTED), 0);
    }
}

static void on_pick(lv_event_t * e) {
    lv_obj_t * btn = lv_event_get_target(e);
    char * ud = (char *)lv_obj_get_user_data(btn);
    if (!ud) return;
    char id[64] = "", sym[24] = "";
    char * tab = strchr(ud, '\t');
    if (tab) { *tab = 0; snprintf(id, sizeof id, "%s", ud); snprintf(sym, sizeof sym, "%s", tab + 1); *tab = '\t'; }
    int at = sel_index(id);
    if (at >= 0) {                          /* already picked -> remove */
        for (int i = at; i < sel_n - 1; i++) {
            strcpy(sel_id[i], sel_id[i + 1]); strcpy(sel_sym[i], sel_sym[i + 1]);
        }
        sel_n--;
    } else if (sel_n < MAX_PICK) {          /* add */
        snprintf(sel_id[sel_n], sizeof sel_id[0], "%s", id);
        str_copy(sel_sym[sel_n], sizeof sel_sym[0], sym[0] ? sym : id);
        sel_n++;
    }
    update_picked_label();
    refilter();                             /* redraw to show/clear the check mark */
}

static void on_search_changed(lv_event_t * e) { (void)e; refilter(); }

static void on_search_focus(lv_event_t * e) {
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_FOCUSED) { lv_keyboard_set_textarea(kb, ta_search); lv_obj_clear_flag(kb, LV_OBJ_FLAG_HIDDEN); }
    else if (c == LV_EVENT_DEFOCUSED) lv_obj_add_flag(kb, LV_OBJ_FLAG_HIDDEN);
}

/* Read the current COIN= ids from crypto.conf so the picker opens pre-populated. */
static void load_current(void) {
    sel_n = 0;
    FILE * f = fopen(CRYPTO_CONF, "r");
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof line, f) && sel_n < MAX_PICK) {
        if (strncmp(line, "COIN=", 5) != 0) continue;
        char * v = line + 5;
        char * c1 = strchr(v, ','); if (c1) *c1 = 0;
        char id[64]; str_copy(id, sizeof id, v);
        char * nl = strchr(id, '\n'); if (nl) *nl = 0;
        char sym[24] = "";
        if (c1) { char * c2 = strchr(c1 + 1, ','); if (c2) *c2 = 0; snprintf(sym, sizeof sym, "%s", c1 + 1); }
        if (id[0]) {
            snprintf(sel_id[sel_n], sizeof sel_id[0], "%s", id);
            str_copy(sel_sym[sel_n], sizeof sel_sym[0], sym[0] ? sym : id);
            sel_n++;
        }
    }
    fclose(f);
}

/* Write the chosen coins to crypto.conf (preserving VS=/KEY= and any non-COIN
 * lines) and reload the provider daemon so it re-subscribes / re-fetches. */
static void save_and_reload(void) {
    /* slurp existing conf, keep every non-COIN line */
    char keep[2048]; keep[0] = 0;
    FILE * in = fopen(CRYPTO_CONF, "r");
    int have_vs = 0;
    if (in) {
        char line[256];
        while (fgets(line, sizeof line, in)) {
            if (strncmp(line, "COIN=", 5) == 0) continue;          /* drop old COINs */
            if (strncmp(line, "VS=", 3) == 0) have_vs = 1;
            strncat(keep, line, sizeof keep - strlen(keep) - 1);
        }
        fclose(in);
    }
    FILE * out = fopen(CRYPTO_CONF, "w");
    if (!out) return;
    if (!have_vs && !strstr(keep, "VS=")) fputs("VS=eur\n", out);
    fputs(keep, out);
    for (int i = 0; i < sel_n; i++)
        fprintf(out, "COIN=%s,%s,0,below,off\n", sel_id[i], sel_sym[i]);
    fclose(out);
    /* reload the daemon (init respawns it) so it picks up the new coins.
     * Not pkill: it does not exist on Toon 1, where this silently did nothing. */
#ifndef WASM_BUILD
    proc_kill_cmdline("/mnt/data/integrations/crypto/", SIGTERM);
#endif
}

static void on_save(lv_event_t * e) { (void)e; save_and_reload(); ui_pop(); }
static void on_back(lv_event_t * e) { (void)e; ui_pop(); }

/* Built per open and deleted by the stack (ui_push_owned) when it leaves;
 * forget this instance's widgets so nothing touches them afterwards. */
static void on_scr_delete(lv_event_t * e) {
    if (lv_event_get_target(e) != scr_root) return;
    scr_root = ta_search = lst_results = lbl_picked = kb = NULL;
}

lv_obj_t * screen_crypto_picker_create(void) {
    scr_root = lv_obj_create(NULL);
    lv_obj_add_event_cb(scr_root, on_scr_delete, LV_EVENT_DELETE, NULL);
    lv_obj_set_style_bg_color(scr_root, lv_color_hex(THEME_BG), 0);
    lv_obj_clear_flag(scr_root, LV_OBJ_FLAG_SCROLLABLE);

    int x_w = (DISP_VER < 600) ? 60 : 70;
    int x_h = (DISP_VER < 600) ? 46 : 50;
    lv_obj_t * back = lv_btn_create(scr_root);
    lv_obj_set_size(back, x_w, x_h);
    lv_obj_set_style_bg_color(back, lv_color_hex(THEME_BTN_BG), 0);
    lv_obj_set_style_radius(back, 12, 0);
    lv_obj_set_ext_click_area(back, 25);
    lv_obj_align(back, LV_ALIGN_TOP_LEFT, SX(8), SY(8));
    lv_obj_t * bl = lv_label_create(back);
    lv_label_set_text(bl, LV_SYMBOL_CLOSE);
    lv_obj_set_style_text_color(bl, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(bl, SF(22), 0);
    lv_obj_center(bl);
    lv_obj_add_event_cb(back, on_back, LV_EVENT_CLICKED, NULL);

    lv_obj_t * save = lv_btn_create(scr_root);
    lv_obj_set_style_bg_color(save, lv_color_hex(THEME_BTN_ACCENT), 0);
    lv_obj_align(save, LV_ALIGN_TOP_RIGHT, SX(-8), SY(8));
    lv_obj_t * sl = lv_label_create(save);
    lv_obj_set_style_text_color(sl, lv_color_hex(0xffffff), 0);
    lv_label_set_text(sl, tr(LV_SYMBOL_SAVE " Opslaan", LV_SYMBOL_SAVE " Save"));
    lv_obj_add_event_cb(save, on_save, LV_EVENT_CLICKED, NULL);

    lv_obj_t * title = lv_label_create(scr_root);
    lv_obj_set_style_text_font(title, SF(22), 0);
    lv_obj_set_style_text_color(title, lv_color_hex(THEME_TEXT_HI), 0);
    lv_label_set_text(title, tr("Crypto munten", "Crypto coins"));
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, SY(14));

    ta_search = lv_textarea_create(scr_root);
    lv_textarea_set_one_line(ta_search, true);
    lv_textarea_set_placeholder_text(ta_search, tr("Zoek munt (bv. bitcoin, eth, solana)...",
                                                   "Search coin (e.g. bitcoin, eth, solana)..."));
    lv_obj_set_width(ta_search, LV_PCT(70));
    lv_obj_align(ta_search, LV_ALIGN_TOP_MID, 0, SY(64));
    lv_obj_set_style_bg_color(ta_search, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_text_color(ta_search, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_border_color(ta_search, lv_color_hex(THEME_BORDER), 0);
    lv_obj_add_event_cb(ta_search, on_search_changed, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(ta_search, on_search_focus, LV_EVENT_FOCUSED, NULL);
    lv_obj_add_event_cb(ta_search, on_search_focus, LV_EVENT_DEFOCUSED, NULL);

    lbl_picked = lv_label_create(scr_root);
    lv_obj_set_style_text_color(lbl_picked, lv_color_hex(settings.home_light_mode ? 0x15803d : 0x88dd66), 0);
    lv_obj_align(lbl_picked, LV_ALIGN_TOP_MID, 0, SY(112));

    lst_results = lv_list_create(scr_root);
    lv_obj_set_size(lst_results, LV_PCT(94), SY(330));
    lv_obj_align(lst_results, LV_ALIGN_TOP_MID, 0, SY(140));
    lv_obj_set_style_bg_color(lst_results, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_border_color(lst_results, lv_color_hex(THEME_BORDER), 0);
    lv_obj_set_style_border_width(lst_results, settings.home_light_mode ? 1 : 0, 0);

    kb = lv_keyboard_create(lv_layer_top());
    lv_obj_add_flag(kb, LV_OBJ_FLAG_HIDDEN);

    load_current();
    update_picked_label();
    refilter();
    return scr_root;
}
