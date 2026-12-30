/*
 * settings_telegram.c - Settings window "Telegram" (bot token, chats, alerts), on the styleguide (30 Dec 2026):
 * header switch "Inschakelen", three tabs (Bot, Chats, Meldingen), standard buttons, no scrolling window.
 * Moved out of screen_settings.c (#104); the shared window helpers are in settings_internal.h.
 */
#include "screens.h"
#include "settings.h"
#include "theme.h"
#include "i18n.h"
#include "telegram.h"
#include "ui_form.h"
#include "ui_style.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "settings_internal.h"

/* ============================ Telegram bot ============================
 * Settings -> Telegram: token, on/off, the chat allow-list (approve chats that messaged the bot), push-alert
 * switches and the last commands. The bot runs in telegram.c; this window only talks to it through telegram_*().
 *   Tab Bot:       token + Opslaan, how to make a bot (blue steps), status lines
 *   Tab Chats:     one row per chat: Weigeren / Toestaan, a Meldingen switch + bin, or Toch toestaan (grey) + bin
 *   Tab Meldingen: the alert switches, Testmelding sturen, the last messages */
static ui_tabs_t   tg_tabs;
static lv_obj_t *  tg_ta_token   = NULL;
static lv_obj_t *  tg_tok_checks = NULL;    /* line 0: the token that is set, line 1: the result of Opslaan */
static lv_obj_t *  tg_stat_checks = NULL;   /* line 0: the bot, line 1: allowed chats, line 2: waiting chats */
static lv_obj_t *  tg_chats_cont = NULL;
static lv_obj_t *  tg_lbl_log    = NULL;
static lv_obj_t *  tg_lbl_result = NULL;
static lv_obj_t *  tg_sw         = NULL;    /* the header switch */
static lv_obj_t *  tg_sw_alert[3];          /* the alert switches, in the order of k_alert_bit */
static const int   k_alert_bit[3] = { TG_ALERT_BOILER, TG_ALERT_PRESSURE, TG_ALERT_OFFLINE };
static unsigned    tg_ui_ver     = 0;
static tg_chat_t   tg_ui_chats[TG_MAX_CHATS];
static int         tg_ui_nchats  = 0;
static int         tg_cont_w     = 0;       /* design px width of the chat list */
static long long   tg_rm_id      = 0;       /* the chat the question "Verwijderen?" is about */

enum { TG_ACT_ALLOW, TG_ACT_DENY, TG_ACT_REMOVE };

static void tg_show_token(void) {
    if (!tg_tok_checks) return;
    const char * t = settings.telegram_token;
    if (!t[0]) {
        ui_form_check_set(tg_tok_checks, 0, UI_CHECK_WARN, tr("Nog geen token ingesteld", "No token set yet"));
        return;
    }
    /* Show only the bot id and the last 4 characters. */
    const char * colon = strchr(t, ':');
    size_t len = strlen(t);
    char b[96];
    snprintf(b, sizeof b, tr("Token ingesteld: %.*s:****%s", "Token set: %.*s:****%s"),
             colon ? (int)(colon - t) : 0, t, len > 4 ? t + len - 4 : "");
    ui_form_check_set(tg_tok_checks, 0, UI_CHECK_OK, b);
}

static void tg_set_result(int state, const char * text) {
    if (tg_tok_checks) ui_form_check_set(tg_tok_checks, 1, state, text);
}

static void tg_on_enabled(lv_event_t * e) {
    telegram_set_enabled(lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED));
}

static void tg_on_save_token(lv_event_t * e) {
    (void)e;
    const char * t = tg_ta_token ? lv_textarea_get_text(tg_ta_token) : "";
    if (!t || !*t || !strchr(t, ':')) {
        tg_set_result(UI_CHECK_BAD, tr("Vul de hele token in, bijvoorbeeld 123456789:AAH...",
                                       "Enter the whole token, for example 123456789:AAH..."));
        return;
    }
    telegram_set_token(t);
    if (!settings.telegram_enabled) telegram_set_enabled(1);
    lv_textarea_set_text(tg_ta_token, "");
    tg_show_token();
    tg_set_result(UI_CHECK_OK, tr("Opgeslagen. Stuur /start naar je bot en keur de chat goed bij Chats.",
                                  "Saved. Send /start to your bot and approve the chat under Chats."));
}

static void tg_on_alert_sw(lv_event_t * e) {
    int bit = (int)(intptr_t)lv_event_get_user_data(e);
    if (lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED)) settings.telegram_alerts |= bit;
    else                                                          settings.telegram_alerts &= ~bit;
    settings_save();
}

static void tg_on_test(lv_event_t * e) {
    (void)e;
    int n = telegram_send_test();
    if (!tg_lbl_result) return;
    if (n > 0) lv_label_set_text_fmt(tg_lbl_result, tr("Testmelding gestuurd naar %d chat(s).", "Test alert sent to %d chat(s)."), n);
    else       lv_label_set_text(tg_lbl_result, tr("Geen goedgekeurde chat met meldingen aan.", "No approved chat with alerts on."));
}

/* The token, the bot and the alerts can also be set on the web page /telegram (the QR code) while this window is open:
 * show what is set now. */
static void tg_sync(void) {
    tg_show_token();
    int on = settings.telegram_enabled != 0;
    if (tg_sw && lv_obj_has_state(tg_sw, LV_STATE_CHECKED) != on) ui_page_switch_set(tg_sw, on);
    for (int i = 0; i < 3; i++) {
        if (!tg_sw_alert[i]) continue;
        if (settings.telegram_alerts & k_alert_bit[i]) lv_obj_add_state(tg_sw_alert[i], LV_STATE_CHECKED);
        else                                           lv_obj_clear_state(tg_sw_alert[i], LV_STATE_CHECKED);
    }
}

/* ---- the chat rows ---- */

static void tg_on_remove_yes(lv_event_t * e) {
    (void)e;
    telegram_chat_remove(tg_rm_id);
}

static void tg_on_chat_btn(lv_event_t * e) {
    int v = (int)(intptr_t)lv_event_get_user_data(e);
    int idx = v / 4, act = v % 4;          /* packed as idx * 4 + act */
    if (idx < 0 || idx >= tg_ui_nchats) return;
    /* idx indexes tg_ui_chats (sorted pending / allowed / denied), the copy the rows were built from */
    const tg_chat_t * c = &tg_ui_chats[idx];
    switch (act) {
        case TG_ACT_ALLOW:  telegram_chat_set_state(c->id, TG_CHAT_ALLOWED); break;
        case TG_ACT_DENY:   telegram_chat_set_state(c->id, TG_CHAT_DENIED); break;
        case TG_ACT_REMOVE: {
            /* removing asks first: "Behoud <name>" at the left, the red "Verwijderen" at the right */
            tg_rm_id = c->id;
            char title[96], body[200], stay[64];
            snprintf(title, sizeof title, "%s", tr("Chat verwijderen?", "Remove chat?"));
            snprintf(body, sizeof body, tr("De chat \"%s\" verdwijnt uit de lijst en krijgt geen meldingen meer. "
                                           "Schrijft die chat de bot weer aan, dan moet je hem opnieuw goedkeuren.",
                                           "The chat \"%s\" leaves the list and gets no more alerts. If it writes to the bot "
                                           "again, you have to approve it again."), c->name);
            snprintf(stay, sizeof stay, strlen(c->name) > 14 ? tr("Behoud chat", "Keep chat") : tr("Behoud \"%s\"", "Keep \"%s\""), c->name);
            ui_form_dialog(cur_modal, title, body, stay, tr("Verwijderen", "Remove"), UI_BAD_BG, tg_on_remove_yes, NULL);
            break;
        }
    }
    /* The list is rebuilt by tg_tick() (not here: we're inside one of its buttons). */
}

static void tg_on_chat_sw(lv_event_t * e) {
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    if (idx < 0 || idx >= tg_ui_nchats) return;
    telegram_chat_set_alerts(tg_ui_chats[idx].id, lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED));
}

#define TG_ROW_H (UI_FORM_BTN_H + 10)    /* a list row is a standard button plus 5 above and below (9.2 rule 6) */
#define TG_BTN_W 130
#define TG_BIN_W UI_FORM_BTN_H

static lv_obj_t * tg_row_btn(lv_obj_t * row, const char * txt, int w, uint32_t col, int idx, int act, lv_obj_t * left_of) {
    lv_obj_t * b = ui_form_button(row, txt, w, col, tg_on_chat_btn, (void *)(intptr_t)(idx * 4 + act));
    if (left_of) lv_obj_align_to(b, left_of, LV_ALIGN_OUT_LEFT_MID, -SX(8), 0);
    else         lv_obj_align(b, LV_ALIGN_RIGHT_MID, -SX(5), 0);
    return b;
}

static void tg_build_chats(void) {
    if (!tg_chats_cont) return;
    lv_obj_clean(tg_chats_cont);
    tg_chat_t all[TG_MAX_CHATS];
    int n = telegram_get_chats(all, TG_MAX_CHATS);
    /* Pending first: those are what the user came here for. */
    tg_ui_nchats = 0;
    for (int pass = 0; pass < 3; pass++)
        for (int i = 0; i < n; i++) {
            int want = pass == 0 ? TG_CHAT_PENDING : pass == 1 ? TG_CHAT_ALLOWED : TG_CHAT_DENIED;
            if (all[i].state == want) tg_ui_chats[tg_ui_nchats++] = all[i];
        }

    if (tg_ui_nchats == 0) {
        lv_obj_t * l = lv_label_create(tg_chats_cont);
        lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_obj_set_style_text_font(l, UI_FONT_BODY, 0);
        lv_obj_set_width(l, SX(tg_cont_w));
        lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
        lv_label_set_text(l, tr("Nog geen chats. Stuur /start naar je bot in Telegram: de chat verschijnt hier om goed te keuren.",
                                "No chats yet. Send /start to your bot in Telegram: the chat shows up here for approval."));
        return;
    }
    for (int i = 0; i < tg_ui_nchats; i++) {
        const tg_chat_t * c = &tg_ui_chats[i];
        lv_obj_t * row = lv_obj_create(tg_chats_cont);
        lv_obj_set_size(row, SX(tg_cont_w), SY(TG_ROW_H));
        lv_obj_set_style_bg_color(row, lv_color_hex(THEME_ROW_BG_ALT), 0);
        lv_obj_set_style_border_width(row, 0, 0);
        lv_obj_set_style_radius(row, 12, 0);
        lv_obj_set_style_pad_all(row, 0, 0);
        lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

        /* the buttons first, so the name knows how much room it has */
        lv_obj_t * left;
        int used;
        if (c->state == TG_CHAT_PENDING) {
            lv_obj_t * b2 = tg_row_btn(row, tr("Toestaan", "Allow"), TG_BTN_W, UI_FORM_BTN_DO, i, TG_ACT_ALLOW, NULL);
            left = tg_row_btn(row, tr("Weigeren", "Deny"), TG_BTN_W, UI_BAD_BG, i, TG_ACT_DENY, b2);
            used = 2 * TG_BTN_W + 8 + 5;
        } else if (c->state == TG_CHAT_ALLOWED) {
            lv_obj_t * bin = tg_row_btn(row, LV_SYMBOL_TRASH, TG_BIN_W, UI_BAD_BG, i, TG_ACT_REMOVE, NULL);
            lv_obj_t * sw = lv_switch_create(row);
            lv_obj_set_size(sw, SX(64), SY(30));
            lv_obj_align_to(sw, bin, LV_ALIGN_OUT_LEFT_MID, -SX(14), 0);
            if (c->alerts) lv_obj_add_state(sw, LV_STATE_CHECKED);
            lv_obj_add_event_cb(sw, tg_on_chat_sw, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)i);
            lv_obj_t * al = lv_label_create(row);
            lv_obj_set_style_text_color(al, lv_color_hex(THEME_TEXT_HI), 0);
            lv_label_set_text(al, tr("Krijgt meldingen", "Gets alerts"));
            lv_obj_align_to(al, sw, LV_ALIGN_OUT_LEFT_MID, -SX(10), 0);
            left = al;
            used = TG_BIN_W + 14 + 64 + 10 + 190 + 5;
        } else {
            /* denied: a grey "Toch toestaan" (not a green invitation) and the bin */
            lv_obj_t * bin = tg_row_btn(row, LV_SYMBOL_TRASH, TG_BIN_W, UI_BAD_BG, i, TG_ACT_REMOVE, NULL);
            left = tg_row_btn(row, tr("Toch toestaan", "Allow anyway"), 170, UI_OFFLINE, i, TG_ACT_ALLOW, bin);
            used = TG_BIN_W + 8 + 170 + 5;
        }
        (void)left;

        int tw = tg_cont_w - used - 24;
        lv_obj_t * nm = lv_label_create(row);
        lv_obj_set_style_text_color(nm, lv_color_hex(THEME_TEXT_HI), 0);
        lv_obj_set_width(nm, SX(tw));
        lv_label_set_long_mode(nm, LV_LABEL_LONG_DOT);
        lv_label_set_text(nm, c->name);
        lv_obj_align(nm, LV_ALIGN_TOP_LEFT, SX(12), SY(6));

        const char * st = c->state == TG_CHAT_PENDING ? tr("wacht op goedkeuring", "awaiting approval")
                        : c->state == TG_CHAT_ALLOWED ? tr("toegestaan", "allowed")
                        : tr("geweigerd", "denied");
        lv_obj_t * sub = lv_label_create(row);
        lv_obj_set_style_text_color(sub, lv_color_hex(c->state == TG_CHAT_PENDING ? UI_AMBER : THEME_TEXT_DIM), 0);
        lv_obj_set_style_text_font(sub, UI_FONT_CAPTION, 0);
        lv_obj_set_width(sub, SX(tw));
        lv_label_set_long_mode(sub, LV_LABEL_LONG_DOT);
        if (c->state == TG_CHAT_ALLOWED) lv_label_set_text_fmt(sub, "%lld", c->id);
        else                             lv_label_set_text_fmt(sub, "%lld  -  %s", c->id, st);
        lv_obj_align(sub, LV_ALIGN_BOTTOM_LEFT, SX(12), -SY(6));
    }
}

/* The first `max` bytes of s, never half a letter (an accent is two bytes). */
static int tg_cut(const char * s, int max) {
    int n = (int)strlen(s);
    if (n <= max) return n;
    while (max > 0 && ((unsigned char)s[max] & 0xC0) == 0x80) max--;
    return max;
}

static void tg_build_log(void) {
    if (!tg_lbl_log) return;
    tg_log_t log[TG_LOG_MAX];
    int n = telegram_get_log(log, TG_LOG_MAX);
    if (n == 0) {
        lv_label_set_text(tg_lbl_log, tr("Nog geen berichten ontvangen.", "No messages received yet."));
        return;
    }
    char buf[TG_LOG_MAX * 160];
    size_t o = 0;
    for (int i = 0; i < n && o < sizeof buf; i++) {
        struct tm tm;
        localtime_r(&log[i].t, &tm);
        o += (size_t)snprintf(buf + o, sizeof buf - o, "%s%02d:%02d  %.*s: %.*s  (%.*s)",
                              i ? "\n" : "", tm.tm_hour, tm.tm_min, tg_cut(log[i].who, 12), log[i].who,
                              tg_cut(log[i].text, 22), log[i].text, tg_cut(log[i].result, 10), log[i].result);
    }
    lv_label_set_text(tg_lbl_log, buf);
}

static void tg_paint_status(void) {
    if (!tg_stat_checks) return;
    char s[160];
    telegram_status(s, sizeof s);
    if (!settings.telegram_token[0])           /* the own short text: the long one (with an import note) would be cut */
        snprintf(s, sizeof s, "%s", settings.telegram_enabled ? tr("Geen token, de bot draait niet", "No token, the bot is not running")
                                                              : tr("Uitgeschakeld", "Disabled"));
    int st = strchr(s, '@') ? UI_CHECK_OK : strstr(s, "...") ? UI_CHECK_WAIT
           : (settings.telegram_enabled && settings.telegram_token[0]) ? UI_CHECK_BAD : UI_CHECK_WARN;
    if (strcmp(ui_form_check_text(tg_stat_checks, 0) ? ui_form_check_text(tg_stat_checks, 0) : "", s) != 0)
        ui_form_check_set(tg_stat_checks, 0, st, s);
    int allowed = 0, pending = 0;
    tg_chat_t all[TG_MAX_CHATS];
    int n = telegram_get_chats(all, TG_MAX_CHATS);
    for (int i = 0; i < n; i++) { if (all[i].state == TG_CHAT_ALLOWED) allowed++; else if (all[i].state == TG_CHAT_PENDING) pending++; }
    char b[96];
    snprintf(b, sizeof b, allowed == 1 ? tr("%d chat goedgekeurd", "%d chat approved") : tr("%d chats goedgekeurd", "%d chats approved"), allowed);
    if (strcmp(ui_form_check_text(tg_stat_checks, 1) ? ui_form_check_text(tg_stat_checks, 1) : "", b) != 0)
        ui_form_check_set(tg_stat_checks, 1, allowed ? UI_CHECK_OK : UI_CHECK_WARN, b);
    if (pending) {
        snprintf(b, sizeof b, pending == 1 ? tr("%d chat wacht op goedkeuring", "%d chat waits for approval")
                                           : tr("%d chats wachten op goedkeuring", "%d chats wait for approval"), pending);
        ui_form_check_set(tg_stat_checks, 2, UI_CHECK_WARN, b);
    } else {
        ui_form_check_set(tg_stat_checks, 2, UI_CHECK_HIDE, NULL);
    }
}

static void tg_tick(void) {
    unsigned v = telegram_version();
    if (v != tg_ui_ver) {
        tg_ui_ver = v;
        tg_sync();
        tg_build_chats();
        tg_build_log();
    }
    tg_paint_status();
}

static void tg_on_modal_delete(lv_event_t * e) {
    (void)e;
    tg_ta_token = tg_tok_checks = tg_stat_checks = tg_chats_cont = tg_lbl_log = tg_lbl_result = tg_sw = NULL;
    memset(tg_sw_alert, 0, sizeof tg_sw_alert);
}

/* ---- the tabs ---- */

static void tg_build_bot(lv_obj_t * page, int W) {
    ui_form_t f = ui_form_begin(page, 0, 0, W);
    ui_form_t g = ui_form_group_begin(&f, 1, tr("BOT-TOKEN", "BOT TOKEN"));
    /* the QR code at the left, the scan hint, the field with Opslaan, the check lines and the address at its right */
    char ip[40], url[80];
    ft_lan_ip(ip, sizeof ip);
    snprintf(url, sizeof url, "http://%s:10081/telegram", ip[0] ? ip : "<toon-ip>");
    int box_d = 0;
    const int y0 = g.y;
    ui_form_qr(g.parent, g.x, y0, url, &box_d);
    ui_form_t r = ui_form_begin(g.parent, g.x + box_d + 14, y0, g.w - box_d - 14);
    lv_obj_t * hint = ui_form_note(&r, tr("Scan de code: op je telefoon plak je het token makkelijker.",
                                          "Scan the code: on your phone you paste the token more easily."));
    lv_obj_set_style_text_font(hint, UI_FONT_BODY, 0);
    lv_obj_t * save = NULL;
    ui_form_newline(&r);
    tg_ta_token = ui_form_field_btn(&r, 1, tr("Of typ het token hier", "Or type the token here"), tr("Opslaan", "Save"),
                                    tg_on_save_token, NULL, &save);
    lv_textarea_set_one_line(tg_ta_token, true);
    lv_textarea_set_max_length(tg_ta_token, 63);
    lv_textarea_set_placeholder_text(tg_ta_token, "123456789:AAH...");
    lv_obj_set_style_bg_color(save, lv_color_hex(UI_FORM_BTN_DO), 0);       /* the "do it" button is green */
    lv_obj_set_style_text_color(lv_obj_get_child(save, 0), lv_color_hex(0xffffff), 0);
    tg_tok_checks = ui_form_checks(&r, 1, 2);
    ui_form_check_set(tg_tok_checks, 1, UI_CHECK_HIDE, NULL);
    lv_obj_t * addr = ui_form_note(&r, url);
    lv_obj_set_style_text_color(addr, lv_color_hex(THEME_ACCENT_BLUE), 0);
    lv_obj_set_style_text_font(addr, UI_FONT_BODY, 0);
    int ry = ui_form_end(&r);
    int h = ry - y0;
    if (h < box_d) h = box_d;
    ui_form_custom(&g, 1, h, NULL, NULL);                                   /* the block is as high as the taller side */
    ui_form_group_end(&g);
    int y = ui_form_end(&f);

    /* the steps and the status side by side, under the token block */
    ui_form_t row = ui_form_begin(page, 0, y, W);
    ui_form_cols(&row, 2);
    ui_form_t gs = ui_form_group_begin(&row, 1, tr("ZO MAAK JE EEN BOT", "HOW TO MAKE A BOT"));
    const char * steps[3] = {
        tr("Open @BotFather in Telegram", "Open @BotFather in Telegram"),
        tr("Stuur /newbot en kies een naam", "Send /newbot and choose a name"),
        tr("Plaats het token hierboven", "Put the token above"),
    };
    ui_form_steps(&gs, 1, steps, 3);
    ui_form_group_end(&gs);
    ui_form_t gt = ui_form_group_begin(&row, 1, tr("STATUS", "STATUS"));
    tg_stat_checks = ui_form_checks(&gt, 1, 3);
    ui_form_group_end(&gt);
    ui_form_end(&row);
    tg_show_token();
}

static void tg_build_chats_tab(lv_obj_t * page, int W) {
    ui_form_t f = ui_form_begin(page, 0, 0, W);
    ui_form_t g = ui_form_group_begin(&f, 1, tr("CHATS", "CHATS"));
    lv_obj_t * ex = ui_form_note(&g, tr("Een toegestane chat mag de Toon bedienen (/info, /energie). Met de schakelaar krijgt die chat ook "
                                        "meldingen van de Toon (storing, waterdruk).",
                                        "An allowed chat may control the Toon (/info, /energie). The switch also gives that chat "
                                        "alerts from the Toon (fault, water pressure)."));
    lv_obj_set_style_text_font(ex, UI_FONT_BODY, 0);
    int x, w;
    const int h = 4 * TG_ROW_H + 3 * 6;        /* four rows; more scroll inside the block */
    lv_obj_t * parent = ui_form_custom(&g, 1, h, &x, &w);
    tg_cont_w = w;
    tg_chats_cont = lv_obj_create(parent);
    lv_obj_remove_style_all(tg_chats_cont);
    lv_obj_set_size(tg_chats_cont, SX(w), SY(h));
    lv_obj_align(tg_chats_cont, LV_ALIGN_TOP_LEFT, SX(x), SY(g.y));
    lv_obj_set_flex_flow(tg_chats_cont, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(tg_chats_cont, SY(6), 0);
    lv_obj_add_flag(tg_chats_cont, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(tg_chats_cont, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(tg_chats_cont, LV_SCROLLBAR_MODE_AUTO);
    ui_form_group_end(&g);
    ui_form_end(&f);
}

static void tg_build_alerts_tab(lv_obj_t * page, int W) {
    ui_form_t f = ui_form_begin(page, 0, 0, W);
    ui_form_cols(&f, 2);
    ui_form_t g = ui_form_group_begin(&f, 1, tr("MELDINGEN STUREN BIJ", "SEND ALERTS FOR"));
    tg_sw_alert[0] = ui_form_toggle(&g, 1, tr("Ketelstoring (OpenTherm)", "Boiler fault (OpenTherm)"), (settings.telegram_alerts & TG_ALERT_BOILER) != 0,
                   tg_on_alert_sw, (void *)(intptr_t)TG_ALERT_BOILER, 0);
    tg_sw_alert[1] = ui_form_toggle(&g, 1, tr("Lage waterdruk (< 0,8 bar)", "Low water pressure (< 0.8 bar)"), (settings.telegram_alerts & TG_ALERT_PRESSURE) != 0,
                   tg_on_alert_sw, (void *)(intptr_t)TG_ALERT_PRESSURE, 0);
    tg_sw_alert[2] = ui_form_toggle(&g, 1, tr("Thermostaat niet bereikbaar", "Thermostat unreachable"), (settings.telegram_alerts & TG_ALERT_OFFLINE) != 0,
                   tg_on_alert_sw, (void *)(intptr_t)TG_ALERT_OFFLINE, 0);
    ui_form_btn_t bt = { tr("Testmelding sturen", "Send test alert"), 240, tg_on_test, NULL, 0 };
    ui_form_buttons_left(&g, &bt, 1, NULL);
    tg_lbl_result = ui_form_note(&g, " ");
    lv_obj_set_style_text_color(tg_lbl_result, lv_color_hex(UI_AMBER), 0);
    lv_obj_set_style_text_font(tg_lbl_result, UI_FONT_BODY, 0);
    lv_label_set_text(tg_lbl_result, "");
    ui_form_group_end(&g);
    ui_form_t g2 = ui_form_group_begin(&f, 1, tr("LAATSTE BERICHTEN", "LAST MESSAGES"));
    int x, w;
    const int lh = TG_LOG_MAX * 20;
    lv_obj_t * parent = ui_form_custom(&g2, 1, lh, &x, &w);
    tg_lbl_log = lv_label_create(parent);
    lv_obj_set_style_text_color(tg_lbl_log, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(tg_lbl_log, UI_FONT_CAPTION, 0);
    lv_obj_set_width(tg_lbl_log, SX(w));
    lv_label_set_long_mode(tg_lbl_log, LV_LABEL_LONG_DOT);
    lv_obj_set_height(tg_lbl_log, SY(lh));
    lv_obj_align(tg_lbl_log, LV_ALIGN_TOP_LEFT, SX(x), SY(g2.y));
    ui_form_group_end(&g2);
    int y = ui_form_end(&f);
    ui_form_t n = ui_form_begin(page, 0, y, W);
    lv_obj_t * hint = ui_form_note(&n, tr("Commando's zijn gelijk aan ToonBot: /info, /energie, /prog_c|t|s|w, /auto_a|u, /therm_xx. "
                                          "Gebruik ToonBot en deze bot niet tegelijk met hetzelfde token.",
                                          "Commands match ToonBot: /info, /energie, /prog_c|t|s|w, /auto_a|u, /therm_xx. "
                                          "Don't run ToonBot and this bot on the same token."));
    lv_obj_set_style_text_font(hint, UI_FONT_BODY, 0);
    ui_form_end(&n);
}

void open_telegram_modal(lv_event_t * e) {
    (void)e;
    g_modal_wide = 1;
    lv_obj_t * p = modal_open("Telegram", 600);
    modal_set_subtitle(tr("Bediening en meldingen via een Telegram-bot", "Control and alerts through a Telegram bot"));
    lv_obj_add_event_cb(p, tg_on_modal_delete, LV_EVENT_DELETE, NULL);
    const int W = modal_form_w();
    lv_obj_clear_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(p, LV_SCROLLBAR_MODE_OFF);

    tg_sw = modal_add_enable(tr("Inschakelen", "Enable"), settings.telegram_enabled, tg_on_enabled, NULL);

    static const char * names[3];
    names[0] = tr("Koppel Bot", "Link bot");
    names[1] = "Chats";
    names[2] = tr("Meldingen", "Alerts");
    ui_tabs_create(&tg_tabs, p, 4, 70, W, DESIGN_VER - 70 - UI_TABS_OVER - 26, names, 3);
    tg_build_bot(tg_tabs.page[0], W);
    tg_build_chats_tab(tg_tabs.page[1], W);
    tg_build_alerts_tab(tg_tabs.page[2], W);
    ui_tabs_select(&tg_tabs, 0);

    tg_ui_ver = telegram_version() - 1;   /* force the first build */
    tg_tick();
    modal_tick_fn = tg_tick;
    modal_timer = lv_timer_create(modal_timer_cb, 1000, NULL);
}

/* Open Settings -> Telegram directly (sim renders; future inbox deep link).
 * Returns the modal's scrollable body. */
lv_obj_t * screen_settings_open_telegram(void) {
    open_telegram_modal(NULL);
    return cur_modal;
}

#ifdef SIM
lv_obj_t * settings_telegram_sim_switch(int i) { return i < 0 ? tg_sw : tg_sw_alert[i]; }     /* -1 = the header */
void settings_telegram_sim_tab(int i) { ui_tabs_select(&tg_tabs, i); }
#endif
