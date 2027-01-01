/* devoverlay.c -- see devoverlay.h. */
#include "devoverlay.h"
#include "sysinfo.h"
#include "loopstat.h"
#include "settings.h"
#include "display.h"
#include "theme.h"
#include "i18n.h"
#include <stdio.h>
#include <string.h>

static lv_obj_t * s_strip = NULL;       /* black strip, top right (left of a window's X), with the text */
static lv_obj_t * s_lbl = NULL;
static lv_obj_t * s_dot = NULL;         /* where the screen is touched */
static lv_timer_t * s_tick = NULL;      /* 1 s: the numbers */
static lv_timer_t * s_touch = NULL;     /* 30 ms: the dot */

#define SLOW_TICKS 5                    /* meminfo and loadavg are cached for five seconds */

static sysinfo_cpu_history s_cpu_history;
static unsigned s_slow_tick = 0;
static sysinfo_dev_data s_data = {
    .cpu_1s = -1, .cpu_5s = -1, .cpu_1m = -1,
    .load_1m = -1, .load_5m = -1, .load_15m = -1,
    .mem_used_kb = 0, .mem_total_kb = 0, .mem_free_kb = 0, .mem_cached_kb = 0,
    .fps = -1
};
static unsigned s_frames = 0;           /* refresh cycles since the last tick (monitor_cb) */
static int s_own_frame = 0;             /* the strip changed its text: the next small redraw is its own, not the screen's */
static int s_fps = -1;
static void (*s_prev_monitor)(lv_disp_drv_t *, uint32_t, uint32_t) = NULL;
static lv_disp_drv_t * s_drv = NULL;

static int read_file(const char * path, char * buf, size_t n) {
    FILE * f = fopen(path, "r");
    if (!f) return 0;
    size_t r = fread(buf, 1, n - 1, f);
    fclose(f);
    buf[r] = 0;
    return 1;
}

static void reset_data(void) {
    memset(&s_data, 0, sizeof s_data);
    s_data.cpu_1s = s_data.cpu_5s = s_data.cpu_1m = -1;
    s_data.load_1m = s_data.load_5m = s_data.load_15m = -1;
    s_data.fps = -1;
}

static void reset_cpu_history(void) {
    sysinfo_cpu_history_reset(&s_cpu_history);
    s_data.cpu_1s = s_data.cpu_5s = s_data.cpu_1m = -1;
}

static void on_monitor(lv_disp_drv_t * d, uint32_t t, uint32_t px) {
    /* The strip redraws itself once a second. That frame is not the screen's: a still screen counts 0. A frame that also
     * redraws something else is bigger than the strip (old and new size) and counts. */
    uint32_t own = s_strip ? (uint32_t)lv_obj_get_width(s_strip) * (uint32_t)lv_obj_get_height(s_strip) * 2u : 0;
    if (s_own_frame && px <= own) s_own_frame = 0;
    else s_frames++;
    if (s_prev_monitor) s_prev_monitor(d, t, px);
}

/* Count the drawn frames: LVGL draws only when something changed, so a still screen counts 0. */
static void fps_hook(int on) {
    /* loopstat.c wraps the callback while it measures and calls ours from there: hooking in again would make the two call
     * each other without end. It puts ours back when it is done, and the next tick hooks in when it did not. */
    if (on && loopstat_active()) return;
    lv_disp_t * d = lv_disp_get_default();
    if (!d) return;
    s_drv = d->driver;
    if (on && s_drv->monitor_cb != on_monitor) { s_prev_monitor = s_drv->monitor_cb; s_drv->monitor_cb = on_monitor; }
    if (!on && s_drv->monitor_cb == on_monitor) { s_drv->monitor_cb = s_prev_monitor; s_prev_monitor = NULL; }
}

static void do_tick(void) {
    char text[256];
    char buf[2048];
    int slow = s_slow_tick == 0;

    if (settings.dev_cpu) {
        unsigned long long b, t;
        if (read_file("/proc/stat", buf, sizeof buf) && sysinfo_parse_stat(buf, &b, &t))
            sysinfo_cpu_history_add(&s_cpu_history, b, t, &s_data.cpu_1s, &s_data.cpu_5s, &s_data.cpu_1m);
        else reset_cpu_history();
    }
    if (slow && settings.dev_mem && read_file("/proc/meminfo", buf, sizeof buf)) {
        long used, total, free_kb, cached_kb;
        if (sysinfo_parse_meminfo(buf, &used, &total, &free_kb, &cached_kb)) {
            s_data.mem_used_kb = used;
            s_data.mem_total_kb = total;
            s_data.mem_free_kb = free_kb;
            s_data.mem_cached_kb = cached_kb;
        }
    }
    if (slow && settings.dev_cpu && read_file("/proc/loadavg", buf, sizeof buf)) {
        int l1, l5, l15;
        if (sysinfo_parse_loadavg(buf, &l1, &l5, &l15)) {
            s_data.load_1m = l1;
            s_data.load_5m = l5;
            s_data.load_15m = l15;
        }
    }
    if (settings.dev_fps) {
        fps_hook(1);   /* LVGL's own timer may have replaced the callback while measuring (loopstat) */
        s_fps = (int)s_frames;
        s_data.fps = s_fps;
    }
    s_frames = 0;
    s_slow_tick = (s_slow_tick + 1) % SLOW_TICKS;
    sysinfo_strip(text, sizeof text, settings.dev_cpu, settings.dev_mem, settings.dev_fps, settings.language != LANG_EN, &s_data);
    if (!s_lbl) return;
    const char * old = lv_label_get_text(s_lbl);
    if (!old || strcmp(old, text) != 0) { lv_label_set_text(s_lbl, text); s_own_frame = 1; }
    if (text[0]) lv_obj_clear_flag(s_strip, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(s_strip, LV_OBJ_FLAG_HIDDEN);
}

static void on_tick(lv_timer_t * t) { (void)t; do_tick(); }

static void on_touch(lv_timer_t * t) {
    (void)t;
    if (!s_dot) return;
    lv_indev_t * in = NULL;
    while ((in = lv_indev_get_next(in)) != NULL)
        if (lv_indev_get_type(in) == LV_INDEV_TYPE_POINTER) break;
    if (!in) return;
    lv_point_t p;
    lv_indev_get_point(in, &p);
    if (in->proc.state == LV_INDEV_STATE_PRESSED) {
        lv_obj_set_pos(s_dot, p.x - SX(14), p.y - SY(14));
        lv_obj_clear_flag(s_dot, LV_OBJ_FLAG_HIDDEN);
    } else lv_obj_add_flag(s_dot, LV_OBJ_FLAG_HIDDEN);
}

static void make_strip(void) {
    s_strip = lv_obj_create(lv_layer_sys());
    lv_obj_remove_style_all(s_strip);
    lv_obj_clear_flag(s_strip, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);   /* a tap goes through */
    lv_obj_set_style_bg_color(s_strip, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_strip, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_strip, SX(4), 0);
    lv_obj_set_style_pad_hor(s_strip, SX(8), 0);
    lv_obj_set_style_pad_ver(s_strip, SY(2), 0);
    lv_obj_set_size(s_strip, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    /* top right, left of the X of a window (ui_page.c: 12 px from the edge, 60 or 70 wide), so the X stays in sight */
    const lv_coord_t x_w = (DISP_VER < 600) ? 60 : 70;
    lv_obj_align(s_strip, LV_ALIGN_TOP_RIGHT, -(SX(12) + x_w + SX(8)), SY(4));
    lv_obj_add_flag(s_strip, LV_OBJ_FLAG_HIDDEN);
    s_lbl = lv_label_create(s_strip);
    lv_obj_clear_flag(s_lbl, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_text_font(s_lbl, SF(12), 0);
    lv_obj_set_style_text_color(s_lbl, lv_color_hex(0x78f08c), 0);
    lv_label_set_text(s_lbl, "");
}

static void make_dot(void) {
    s_dot = lv_obj_create(lv_layer_sys());
    lv_obj_remove_style_all(s_dot);
    lv_obj_clear_flag(s_dot, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(s_dot, SX(28), SX(28));
    lv_obj_set_style_radius(s_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_dot, lv_color_hex(0xff5040), 0);
    lv_obj_set_style_bg_opa(s_dot, LV_OPA_50, 0);
    lv_obj_set_style_border_color(s_dot, lv_color_white(), 0);
    lv_obj_set_style_border_width(s_dot, 2, 0);
    lv_obj_add_flag(s_dot, LV_OBJ_FLAG_HIDDEN);
}

void devoverlay_apply(void) {
    int on = settings.dev_enabled;                  /* the switch of the Ontwikkelaar window: off, nothing is in force */
    int numbers = on && (settings.dev_cpu || settings.dev_mem || settings.dev_fps);
    if (numbers) {
        if (!s_strip) make_strip();
        if (!s_tick) s_tick = lv_timer_create(on_tick, 1000, NULL);
        reset_data();
        reset_cpu_history();
        s_fps = -1;
        s_slow_tick = 0;
        fps_hook(settings.dev_fps);
        do_tick();
    } else {
        if (s_tick) { lv_timer_del(s_tick); s_tick = NULL; }
        fps_hook(0);
        if (s_strip) lv_obj_add_flag(s_strip, LV_OBJ_FLAG_HIDDEN);
    }
    if (on && settings.dev_touch) {
        if (!s_dot) make_dot();
        if (!s_touch) s_touch = lv_timer_create(on_touch, 30, NULL);
    } else {
        if (s_touch) { lv_timer_del(s_touch); s_touch = NULL; }
        if (s_dot) lv_obj_add_flag(s_dot, LV_OBJ_FLAG_HIDDEN);
    }
}

#ifdef SIM
lv_obj_t * devoverlay_sim_strip(void) { return s_strip; }
lv_obj_t * devoverlay_sim_dot(void) { return s_dot; }
void devoverlay_sim_tick(void) { do_tick(); }
#endif
