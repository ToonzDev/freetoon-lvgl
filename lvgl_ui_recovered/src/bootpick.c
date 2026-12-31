/*
 * Boot picker — 10-second countdown screen the user sees right after
 * power-on. Lets them choose between freetoon-lvgl (default; its dark
 * dashboard or its stock-theme home) and the stock Eneco qt-gui without
 * needing to drop to a shell. After a warm restart it only shows a short
 * "UI herstart" splash.
 *
 * Drawn in LVGL so we can reuse the existing fbdev + evdev setup; the
 * picker process exits as soon as a button is tapped or the timer fires,
 * and ui_launcher.sh dispatches to the chosen binary based on rc.
 */
#include "bootpick.h"
#include "platform.h"
#include "display.h"
#include "i18n.h"
#include "settings.h"
#include "lvgl/lvgl.h"
#include "fbdev.h"
#include "lv_drivers/indev/evdev.h"
#include "ui_thumbs.h"
#include "ui_form.h"       /* UI_FORM_BTN_H: the standard button height */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>

/* Drive LVGL + the draw buffer from the REAL panel resolution. Hardcoding
 * 1024x600 told LVGL the Toon 1 panel (800x480) was wider/taller than it is, so
 * fbdev_flush wrote every row at the wrong stride → the garbled "text up top,
 * noise below" boot splash the tester saw. DISP_HOR/VER are 800x480 under TOON1,
 * 1024x600 otherwise (display.h). */
#define BP_HOR DISP_HOR
#define BP_VER DISP_VER
#define BP_DRAW_LINES 100
#define BP_COUNTDOWN_S 10
#define BP_CHOSEN_MS   1000     /* how long the chosen card stays on screen after a tap */

/* Launcher-visible return codes (ui_launcher.sh dispatches on these). The
 * stock-LVGL-theme pick is still freetoon as far as the launcher is concerned —
 * it boots the same toonui binary, only with settings.home_theme=1 — so it maps
 * back to CHOICE_FREETOON on exit. */
#define CHOICE_FREETOON 0
#define CHOICE_QTGUI    99

/* Picker-internal choices (NOT launcher rc): the stock-theme variant exists only
 * inside the picker so we can write home_theme before returning CHOICE_FREETOON. */
#define PICK_FREETOON       0   /* freetoon dark dashboard  (home_theme=0) */
#define PICK_FREETOON_STOCK 1   /* freetoon stock LVGL home (home_theme=1) */
#define PICK_QTGUI          99  /* original Eneco qt-gui */

#define CHOICE_FILE "/mnt/data/ui_choice"

/* Above this system uptime (seconds) we treat a bootpick invocation as a WARM
 * restart of toonui (update install, settings restart, crash respawn) rather
 * than a cold power-on. Warm = no chooser, just a "Restarting…" splash.
 * Toon 1 boots considerably slower (~140-180s to reach inittab) due to slow
 * NAND flash and single-core ARM9 CPU, so allow 300s there. */
#ifdef TOON1
#define BP_WARM_RESTART_S 300.0
#else
#define BP_WARM_RESTART_S 120.0
#endif

/* Milliseconds on the monotonic clock (for lv_tick_inc). */
static uint32_t bp_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000u + ts.tv_nsec / 1000000);
}

static double system_uptime(void) {
    FILE * f = fopen("/proc/uptime", "r");
    if (!f) return 1e9;                 /* unknown → treat as warm (no picker) */
    double up = 1e9;
    if (fscanf(f, "%lf", &up) != 1) up = 1e9;
    fclose(f);
    return up;
}

static int  bp_default_choice    = PICK_FREETOON;
static int  bp_final_choice      = PICK_FREETOON;   /* a PICK_* value */
static int  bp_user_picked       = 0;       /* 1 once a button is tapped */
static int  bp_remaining_seconds = BP_COUNTDOWN_S;
static lv_obj_t * bp_lbl_countdown      = NULL;
static lv_obj_t * bp_btn[3];                /* the three cards */
static lv_obj_t * bp_name[3];               /* the buttons under the cards */
static lv_obj_t * bp_badge              = NULL;     /* the label on a card */
static lv_obj_t * bp_bar                = NULL;     /* the countdown bar */
static lv_timer_t * bp_cd_timer         = NULL;
static int  bp_chosen = 0;                  /* 1 once a card is tapped: the choice is shown, then we leave */
static int  bp_done = 0;                    /* set to break out of loop */

/* Map a picker-internal PICK_* to the launcher return code. Both freetoon
 * variants boot the same toonui binary, so they share CHOICE_FREETOON; the
 * dark-vs-stock distinction is carried by settings.home_theme, not the rc. */
static int pick_to_rc(int pick) {
    return (pick == PICK_QTGUI) ? CHOICE_QTGUI : CHOICE_FREETOON;
}

/* Returns a PICK_* value. settings_load() must already have run so we can read
 * settings.home_theme to tell the two freetoon variants apart. */
static int read_choice_file(void) {
    FILE * f = fopen(CHOICE_FILE, "r");
    char buf[32] = {0};
    if (f) { fgets(buf, sizeof(buf), f); fclose(f); }
    /* strip trailing newline / whitespace */
    for (char * p = buf; *p; p++) {
        if (*p == '\n' || *p == '\r' || *p == ' ' || *p == '\t') { *p = 0; break; }
    }
    if (strcmp(buf, "qt-gui") == 0 || strcmp(buf, "qtgui") == 0 || strcmp(buf, "stock") == 0)
        return PICK_QTGUI;
    /* freetoon (or no file): remember whether the stock LVGL home was last in
     * use, so the default-highlight + timeout boot match the user's last state. */
    return (settings.home_theme == 1) ? PICK_FREETOON_STOCK : PICK_FREETOON;
}

static void write_choice_file(int choice) {
    FILE * f = fopen(CHOICE_FILE, "w");
    if (!f) return;
    fprintf(f, "%s\n", (choice == CHOICE_QTGUI) ? "qt-gui" : "freetoon");
    fclose(f);
}

/* Persist the home_theme implied by an explicit freetoon-variant pick. Only
 * called on a real user tap — a timeout leaves the user's saved theme alone. */
static void apply_pick_home_theme(int pick) {
    if (pick == PICK_FREETOON_STOCK && settings.home_theme != 1) {
        settings.home_theme = 1; settings_save();
    } else if (pick == PICK_FREETOON && settings.home_theme != 0) {
        settings.home_theme = 0; settings_save();
    }
}

/* Colours of the picker (it has its own dark look, whatever the theme is). */
#define BP_LIGHT   0x88ccff     /* the frame of the card that starts by itself, the bar, the label */
#define BP_BLUE    0x3d9bff     /* the lit button */
#define BP_BTN     0x2a405e     /* the other buttons */
#define BP_NAVY    0x0f1a2a

static void bp_mark(int card, int on) {        /* the card that starts: a frame and a lit button */
    lv_obj_set_style_border_width(bp_btn[card], on ? 4 : 0, 0);
    lv_obj_set_style_border_color(bp_btn[card], lv_color_hex(BP_LIGHT), 0);
    lv_obj_set_style_bg_color(bp_name[card], lv_color_hex(on ? BP_BLUE : BP_BTN), 0);
    lv_obj_set_style_text_color(lv_obj_get_child(bp_name[card], 0), lv_color_hex(on ? BP_NAVY : 0xffffff), 0);
}

/* The three cards, left to right: a screenshot (the same pictures as the window "Stijl en
 * besturingssysteem") with a chip that says whose software it is, and under it a button with the style's
 * name. The names are the same as in that window. */
typedef struct { int pick; const lv_img_dsc_t * img; uint32_t bg; const char * chip; uint32_t chip_bg; uint32_t chip_fg; } bp_card_t;
static const bp_card_t bp_cards[3] = {
    { PICK_FREETOON,       &ui_thumb_tegel, 0x2a4060, "FreeToon", 0x3d9bff, 0x0a1422 },
    { PICK_FREETOON_STOCK, &ui_thumb_oud,   0x35506e, "FreeToon", 0x3d9bff, 0x0a1422 },
    { PICK_QTGUI,          &ui_thumb_orig,  0x483a2a, "Eneco",    0x5a6678, 0xffffff },
};

static const char * bp_card_name(int i) {
    switch (i) {
        case 0:  return tr("Tegel-stijl", "Tile style");
        case 1:  return tr("Oude Toon-stijl", "Old Toon style");
        default: return tr("Originele Toon", "Original Toon");
    }
}

static int bp_card_of(int pick) {
    for (int i = 0; i < 3; i++) if (bp_cards[i].pick == pick) return i;
    return 0;
}

/* "Tegel-stijl start over 7 seconden" (and "1 seconde" when one second is left). */
static void bp_countdown_set(void) {
    if (!bp_lbl_countdown) return;
    const char * st = bp_card_name(bp_card_of(bp_default_choice));
    int n = bp_remaining_seconds;
    if (settings.language == LANG_EN)
        lv_label_set_text_fmt(bp_lbl_countdown, "%s starts in %d %s", st, n, n == 1 ? "second" : "seconds");
    else
        lv_label_set_text_fmt(bp_lbl_countdown, "%s start over %d %s", st, n, n == 1 ? "seconde" : "seconden");
}

/* The label on a card: a check mark and a word, just above the card's top edge (not over the
 * card: the layout checker counts text over another button as a fault). */
static void bp_badge_show(int card, const char * text) {
    if (!bp_badge) return;
    lv_label_set_text_fmt(bp_badge, LV_SYMBOL_OK "  %s", text);
    lv_obj_update_layout(bp_badge);
    lv_obj_align_to(bp_badge, bp_btn[card], LV_ALIGN_OUT_TOP_LEFT, SX(10), -SY(6));
}

/* The screen after a tap: the chosen card gets the frame, the lit button and the label "Gekozen", the other
 * cards fade, the bar goes, the top line says what starts. The other cards are dimmed with one opacity each
 * (no per-control theme transitions). */
static void bp_show_chosen(int card) {
    for (int i = 0; i < 3; i++) {
        bp_mark(i, i == card);
        if (i != card) {
            lv_obj_set_style_opa(bp_btn[i], LV_OPA_30, 0);
            lv_obj_set_style_opa(bp_name[i], LV_OPA_30, 0);
        }
    }
    if (bp_bar) lv_obj_add_flag(bp_bar, LV_OBJ_FLAG_HIDDEN);
    bp_badge_show(card, tr("Gekozen", "Chosen"));
    lv_label_set_text_fmt(bp_lbl_countdown, tr("%s start nu", "%s starts now"), bp_card_name(card));
}

static void bp_finish_cb(lv_timer_t * t) {
    (void)t;
    bp_done = 1;
}

static void on_pick_card(lv_event_t * e) {
    if (bp_chosen) return;
    int card = (int)(intptr_t)lv_event_get_user_data(e);
    bp_chosen       = 1;
    bp_final_choice = bp_cards[card].pick;
    bp_user_picked  = 1;
    if (bp_cd_timer) lv_timer_pause(bp_cd_timer);
    bp_show_chosen(card);
    /* stay on screen for a moment so the choice can be seen, then leave */
    lv_timer_t * t = lv_timer_create(bp_finish_cb, BP_CHOSEN_MS, NULL);
    lv_timer_set_repeat_count(t, 1);
}

static void tick_countdown(lv_timer_t * t) {
    (void)t;
    if (bp_chosen) return;
    bp_remaining_seconds--;
    if (bp_remaining_seconds <= 0) {
        bp_final_choice = bp_default_choice;
        bp_done = 1;
        return;
    }
    bp_countdown_set();
    if (bp_bar) lv_bar_set_value(bp_bar, bp_remaining_seconds * 100 / BP_COUNTDOWN_S, LV_ANIM_ON);
}

/* Build the picker UI (title + countdown + three cards with a screenshot and a button) onto `scr`.
 * Shared by bootpick_run() and the headless-sim wrapper so the exact layout can be
 * verified at 800x480 without the device. Coords are SX/SY-scaled so the picker
 * fits the Toon 1 panel, not just the 1024x600 design size. */
static void bootpick_build_ui(lv_obj_t * scr) {
    lv_obj_set_style_bg_color(scr, lv_color_hex(BP_NAVY), 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    bp_chosen = 0;
    bp_cd_timer = NULL;

    lv_obj_t * title = lv_label_create(scr);
    lv_obj_set_style_text_font(title, SF(28), 0);
    lv_obj_set_style_text_color(title, lv_color_hex(0xffffff), 0);
    lv_label_set_text(title, tr("Keuze scherm-stijl", "Choose screen style"));
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, SY(40));

    bp_lbl_countdown = lv_label_create(scr);
    lv_obj_set_style_text_font(bp_lbl_countdown, SF(22), 0);
    lv_obj_set_style_text_color(bp_lbl_countdown, lv_color_hex(0x88aabb), 0);
    bp_countdown_set();
    lv_obj_align(bp_lbl_countdown, LV_ALIGN_TOP_MID, 0, SY(92));

    const lv_coord_t BW = SX(300), TH = SY(185), DX = SX(335), TOP = SY(166);
    for (int i = 0; i < 3; i++) {
        lv_obj_t * b = lv_btn_create(scr);          /* the card: the picture */
        bp_btn[i] = b;
        lv_obj_set_size(b, BW, TH);
        lv_obj_align(b, LV_ALIGN_TOP_MID, (i - 1) * DX, TOP);
        lv_obj_set_style_bg_color(b, lv_color_hex(bp_cards[i].bg), 0);
        lv_obj_set_style_radius(b, SX(24), 0);
        lv_obj_set_style_pad_all(b, 0, 0);
        lv_obj_add_event_cb(b, on_pick_card, LV_EVENT_CLICKED, (void *)(intptr_t)i);

        lv_obj_t * im = lv_img_create(b);
        lv_img_set_src(im, bp_cards[i].img);
        lv_obj_align(im, LV_ALIGN_TOP_MID, 0, SY(10));

        lv_obj_t * ct = lv_obj_create(b);           /* the chip in the corner of the picture */
        lv_obj_remove_style_all(ct);
        lv_obj_set_size(ct, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        lv_obj_clear_flag(ct, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_style_bg_color(ct, lv_color_hex(bp_cards[i].chip_bg), 0);
        lv_obj_set_style_bg_opa(ct, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(ct, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_pad_hor(ct, SX(9), 0);
        lv_obj_set_style_pad_ver(ct, SY(2), 0);
        lv_obj_t * cl = lv_label_create(ct);
        lv_obj_set_style_text_color(cl, lv_color_hex(bp_cards[i].chip_fg), 0);
        lv_obj_set_style_text_font(cl, SF(12), 0);
        lv_label_set_text(cl, bp_cards[i].chip);
        lv_obj_update_layout(im);
        lv_obj_align_to(ct, im, LV_ALIGN_TOP_LEFT, SX(6), SY(6));

        lv_obj_t * nb = lv_btn_create(scr);         /* the button under the card: the style's name */
        bp_name[i] = nb;
        lv_obj_set_size(nb, BW, SY(UI_FORM_BTN_H));
        lv_obj_align_to(nb, b, LV_ALIGN_OUT_BOTTOM_MID, 0, SY(8));
        lv_obj_set_style_radius(nb, SX(14), 0);
        lv_obj_set_style_shadow_width(nb, 0, 0);
        lv_obj_add_event_cb(nb, on_pick_card, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_t * l = lv_label_create(nb);
        lv_obj_set_style_text_font(l, SF(22), 0);
        lv_label_set_text_fmt(l, tr("Start %s", "Start %s"), bp_card_name(i));
        lv_obj_center(l);
    }
    int def = bp_card_of(bp_default_choice);
    for (int i = 0; i < 3; i++) bp_mark(i, i == def);

    /* the countdown as a bar under the button of the card that starts by itself */
    bp_bar = lv_bar_create(scr);
    lv_obj_set_size(bp_bar, BW, SY(8));
    lv_bar_set_range(bp_bar, 0, 100);
    lv_bar_set_value(bp_bar, bp_remaining_seconds * 100 / BP_COUNTDOWN_S, LV_ANIM_OFF);
    lv_obj_set_style_radius(bp_bar, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_radius(bp_bar, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(bp_bar, lv_color_hex(0x24364f), 0);
    lv_obj_set_style_bg_color(bp_bar, lv_color_hex(BP_LIGHT), LV_PART_INDICATOR);
    lv_obj_set_style_anim_time(bp_bar, 900, 0);
    lv_obj_update_layout(scr);
    lv_obj_align_to(bp_bar, bp_name[def], LV_ALIGN_OUT_BOTTOM_MID, 0, SY(12));

    /* the label "Vorige keuze" on the card that starts by itself */
    bp_badge = lv_label_create(scr);
    lv_obj_set_style_text_font(bp_badge, SF(16), 0);
    lv_obj_set_style_text_color(bp_badge, lv_color_hex(BP_NAVY), 0);
    lv_obj_set_style_bg_color(bp_badge, lv_color_hex(BP_LIGHT), 0);
    lv_obj_set_style_bg_opa(bp_badge, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(bp_badge, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_hor(bp_badge, SX(12), 0);
    lv_obj_set_style_pad_ver(bp_badge, SY(5), 0);
    bp_badge_show(def, tr("Vorige keuze", "Previous choice"));

    lv_obj_t * hint = lv_label_create(scr);
    lv_obj_set_style_text_font(hint, SF(16), 0);
    lv_obj_set_style_text_color(hint, lv_color_hex(0x6f8aa0), 0);
    lv_label_set_text(hint, tr("Je keuze blijft bewaard voor de volgende keer",
                               "Your choice is kept for the next time"));
    lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -SY(30));
}

/* Headless-sim wrapper: render the picker layout at the build's panel size
 * (sim1 = 800x480) so the Toon 1 layout can be checked without the device. */
lv_obj_t * screen_bootpick_create(void) {
    bp_default_choice    = PICK_FREETOON;
    bp_remaining_seconds = BP_COUNTDOWN_S;
    lv_obj_t * scr = lv_obj_create(NULL);
    bootpick_build_ui(scr);
    return scr;
}

/* The same, after a tap on the middle card (the "Gekozen" look). */
lv_obj_t * screen_bootpick_chosen_create(void) {
    lv_obj_t * scr = screen_bootpick_create();
    bp_show_chosen(1);
    return scr;
}

/* Single-shot LVGL/fb/evdev init + render + tap-loop. Returns the rc to
 * pass back to ui_launcher.sh. */
int bootpick_run(void) {
    settings_load();

    bp_default_choice = read_choice_file();
    bp_final_choice   = bp_default_choice;

    /* User said "no picker, just boot": skip the screen entirely and let
     * the launcher dispatch on the persisted choice. settings.h marks
     * boot_picker_enabled as default-1, so this only short-circuits when
     * a user explicitly toggled it off in Settings → UI mode. */
    if (!settings.boot_picker_enabled) {
        fprintf(stderr, "[bootpick] disabled — returning rc=%d\n", pick_to_rc(bp_default_choice));
        return pick_to_rc(bp_default_choice);
    }

    uint32_t t_start = bp_now_ms();
    fprintf(stderr, "[bootpick] starting (default=%s, %d s timer)\n",
        bp_default_choice == PICK_QTGUI ? "qt-gui" : "freetoon",
        BP_COUNTDOWN_S);

    lv_init();
    fbdev_init();

    static lv_color_t buf1[BP_HOR * BP_DRAW_LINES];
    static lv_color_t buf2[BP_HOR * BP_DRAW_LINES];
    static lv_disp_draw_buf_t draw_buf;
    lv_disp_draw_buf_init(&draw_buf, buf1, buf2, BP_HOR * BP_DRAW_LINES);
    static lv_disp_drv_t disp_drv;
    lv_disp_drv_init(&disp_drv);
    disp_drv.draw_buf = &draw_buf;
    disp_drv.flush_cb = fbdev_flush;
    disp_drv.hor_res  = BP_HOR;
    disp_drv.ver_res  = BP_VER;
    lv_disp_drv_register(&disp_drv);

    /* WARM restart (box already up a while or restart marker set): toonui is
     * respawning, not a cold boot — skip the chooser, show a brief "Restarting…"
     * splash, then dispatch straight to the persisted UI. The picker only makes
     * sense at power-on. */
    int is_warm = (getenv("TOONUI_WARM_RESTART") != NULL) ||
                  (access("/var/volatile/tmp/toonui_restart", F_OK) == 0) ||
                  (system_uptime() > BP_WARM_RESTART_S);
    if (is_warm) {
        fprintf(stderr, "[bootpick] warm restart — splash only, rc=%d\n",
                pick_to_rc(bp_default_choice));
        lv_obj_t * scr = lv_scr_act();
        lv_obj_set_style_bg_color(scr, lv_color_hex(0x0f1a2a), 0);
        lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_t * msg = lv_label_create(scr);
        lv_obj_set_style_text_font(msg, SF(28), 0);
        lv_obj_set_style_text_color(msg, lv_color_hex(0xffffff), 0);
        lv_label_set_text(msg, tr(LV_SYMBOL_REFRESH "  UI herstart", LV_SYMBOL_REFRESH "  UI restarting"));
        lv_obj_center(msg);
        for (int i = 0; i < 300; i++) {     /* ~1.5 s so it actually shows */
            lv_timer_handler();
            usleep(5000);
            lv_tick_inc(5);
        }
        fbdev_exit();
        return pick_to_rc(bp_default_choice);
    }

    static lv_indev_drv_t indev_drv;
    lv_indev_drv_init(&indev_drv);
    indev_drv.type    = LV_INDEV_TYPE_POINTER;
#ifdef TOON1
    /* Same Toon-1-specific touch path the main UI uses (TSC2007 at
     * /dev/input/event0, scaled). LVGL's stock evdev_init/read look at
     * event1 + pass raw ADC values, so the picker was untappable too. */
    extern int  toon1_touch_init(void);
    extern void toon1_touch_read(lv_indev_drv_t *, lv_indev_data_t *);
    toon1_touch_init();
    indev_drv.read_cb = toon1_touch_read;
#else
    {   /* the touchscreen by name: event1 on the Toon 2 (platform.h) */
        char tdev[32];
        platform_touch_device(tdev, sizeof tdev, EVDEV_NAME);
        fprintf(stderr, "[touch] %s\n", tdev);
        evdev_set_file(tdev);
    }
    extern void toon2_touch_read(lv_indev_drv_t *, lv_indev_data_t *);
    indev_drv.read_cb = toon2_touch_read;
#endif
    lv_indev_drv_register(&indev_drv);

    lv_obj_t * scr = lv_scr_act();
    bootpick_build_ui(scr);

    /* Force one paint so the screen actually appears before we drop into
     * the 1 Hz timer — without this the framebuffer can stay black for
     * a frame and the user sees nothing until the first tick. */
    lv_timer_handler();
    fprintf(stderr, "[bootpick] first frame after %u ms (uptime %.1f s)\n", (unsigned)(bp_now_ms() - t_start), system_uptime());

    bp_cd_timer = lv_timer_create(tick_countdown, 1000, NULL);

    /* Run the LVGL loop until a button fires or the timer expires. The LVGL clock moves by the time that
     * really passed: a fixed 5 ms per pass let it run at half speed on a Toon 1, where drawing the cards
     * and the countdown bar takes longer than that (the 10 s countdown took 19 s). */
    uint32_t last = bp_now_ms();
    while (!bp_done) {
        lv_timer_handler();
        usleep(5000);
        uint32_t now = bp_now_ms();
        lv_tick_inc(now - last);
        last = now;
    }

    fprintf(stderr, "[bootpick] picked=%s (%s) after %u ms\n",
        bp_final_choice == PICK_QTGUI          ? "qt-gui" :
        bp_final_choice == PICK_FREETOON_STOCK ? "freetoon-stock" : "freetoon",
        bp_user_picked ? "user-tap" : "timeout", (unsigned)(bp_now_ms() - t_start));

    /* On an explicit tap, persist the home_theme implied by the freetoon
     * variant the user chose (a timeout leaves their saved theme untouched). */
    if (bp_user_picked) apply_pick_home_theme(bp_final_choice);

    /* Persist the launcher-level choice so the launcher's fallback path agrees
     * with what the user just selected (even on timeout — that confirms the
     * default). */
    int rc = pick_to_rc(bp_final_choice);
    write_choice_file(rc);
    fbdev_exit();
    return rc;
}
