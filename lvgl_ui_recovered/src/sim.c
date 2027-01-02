/*
 * Toon simulator — renders the LVGL UI to an offscreen framebuffer and dumps
 * it as a PPM, with no real hardware or SDL (headless modes need no X either;
 * only the interactive `gui` mode opens an X11 window). Lets us eyeball the
 * layout (especially the Toon-1 800x480 target) and iterate on screens without
 * a device. Build via `make TARGET=sim` (1024x600) or `make TARGET=sim1`
 * (800x480, -DTOON1). Hardware-bound bits (meteradapter / Z-Wave / WiFi / live
 * BoxTalk) are not emulated — the global state structs are filled with mock
 * data so the screens have something representative to draw.
 *
 *   ./toonui-sim <screen> [out.ppm]   render one screen directly
 *   ./toonui-sim all [outdir]         render every screen to <outdir>/sim_<name>.ppm
 *   ./toonui-sim nav <out.ppm> X,Y..  start at home, inject taps, dump active screen
 *   ./toonui-sim gui                  interactive window (X11 / WSLg); also with no
 *                                     arguments when $DISPLAY is set
 * Many SIM_* / TOONUI_SIM_* environment variables pick the mock data and
 * settings (language, theme, ReToon, client mode, ...); see main().
 */
#include "lvgl/lvgl.h"
#include "display.h"
#include "screens.h"
#include "screen_zwave.h"
#include "data_dir.h"
extern lv_obj_t * screen_zwave_sim_repeater(void);   /* screen_zwave.c (SIM) */
extern int screen_zwave_selftest(void (*pump)(int), void (*tap)(int, int));   /* screen_zwave.c (SIM) */
extern lv_obj_t * screen_zwave_sim_dlg(void);        /* screen_zwave.c (SIM): SIM_ZW_TAB, SIM_ZW_DLG */
#include "clock_studio.h"
#include "flame_anim.h"
#include "tile_flows.h"
#include "buienradar_rain.h"
#include "rain_graph.h"
#include "stats_curve.h"   /* daycurve mock-up (#136) */
#include "hist.h"          /* hist_parse, hist_pt_t */
#include "theme.h"
#include "platform.h"
#include "retoon_bridge.h"
#include "msgstore.h"
#include "schedule.h"
#include "settings.h"
#include "devoverlay.h"
#include "sysinfo.h"
#include "tile_slots.h"
#include "hourbars.h"     /* SIM_HOURBARS */
#include "update_check.h"
#include "homeassistant.h"
#include "layout.h"
#include "layout_pick.h"
#include "tile_slots.h"
#include "boxtalk.h"
#include "setpoint_hold.h"
#include "weather.h"
#include "daytemp.h"
#include "thermo_quick.h"
#include "radar_math.h"   /* rp_gif_head_len: radar-test */
#include "client_link.h"
#include "wastecollection.h"
#include "homewizard.h"
#include "energy.h"
#include "energy_loggers.h"
#include "meteradapter.h"
#include "inbox.h"
#include "tile_news.h"
#include "tile_climate.h"
#include "tile_eflow.h"
#include "sound.h"
#include "ventilation.h"
#include "efanlamp.h"
#include "anim_overlay.h"
#include "hue.h"
#include "domoticz.h"
#include "calendar.h"
#include "camera.h"
#include "tile_camera.h"
#include "energy_prices.h"
#include "homey.h"
#include "tile_ext.h"
#include "tile_lights.h"
#include "radar_view.h"
#include "loopstat.h"
#include "doorbell.h"
#include "ui_tile_add.h"
#include "tile_preview.h"
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <signal.h>
#include <utime.h>
#include <sys/stat.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>

int g_x11_running = 1;

static void sim_signal_handler(int sig) {
    (void)sig;
    g_x11_running = 0;
}

static int sim_xio_error_handler(Display * d) {
    (void)d;
    g_x11_running = 0;
    return 0;
}

static Display * g_x_display = NULL;
static Window    g_x_window  = 0;
static GC        g_x_gc      = 0;
static XImage  * g_x_image   = NULL;
static uint32_t* g_x_pixels  = NULL;
static Atom      g_wm_delete = 0;
static int       g_mouse_x = 0, g_mouse_y = 0, g_mouse_down = 0;
static int       g_press_seen = 0;   /* a press not yet reported to LVGL (a fast click: press + release before the next read) */

static lv_color_t fb[DISP_HOR * DISP_VER];

static int x11_gui_init(int width, int height, const char * title) {
    g_x_display = XOpenDisplay(NULL);
    if (!g_x_display) return 0;
    int screen = DefaultScreen(g_x_display);
    Window root = RootWindow(g_x_display, screen);

    g_x_window = XCreateSimpleWindow(g_x_display, root, 100, 100, width, height, 0,
                                     BlackPixel(g_x_display, screen),
                                     BlackPixel(g_x_display, screen));

    XStoreName(g_x_display, g_x_window, title);

    XSizeHints * size_hints = XAllocSizeHints();
    if (size_hints) {
        size_hints->flags = PMinSize | PMaxSize | PSize;
        size_hints->min_width = size_hints->max_width = size_hints->base_width = width;
        size_hints->min_height = size_hints->max_height = size_hints->base_height = height;
        XSetWMNormalHints(g_x_display, g_x_window, size_hints);
        XFree(size_hints);
    }

    g_wm_delete = XInternAtom(g_x_display, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(g_x_display, g_x_window, &g_wm_delete, 1);

    XSelectInput(g_x_display, g_x_window,
                 ExposureMask | KeyPressMask | ButtonPressMask | ButtonReleaseMask |
                 PointerMotionMask | StructureNotifyMask);

    g_x_gc = DefaultGC(g_x_display, screen);

    g_x_pixels = (uint32_t *)calloc(width * height, sizeof(uint32_t));
    Visual * visual = DefaultVisual(g_x_display, screen);
    g_x_image = XCreateImage(g_x_display, visual, 24, ZPixmap, 0,
                             (char *)g_x_pixels, width, height, 32, 0);

    XWMHints * wm_hints = XAllocWMHints();
    if (wm_hints) {
        wm_hints->flags = InputHint | StateHint;
        wm_hints->input = True;
        wm_hints->initial_state = NormalState;
        XSetWMHints(g_x_display, g_x_window, wm_hints);
        XFree(wm_hints);
    }

    XSetIOErrorHandler(sim_xio_error_handler);
    XMapRaised(g_x_display, g_x_window);
    XRaiseWindow(g_x_display, g_x_window);
    XFlush(g_x_display);
    return 1;
}

static void x11_handle_events(void) {
    if (!g_x_display) return;
    while (XPending(g_x_display) > 0) {
        XEvent ev;
        XNextEvent(g_x_display, &ev);
        switch (ev.type) {
            case Expose:
                if (g_x_display && g_x_window && g_x_image) {
                    XPutImage(g_x_display, g_x_window, g_x_gc, g_x_image,
                              0, 0, 0, 0, DISP_HOR, DISP_VER);
                    XFlush(g_x_display);
                }
                break;
            case ButtonPress:
                if (ev.xbutton.button == Button1) {
                    g_mouse_down = 1;
                    g_press_seen = 1;
                    g_mouse_x = ev.xbutton.x;
                    g_mouse_y = ev.xbutton.y;
                }
                break;
            case ButtonRelease:
                if (ev.xbutton.button == Button1) {
                    g_mouse_down = 0;
                    g_mouse_x = ev.xbutton.x;
                    g_mouse_y = ev.xbutton.y;
                }
                break;
            case MotionNotify:
                g_mouse_x = ev.xmotion.x;
                g_mouse_y = ev.xmotion.y;
                break;
            case ClientMessage:
                if ((Atom)ev.xclient.data.l[0] == g_wm_delete) {
                    g_x11_running = 0;
                }
                break;
            case DestroyNotify:
            case UnmapNotify:
                g_x11_running = 0;
                break;
            case KeyPress: {
                KeySym sym = XLookupKeysym(&ev.xkey, 0);
                if (sym == XK_Escape) {
                    g_x11_running = 0;
                }
                break;
            }
            default:
                break;
        }
    }
}

static void x11_flush(lv_disp_drv_t * drv, const lv_area_t * a, lv_color_t * px) {
    for (int y = a->y1; y <= a->y2; y++) {
        for (int x = a->x1; x <= a->x2; x++) {
            lv_color_t c = *px++;
            fb[y * DISP_HOR + x] = c;
#if LV_COLOR_DEPTH == 16
            uint32_t r = ((c.ch.red << 3) | (c.ch.red >> 2));
            uint32_t g = ((c.ch.green << 2) | (c.ch.green >> 4));
            uint32_t b = ((c.ch.blue << 3) | (c.ch.blue >> 2));
            g_x_pixels[y * DISP_HOR + x] = (r << 16) | (g << 8) | b;
#else
            g_x_pixels[y * DISP_HOR + x] = (c.ch.red << 16) | (c.ch.green << 8) | c.ch.blue;
#endif
        }
    }
    if (g_x_display && g_x_window && g_x_image) {
        int w = a->x2 - a->x1 + 1;
        int h = a->y2 - a->y1 + 1;
        XPutImage(g_x_display, g_x_window, g_x_gc, g_x_image,
                  a->x1, a->y1, a->x1, a->y1, w, h);
        XFlush(g_x_display);
    }
    lv_disp_flush_ready(drv);
}

static void x11_indev_read(lv_indev_drv_t * drv, lv_indev_data_t * data) {
    (void)drv;
    data->point.x = g_mouse_x;
    data->point.y = g_mouse_y;
    /* A click through VNC / xdotool sends press and release at once; LVGL reads the pointer
     * only every ~30 ms and would see "released" both times, so the tap (and the wake from
     * the dim screen) was lost. Report the press once, then the release. */
    if (g_press_seen) { data->state = LV_INDEV_STATE_PR; g_press_seen = 0; }
    else data->state = g_mouse_down ? LV_INDEV_STATE_PR : LV_INDEV_STATE_REL;
    static int was_pressed = 0;
    if (data->state == LV_INDEV_STATE_PR) ui_mark_activity();
    if (data->state == LV_INDEV_STATE_PR && !was_pressed)   /* only the press itself, as toon1_touch.c */
        tile_slots_rot_touch_at(data->point.x, data->point.y);
    was_pressed = data->state == LV_INDEV_STATE_PR;
}

static void x11_gui_close(void) {
    if (g_x_display) {
        if (g_x_image) XDestroyImage(g_x_image);
        if (g_x_window) XDestroyWindow(g_x_display, g_x_window);
        XCloseDisplay(g_x_display);
        g_x_display = NULL;
    }
}

static int rs_trace;   /* redrawstat: REDRAW_TRACE=N prints the first N flushed areas */
static void sim_flush(lv_disp_drv_t * drv, const lv_area_t * a, lv_color_t * px) {
    if (rs_trace > 0) {
        rs_trace--;
        fprintf(stderr, "[redrawstat] flush %d,%d-%d,%d (%dx%d)\n", a->x1, a->y1, a->x2, a->y2,
                a->x2 - a->x1 + 1, a->y2 - a->y1 + 1);
    }
    for (int y = a->y1; y <= a->y2; y++)
        for (int x = a->x1; x <= a->x2; x++)
            fb[y * DISP_HOR + x] = *px++;
    lv_disp_flush_ready(drv);
}

static void dump_ppm(const char * path) {
    FILE * f = fopen(path, "wb");
    if (!f) { perror("ppm"); return; }
    fprintf(f, "P6\n%d %d\n255\n", DISP_HOR, DISP_VER);
    for (int i = 0; i < DISP_HOR * DISP_VER; i++) {
#if LV_COLOR_DEPTH == 16
        /* RGB565: channels are 5/6/5-bit. Scale up to full 8-bit (replicate
           the high bits into the low ones) so the PPM isn't a dark cast of
           the real RGB565 device output. */
        unsigned r5 = fb[i].ch.red, g6 = fb[i].ch.green, b5 = fb[i].ch.blue;
        unsigned char rgb[3] = {
            (unsigned char)((r5 << 3) | (r5 >> 2)),
            (unsigned char)((g6 << 2) | (g6 >> 4)),
            (unsigned char)((b5 << 3) | (b5 >> 2)),
        };
#else
        unsigned char rgb[3] = { fb[i].ch.red, fb[i].ch.green, fb[i].ch.blue };
#endif
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}

/* ---- scripted pointer input ---- */
static lv_coord_t tap_x = 0, tap_y = 0;
static int        tap_pressed = 0;
static void sim_indev_read(lv_indev_drv_t * drv, lv_indev_data_t * data) {
    data->point.x = tap_x;
    data->point.y = tap_y;
    data->state = tap_pressed ? LV_INDEV_STATE_PR : LV_INDEV_STATE_REL;
}
/* redrawstat: LVGL's monitor_cb reports each finished refresh (time, px). */
static uint64_t * rs_px; static uint32_t * rs_n; static uint32_t * rs_ms;
static void redrawstat_ptr(uint64_t * px, uint32_t * n, uint32_t * ms) { rs_px = px; rs_n = n; rs_ms = ms; }
static void redrawstat_monitor(lv_disp_drv_t * drv, uint32_t time, uint32_t px) {
    (void)drv;
    if (rs_px) { *rs_px += px; (*rs_n)++; *rs_ms += time; }
}

/* scrollbench helpers: the scrollable object with the most content to scroll,
 * and a tree walk that switches shadows off (SB_NOSHADOW experiment). */
static lv_obj_t * sb_find_scroller(lv_obj_t * o, lv_coord_t * best) {
    lv_obj_t * found = NULL;
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_SCROLLABLE)) {
        lv_coord_t r = lv_obj_get_scroll_top(o) + lv_obj_get_scroll_bottom(o);
        if (r > *best) { *best = r; found = o; }
    }
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); i++) {
        lv_obj_t * f = sb_find_scroller(lv_obj_get_child(o, i), best);
        if (f) found = f;
    }
    return found;
}
static void sb_strip_shadow(lv_obj_t * o) {
    if (getenv("SB_NOSHADOW")) lv_obj_set_style_shadow_width(o, 0, 0);
    if (getenv("SB_NORADIUS")) lv_obj_set_style_radius(o, 0, 0);
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); i++) sb_strip_shadow(lv_obj_get_child(o, i));
}

/* Run `frames` LVGL frames: 16 ms of LVGL time each (~60 fps), with 1 ms of
 * real sleep so the background threads (fetchers, mocks) get a turn. */
static void pump(int frames) {
    for (int i = 0; i < frames; i++) { lv_timer_handler(); lv_tick_inc(16); usleep(1000); }
}
/* CRC-32 of a buffer (the radar tests compare frames by it) */
static unsigned rt_crc32(const void * data, size_t n) {
    const unsigned char * p = data;
    unsigned c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) {
        c ^= p[i];
        for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return ~c;
}
/* The focused textarea under o (the "type:" nav step). */
lv_obj_t * sim_find_focused_ta(lv_obj_t * o) {
    if (!o) return NULL;
    if (lv_obj_check_type(o, &lv_textarea_class) && lv_obj_has_state(o, LV_STATE_FOCUSED)) return o;
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); i++) {
        lv_obj_t * r = sim_find_focused_ta(lv_obj_get_child(o, i));
        if (r) return r;
    }
    return NULL;
}

static void sim_tap(int x, int y) {
    tap_x = x; tap_y = y; tap_pressed = 1; pump(25);
    tap_pressed = 0;                          pump(25);
}

/* The camera button of the thermostat tile: the button whose label is the video symbol. */
static lv_obj_t * camb_find(lv_obj_t * o) {
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); i++) {
        lv_obj_t * c = lv_obj_get_child(o, i);
        if (lv_obj_check_type(c, &lv_label_class) && !strcmp(lv_label_get_text(c), LV_SYMBOL_VIDEO)) return o;
        lv_obj_t * r = camb_find(c);
        if (r) return r;
    }
    return NULL;
}
/* visible buttons and labels under o that share pixels with cam (its own label aside) */
static int camb_overlaps(lv_obj_t * o, lv_obj_t * cam) {
    int n = 0;
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); i++) {
        lv_obj_t * c = lv_obj_get_child(o, i);
        if (c == cam || lv_obj_has_flag(c, LV_OBJ_FLAG_HIDDEN)) continue;
        lv_area_t a, b, both;
        lv_obj_get_coords(c, &a); lv_obj_get_coords(cam, &b);
        int text = lv_obj_check_type(c, &lv_label_class) && lv_label_get_text(c)[0];
        if ((text || lv_obj_check_type(c, &lv_btn_class)) && _lv_area_intersect(&both, &a, &b)) n++;
        n += camb_overlaps(c, cam);
    }
    return n;
}
/* camera-button-test: the button is there only when it is switched on and there is a camera, overlaps
 * nothing at any tile size, and a tap opens the doorbell picture (no vpu_stream helper here). */
static int sim_camera_button_test(void) {
    int fails = 0;
#define CB_CHECK(cond, ...) do { if (cond) fprintf(stderr, "  ok   " __VA_ARGS__); \
        else { fails++; fprintf(stderr, "  FAIL " __VA_ARGS__); } fputc('\n', stderr); } while (0)
    static const int size[][2] = { {2,2}, {3,2}, {4,2}, {5,2}, {3,3}, {4,3}, {5,3}, {4,4}, {5,4} };
    settings.home_theme = 0;
    settings.video_enabled = 1;
    settings.doorbell_stream_url[0] = settings.doorbell_camera[0] = settings.doorbell_start[0] = 0;
    ui_init();
    pump(10);
    CB_CHECK(!camb_find(lv_scr_act()), "switched on without a camera: no button");
    snprintf(settings.doorbell_stream_url, sizeof settings.doorbell_stream_url, "http://127.0.0.1:9/x.mjpeg");
    for (int b = 0; b < 2; b++) {
        toon_state.burner_on = b;                       /* heating: the longer "naar 20.5°" */
        for (unsigned i = 0; i < sizeof size / sizeof size[0]; i++) {
            for (int t = 0; t < g_layout.count; t++)
                if (g_layout.tiles[t].type == LT_THERMOSTAT) { g_layout.tiles[t].w = size[i][0]; g_layout.tiles[t].h = size[i][1]; }
            ui_refresh_home();
            pump(80);
            lv_obj_t * cam = camb_find(lv_scr_act());
            if (size[i][0] == 2) { CB_CHECK(!cam, "%dx%d: no room, no button", size[i][0], size[i][1]); continue; }
            lv_obj_t * tile = cam ? lv_obj_get_parent(lv_obj_get_parent(cam)) : NULL;
            CB_CHECK(cam && camb_overlaps(tile, cam) == 0, "%dx%d%s: button, nothing under or over it",
                     size[i][0], size[i][1], b ? " heating" : "");
        }
    }
    doorbell_ui_init();
    lv_obj_t * cam = camb_find(lv_scr_act());
    if (cam) {
        float sp = toon_state.setpoint;
        uint32_t before = lv_obj_get_child_cnt(lv_layer_sys());
        lv_area_t a; lv_obj_get_coords(cam, &a);
        sim_tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2);
        pump(80);
        CB_CHECK(lv_obj_get_child_cnt(lv_layer_sys()) > before, "a tap opens the doorbell picture");
        CB_CHECK(toon_state.setpoint == sp, "and leaves the setpoint alone");
    }
    settings.video_enabled = 0;
    ui_refresh_home();
    pump(10);
    CB_CHECK(!camb_find(lv_scr_act()), "switched off: no button");
    fprintf(stderr, "[camera-button] %s\n", fails ? "FAILED" : "all passed");
    return fails ? 1 : 0;
}

/* Simulate realistic OpenTherm boiler behaviour based on thermostat setpoint vs indoor temp */
static void sim_boiler_tick(void) {
    if (!toon_state.connected) return;

    float diff = toon_state.setpoint - toon_state.indoor_temp;
    if (diff > 0.05f) {
        /* Heat demand */
        toon_state.burner_on = 1;
        float mod = diff * 35.0f;
        if (mod > 100.0f) mod = 100.0f;
        if (mod < 20.0f) mod = 20.0f;
        toon_state.modulation_level = mod;

        float target_flow = 45.0f + diff * 15.0f;
        if (target_flow > 75.0f) target_flow = 75.0f;
        toon_state.ch_setpoint = target_flow;

        /* Aanvoer climbs towards target_flow */
        if (toon_state.boiler_out_temp < target_flow) {
            toon_state.boiler_out_temp += 0.8f;
            if (toon_state.boiler_out_temp > target_flow) toon_state.boiler_out_temp = target_flow;
        } else if (toon_state.boiler_out_temp > target_flow) {
            toon_state.boiler_out_temp -= 0.3f;
        }

        /* Retour climbs towards flow - 12°C */
        float target_ret = toon_state.boiler_out_temp - 12.0f;
        if (target_ret < 25.0f) target_ret = 25.0f;
        if (toon_state.boiler_in_temp < target_ret) {
            toon_state.boiler_in_temp += 0.6f;
            if (toon_state.boiler_in_temp > target_ret) toon_state.boiler_in_temp = target_ret;
        } else if (toon_state.boiler_in_temp > target_ret) {
            toon_state.boiler_in_temp -= 0.3f;
        }

        /* Indoor temp slowly warms up */
        toon_state.indoor_temp += 0.02f;
        if (toon_state.indoor_temp > toon_state.setpoint)
            toon_state.indoor_temp = toon_state.setpoint;
    } else {
        /* Boiler idle */
        toon_state.burner_on = 0;
        toon_state.modulation_level = 0.0f;

        /* Cool down towards ambient */
        if (toon_state.boiler_out_temp > 28.0f) {
            toon_state.boiler_out_temp -= 0.4f;
        }
        if (toon_state.boiler_in_temp > 24.0f) {
            toon_state.boiler_in_temp -= 0.4f;
        }

        /* Slow cooling down if indoor temp is higher than setpoint */
        if (diff < -0.2f && toon_state.indoor_temp > 17.0f) {
            toon_state.indoor_temp -= 0.008f;
        }
    }
}

/* Representative data so the screens render like a live Toon. */
/* SIM_MA=1: meter-adapter management (screen_meteradapters) with the payloads
 * hdrv_p1 sends on a real Toon 2; the config/caps replies are re-sent every
 * second so a "Meters" request in the sim gets an answer. */
#include "ma_admin.h"
/* SIM_MA=solar: the adapter also reads an analog (S0) solar meter, 1000 imp/kWh.
 * The mock adapter remembers what Ingangen instellen sends (the inputs and the pulses): ma_admin.c hands
 * SetSensorConfiguration / SetMeterConfiguration to sim_ma_set_sensors() / sim_ma_set_meter() here, which store it,
 * answer like hdrv_p1 and send the new usageDevicesInfo. */
static int sim_ma_solar(void) { const char * v = getenv("SIM_MA"); return v && !strcmp(v, "solar"); }
#define SIM_MA_UUID "a0835b8f-9b1e-439c-9f59-c96019142247"
static char   sim_ma_sens[MA_MAX_SENS][16];
static int    sim_ma_ns = -1;
static double sim_ma_div[3];                       /* elec, gas, solar: the divider the adapter has (0 = none) */
static int    sim_ma_dtype[3], sim_ma_mtype[3];
static void sim_ma_init(void) {
    if (sim_ma_ns >= 0) return;
    sim_ma_ns = 0;
    snprintf(sim_ma_sens[sim_ma_ns++], 16, "p1Elec");
    snprintf(sim_ma_sens[sim_ma_ns++], 16, "p1Gas");
    if (sim_ma_solar()) { snprintf(sim_ma_sens[sim_ma_ns++], 16, "analogSolar"); sim_ma_div[2] = 1000; sim_ma_mtype[2] = -1; }
}
static void sim_ma_usage(void) {                  /* the usageDevicesInfo hdrv_p1 sends: one usage per input */
    static char xml[2400];
    static const struct { const char * sensor, * type; int measure, k; } M[] = {
        { "p1Elec", "elec", 1, -1 }, { "analogElec", "elec", 0, 0 }, { "laserElec", "elec", 2, -1 },
        { "p1Gas", "gas", 1, -1 }, { "analogGas", "gas", 0, 1 }, { "analogHeat", "heat", 0, -1 },
        { "analogSolar", "solar", 0, 2 }, { "analogWater", "water", 0, -1 } };
    size_t o = (size_t)snprintf(xml, sizeof xml, "<action class=\"invoke\"><u:UpdateDataSet><usageDevicesInfo><usageDeviceInfo>");
    for (int s = 0; s < sim_ma_ns; s++)
        for (size_t m = 0; m < sizeof M / sizeof M[0]; m++) {
            if (strcmp(sim_ma_sens[s], M[m].sensor)) continue;
            o += (size_t)snprintf(xml + o, sizeof xml - o, "<usage><type>%s</type><measureType>%d</measureType><status>1</status>",
                                  M[m].type, M[m].measure);
            if (M[m].k >= 0 && sim_ma_div[M[m].k] > 0)
                o += (size_t)snprintf(xml + o, sizeof xml - o, "<divider>%.10g</divider><dividerType>%d</dividerType>",
                                      sim_ma_div[M[m].k], sim_ma_dtype[M[m].k]);
            o += (size_t)snprintf(xml + o, sizeof xml - o, "</usage>");
        }
    snprintf(xml + o, sizeof xml - o,
        "<deviceUuid>" SIM_MA_UUID "</deviceUuid><deviceIdentifier>Meetmodule 1</deviceIdentifier>"
        "<deviceStatus>2</deviceStatus><showErrorIndicator>0</showErrorIndicator><statusString>Verbonden</statusString>"
        "</usageDeviceInfo><statusString>Verbonden</statusString><showErrorIndicator>0</showErrorIndicator>"
        "</usageDevicesInfo></u:UpdateDataSet></action>");
    ma_handle_action(xml);
}
static void sim_ma_replies(lv_timer_t * t) {
    (void)t;
    char xml[900];
    size_t o = (size_t)snprintf(xml, sizeof xml, "<action class=\"response\"><u:GetSensorConfigurationResponse><devices>"
                                "<device><sensors>");
    for (int s = 0; s < sim_ma_ns; s++) o += (size_t)snprintf(xml + o, sizeof xml - o, "<sensor>%s</sensor>", sim_ma_sens[s]);
    snprintf(xml + o, sizeof xml - o, "</sensors><deviceUuid>" SIM_MA_UUID "</deviceUuid></device>"
             "</devices></u:GetSensorConfigurationResponse></action>");
    ma_handle_action(xml);
    ma_handle_action("<action class=\"response\"><u:GetMeasureCapabilitiesResponse>"
        "<device><deviceUuid>" SIM_MA_UUID "</deviceUuid><capabilities>"
        "<capability>p1Elec</capability><capability>analogElec</capability><capability>laserElec</capability>"
        "<capability>p1Gas</capability><capability>analogGas</capability><capability>analogHeat</capability>"
        "<capability>analogSolar</capability><capability>analogWater</capability>"
        "</capabilities></device></u:GetMeasureCapabilitiesResponse></action>");
}
/* Called by ma_set_sensor_config(): 1 = the mock adapter took it. */
int sim_ma_set_sensors(const ma_sensconf_t * all) {
    const char * v = getenv("SIM_MA");
    if (!v || !strcmp(v, "own") || sim_ma_ns < 0) return 0;
    for (int i = 0; i < all->n; i++) {
        if (strcmp(all->dev[i].uuid, SIM_MA_UUID)) continue;
        sim_ma_ns = 0;
        for (int s = 0; s < all->dev[i].n && sim_ma_ns < MA_MAX_SENS; s++)
            snprintf(sim_ma_sens[sim_ma_ns++], 16, "%s", all->dev[i].sensor[s]);
    }
    ma_handle_action("<action class=\"response\"><u:SetSensorConfigurationResponse><success>true</success>"
                     "</u:SetSensorConfigurationResponse></action>");
    sim_ma_usage();
    return 1;
}
/* Called by ma_set_meter_config(): 1 = the mock adapter took it. */
int sim_ma_set_meter(const char * uuid, const char * res, int meter_type, double divider, int divider_type) {
    const char * v = getenv("SIM_MA");
    (void)uuid;
    if (!v || !strcmp(v, "own") || sim_ma_ns < 0) return 0;
    int k = !strcmp(res, "elec") ? 0 : !strcmp(res, "gas") ? 1 : !strcmp(res, "solar") ? 2 : -1;
    if (k >= 0) { sim_ma_div[k] = divider; sim_ma_dtype[k] = divider_type; sim_ma_mtype[k] = meter_type; }
    ma_handle_action("<action class=\"response\"><u:SetMeterConfigurationResponse><success>true</success>"
                     "</u:SetMeterConfigurationResponse></action>");
    sim_ma_usage();
    return 1;
}
static void sim_ma_mock(void) {
    sim_ma_init();
    sim_ma_usage();
    lv_timer_create(sim_ma_replies, 1000, NULL);
}

/* SIM_DATA=<mode> reshapes the mock data of mock_state() so one screen can be rendered with
 * data that hides or shows layout problems (phase 0 data matrix). Applied last, on top of
 * the normal mock, so each other SIM_* switch still works.
 *   normal   (default) the usual mock
 *   full     lists filled where the default mock leaves them empty or "(laden)": wifi networks,
 *            Itho settings, hourly energy prices, Domoticz devices (also on in long and extreme)
 *   empty    no lists: no lights, devices, events, waste dates; no CO2 / TVOC (as on ReToon)
 *   long     very long names in every list (tests wrapping, clipping, truncation)
 *   extreme  largest and smallest numbers (tests number width)
 * Only the sim reads this; nothing in the app changes. */
/* SIM_DATA=long: fill a name field up to its size limit, as a user with a very long name
 * would. The number keeps rows apart; it is cut off first when the field is short, which
 * is fine (the point is a full-width name). Copied by hand, so the cut is on purpose and
 * not a -Wformat-truncation warning. */
static void fill_long(char * dst, size_t n, const char * base, int i) {
    char tmp[160];
    snprintf(tmp, sizeof tmp, "%s %d", base, i);
    size_t len = strlen(tmp);
    if (len > n - 1) len = n - 1;
    memcpy(dst, tmp, len);
    dst[len] = 0;
}

/* Modes that show filled lists (not the empty default of a headless sim). */
static int data_loaded(void) {
    const char * m = getenv("SIM_DATA");
    return m && (!strcmp(m, "full") || !strcmp(m, "long") || !strcmp(m, "extreme"));
}
extern void screen_wifi_sim_aps(int long_names);
extern void screen_wifi_sim_link(const char * ssid, int quality, const char * ip, int internet);
static void prep_wifi(void) {
    if (data_loaded()) screen_wifi_sim_aps(!strcmp(getenv("SIM_DATA"), "long"));
    const char * m = getenv("SIM_WIFI");        /* off = not connected, nonet = connected without internet, weak = a weak signal */
    if (m && !strcmp(m, "off"))        screen_wifi_sim_link("", -1, "", -1);
    else if (m && !strcmp(m, "nonet")) screen_wifi_sim_link("Thuisnetwerk", 74, "192.168.1.24", 0);
    else if (m && !strcmp(m, "weak"))  screen_wifi_sim_link("Thuisnetwerk", 18, "192.168.1.24", 1);
    else                               screen_wifi_sim_link("Thuisnetwerk", 82, "192.168.1.24", 1);
}

static void prep_wifi_link(void) { if (getenv("SIM_WIFI")) prep_wifi(); }   /* the WiFi tile of the grid shows the link */

static void apply_data_mode(void) {
    const char * m0 = getenv("SIM_DATA");
    if (data_loaded()) {
        /* Itho settings table (Ventilatie - Instellingen): normally fetched over HTTP. */
        static const char * VL[] = { "Ventilation level low (%)", "Ventilation level medium (%)",
            "Ventilation level high (%)", "Timer duration 1 (min)", "Timer duration 2 (min)",
            "Timer duration 3 (min)", "CO2 setpoint (ppm)", "Filter interval (days)" };
        for (int i = 0; i < VENT_SETTING_COUNT; i++) {
            vent_setting_t * s = &vent_settings[i];
            s->idx = i; s->loaded = 1; s->minimum = 0; s->maximum = 255;
            s->current = !strcmp(m0, "extreme") ? 65535 : 20 + (i * 7) % 80;
            if (!strcmp(m0, "long"))
                snprintf(s->label, sizeof s->label, "Ventilation level when the CO2 sensor reports a high value in the night (%%) %d", i);
            else
                snprintf(s->label, sizeof s->label, "%s", VL[i % 8]);
        }
        extern void ep_sim_seed(int extreme);
        settings.dyn_elec = 1; settings.dyn_gas = 1;
        ep_sim_seed(!strcmp(m0, "extreme"));

        /* Domoticz device list: two switches, two dimmers, two blinds, so the Domoticz screen shows
         * every row type. name[] is 40 bytes, so a long name fills it. Only the state is set,
         * settings.enable_domoticz stays as it is (it decides the lights backend elsewhere). */
        static const struct { const char * name; int kind, on, level; } DZ[] = {
            { "Tuinverlichting", DZ_SWITCH, 1, -1 }, { "Koffiezetapparaat", DZ_SWITCH, 0, -1 },
            { "Woonkamer plafondlamp", DZ_DIMMER, 1, 70 }, { "Slaapkamer nachtlamp", DZ_DIMMER, 0, 0 },
            { "Rolluik woonkamer", DZ_BLIND, 1, 100 }, { "Zonwering achterkant", DZ_BLIND, 0, 0 } };
        domoticz_state.count = (int)(sizeof DZ / sizeof DZ[0]);
        for (int i = 0; i < domoticz_state.count; i++) {
            domoticz_dev_t * d = &domoticz_state.dev[i];
            d->idx = 100 + i; d->kind = DZ[i].kind; d->on = DZ[i].on; d->level = DZ[i].level; d->hidden = 0;
            if (!strcmp(m0, "long")) fill_long(d->name, sizeof d->name, "Woonkamer plafondlamp boven de eettafel links", i + 1);
            else snprintf(d->name, sizeof d->name, "%s", DZ[i].name);
        }
        domoticz_state.connected = 1;
    }
    const char * m = getenv("SIM_DATA");
    if (!m || !strcmp(m, "normal") || !strcmp(m, "full")) return;
    static const char LONG[] = "Woonkamer plafondlamp boven de eettafel links";
    if (!strcmp(m, "empty")) {
        toon_state.eco2 = 0; toon_state.tvoc = 0;
        hue_state.count = 0; hue_state.group_count = 0;
        ha_device_count = 0;
        domoticz_state.count = 0;
        calendar_state.count = 0;
        waste_state.connected = 0; waste_state.event_count = 0;
        for (int i = 0; i < WASTE_TYPES; i++) waste_state.items[i].date[0] = 0;
    } else if (!strcmp(m, "long")) {
        for (int i = 0; i < hue_state.count; i++)
            fill_long(hue_state.lights[i].name, sizeof hue_state.lights[i].name, LONG, i + 1);
        for (int i = 0; i < hue_state.group_count; i++)
            fill_long(hue_state.groups[i].name, sizeof hue_state.groups[i].name, LONG, i + 1);
        for (int i = 0; i < ha_device_count; i++) {
            fill_long(ha_devices[i].name, sizeof ha_devices[i].name, LONG, i + 1);
            snprintf(ha_devices[i].area, sizeof ha_devices[i].area, "Begane grond, achterkamer");
        }
        for (int i = 0; i < calendar_state.count && i < CAL_MAX; i++)
            snprintf(calendar_state.ev[i].summary, sizeof calendar_state.ev[i].summary,
                     "%s, vergadering met het hele team", LONG);
    } else if (!strcmp(m, "extreme")) {
        toon_state.indoor_temp = 30.5f;
        toon_state.setpoint = 30.0f;
        toon_state.water_pressure = 0.3f;
        hw_state.power_w = 99999.0f;
        ha_state.solar_w = 12345.0f;
    } else {
        fprintf(stderr, "[sim] SIM_DATA=%s unknown (normal, empty, long, extreme)\n", m);
    }
}

    /* SIM_RAIN=<scenario>: Buienradar rain for the Neerslag block and the rain views (3 h at 5 min,
     * 24 h per hour). Scenarios: later (light, from +65 min), soon (from +15 min, middel),
     * heavy3h (all 3 h, zwaar), extreme (26 mm/u), dry (nothing for 24 h), dry_tonight (shower in
     * 3.5 h), dry_tomorrow (shower in 18.5 h), blobs (three showers after the first 3 h);
     * "1" = later. */
static void sim_rain_set(const char * sc) {
    extern void buienradar_rain_sim_set(const buienradar_rain_snapshot_t * in);
    static buienradar_rain_snapshot_t r;
    if (!strcmp(sc, "1")) sc = "later";
    float day[288];
    for (int i = 0; i < 288; i++) {
        float m = i * 5.0f, v = 0;
#define BLOB(c, w, a) v += (a) * expf(-((m - (c)) / (w)) * ((m - (c)) / (w)))
        if (!strcmp(sc, "later"))        { BLOB(65, 13, 0.9f); BLOB(115, 15, 0.3f); }
        else if (!strcmp(sc, "soon"))    { BLOB(15, 15, 6.5f); BLOB(110, 20, 2.0f); }
        else if (!strcmp(sc, "heavy3h")) { BLOB(40, 25, 5.0f); BLOB(130, 30, 12.0f); if (m < 180 && v < 0.5f) v = 0.5f; }
        else if (!strcmp(sc, "extreme")) { BLOB(50, 17, 26.0f); BLOB(120, 25, 6.0f); }
        else if (!strcmp(sc, "dry_tonight"))  { BLOB(225, 25, 1.4f); }
        else if (!strcmp(sc, "dry_tomorrow")) { BLOB(1125, 30, 0.8f); }
        else if (!strcmp(sc, "blobs"))   { BLOB(260, 20, 0.6f); BLOB(520, 40, 2.0f); BLOB(1140, 30, 5.0f); }
        /* more cases for the rain-test mode (overlap checks) */
        else if (!strcmp(sc, "allday"))    { if (m < 180) v = 0.6f + 0.4f * sinf(m / 20.0f); }
        else if (!strcmp(sc, "nowstop"))   { BLOB(0, 8, 3.0f); }
        else if (!strcmp(sc, "drizzle"))   { BLOB(60, 20, 0.2f); }
        else if (!strcmp(sc, "edge"))      { BLOB(172, 6, 1.5f); }
        else if (!strcmp(sc, "two_close")) { BLOB(190, 8, 1.0f); BLOB(235, 8, 2.0f); BLOB(280, 8, 4.0f); }
        else if (!strcmp(sc, "midnight"))  { BLOB(240, 10, 1.5f); }
        else if (!strcmp(sc, "showers"))   { for (int k = 2; k < 12; k++) BLOB(k * 120 + 30, 15, 1.0f + (k % 3)); }
        else if (!strcmp(sc, "huge"))      { BLOB(60, 20, 40.0f); BLOB(130, 20, 9.0f); }
#undef BLOB
        day[i] = v < 0.06f ? 0 : v;
    }
    memset(&r, 0, sizeof r);
    time_t nt = time(NULL);
    struct tm tmn; localtime_r(&nt, &tmn);
    int now_min = tmn.tm_hour * 60 + tmn.tm_min;
    int t3 = (now_min / 5) * 5, t24 = (now_min / 60) * 60;
    r.count_3h = 36;
    for (int i = 0; i < r.count_3h; i++) {
        r.points_3h[i].mm = day[i];
        r.points_3h[i].value = (int)(day[i] * 10 > 100 ? 100 : day[i] * 10);
        int tm = (t3 + i * 5) % 1440;
        snprintf(r.points_3h[i].time_str, sizeof r.points_3h[i].time_str, "%02d:%02d", tm / 60, tm % 60);
        if (day[i] > r.max_mm_3h) r.max_mm_3h = day[i];
    }
    r.count_24h = 24;
    for (int i = 0; i < r.count_24h; i++) {
        float sum = 0;
        for (int k = 0; k < 12; k++) {
            int slot = (i * 60 + k * 5 - (now_min - t24)) / 5;      /* the first hour started before now */
            if (slot >= 0 && slot < 288) sum += day[slot];
        }
        r.points_24h[i].mm = sum / 12;
        r.points_24h[i].value = (int)(r.points_24h[i].mm * 10 > 100 ? 100 : r.points_24h[i].mm * 10);
        int tm = (t24 + i * 60) % 1440;
        snprintf(r.points_24h[i].time_str, sizeof r.points_24h[i].time_str, "%02d:%02d", tm / 60, tm % 60);
        if (r.points_24h[i].mm > r.max_mm_24h) r.max_mm_24h = r.points_24h[i].mm;
    }
    r.has_rain_3h = r.max_mm_3h > 0.05f;
    r.has_rain_24h = r.max_mm_24h > 0.05f;
    snprintf(r.summary_3h, sizeof r.summary_3h, "%s", getenv("SIM_RAIN_TEXT") ? getenv("SIM_RAIN_TEXT") : "");
    r.is_valid = 1;
    r.last_updated = time(NULL);
    buienradar_rain_sim_set(&r);
}

static void mock_state(void) {
    /* SIM_MA=own (with SIM_RETOON=1 or TOONUI_ZWAVE_OWN=1): the meter
     * adapter from FreeToon's own Z-Wave driver, i.e. its API on
     * 127.0.0.1:10082 (a stand-in serving /nodes and /meters); the first
     * poll is awaited so the screen shows it */
    if (getenv("SIM_MA") && !strcmp(getenv("SIM_MA"), "own")) {
        extern int meteradapter_own_start(void);
        if (meteradapter_own_start() > 0) usleep(1500000);
    } else if (getenv("SIM_MA")) sim_ma_mock();
    /* SIM_READINGS="<normal Wh>,<low Wh>,<gas l>": the meter adapter's own
     * registers (happ_pwrusage datasets), as in the "Meterstanden" pop-up */
    if (getenv("SIM_READINGS")) {
        double a = -1, b = -1, c = -1;
        sscanf(getenv("SIM_READINGS"), "%lf,%lf,%lf", &a, &b, &c);
        meter_state.reading_elec_normal_wh = a;
        meter_state.reading_elec_low_wh    = b;
        meter_state.reading_gas_l          = c;
    }
    /* Hue: a few lamps so the Hue screen has rows to render. */
    {
        static const struct { const char * id, * name; int on, pct, dim; } H[] = {
            { "1", "Woonkamer plafond", 1, 70, 1 },
            { "2", "Leeslamp",          0, 40, 1 },
            { "3", "Tuinverlichting",   1, 100, 0 },
        };
        hue_state.connected = 1;
        hue_state.count = (int)(sizeof H / sizeof H[0]);
        for (int i = 0; i < hue_state.count; i++) {
            hue_light_t * L = &hue_state.lights[i];
            snprintf(L->id, sizeof L->id, "%s", H[i].id);
            snprintf(L->name, sizeof L->name, "%s", H[i].name);
            L->on = H[i].on; L->bri_pct = H[i].pct; L->bri = H[i].pct * 254 / 100;
            L->reachable = 1; L->is_dimmable = H[i].dim;
        }
        settings.hue_enabled = 1;
        /* A room and a zone ("everything except the reading lamp"). */
        static const struct { const char * id, * name; int zone, n, any, all, pct; const char * ids; } G[] = {
            { "1", "Woonkamer",                  0, 2, 1, 0, 70, ",1,2," },
            { "7", "Woonkamer zonder leeslamp",  1, 1, 1, 1, 70, ",1," },
        };
        hue_state.group_count = (int)(sizeof G / sizeof G[0]);
        for (int i = 0; i < hue_state.group_count; i++) {
            hue_group_t * g = &hue_state.groups[i];
            snprintf(g->id, sizeof g->id, "%s", G[i].id);
            snprintf(g->name, sizeof g->name, "%s", G[i].name);
            g->is_zone = G[i].zone; g->n_lights = G[i].n;
            g->any_on = G[i].any; g->all_on = G[i].all; g->bri_pct = G[i].pct;
            snprintf(g->light_ids, sizeof g->light_ids, "%s", G[i].ids);
        }
        if (!settings.hue_tile_group[0]) snprintf(settings.hue_tile_group, sizeof settings.hue_tile_group, "7");
    }
    toon_state.connected     = 1;
    toon_state.msg_count     = 1;
    flame_anim_enabled   = !(getenv("SIM_ANIM") && !strcmp(getenv("SIM_ANIM"), "0"));   /* SIM_ANIM=0: still flame (sheets) */
    toon_state.boiler_type   = getenv("SIM_OT") ? 0 : 1;   /* 1 = on/off; SIM_OT=1: OpenTherm (0) */
    toon_state.water_pressure= 1.8f;/* 1.8 bar */
    if (getenv("SIM_PRESSURE")) {          /* "1.4,1.1": now, and at rest over the last day */
        extern void airhist_sim_pressure(float rest);
        float n = 1.4f, r = 1.1f;
        sscanf(getenv("SIM_PRESSURE"), "%f,%f", &n, &r);
        toon_state.water_pressure = n;
        airhist_sim_pressure(r);
    }
    toon_state.indoor_temp   = getenv("SIM_IN_TEMP") ? (float)atof(getenv("SIM_IN_TEMP")) : 20.0f;   /* SIM_IN_TEMP=7.0: room temperature */
    toon_state.setpoint      = getenv("SIM_OT") ? 21.0f : 19.5f;   /* SIM_OT: heat demand */
    if (getenv("SIM_SP")) toon_state.setpoint = (float)atof(getenv("SIM_SP"));   /* e.g. 6 or 30: the ends of the dial */
    toon_state.ch_setpoint   = 55.0f;
    toon_state.humidity      = 53.0f;
    toon_state.eco2          = 650;   /* ppm — Binnenklimaat tile */
    toon_state.tvoc          = 120;   /* ppb */
    if (getenv("SIM_CAL") || getenv("SIM_DEMO")) {          /* agenda mock: Klok Studio calendar face */
        time_t now = time(NULL);
        static const char * what[] = { "Tandarts", "Voetbaltraining Daan", "Verjaardag oma",
                                       "Afval: GFT aan de straat", "Etentje bij Sanne" };
        static const char * when[] = { "14:00", "18:30", "", "07:00", "19:00" };
        static const int day[] = { 0, 0, 1, 2, 4 };
        static const unsigned char feed[] = { 1, 2, 1, 3, 2 };   /* which calendar (colours) */
        for (int i = 0; i < 5; i++) {
            calendar_state.ev[i].feed = feed[i];
            time_t t = now + day[i] * 86400;
            struct tm tm; localtime_r(&t, &tm);
            strftime(calendar_state.ev[i].date, sizeof calendar_state.ev[i].date, "%Y-%m-%d", &tm);
            snprintf(calendar_state.ev[i].time, sizeof calendar_state.ev[i].time, "%s", when[i]);
            snprintf(calendar_state.ev[i].summary, sizeof calendar_state.ev[i].summary, "%s", what[i]);
        }
        calendar_state.count = 5;
        calendar_state.connected = 1;
        if (getenv("SIM_CAL_MANY")) {     /* 40 events over two weeks: agenda pages */
            static const char * t[] = { "", "08:30", "12:00", "17:15", "19:30" };
            for (int i = 0; i < 40; i++) {
                calendar_event_t * e = &calendar_state.ev[i];
                time_t tt = now + (i / 3) * 86400;
                struct tm tm; localtime_r(&tt, &tm);
                strftime(e->date, sizeof e->date, "%Y-%m-%d", &tm);
                snprintf(e->time, sizeof e->time, "%s", t[i % 5]);
                if (t[i % 5][0])                       /* start + 1 h: the "start - end" form */
                    snprintf(e->end_time, sizeof e->end_time, "%02u:%.2s", (unsigned)(atoi(t[i % 5]) + 1) % 24u, t[i % 5] + 3);
                snprintf(e->summary, sizeof e->summary, "Afspraak %d met een wat langere omschrijving", i + 1);
                e->feed = (unsigned char)(1 + i % 3);
            }
            calendar_state.count = 40;
            /* sorted as calendar.c does it (date, then time; all-day first in its day) */
            for (int i = 1; i < 40; i++)
                for (int j = i; j > 0; j--) {
                    calendar_event_t * a = &calendar_state.ev[j - 1], * b = &calendar_state.ev[j];
                    int d = strcmp(a->date, b->date);
                    if (d < 0 || (d == 0 && strcmp(a->time[0] ? a->time : "00:00", b->time[0] ? b->time : "00:00") <= 0)) break;
                    calendar_event_t tmp = *a; *a = *b; *b = tmp;
                }
        }
    }
    toon_state.boiler_in_temp  = 35.0f;
    toon_state.boiler_out_temp = 42.0f;
    toon_state.modulation_level = 0.0f;
    toon_state.burner_on     = 0;
    toon_state.dhw_on        = 0;
    if (getenv("SIM_OT")) { toon_state.burner_on = 1; toon_state.modulation_level = 45.0f; }   /* OT boiler firing */
    if (getenv("SIM_MOD")) toon_state.modulation_level = (float)atof(getenv("SIM_MOD"));   /* e.g. SIM_OT=1 SIM_MOD=0 */
    if (getenv("SIM_NO_TEMP")) toon_state.indoor_temp = 0;   /* no room temperature yet ("--.-°C") */
    if (getenv("SIM_DHW")) toon_state.dhw_on = 1;   /* hot water being drawn (faucet + red drop on dim) */
    if (getenv("SIM_BURNER")) toon_state.burner_on = atoi(getenv("SIM_BURNER"));   /* e.g. SIM_OT=1 SIM_BURNER=0 SIM_DHW=1: hot water with a modulation level */
    if (getenv("SIM_OFFLINE")) toon_state.connected = 0;   /* the boiler does not answer */
    /* SIM_ZWAVE="uuid:name:node,uuid:name:node": this Toon's Z-Wave switches
     * (on), as hdrv_zwave lists them; SIM_ZWAVE_MASTER: the master's, as its
     * state frames bring them (shown in client mode). A rename lives in
     * toonui_zwave_names.cfg. */
    for (int which = 0; which < 2; which++) {
        const char * spec = getenv(which ? "SIM_ZWAVE_MASTER" : "SIM_ZWAVE");
        if (!spec) continue;
        zwave_dev_t zd[ZWAVE_DEV_MAX];
        int nz = 0;
        char buf[512];
        snprintf(buf, sizeof buf, "%s", spec);
        for (char * sv = NULL, * tok = strtok_r(buf, ",", &sv); tok && nz < ZWAVE_DEV_MAX; tok = strtok_r(NULL, ",", &sv)) {
            char * c1 = strchr(tok, ':'); if (!c1) continue; *c1++ = 0;
            char * c2 = strchr(c1, ':');  if (c2) *c2++ = 0;
            char * c3 = c2 ? strchr(c2, ':') : NULL;  if (c3) *c3++ = 0;     /* optional 4th field: the driver's type */
            memset(&zd[nz], 0, sizeof zd[nz]);
            snprintf(zd[nz].uuid, sizeof zd[nz].uuid, "%s", tok);
            snprintf(zd[nz].name, sizeof zd[nz].name, "%s", c1);
            snprintf(zd[nz].type, sizeof zd[nz].type, "%s", c3 && c3[0] ? c3 : "NAS_WR01Z");
            zd[nz].node_id = c2 ? atoi(c2) : nz + 2;
            zd[nz].is_switch = zwave_is_switch_device(zd[nz].type, zd[nz].name, "", zd[nz].node_id) && zd[nz].node_id != 1;
            zd[nz].state = 1;
            nz++;
        }
        if (which) zwave_set_devices_from_remote(nz, zd);
        else       zwave_sim_set_local(nz, zd);
    }
    toon_state.program_state = 1;   /* scheme mode = PROG_BASE (weekly schedule) */
    toon_state.active_state  = 1;   /* live comfort preset = Home */
    /* Sim-only: SIM_MANUAL=1 emulates manual hold — happ reports programState=0
     * (PROG_MANUAL) yet activeState still names the value-matching preset, so we
     * can verify no preset/program highlight leaks through in manual mode. */
    if (getenv("SIM_MANUAL")) { toon_state.program_state = 0; toon_state.active_state = 0; }
    /* SIM_OTGW_HOST=127.0.0.1:8099: an OTGW to talk to (scripts/fake_otgw.py): the Ketel page button, "Alle velden", the telemetry poller */
    if (getenv("SIM_OTGW_HOST")) snprintf(settings.otgw_host, sizeof settings.otgw_host, "%s", getenv("SIM_OTGW_HOST"));
    /* SIM_OTGW_DATA=normaal|meldingen|zonder_tellers|veel|geen_overig|oud|offline|geen_otmonitor|wachten: made-up OTGW values
     * without a server (otgw_api.c); `echo <scenario> > /tmp/sim_otgw_data` changes it in a running simulator (VNC). */
    if ((getenv("SIM_OTGW_DATA") || access("/tmp/sim_otgw_data", F_OK) == 0) && !settings.otgw_host[0]) snprintf(settings.otgw_host, sizeof settings.otgw_host, "sim.otgw");
    /* SIM_ZW_DATA=1 or a file /tmp/sim_zonwater: mock solar and water meters (settings_zonwater.c, homewizard.c sim_mock()) */
    { extern void settings_zonwater_sim_setup(void); settings_zonwater_sim_setup(); }
    if (getenv("SIM_BOOST")) { settings.boost_until = (int)(time(NULL) + 2400); settings.boost_target_centi = (int)(toon_state.setpoint * 100 + 0.5f) + 100; toon_state.setpoint += 1.0f; }   /* a boost running: 40 minutes left */
    if (getenv("SIM_HOLIDAY")) { settings.holiday_until = (int)(time(NULL) + (long)atoi(getenv("SIM_HOLIDAY")) * 86400); toon_state.active_state = 3; toon_state.program_state = 8; }   /* a holiday running: back in that many days */
    /* SIM_SCHED_COMFORT=1: every day Sleep until 07:00, Comfort until 23:00, Sleep: the longest "next switch" text of the week card */
    if (getenv("SIM_SCHED_COMFORT")) {
        schedule_entry_t e[21]; int n = 0;
        for (int d = 0; d < 7; d++) {
            int dn = (d + 1) % 7;
            e[n++] = (schedule_entry_t){ 2, 0, 0, d, 0, 7, d };
            e[n++] = (schedule_entry_t){ 0, 0, 7, d, 0, 23, d };
            e[n++] = (schedule_entry_t){ 2, 0, 23, d, 0, 0, dn };
        }
        schedule_set_all(e, n);
    }
    /* SIM_DAYAS=t5 / m6 / b3: "vandaag als zaterdag" / "morgen als zondag" / both days as Thursday (day 0 = Monday) */
    if (getenv("SIM_DAYAS") && strlen(getenv("SIM_DAYAS")) >= 2) {
        const char * v = getenv("SIM_DAYAS"); int tom = v[0] == 'm', day = atoi(v + 1);
        settings.dayas_from  = (int)(tom ? thermo_day_start(1) : time(NULL));
        settings.dayas_until = (int)thermo_day_start(tom || v[0] == 'b' ? 2 : 1);
        settings.dayas_day   = day;
    }
    /* Render an EXACT live device state (verify against real happ data):
     * SIM_PS=<programState> SIM_AS=<activeState>. */
    if (getenv("SIM_PS")) toon_state.program_state = atoi(getenv("SIM_PS"));
    if (getenv("SIM_AS")) toon_state.active_state  = atoi(getenv("SIM_AS"));
    /* SIM_PREHEAT=1: pre-heating enabled; =2: also active (burnerInfo 3,
     * heading for 20.5 °C in the block starting in 95 min). */
    if (getenv("SIM_PREHEAT")) {
        int ph = atoi(getenv("SIM_PREHEAT"));
        toon_state.preheating_enabled = ph >= 1;
        toon_state.max_preheat_time   = ph >= 1 ? 360 : 0;
        if (ph >= 2) {
            toon_state.preheating_active = 1;
            toon_state.burner_on         = 1;
            toon_state.next_setpoint     = 20.5f;
            toon_state.next_time         = (int)time(NULL) + 95 * 60;
        }
    }

    weather_state.connected   = 1;
    weather_state.current_temp = 22.6f;
    weather_state.feel_temp    = 22.0f;
    if (getenv("SIM_OUT_TEMP")) weather_state.current_temp = weather_state.feel_temp = (float)atof(getenv("SIM_OUT_TEMP"));
    if (getenv("SIM_FEEL_TEMP")) weather_state.feel_temp = (float)atof(getenv("SIM_FEEL_TEMP"));
    if (getenv("SIM_RAIN")) sim_rain_set(getenv("SIM_RAIN"));
    strcpy(weather_state.current_desc, "Zonnig");
    strcpy(weather_state.current_icon, "a");
    if (getenv("SIM_WX_ICON")) snprintf(weather_state.current_icon, sizeof weather_state.current_icon, "%s", getenv("SIM_WX_ICON"));   /* e.g. "aa" = clear night (moon) */
    /* SIM_WATER_LPM=<l/min>: a HomeWizard watermeter that is pouring (dim water indicator).
     * It counts as switched on (energy.h water_source asks water_enabled()). */
    if (getenv("SIM_WATER_LPM")) { hw_state.connected_water = 1; hw_state.water_lpm = (float)atof(getenv("SIM_WATER_LPM")); }
    if (getenv("SIM_WATER_M3"))  { hw_state.connected_water = 1; hw_state.water_total_m3 = (float)atof(getenv("SIM_WATER_M3")); }
    if (getenv("SIM_WATER_LPM") || getenv("SIM_WATER_M3")) { settings.enable_p1_water = 1; settings.water_src = 1; }   /* water_choice(): a HomeWizard meter */
    /* SIM_WATER_SESSION_L=<litres>: litres of the current / last tap session (Water tile subtitle) */
    if (getenv("SIM_WATER_SESSION_L")) hw_state.water_session_l = (float)atof(getenv("SIM_WATER_SESSION_L"));
    /* SIM_WATER_ENECO="<L/h>,<litres today>[,<meter litres>]": Eneco's own
     * water reader, as happ_pwrusage's waterUsage dataset, through the real
     * BoxTalk dispatcher (boxtalk.c) */
    /* SIM_DAYUSE="<electricity kWh>,<gas m3>": used today according to the meter adapter */
    if (getenv("SIM_DAYUSE")) {
        sscanf(getenv("SIM_DAYUSE"), "%f,%f", &meter_state.elec_today_kwh, &meter_state.gas_today_m3);
        settings.energy_source = 0;
        hw_state.connected_p1 = 0;
    }
    if (getenv("SIM_WATER_ENECO")) {
        double lph = 0, day = 0, rd = -1;
        sscanf(getenv("SIM_WATER_ENECO"), "%lf,%lf,%lf", &lph, &day, &rd);
        char xml[512], rds[64] = "";
        if (rd > 0) snprintf(rds, sizeof rds, "<meterReading>%.0f</meterReading>", rd);
        snprintf(xml, sizeof xml,
            "<action class=\"invoke\" uuid=\"sim:happ_pwrusage\"><u:UpdateDataSet><waterUsage>"
            "<installed>1</installed><value>%.0f</value><avgValue>NaN</avgValue>"
            "<dayUsage>%.0f</dayUsage><avgDayValue>120</avgDayValue>%s</waterUsage></u:UpdateDataSet></action>",
            lph, day, rds);
        extern void boxtalk_sim_feed(const char * xml);
        boxtalk_sim_feed(xml);
    }
    /* the report on the forecast screen (a typical Buienradar length: about 5 lines on a Toon 1) */
    snprintf(weather_state.weatherreport_title, sizeof weather_state.weatherreport_title, "%s",
             getenv("SIM_WX_TITLE") ? getenv("SIM_WX_TITLE") : "Zonnig en warm, later wat wolken");
    snprintf(weather_state.weatherreport_text, sizeof weather_state.weatherreport_text, "%s",
        "Vandaag is het overwegend zonnig en warm met in de middag tijdelijk wat meer wolkenvelden. "
        "De wind is zwak tot matig en komt uit het zuidoosten. Vanavond en vannacht blijft het droog "
        "met af en toe hoge bewolking. Morgen begint de dag zonnig, in de loop van de middag trekt van "
        "het westen uit een bui binnen. De temperatuur loopt op tot 26 graden, aan zee blijft het koeler. "
        "Op woensdag is het wisselend bewolkt met een kans op een enkele bui en een maximum rond 21 graden.");
    static const char * hlbl[] = { "Nu", "16:00", "19:00", "22:00", "01:00", "04:00" };
    static const char * hic[]  = { "a",  "a",     "a",     "aa",    "aa",    "aa"   };
    static const float  htmp[] = { 22.6f,26,24,19,16,15 };
    weather_state.hour_count = WEATHER_FORECAST_HOURS;
    char hicbuf[64] = ""; const char * hicv[6] = { 0 };
    if (getenv("SIM_WX_HOURS")) {                 /* e.g. "b,bb,f,q,aa,c": the hourly icon codes */
        snprintf(hicbuf, sizeof hicbuf, "%s", getenv("SIM_WX_HOURS"));
        int k = 0; for (char * t = strtok(hicbuf, ","); t && k < 6; t = strtok(NULL, ",")) hicv[k++] = t;
    }
    for (int i = 0; i < WEATHER_FORECAST_HOURS; i++) {
        snprintf(weather_state.hours[i].label, 8, "%s", hlbl[i]);
        snprintf(weather_state.hours[i].icon, 8, "%s", hicv[i] ? hicv[i] : hic[i]);
        weather_state.hours[i].temperature = htmp[i];
        weather_state.hours[i].wind_bft = 2;
        snprintf(weather_state.hours[i].wind_dir, 6, "ZO");
    }
    static const char * dday[] = { "vr 22-5","za 23-5","zo 24-5","ma 25-5","di 26-5" };
    static const char * dic[]  = { "a","b","f","q","a" };
    weather_state.day_count = WEATHER_FORECAST_DAYS;
    for (int i = 0; i < WEATHER_FORECAST_DAYS; i++) {
        snprintf(weather_state.days[i].day, 16, "%s", dday[i]);
        snprintf(weather_state.days[i].icon, 8, "%s", dic[i]);
        weather_state.days[i].min_temp = 12 + i;
        weather_state.days[i].max_temp = 22 + i;
        if (getenv("SIM_FC_WINTER")) {          /* the #76 photo: 2/-1, 1/-3, 0/-5, 2/-3, 5/-1 */
            static const int mx[5] = { 2, 1, 0, 2, 5 }, mn[5] = { -1, -3, -5, -3, -1 };
            weather_state.days[i].max_temp = mx[i % 5];
            weather_state.days[i].min_temp = mn[i % 5];
        }
        weather_state.days[i].wind_bft = 3;
        snprintf(weather_state.days[i].wind_dir, 6, "ZW");
    }

    /* SIM_WX_CASE=<0..9>: one of ten mock weather situations (temperatures from -18 to 35,
     * every kind of icon, short and long wind directions) to look for clipping. */
    if (getenv("SIM_WX_CASE")) {
        static const struct {
            float cur, feel; const char * ci, * desc; int bft; const char * dir;
            const char * hi[6]; float ht[6]; const char * di[5]; float mx[5], mn[5];
        } C[10] = {
            /* 0 */ { 20.0f, 19.0f, "a",  "Zonnig",        2, "ZO",  {"a","a","b","bb","aa","aa"}, {20,22,21,17,14,12},   {"a","b","c","f","a"}, {20,21,19,17,22},  {10,11,9,8,12} },
            /* 1 */ { -18.4f,-27.0f,"i",  "Sneeuw",        8, "NNO", {"i","i","w","t","v","i"},    {-18,-17,-15,-18,-19,-20},{"i","w","c","i","a"},{-15,-14,-12,-16,-10},{-22,-21,-20,-24,-19} },
            /* 2 */ { -5.0f, -9.0f, "c",  "Bewolkt",       3, "ZW",  {"c","c","d","d","n","c"},    {-5,-4,-6,-7,-8,-8},      {"d","c","j","a","i"},{-3,-2,0,1,-1},  {-8,-9,-7,-5,-6} },
            /* 3 */ { 0.0f,  -4.0f, "f",  "Lichte regen",  4, "W",   {"f","k","m","i","w","t"},    {1,0,0,-1,-1,-2},         {"f","i","w","c","a"},{1,0,1,2,3},     {-2,-3,-1,-2,-4} },
            /* 4 */ { 9.6f,   7.0f, "h",  "Regen",         7, "ZZW", {"h","l","q","g","s","q"},    {10,10,9,9,8,8},          {"h","q","l","g","c"},{10,11,9,8,9},   {6,7,5,4,5} },
            /* 5 */ { 35.4f, 38.0f, "a",  "Zonnig en heet",1, "Z",   {"a","a","a","b","bb","aa"},  {35,36,34,30,27,25},       {"a","a","b","a","g"},{35,36,34,33,31}, {22,23,21,20,19} },
            /* 6 */ { 8.2f,   6.0f, "aa", "Helder",        2, "O",   {"aa","aa","bb","bb","cc","aa"},{8,7,6,6,5,5},          {"a","b","c","aa","a"},{9,10,8,7,9},    {3,4,2,1,3} },
            /* 7 */ { 3.5f,   1.0f, "d",  "Mist",          1, "NW",  {"d","d","n","n","dd","d"},   {4,3,3,2,2,3},            {"d","n","d","c","a"},{5,4,5,6,7},     {1,0,1,2,2} },
            /* 8 */ { 27.3f, 29.0f, "g",  "Onweer",        6, "WZW", {"g","s","g","b","c","g"},    {27,26,25,24,23,22},      {"g","s","h","c","a"},{27,25,24,23,26},{18,17,16,15,17} },
            /* 9 */ { -9.9f,-15.0f, "j",  "Half bewolkt",  5, "ONO", {"j","o","r","j","aa","bb"},  {-10,-11,-12,-13,-14,-15},{"j","o","r","j","i"},{-9,-10,-11,-12,-8},{-14,-15,-16,-17,-13} },
        };
        int k = atoi(getenv("SIM_WX_CASE")); if (k < 0 || k > 9) k = 0;
        weather_state.current_temp = weather_state.feel_temp = C[k].cur;
        weather_state.feel_temp = C[k].feel;
        snprintf(weather_state.current_icon, sizeof weather_state.current_icon, "%s", C[k].ci);
        snprintf(weather_state.current_desc, sizeof weather_state.current_desc, "%s", C[k].desc);
        for (int i = 0; i < WEATHER_FORECAST_HOURS && i < 6; i++) {
            snprintf(weather_state.hours[i].icon, 8, "%s", C[k].hi[i]);
            weather_state.hours[i].temperature = C[k].ht[i];
            weather_state.hours[i].feel_temp = C[k].ht[i] - 3;
            weather_state.hours[i].wind_bft = C[k].bft;
            snprintf(weather_state.hours[i].wind_dir, 6, "%s", C[k].dir);
        }
        for (int i = 0; i < WEATHER_FORECAST_DAYS; i++) {
            snprintf(weather_state.days[i].icon, 8, "%s", C[k].di[i]);
            weather_state.days[i].max_temp = C[k].mx[i];
            weather_state.days[i].min_temp = C[k].mn[i];
            weather_state.days[i].wind_bft = C[k].bft;
            snprintf(weather_state.days[i].wind_dir, 6, "%s", C[k].dir);
        }
    }
    /* SIM_WX14=1: a synthetic 14-day forecast (winter-like) for the
     * "14 dagen" chart; day 0 also has hours so a tap opens the hour view. */
    if (getenv("SIM_WX14")) {
        static const char * ic[14] = { "j","a","b","m","c","c","c","j","r","r","c","r","c","c" };
        static const float mx[14] = { 1.1f,0.4f,2.0f,4.2f,6.1f,5.6f,5.6f,5.8f,5.0f,4.9f,4.9f,4.7f,4.1f,4.3f };
        static const float mn[14] = { -1.3f,-2.2f,-1.8f,1.3f,3.6f,2.7f,2.0f,3.0f,2.5f,2.4f,2.8f,1.9f,1.7f,1.7f };
        static const int   rn[14] = { 0,0,0,75,10,0,2,2,0,1,2,2,30,60 };
        static const char * wd[7] = { "ma","di","wo","do","vr","za","zo" };
        weather_ext_count = 14;
        for (int i = 0; i < 14; i++) {
            weather_ext_day_t * E = &weather_ext[i];
            memset(E, 0, sizeof *E);
            snprintf(E->day, sizeof E->day, "%s %d-%d", wd[(3 + i) % 7], 26 + i > 30 ? i - 4 : 26 + i, 26 + i > 30 ? 12 : 11);
            snprintf(E->date_iso, sizeof E->date_iso, "2026-%02d-%02d", 26 + i > 30 ? 12 : 11, 26 + i > 30 ? i - 4 : 26 + i);
            snprintf(E->icon, sizeof E->icon, "%s", ic[i]);
            snprintf(E->desc, sizeof E->desc, "%s", i == 3 ? "Lichte regen" : "Half bewolkt");
            /* SIM_WX14 + SIM_WX_CASE: shift the 14 days to the temperature of the case and vary the icons */
            float off = getenv("SIM_WX_CASE") ? weather_state.current_temp - 1.0f : 0.0f;
            if (getenv("SIM_WX_CASE")) { static const char * cy[8] = { "a","b","c","f","h","g","i","d" }; snprintf(E->icon, sizeof E->icon, "%s", cy[i % 8]); }
            E->max_temp = mx[i] + off; E->min_temp = mn[i] + off; E->rain_chance = rn[i];
            E->rain_mm = rn[i] / 25.0f;
            /* SIM_WX14_MM=1: rain like the Buienradar page (0, 0,4, 3,1, 4,9 ...); =2: also 12 and 27 mm; =3: 0,1 / 1,9 / 12,8 mm (scale check) */
            if (getenv("SIM_WX14_MM")) {
                static const float mmv[14] = { 3.1f,1.7f,0,3.2f,0.4f,0,0,0,0,4.9f,2.3f,0,0,0 };
                static const int   pcv[14] = { 80,60,5,75,30,0,0,0,10,90,70,0,0,10 };
                E->rain_mm = mmv[i]; E->rain_chance = pcv[i];
                if (atoi(getenv("SIM_WX14_MM")) == 3) {
                    static const float t3[14] = { 0.1f,1.9f,12.8f,0,0.4f,0.1f,1.9f,0,12.8f,0,0,0.1f,0,1.9f };
                    E->rain_mm = t3[i];
                }
                if (atoi(getenv("SIM_WX14_MM")) == 2) { if (i == 3) E->rain_mm = 12.4f; if (i == 10) E->rain_mm = 27.0f; if (i == 4) E->rain_chance = 100; }
            }
            E->wind_bft = 2 + i % 3; E->wind_deg = 135;
            snprintf(E->wind_dir, sizeof E->wind_dir, "ZO");
            E->cloud = 75; snprintf(E->sunrise, 6, "08:3%d", i % 10); snprintf(E->sunset, 6, "16:2%d", 8 - i % 9);
        }
        snprintf(weather_state.days[0].date_iso, sizeof weather_state.days[0].date_iso, "%s", weather_ext[0].date_iso);
        weather_state.days[0].hour_count = 12;
        for (int h = 0; h < 12; h++) {
            weather_hourly_slot_t * H = &weather_state.days[0].hours[h];
            snprintf(H->label, sizeof H->label, "%02d:00", 12 + h);
            { static const char * hy[12] = { "j","a","aa","f","h","g","i","d","c","b","bb","r" };
              snprintf(H->icon, sizeof H->icon, "%s", getenv("SIM_WX_CASE") ? hy[h] : "j"); }
            H->temperature = (getenv("SIM_WX_CASE") ? weather_state.current_temp + (h - 5) * 0.8f : 1.0f) - h * 0.2f; H->feel_temp = H->temperature - 3; H->wind_bft = 2;
            snprintf(H->wind_dir, sizeof H->wind_dir, "ZO"); H->wind_deg = 135;
        }
    }

    /* Energy/gas so the dim-screen usage bars render. Both auto-scale, so a
     * single frame pins them full (first reading == running max). */
    meter_state.connected = 1;
    meter_state.power_w   = 384.0f;
    hw_state.connected_p1 = 1;
    hw_state.power_w      = 384.0f;
    if (getenv("SIM_POWER")) {      /* SIM_POWER=<watts>: the power now (bars, gauges), e.g. 250, 4000, -1200 */
        meter_state.power_w = hw_state.power_w = (float)atof(getenv("SIM_POWER"));
    }
    hw_state.gas_hour_m3  = 0.0f;   /* boiler idle → empty gas channel (visible track) */

    /* Itho ventilation so the vent tiles render ("Low 31%"). */
    vent_state.connected     = 1;
    vent_state.itho_online   = 1;
    vent_state.speed_pct     = 31;
    vent_state.fan_rpm       = 900;
    vent_state.remaining_min = 0;
    snprintf(vent_state.fan_info, sizeof vent_state.fan_info, "%s", "low");

    /* ESPHome BLE fan+lamp so the efan tiles render. */
    efanlamp.connected = 1;
    efanlamp.fan_on    = 1;
    efanlamp.fan_speed = 3;
    efanlamp.light_on  = 1;
    efanlamp.light_brightness = 80;

    /* Waste: dates relative to today (so "Vandaag" / "Morgen" show whatever day the sim runs), and a
     * long list of events with every kind of waste for the full-screen calendar. */
    waste_state.connected = 1;
    struct { const char * lbl; int in_days; } w[] = {
        { "GFT",       1 },
        { "Plastic",   0 },
        { "Papier",    4 },
        { "Restafval", 7 },
    };
    for (int i = 0; i < WASTE_TYPES; i++) {
        time_t t = time(NULL) + w[i].in_days * 86400L;
        struct tm tm; localtime_r(&t, &tm);
        snprintf(waste_state.items[i].label, sizeof waste_state.items[i].label, "%s", w[i].lbl);
        /* strftime: the compiler cannot prove int fields fit "%04d-%02d-%02d" in 16 bytes */
        strftime(waste_state.items[i].date, sizeof waste_state.items[i].date, "%Y-%m-%d", &tm);
    }
    /* SIM_WASTE_TWO=1: two types on the same day (the next pickup is "GFT+Plastic"), for the dim screens' second icon. */
    if (getenv("SIM_WASTE_TWO"))
        snprintf(waste_state.items[1].date, sizeof waste_state.items[1].date, "%s", waste_state.items[0].date);
    {
        /* SIM_WASTE_LONG=1: the providers' own long words, to check the text fits the tiles */
        int lng = getenv("SIM_WASTE_LONG") != NULL;
        static const char * const kinds[] = { "Plastic", "GFT", "Papier", "Restafval", "Glas", "Textiel",
                                              "Kerstbomen", "Grof vuil", "Klein chemisch afval" };
        static const char * const kinds_long[] = { "Plastic, metalen verpakkingen en drankkartons",
                                                   "Groente-, fruit- en tuinafval", "Oud papier en karton",
                                                   "Restafval", "Glas", "Textiel", "Kerstbomen", "Grof huisvuil",
                                                   "Klein chemisch afval" };
        if (lng) {
            static const char * const top[] = { "Groente-, fruit- en tuinafval",
                                                "Plastic, metalen verpakkingen en drankkartons",
                                                "Oud papier en karton", "Restafval" };
            for (int i = 0; i < WASTE_TYPES && i < 4; i++)
                snprintf(waste_state.items[i].label, sizeof waste_state.items[i].label, "%s", top[i]);
        }
        /* SIM_WASTE_N=7: fewer events, to see the full-screen list fill the left column first */
        int nev = getenv("SIM_WASTE_N") ? atoi(getenv("SIM_WASTE_N")) : 18;
        if (nev < 0 || nev > 18) nev = 18;
        waste_state.event_count = 0;
        for (int i = 0; i < nev; i++) {
            time_t t = time(NULL) + (i * 2L) * 86400L;
            struct tm tm; localtime_r(&t, &tm);
            waste_event_t * ev = &waste_state.events[waste_state.event_count++];
            strftime(ev->date, sizeof ev->date, "%Y-%m-%d", &tm);
            snprintf(ev->label, sizeof ev->label, "%s", (lng ? kinds_long : kinds)[i % 9]);
        }
        waste_sim_calendar(waste_state.events, waste_state.event_count);     /* the bins in Settings > Apps > Waste */
    }

    /* HA devices so the Devices screen renders populated (one of each type). */
    settings.enable_ha = 1;
    /* Sim-only: SIM_BACKEND=domoticz flips the active lights backend so the
     * backend-aware home handle/Devices routing can be verified both ways. */
    if (getenv("SIM_BACKEND") && !strcmp(getenv("SIM_BACKEND"), "domoticz")) {
        settings.enable_domoticz = 1;
        settings.enable_ha = 0;
    }
    ha_state.connected = 1;
    /* SIM_HW_SOCKET=1: one HomeWizard Energy Socket is configured, so screens that show a
     * "Stekkers" button (Domoticz, Hue) have it. Off by default: the other screens stay as they are. */
    if (getenv("SIM_HW_SOCKET")) {
        snprintf(settings.hw_socket_host[0], sizeof settings.hw_socket_host[0], "192.168.1.50");
        snprintf(settings.hw_socket_name[0], sizeof settings.hw_socket_name[0], "Wasmachine");
    }
    /* Solar production, so the Zonnepanelen tile has something to draw.
     * SIM_NO_SOLAR=1 renders the unconfigured state instead. */
    /* SIM_GAS_M3=<m3>: a HomeWizard P1 as energy source with this gas
     * reading (Energie tile "Gas vandaag"; the 00:00 baseline then comes
     * from hcb_rrd if one answers on 127.0.0.1:10080). */
    if (getenv("SIM_GAS_M3")) {
        settings.energy_source = 1;
        hw_state.connected_p1 = 1;
        hw_state.power_w = 412.0f;
        hw_state.gas_m3 = (float)atof(getenv("SIM_GAS_M3"));
    }
    /* SIM_METER=1: meter registers as happ_pwrusage publishes them (#38). */
    if (getenv("SIM_METER")) {
        meter_state.reading_elec_normal_wh = 2384117; meter_state.reading_elec_low_wh = 3051950;
        meter_state.reading_prod_normal_wh = 812004;  meter_state.reading_gas_l = 1873441;
    }
    if (!getenv("SIM_NO_SOLAR")) {
        snprintf(settings.ha_solar_entity, sizeof settings.ha_solar_entity, "sensor.solar_power");
        ha_state.solar_w = 1240.0f;
        ha_state.have_solar = 1;
    }
    /* SIM_DEMO=1: a lived-in home screen for README screenshots. Fills the tiles that are
     * empty by default (calendar, vent, family, water) with example data. */
    if (getenv("SIM_DEMO")) {
        settings.calendar_enabled = 1;                       /* the agenda tile only shows events when an agenda is set up */
        snprintf(settings.calendar_ha_entity, sizeof settings.calendar_ha_entity, "calendar.family");
        settings.calendar_colors = 1;
        settings.enable_vent = 1;                            /* vent tile instead of "No settings" */
        vent_state.exh_fan_pct = 31;
        snprintf(settings.life360_a_name, sizeof settings.life360_a_name, "Anna");
        snprintf(settings.life360_b_name, sizeof settings.life360_b_name, "Tom");
        snprintf(ha_state.loc_a, sizeof ha_state.loc_a, "%s", settings.language ? "Home" : "Thuis");
        snprintf(ha_state.loc_b, sizeof ha_state.loc_b, "%s", settings.language ? "Work" : "Werk");
        hw_state.connected_water = 1;                        /* water tile: flow now, usage today */
        hw_state.water_lpm = 0.0f;
        hw_state.water_total_m3 = 312.4f;
        settings.enable_p1_water = 1;
        snprintf(vent_state.last_source, sizeof vent_state.last_source, "vremote");   /* "via API" under the vent speed */
    }
    /* SIM_TEMPLOG=1: the temperature log runs (templogger.c), with the day in its files
     * (/mnt/data/actualTemp*24H.txt); it takes its first sample after 5 s. */
    if (getenv("SIM_TEMPLOG")) { extern void templogger_start(void); templogger_start(); usleep(5500000); }
    /* SIM_TELEGRAM=1: the bot runs, against $TOONUI_TELEGRAM_API (a stand-in), so the Telegram window has a status */
    if (getenv("SIM_TELEGRAM")) { extern int telegram_start(void); telegram_start(); usleep(2500000); }
    /* SIM_CAL_FEEDS=1: three calendars (the HA one of SIM_DEMO plus two iCal
     * URLs, never fetched in the sim), so the agenda shows its colour bars;
     * the mock events use feeds 1..3. */
    if (getenv("SIM_CAL_FEEDS")) {
        settings.calendar_enabled = 1;
        settings.calendar_colors = 1;
        snprintf(settings.calendar_ha_entity, sizeof settings.calendar_ha_entity, "calendar.family");
        snprintf(settings.calendar_ics_url, sizeof settings.calendar_ics_url,
                 "https://example.invalid/work.ics\nhttps://example.invalid/sport.ics");
    }
    /* Sim-only: SIM_TRACKERS=1 seeds the stock-home Trackers tile (one tile,
     * 3 rows) so the new tile can be rendered/verified headless. */
    if (getenv("SIM_TRACKERS")) {
        snprintf(settings.life360_a_entity, sizeof settings.life360_a_entity, "device_tracker.auto");
        snprintf(settings.life360_a_name,   sizeof settings.life360_a_name,   "Auto");
        snprintf(settings.life360_b_entity, sizeof settings.life360_b_entity, "device_tracker.google_pixel_6a");
        snprintf(settings.life360_b_name,   sizeof settings.life360_b_name,   "Ronald");
        snprintf(settings.life360_c_entity, sizeof settings.life360_c_entity, "device_tracker.life360_member");
        snprintf(settings.life360_c_name,   sizeof settings.life360_c_name,   "Caja");
        snprintf(ha_state.loc_a, sizeof ha_state.loc_a, "Niet thuis");
        snprintf(ha_state.loc_b, sizeof ha_state.loc_b, "Thuis");
        snprintf(ha_state.loc_c, sizeof ha_state.loc_c, "Breezand");
        snprintf(settings.stock_tiles, sizeof settings.stock_tiles,
                 "clock,trackers,efan,power,indoor,weather,vent,agenda,empty,empty,empty,empty,empty,empty,empty,empty");
        extern efanlamp_state_t efanlamp;
        efanlamp.connected = 1; efanlamp.fan_on = 1; efanlamp.fan_speed = 3;
        efanlamp.light_on = 1;  efanlamp.light_brightness = 50;
    }
    struct { int type; const char * ent; const char * name; int on; int bri; int pos; int pin; const char * area; } d[] = {
        { HADEV_LIGHT,  "light.woonkamer",  "Woonkamer",   1, 200, -1, 0, "woonkamer" },
        { HADEV_LIGHT,  "light.keuken",      "Keuken",      0,  -1, -1, 0, "Keuken" },
        { HADEV_COVER,  "cover.gordijnen",   "Gordijnen",   0,  -1, 60, 1, "Woonkamer" },
        { HADEV_SWITCH, "switch.tuinpomp",   "Tuinpomp",    1,  -1, -1, 0, "Tuin" },
        { HADEV_SCRIPT, "script.avondmodus", "Avondmodus",  0,  -1, -1, 0, "" },
        { HADEV_SCENE,  "scene.film",        "Filmavond",   0,  -1, -1, 0, "" },
    };
    ha_device_count = (int)(sizeof(d)/sizeof(d[0]));
    for (int i = 0; i < ha_device_count; i++) {
        ha_device_t * D = &ha_devices[i];
        memset((void *)D, 0, sizeof *D);
        D->type = d[i].type;
        snprintf(D->entity_id, sizeof D->entity_id, "%s", d[i].ent);
        snprintf(D->name, sizeof D->name, "%s", d[i].name);
        D->available = 1; D->on = d[i].on; D->brightness = d[i].bri;
        D->position = d[i].pos; D->pin_home = d[i].pin;
        snprintf(D->area, sizeof D->area, "%s", d[i].area);
        if (d[i].type == HADEV_COVER) snprintf(D->state, sizeof D->state, "%s", d[i].pos > 0 ? "open" : "closed");
    }
    apply_data_mode();
}

typedef lv_obj_t * (*create_fn)(void);
/* "plugin": a marketplace UI plugin (.so) from SIM_PLUGIN, built for the
 * host (e.g. make sim in an integration); its screen_create(). */
#include <dlfcn.h>
#include "wxblock.h"
#include "wxicon.h"
static lv_obj_t * sim_plugin_create(void) {
    const char * so = getenv("SIM_PLUGIN");
    void * h = so ? dlopen(so, RTLD_NOW | RTLD_GLOBAL) : NULL;
    lv_obj_t * (*f)(void) = h ? (lv_obj_t * (*)(void))dlsym(h, "screen_create") : NULL;
    if (!f) { fprintf(stderr, "[sim] plugin: %s\n", h ?"no screen_create" : (so ? dlerror() : "set SIM_PLUGIN")); return lv_obj_create(NULL); }
    return f();
}
/* "clockfaces": Klok Studio faces at the sizes in SIM_CS_SIZES ("WxH,WxH,..."),
 * packed left to right. SIM_CS_FACE=<CS_FACE_* number> SIM_CS_SEC=1 SIM_CS_H12=1
 * SIM_CS_DATE=1; the time comes from TOONUI_SIM_TIME. Prints "[clockfaces] x y w h"
 * per face so a script can check where the colon sits. */
static lv_obj_t * sim_clockfaces_create(void) {
    lv_obj_t * scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x000000), 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    cs_load();
    cs_cfg_t * c = &g_cs_cfg[CS_HOME];
    if (getenv("SIM_CS_FACE")) c->face = atoi(getenv("SIM_CS_FACE"));
    c->seconds = getenv("SIM_CS_SEC") ? atoi(getenv("SIM_CS_SEC")) : 0;
    c->h12     = getenv("SIM_CS_H12") ? atoi(getenv("SIM_CS_H12")) : 0;
    c->date    = getenv("SIM_CS_DATE") ? atoi(getenv("SIM_CS_DATE")) : 0;
    c->scale   = 100;
    c->title[0] = 0;
    const char * sz = getenv("SIM_CS_SIZES");
    if (!sz) sz = "160x100,240x120,320x160,400x200";
    int x = 10, y = 10, rowh = 0;
    char buf[256]; snprintf(buf, sizeof buf, "%s", sz);
    for (char * tok = strtok(buf, ","); tok; tok = strtok(NULL, ",")) {
        int w = 0, h = 0;
        if (sscanf(tok, "%dx%d", &w, &h) != 2) continue;
        if (x + w > 790) { x = 10; y += rowh + 10; rowh = 0; }
        cs_create(scr, CS_HOME, CS_CTX_TILE, x, y, w, h);
        fprintf(stderr, "[clockfaces] %d %d %d %d\n", x, y, w, h);
        x += w + 10; if (h > rowh) rowh = h;
    }
    return scr;
}

/* "wxblocks": the reusable weather block (wxblock.c) at several sizes, layouts and styles.
 * SIM_WXB="<layout>[+flags]@WxH,..." with layout stack|side|row|auto and flags
 * c=card t=temp first b=big temp d=dim icon n=no wind, e.g. "side+c@150x86,stack+ct@120x140". */
static lv_obj_t * sim_wxblocks_create(void) {
    lv_obj_t * scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr, lv_color_hex(getenv("SIM_WXB_BG") ? (unsigned)strtoul(getenv("SIM_WXB_BG"), NULL, 16) : 0x0e1626), 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    const char * sz = getenv("SIM_WXB");
    if (!sz) sz = "stack+c@110x140,stack+ct@130x150,side+c@150x86,side+cb@190x100,row+c@390x40,stack@90x120,auto+c@70x80,side+c@110x60";
    static const char * lbl[] = { "Nu", "16:00", "19:00", "22:00", "01:00", "04:00" };
    static const char * ic[]  = { "a", "b", "f", "aa", "q", "g" };
    static const float  tp[]  = { 23, 26, 24, 19, 16, 15 };
    static const char * wd[]  = { "ZO", "ZW", "NNW", "O", "ZZO", "W" };
    int x = 10, y = 10, rowh = 0, n = 0;
    char buf[512]; snprintf(buf, sizeof buf, "%s", sz);
    for (char * tok = strtok(buf, ","); tok; tok = strtok(NULL, ","), n++) {
        char * at = strchr(tok, '@'); if (!at) continue;
        *at = 0; int w = 0, h = 0;
        if (sscanf(at + 1, "%dx%d", &w, &h) != 2) continue;
        char * pl = strchr(tok, '+'); unsigned fl = 0;
        if (pl) { *pl++ = 0; for (; *pl; pl++) fl |= *pl=='c' ? WXB_CARD : *pl=='t' ? WXB_TEMP_FIRST : *pl=='b' ? WXB_BIG_TEMP : *pl=='d' ? WXB_ICON_DIM : *pl=='n' ? WXB_NO_WIND : 0; }
        wxb_layout_t l = !strcmp(tok, "stack") ? WXB_STACK : !strcmp(tok, "side") ? WXB_SIDE : !strcmp(tok, "row") ? WXB_ROW : WXB_AUTO;
        if (x + w > DISP_HOR - 10) { x = 10; y += rowh + 10; rowh = 0; }
        wxb_t * b = wxb_create(scr, x, y, w, h, l, fl);
        wxb_data_t d; memset(&d, 0, sizeof d);
        snprintf(d.label, sizeof d.label, "%s", lbl[n % 6]);
        d.temp = tp[n % 6]; d.temp2 = WXB_NO_TEMP;
        snprintf(d.icon, sizeof d.icon, "%s", ic[n % 6]);
        snprintf(d.wind_dir, sizeof d.wind_dir, "%s", wd[n % 6]);
        d.wind_bft = 2 + n % 3;
        wxb_set(b, &d);
        x += w + 10; if (h > rowh) rowh = h;
    }
    return scr;
}

/* "wxicons": every weather icon kind, on a dark and a light background, at 80, 56 and 40 px. */
static lv_obj_t * sim_wxicons_create(void) {
    lv_obj_t * scr = lv_obj_create(NULL);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x0e1626), 0);
    static const char * L[] = { "a", "aa", "b", "bb", "c", "d", "f", "h", "g", "i" };
    static const char * N[] = { "sun", "moon", "partly day", "partly night", "cloud", "fog", "light rain", "heavy rain", "thunder", "snow" };
    int n = 10, cw = DISP_HOR / n;
    for (int half = 0; half < 2; half++) {
        int y0 = half ? DISP_VER / 2 : 0;
        if (half) {
            lv_obj_t * bg = lv_obj_create(scr);
            lv_obj_remove_style_all(bg);
            lv_obj_set_size(bg, DISP_HOR, DISP_VER - y0); lv_obj_set_pos(bg, 0, y0);
            lv_obj_set_style_bg_color(bg, lv_color_hex(0xffffff), 0); lv_obj_set_style_bg_opa(bg, LV_OPA_COVER, 0);
        }
        for (int i = 0; i < n; i++) {
            int cx = i * cw + cw / 2;
            wxicon_t * a = wxicon_create(scr); wxicon_set(a, L[i], 80, cx, y0 + 60, DISP_HOR, DISP_VER, half ? WXI_LIGHT : 0);
            wxicon_t * b = wxicon_create(scr); wxicon_set(b, L[i], 56, cx, y0 + 140, DISP_HOR, DISP_VER, half ? WXI_LIGHT : 0);
            wxicon_t * c = wxicon_create(scr); wxicon_set(c, L[i], 40, cx, y0 + 196, DISP_HOR, DISP_VER, half ? WXI_LIGHT : 0);
            wxicon_t * d = wxicon_create(scr); wxicon_set(d, L[i], 40, cx, y0 + 246, DISP_HOR, DISP_VER, half ? (WXI_LIGHT | WXI_SOFT) : WXI_SOFT);
            lv_obj_t * t = lv_label_create(scr);
            lv_obj_set_style_text_font(t, &lv_font_montserrat_12, 0);
            lv_obj_set_style_text_color(t, lv_color_hex(half ? 0x334455 : 0xaabbcc), 0);
            lv_label_set_text(t, N[i]);
            lv_obj_set_pos(t, cx - 24, y0 + 268);
        }
    }
    return scr;
}

/* ---- screen registry ---------------------------------------------------
 * The one list of screens. Used by `toonui-sim <name>`, `all` (and with it the
 * layout checker, SIM_CHECK=1), `redrawstat`, `scrollbench` and `soak`.
 *   name   what you type after toonui-sim
 *   fn     create function
 *   flags  SCR_OWNED     built per open and handed to ui_push_owned (the stack
 *                        deletes it on back): the soak opens and closes these
 *          SCR_SELF_PUSH fn pushes itself and returns NULL: not rendered by `all`
 *          SCR_WINDOW    a Settings window (modal_open): `all` renders it only with SIM_WINDOWS=1
 *   prep   optional: sets up mock data right before fn runs (NULL = none)
 * Add a new screen here, nowhere else. A screen opened with ui_push_owned in
 * the app must carry SCR_OWNED so the soak covers it. */
enum { SCR_OWNED = 1, SCR_SELF_PUSH = 2, SCR_WINDOW = 4 };
typedef struct { const char * name; create_fn fn; unsigned flags; void (*prep)(void); } sim_screen_t;
/* Statistieken > Gas > Per graaddag (screen_stats_dd.inc), on a made-up house; and plain Statistieken again */
extern void stats_sim_degday(const char * kind, int winters, int back);
extern int (*stats_sim_flow)(const char * logger, long d0, int max, hist_pt_t * pts);
extern lv_obj_t * stats_sim_curve(void);
extern void stats_sim_uren(int metric, int back);
extern void stats_sim_night(const char * kind, int year, int back);
static void prep_stats(void)          { stats_sim_flow = NULL; stats_sim_degday(NULL, 0, 0); stats_sim_night(NULL, 0, 0); }
/* A made-up day for the Lijn view with solar panels (#146), 5-minute averages in W as the history has them. */
enum { SUN_NET = 0, SUN_SPLIT = 1, SUN_NO_EXPORT = 2, SUN_NO_PANELS = 3 };
static int g_sun_kind;            /* the meter: one net value (a P1 meter), import and export apart (the adapter), no export, no panels */
static int g_sun_winter;
static float sun_bump(float h, float at, float dur, float w) { return h >= at && h < at + dur ? w : 0; }
static int sun_flow(const char * logger, long d0, int max, hist_pt_t * pts) {
    int solar = !strcmp(logger, "elec_solar_flow"), prod = !strcmp(logger, "elec_produ_flow");
    if ((prod && g_sun_kind != SUN_SPLIT) || (solar && g_sun_kind == SUN_NO_PANELS)) return HIST_ENOSERIES;
    unsigned r = 7;
    int n = 0;
    for (int i = 0; i < 288 && n < max; i++) {
        time_t t = (time_t)(d0 + i * 300L);
        struct tm tm; localtime_r(&t, &tm);
        float h = (float)tm.tm_hour + (float)tm.tm_min / 60.0f;
        r = r * 1103515245u + 12345u;
        float f = (float)((r >> 16) & 255) / 255.0f;
        float u = 170 + 40 * f + ((i / 4) % 3 == 0 ? 90 : 0);                                         /* standby, the fridge */
        u += sun_bump(h, 7.0f, 0.17f, 1900) + sun_bump(h, 7.0f, 1.5f, 260) + sun_bump(h, 8.0f, 0.08f, 1700);
        u += sun_bump(h, 10.5f, 0.6f, 2050) + sun_bump(h, 11.1f, 1.1f, 280);                          /* the washing machine */
        u += sun_bump(h, 13.0f, 0.5f, 1850) + sun_bump(h, 14.0f, 0.4f, 1750);                         /* the dishwasher */
        u += sun_bump(h, 17.8f, 0.9f, 2300 + 500 * f) + sun_bump(h, 17.0f, 6.3f, 330 + 60 * f);       /* cooking, the evening */
        float x = g_sun_winter ? (h - 12.6f) / 3.9f : (h - 13.6f) / 7.6f;
        float s = x > -1 && x < 1 ? (g_sun_winter ? 1100 : 3500 * (1 - 0.35f * x * x)) * (1 - x * x) : 0;
        if ((h > 11.9f && h < 13.1f) || (h > 15.2f && h < 15.8f)) s *= 0.5f + 0.3f * f;               /* clouds */
        float net = g_sun_kind == SUN_NO_PANELS ? u : u - s;
        float v = solar ? s : prod ? (net < 0 ? -net : 0) : net < 0 && g_sun_kind != SUN_NET ? 0 : net;
        pts[n].ts = d0 + (i + 1) * 300L; pts[n++].v = (double)v;
    }
    return n;
}
/* "stats_sun": SIM_USESUN=winter, SIM_USESUN_SEL=<hour> = tapped at a quarter past that hour */
static void prep_stats_sun(void) {
    const char * e = getenv("SIM_USESUN");
    stats_sim_degday(NULL, 0, 0); stats_sim_night(NULL, 0, 0);
    g_sun_kind = SUN_NET; g_sun_winter = e && !strcmp(e, "winter");
    stats_sim_flow = sun_flow;
    settings.stats_line = 1;
    stats_sim_uren(0, 0);
}
static lv_obj_t * sim_stats_sun_create(void) {
    lv_obj_t * s = screen_stats_create();
    const char * sel = getenv("SIM_USESUN_SEL");
    if (sel) {
        long d0 = ((long)time(NULL) + 299) / 300 * 300 - 86400L;
        for (int i = 0; i < 288; i++) {
            time_t t = (time_t)(d0 + i * 300L); struct tm tm; localtime_r(&t, &tm);
            if (tm.tm_hour == atoi(sel) && tm.tm_min == 15) sc_select(stats_sim_curve(), i);
        }
    }
    return s;
}
static void prep_stats_dd(void)       { stats_sim_degday("full", 0, 0); }
static void prep_stats_dd_more(void)  { stats_sim_degday("full", 0, 3); }
static void prep_stats_ddw(void)      { stats_sim_degday("full", 1, 0); }
static void prep_stats_dd_short(void) { stats_sim_degday("short", 0, 0); }
static void prep_stats_dd_first(void) { stats_sim_degday("first", 0, 0); }
static void prep_stats_dd_none(void)  { stats_sim_degday("failed", 0, 0); }
/* Statistieken > Elektriciteit > Sluipverbruik (screen_stats_sl.inc), on a made-up house. The price is set too: the euros
 * are on the screen. */
static void sl_prep(const char * kind, int year, int back) { settings.stats_show_euro = 0; settings.rate_elec_kwh = 0.30f; stats_sim_degday(NULL, 0, 0); stats_sim_night(kind, year, back); }
static void prep_stats_sl(void)       { sl_prep("more", 0, 0); }
static void prep_stats_sl_last(void)  { sl_prep("lasting", 0, 0); }
static void prep_stats_sl_less(void)  { sl_prep("less", 0, 0); }
static void prep_stats_sl_back(void)  { sl_prep("same", 0, 2); }
static void prep_stats_sl_year(void)  { sl_prep("same", 1, 0); }
static void prep_stats_sl_y2(void)    { sl_prep("same", 1, 2); }
static void prep_stats_sl_new(void)   { sl_prep("new", 0, 0); }
static void prep_stats_sl_bat(void)   { sl_prep("battery", 0, 0); }
static void prep_stats_sl_fail(void)  { sl_prep("failed", 1, 0); }

static lv_obj_t * soak_chart(void) { return screen_chart_24h_create(NULL); }
/* Full-screen agenda (a modal on the top layer): a bare screen to render it on. */
static lv_obj_t * sim_calendar_create(void) {
    lv_obj_t * scr = lv_obj_create(NULL);
    screen_calendar_show();
    return scr;
}
/* ---- Update screen scenarios (SIM_UPD=<name> for `toonui-sim update`, and the `updtest` run) ----
 *   ok       up to date                    new      6.3.0 is out
 *   skip     6.3.0 is out and skipped      newer    6.3.0 skipped, 6.4.0 is out
 *   busy     the check is running          fail     the check failed (no internet)
 *   server   the check failed at GitHub    srv_new  the same, with 6.3.0 found by an earlier check
 *   off      checks are off                apps     up to date, 2 apps have an update
 *   appsmany up to date, 5 apps            apps_new 6.3.0 and 2 apps
 *   inst     installing, step 3/6          instfail the install failed at step 3
 *   appsbusy updating the apps */
#include "update_modal.h"
#include "app_updates.h"
/* Each simulator its own files (removed at the end): the layout check draws every screen, this one too, and emptied the log
 * of an update test that ran at the same time (28 Dec 2026). */
static char UPD_LOG_FILE[64], UPD_SCRIPT_FILE[64], UPD_GUARD_FILE[64];
static void upd_files_remove(void) { unlink(UPD_LOG_FILE); unlink(UPD_SCRIPT_FILE); unlink(UPD_GUARD_FILE); }
static void upd_files(void) {
    if (UPD_LOG_FILE[0]) return;
    snprintf(UPD_LOG_FILE, sizeof UPD_LOG_FILE, "/tmp/sim_update_log.%d.txt", (int)getpid());
    snprintf(UPD_SCRIPT_FILE, sizeof UPD_SCRIPT_FILE, "/tmp/sim_update_script.%d.sh", (int)getpid());
    snprintf(UPD_GUARD_FILE, sizeof UPD_GUARD_FILE, "/tmp/sim_update_restart.%d", (int)getpid());
    atexit(upd_files_remove);
}
static void upd_write_log(const char * txt) {
    upd_files();
    FILE * f = fopen(UPD_LOG_FILE, "w");
    if (f) { if (txt) fputs(txt, f); fclose(f); }
}
static void upd_scn_pre(const char * sc) {
    upd_files();
    update_modal_close();
    memset(&g_update_state, 0, sizeof g_update_state);
    setenv("TOONUI_UPDATE_LOG", UPD_LOG_FILE, 1);
    setenv("TOONUI_UPDATE_SCRIPT", UPD_SCRIPT_FILE, 1);
    setenv("TOONUI_UPDATE_RESTART_GUARD", UPD_GUARD_FILE, 1);
    unlink(UPD_SCRIPT_FILE);
    upd_write_log("");
    settings.update_check_enabled = 1;
    settings.update_channel = 0;
    settings.update_skipped_version[0] = 0;
    app_updates_set_mock(NULL, 0);
    update_modal_test_hooks(1, 0, 1);
    int have_new = !strcmp(sc, "new") || !strcmp(sc, "skip") || !strcmp(sc, "newer") || !strcmp(sc, "apps_new") ||
                   !strcmp(sc, "inst") || !strcmp(sc, "instfail") || !strcmp(sc, "appsbusy_new") || !strcmp(sc, "dev") || !strcmp(sc, "srv_new");
    const char * latest = !strcmp(sc, "newer") ? "6.4.0" : "6.3.0";
    if (have_new) {
        g_update_state.available = strcmp(sc, "dev") != 0;     /* a dev build is offered the release as a button */
        g_update_state.dev_release = !g_update_state.available;
        snprintf(g_update_state.latest_version, sizeof g_update_state.latest_version, "%s", latest);
        snprintf(g_update_state.release_notes, sizeof g_update_state.release_notes,
                 "- Update screen is full screen\n- Shows current version and last check\n- Waste tile: new icons\n"
                 "- Fix: radar frame cache\n- Fix: thermostat buttons\n- Faster boot");
        snprintf(g_update_state.changelog, sizeof g_update_state.changelog, "%s\n%s\n\n6.2.1\n- Dim screen: grid only\n- Fix: thermostat buttons\n",
                 latest, g_update_state.release_notes);
    } else {
        snprintf(g_update_state.changelog, sizeof g_update_state.changelog,
                 "%s\n- Dim screen: grid only\n- Fix: thermostat buttons\n- Weather icons: new animations\n\n6.2.0\n- Older\n", BUILD_VERSION);
    }
    if (!strcmp(sc, "skip") || !strcmp(sc, "newer"))
        snprintf(settings.update_skipped_version, sizeof settings.update_skipped_version, "6.3.0");
    if (!strcmp(sc, "off")) settings.update_check_enabled = 0;
    if (!strcmp(sc, "apps") || !strcmp(sc, "apps_new") || !strcmp(sc, "appsbusy") || !strcmp(sc, "appsbusy_new")) {
        static const app_upd_info_t a[2] = { {"Sonos Player", "1.0.8", "1.0.9"}, {"NOS Teletekst", "1.0.6", "1.0.7"} };
        app_updates_set_mock(a, 2);
    }
    if (!strcmp(sc, "appsmany")) {
        static const app_upd_info_t a[5] = { {"Sonos Player", "1.0.8", "1.0.9"}, {"NOS Teletekst", "1.0.6", "1.0.7"},
            {"Weather+", "2.1.0", "2.2.0"}, {"Garbage calendar", "1.3.2", "1.4.0"}, {"Clock studio", "0.9.1", "1.0.0"} };
        app_updates_set_mock(a, 5);
    }
    if (!strcmp(sc, "inst"))
        upd_write_log("@@STEP 1/6: Nieuwste versie opzoeken\n@@STEP 2/6: Binary downloaden\n@@STEP 3/6: Download controleren\n");
    if (!strcmp(sc, "instfail"))
        upd_write_log("@@STEP 1/6: a\n@@STEP 2/6: b\n@@STEP 3/6: c\n@@FAIL Downloaden van toonui mislukt of beschadigd\n");
    if (!strcmp(sc, "appsbusy") || !strcmp(sc, "appsbusy_new")) update_modal_test_hooks(1, 1, 1);
}
/* After the screen is open: the state of the check (its result comes in "now"). */
static void upd_scn_post(const char * sc) {
    time_t now = time(NULL);
    if (!strcmp(sc, "busy")) { g_update_state.checking = 1; }
    else if (!strcmp(sc, "off")) { }
    else {
        int lim = !strcmp(sc, "limit"), srv = lim || !strcmp(sc, "server") || !strcmp(sc, "srv_new");
        g_update_state.last_check_epoch = (long)now;
        g_update_state.last_check_ok = !srv && strcmp(sc, "fail") != 0;
        g_update_state.last_check_net = lim ? 2 : strcmp(sc, "fail") != 0;
    }
    update_modal_tick();
}
static lv_obj_t * sim_update_create(void) {
    const char * sc = getenv("SIM_UPD") ? getenv("SIM_UPD") : "new";
    upd_scn_pre(sc);
    lv_obj_t * scr = lv_obj_create(NULL);
    update_modal_open(scr);
    upd_scn_post(sc);
    /* SIM_UPD_NOTES=<file>: the release notes page with that text as the changelog (a real release's markdown) */
    const char * nf = getenv("SIM_UPD_NOTES");
    if (nf && *nf) {
        FILE * f = fopen(nf, "r");
        if (f) {
            size_t r = fread(g_update_state.changelog, 1, sizeof g_update_state.changelog - 1, f);
            g_update_state.changelog[r] = 0;
            fclose(f);
        }
        update_modal_tick();
        update_modal_test_click("more");
        if (getenv("SIM_UPD_NOTES_SCROLL")) {
            lv_obj_t * pg = lv_obj_get_child(lv_layer_top(), lv_obj_get_child_cnt(lv_layer_top()) - 1);
            lv_obj_update_layout(pg);
            for (uint32_t i = 0; i < lv_obj_get_child_cnt(pg); i++) {
                lv_obj_t * c = lv_obj_get_child(pg, i);
                if (lv_obj_has_flag(c, LV_OBJ_FLAG_SCROLLABLE) && lv_obj_get_scroll_bottom(c) > 0)
                    lv_obj_scroll_to_y(c, atoi(getenv("SIM_UPD_NOTES_SCROLL")), LV_ANIM_OFF);
            }
        }
    }
    return scr;
}

/* ---- `toonui-sim updtest`: the Update screen, scenario by scenario, read back from the widgets ---- */
#define UPD_AGE_OLD 1200      /* seconds: older than any log may count */
#include <sys/time.h>
static update_modal_probe_t UP;
static int ut_fails = 0, ut_checks = 0;
#define UT_CHECK(cond, ...) do { ut_checks++; if (cond) fprintf(stderr, "  ok   " __VA_ARGS__); \
    else { ut_fails++; fprintf(stderr, "  FAIL " __VA_ARGS__); } fputc('\n', stderr); } while (0)
static void ut_probe(void) { pump(40); update_modal_probe(&UP); }
static void ut_open(const char * sc) {
    upd_scn_pre(sc);
    lv_obj_t * scr = lv_obj_create(NULL);
    lv_scr_load(scr);
    update_modal_open(scr);
    upd_scn_post(sc);
    ut_probe();
}
/* Open the screen again with the state as it is (what a user does after closing it). */
static void ut_reopen(const char * sc) {
    lv_obj_t * scr = lv_obj_create(NULL);
    lv_scr_load(scr);
    update_modal_open(scr);
    upd_scn_post(sc);
    ut_probe();
}
static void ut_close(void) { update_modal_test_click("close"); pump(10); update_modal_probe(&UP); }
static int ut_has(const char * s, const char * sub) { return strstr(s, sub) != NULL; }
/* The install button picks the longest text that fits it (update_modal.c apply_buttons): any of them is right. */
static int ut_busy_txt(const char * t) {
    return !strcmp(t, "Updating FreeToon") || !strcmp(t, "Updating") || !strcmp(t, "FreeToon bijwerken") || !strcmp(t, "Bijwerken");
}
static int ut_anyway_txt(const char * t) {
    return !strcmp(t, "Install 6.3.0 anyway") || !strcmp(t, "6.3.0 anyway") || !strcmp(t, "Install anyway") ||
           !strcmp(t, "Toch 6.3.0 installeren") || !strcmp(t, "Toch 6.3.0") || !strcmp(t, "Toch installeren");
}
static int ut_release_txt(const char * t) {
    return !strcmp(t, "Install release 6.3.0") || !strcmp(t, "Install 6.3.0") || !strcmp(t, "Install") ||
           !strcmp(t, "Installeer release 6.3.0") || !strcmp(t, "Installeer 6.3.0") || !strcmp(t, "Installeer");
}
static lv_obj_t * ut_find_label(lv_obj_t * o, const char * sub) {
    if (lv_obj_check_type(o, &lv_label_class) && ut_has(lv_label_get_text(o), sub)) return o;
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); i++) {
        lv_obj_t * r = ut_find_label(lv_obj_get_child(o, i), sub);
        if (r) return r;
    }
    return NULL;
}
static int ut_find_span(lv_obj_t * o, const char * sub) {       /* a span of a spangroup (the release notes) with `sub` */
    if (lv_obj_check_type(o, &lv_spangroup_class)) {
        for (uint32_t i = 0; i < lv_spangroup_get_child_cnt(o); i++) {
            lv_span_t * sp = lv_spangroup_get_child(o, (int32_t)i);
            if (sp && sp->txt && ut_has(sp->txt, sub)) return 1;
        }
    }
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); i++) if (ut_find_span(lv_obj_get_child(o, i), sub)) return 1;
    return 0;
}
static int ut_scrolls(lv_obj_t * o) {
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_SCROLLABLE) && lv_obj_get_scroll_bottom(o) > 0) return 1;
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); i++)
        if (ut_scrolls(lv_obj_get_child(o, i))) return 1;
    return 0;
}
static void ut_age_file(const char * path, int seconds) {   /* set a file's time to `seconds` ago */
    struct timeval tv[2];
    gettimeofday(&tv[0], NULL);
    tv[0].tv_sec -= seconds;
    tv[1] = tv[0];
    utimes(path, tv);
}
static void ut_age_log(int seconds) {      /* make the installer's log look old */
    ut_age_file(UPD_LOG_FILE, seconds);
}
/* The visible buttons lie inside the screen and do not overlap. */
static void ut_layout(const char * what) {
    int x[3][2], n = 0;
    if (UP.skip_vis)    { x[n][0] = UP.skip_x1;    x[n][1] = UP.skip_x2;    n++; }
    if (UP.apps_vis)    { x[n][0] = UP.apps_x1;    x[n][1] = UP.apps_x2;    n++; }
    if (UP.install_vis) { x[n][0] = UP.install_x1; x[n][1] = UP.install_x2; n++; }
    for (int i = 0; i + 1 < n; i++)            /* left to right */
        for (int j = i + 1; j < n; j++)
            if (x[j][0] < x[i][0]) { int t0 = x[i][0], t1 = x[i][1]; x[i][0] = x[j][0]; x[i][1] = x[j][1]; x[j][0] = t0; x[j][1] = t1; }
    int ok = 1;
    for (int i = 0; i < n; i++) {
        if (x[i][0] < 0 || x[i][1] >= DISP_HOR) ok = 0;
        if (i + 1 < n && x[i][1] >= x[i + 1][0]) ok = 0;
    }
    if (n && UP.btn_y2 >= DISP_VER) ok = 0;
    UT_CHECK(ok, "%s: the buttons fit and do not touch (%d buttons)", what, n);
}
/* The channel a Toon starts on (#190), through a settings file of its own: Stable once for a file of 1.0.55 or
 * older (they all say Beta), after that what the user chose, and Stable without a file. */
static void ut_channel_default(void) {
    char dir[] = "/tmp/sim_utchXXXXXX", cfg[64], line[1200];
    const char * d0 = getenv("TOONUI_DATA_DIR");
    char old[256] = ""; if (d0) snprintf(old, sizeof old, "%s", d0);
    static settings_t was; was = settings;
    if (!mkdtemp(dir)) { UT_CHECK(0, "no temp dir"); return; }
    setenv("TOONUI_DATA_DIR", dir, 1);
    snprintf(cfg, sizeof cfg, "%s/toonui.cfg", dir);
#define UT_CFG(txt) do { FILE * f = fopen(cfg, "w"); if (f) { fputs(txt, f); fclose(f); } settings_load(); } while (0)
    UT_CFG("language=0\nupdate_channel=1\n");
    UT_CHECK(settings.update_channel == 0, "a file of an older version with Beta: Stable");
    settings_load();
    UT_CHECK(settings.update_channel == 0, "...also when it starts again before anything was saved");
    settings.update_channel = 1; settings_save();
    settings.update_channel = 0; settings_load();
    UT_CHECK(settings.update_channel == 1, "Beta chosen after that stays");
    settings.update_channel = 0; settings_save();
    settings.update_channel = 1; settings_load();
    UT_CHECK(settings.update_channel == 0, "and so does Stable");
    UT_CFG("update_channel=0\n");
    UT_CHECK(settings.update_channel == 0, "an older file with Stable: Stable");
    unlink(cfg);
    settings_load();                                    /* a new Toon: this writes the first file */
    int ch = -1, v2 = -1;
    FILE * f = fopen(cfg, "r");
    while (f && fgets(line, sizeof line, f)) { sscanf(line, "update_channel=%d", &ch); sscanf(line, "update_channel_v2=%d", &v2); }
    if (f) fclose(f);
    UT_CHECK(settings.update_channel == 0 && ch == 0 && v2 == 1, "a new Toon: Stable, in its first file (%d, %d)", ch, v2);
#undef UT_CFG
    unlink(cfg); rmdir(dir);
    if (old[0]) setenv("TOONUI_DATA_DIR", old, 1); else unsetenv("TOONUI_DATA_DIR");
    settings = was;
}
static int ut_run(void) {
    const char * rec = getenv("TOONUI_UPDATE_TEST_DIR");   /* where settings_save() writes (set by the caller) */
    (void)rec;
    settings.language = 1;
    settings.home_light_mode = 0;
    int base_children = (int)lv_obj_get_child_cnt(lv_layer_top());
    int base_timers = 0;
    for (lv_timer_t * t = lv_timer_get_next(NULL); t; t = lv_timer_get_next(t)) base_timers++;

    fprintf(stderr, "[updtest] up to date\n");
    ut_open("ok");
    UT_CHECK(UP.open, "the screen is open");
    UT_CHECK(!UP.install_vis && !UP.apps_vis, "no Install, no apps button");
    UT_CHECK(!UP.latest_is_skipped, "the row says Latest when nothing is skipped");
    UT_CHECK(strcmp(UP.current_lbl, "You run") == 0 && strcmp(UP.latest_lbl, "Latest version") == 0,
             "labels '%s' / '%s'", UP.current_lbl, UP.latest_lbl);
    UT_CHECK(strncmp(UP.status, "Checked today ", 14) == 0, "status '%s'", UP.status);
    UT_CHECK(!UP.hdr_spinner, "no spinner when the check is done");
    UT_CHECK(strcmp(UP.current, BUILD_VERSION) == 0 && strcmp(UP.latest, BUILD_VERSION) == 0, "current and latest are the running version (%s / %s)", UP.current, UP.latest);
    UT_CHECK(!UP.seg_dis && !UP.sw_freetoon_dis && !UP.sw_apps_dis, "channel toggle and switches usable");
    UT_CHECK(UP.more_vis && ut_has(UP.notes_title, BUILD_VERSION), "notes of the running version '%s'", UP.notes_title);
    UT_CHECK(ut_has(UP.apps_line, "All apps are up to date"), "apps line '%s'", UP.apps_line);
    UT_CHECK(UP.close_enabled, "the X works");

    fprintf(stderr, "[updtest] update available\n");
    ut_open("new");
    UT_CHECK(!UP.skip_vis && UP.install_vis && !UP.apps_vis, "Install, no Skip (it is gone), no apps button");
    UT_CHECK(strcmp(UP.install_txt, "Update FreeToon") == 0, "install text '%s'", UP.install_txt);
    UT_CHECK(strcmp(UP.latest, "6.3.0") == 0, "latest 6.3.0");
    UT_CHECK(!UP.latest_is_skipped, "the row says Latest");
    UT_CHECK(ut_has(UP.notes_title, "6.3.0") && ut_has(UP.notes_body, "Update screen is full screen"), "notes of 6.3.0 '%s'", UP.notes_title);
    UT_CHECK(!UP.install_dis, "the button is usable");
    ut_layout("update");

    fprintf(stderr, "[updtest] skipped by the crash guard (toonui_good.c), screen reopened\n");
    ut_open("skip");
    UT_CHECK(!UP.skip_vis, "no Skip button for a skipped release");
    UT_CHECK(UP.install_vis && ut_anyway_txt(UP.install_txt), "'%s'", UP.install_txt);
    UT_CHECK(UP.latest_is_skipped && strcmp(UP.latest, "6.3.0") == 0 && strcmp(UP.latest_lbl, "Skipped version") == 0, "the Latest row reads '%s' 6.3.0", UP.latest_lbl);
    ut_layout("skipped");

    fprintf(stderr, "[updtest] skipped 6.3.0, now 6.4.0 is out\n");
    ut_open("newer");
    UT_CHECK(strcmp(UP.install_txt, "Update FreeToon") == 0 && !UP.latest_is_skipped, "plain Update freetoon, the row says Latest");
    UT_CHECK(strcmp(UP.latest, "6.4.0") == 0 && ut_has(UP.notes_title, "6.4.0"), "latest and notes are 6.4.0");

    fprintf(stderr, "[updtest] the check\n");
    ut_open("busy");
    UT_CHECK(strcmp(UP.status, "Checking...") == 0 && UP.hdr_spinner, "Checking... with a spinner ('%s')", UP.status);
    ut_open("fail");
    UT_CHECK(strcmp(UP.status, "Check failed - no internet") == 0 && !UP.hdr_spinner && strcmp(UP.latest, "unknown") == 0,
             "failed: '%s', latest '%s'", UP.status, UP.latest);
    ut_open("server");
    UT_CHECK(strcmp(UP.status, "No answer from GitHub, try again later") == 0 && !UP.hdr_spinner && strcmp(UP.latest, "unknown") == 0,
             "error from GitHub: '%s', latest '%s'", UP.status, UP.latest);
    settings.language = 0;
    ut_open("server");
    UT_CHECK(strcmp(UP.status, "GitHub antwoordt niet, probeer het later") == 0 && strcmp(UP.latest, "onbekend") == 0,
             "in Dutch, not cut off: '%s', latest '%s'", UP.status, UP.latest);
    ut_open("limit");
    UT_CHECK(strcmp(UP.status, "GitHub-limiet, probeer het over een uur") == 0 && strcmp(UP.latest, "onbekend") == 0,
             "GitHub refused, in Dutch: '%s', latest '%s'", UP.status, UP.latest);
    settings.language = 1;
    ut_open("limit");
    UT_CHECK(strcmp(UP.status, "GitHub limit reached, try again in an hour") == 0, "and in English: '%s'", UP.status);
    ut_open("srv_new");
    UT_CHECK(strcmp(UP.status, "No answer from GitHub, try again later") == 0 && strcmp(UP.latest, "6.3.0") == 0,
             "error from GitHub, the update found earlier is still there: '%s' '%s'", UP.status, UP.latest);
    ut_open("off");
    UT_CHECK(strcmp(UP.status, "Update checks are off") == 0, "checks off: '%s'", UP.status);
    {
        int before = update_modal_test_checks();
        ut_open("ok");
        UT_CHECK(update_modal_test_checks() == before + 1, "opening the screen starts a check");
        ut_close();
        ut_reopen("ok");
        UT_CHECK(update_modal_test_checks() == before + 2, "opening it again checks again");
        ut_close();
        before = update_modal_test_checks();
        ut_open("off");
        UT_CHECK(update_modal_test_checks() == before, "no check when update checks are off");
        ut_close();
    }

    fprintf(stderr, "[updtest] apps\n");
    ut_open("apps");
    UT_CHECK(UP.apps_vis && strcmp(UP.apps_txt, "Update all apps (2)") == 0, "'%s'", UP.apps_txt);
    UT_CHECK(!UP.install_vis && !UP.skip_vis, "no freetoon buttons");
    UT_CHECK(strncmp(UP.apps_line, "2 app updates: Sonos Player, ", 29) == 0, "apps line '%s'", UP.apps_line);   /* Toon 1 cuts the end with dots */
    ut_open("appsmany");
    UT_CHECK(strcmp(UP.apps_txt, "Update all apps (5)") == 0, "button never holds names: '%s'", UP.apps_txt);
    UT_CHECK(ut_has(UP.apps_line, "5 app updates: Sonos Player"), "line has the names (cut with dots when long): '%s'", UP.apps_line);
    ut_open("apps_new");
    UT_CHECK(UP.apps_vis && UP.install_vis, "both buttons");
    ut_layout("update and apps");
    UT_CHECK(UP.install_x2 <= DISP_HOR / 2 && UP.apps_x1 >= DISP_HOR / 2, "Update FreeToon in the FreeToon card (left), the apps button in Apps (right)");
    ut_open("apps");
    UT_CHECK(UP.apps_vis && !UP.install_vis && UP.apps_x1 >= DISP_HOR / 2, "no update: only the apps button, in Apps");
    ut_open("apps_new");

    fprintf(stderr, "[updtest] freetoon installing\n");
    ut_open("inst");
    UT_CHECK(ut_busy_txt(UP.install_txt) && UP.install_spinner, "'%s' with a spinner", UP.install_txt);
    UT_CHECK(strcmp(UP.status, "Step 3/6: Verify download") == 0, "status '%s'", UP.status);
    UT_CHECK(UP.seg_dis && UP.sw_freetoon_dis && UP.sw_apps_dis, "channel and both switches greyed out");
    UT_CHECK(!UP.install_dis && UP.close_enabled, "the busy button stays bright; the X works");
    UT_CHECK(!update_modal_test_click("beta") && !update_modal_test_click("sw_ft"), "a greyed-out control does not react");
    settings.language = 0;
    ut_open("inst");
    UT_CHECK(ut_busy_txt(UP.install_txt) && strcmp(UP.status, "Stap 3/6: Download controleren") == 0, "Dutch: '%s' / '%s'", UP.install_txt, UP.status);
    settings.language = 1;
    ut_open("instfail");
    UT_CHECK(ut_has(UP.status, "Failed at step 3: Downloaden van"), "failure shown: '%s'", UP.status);
    UT_CHECK(strcmp(UP.install_txt, "Update FreeToon") == 0 && !UP.install_spinner && !UP.install_dis && !UP.seg_dis, "buttons are back and usable");
    ut_age_log(UPD_AGE_OLD);
    ut_close();
    ut_reopen("new");
    UT_CHECK(!ut_has(UP.status, "Failed"), "an old failure is not shown any more ('%s')", UP.status);
    upd_write_log("@@STEP 2/6: Binary downloaden\n");
    ut_age_log(UPD_AGE_OLD);
    ut_close();
    ut_reopen("new");
    UT_CHECK(strcmp(UP.install_txt, "Update FreeToon") == 0, "a log nobody wrote to for minutes is not an install running");

    fprintf(stderr, "[updtest] a finished install log (the UI restarted after the install)\n");
    {
        static const char * FULL_LOG = "@@STEP 1/6: a\n@@STEP 2/6: b\n@@STEP 3/6: c\n@@STEP 4/6: d\n@@STEP 5/6: e\n@@STEP 6/6: UI herstarten\n";
        /* The new UI process sees the log of the install that restarted it, written seconds ago:
         * not an install of its own, so no restart and no locked screen. */
        ut_open("new");
        ut_close();
        upd_write_log(FULL_LOG);
        int r0 = update_modal_test_restarts();
        unlink(UPD_GUARD_FILE);
        ut_reopen("new");
        pump(300);                       /* ~5 s: longer than the restart nudge waits */
        update_modal_probe(&UP);
        UT_CHECK(update_modal_test_restarts() == r0, "an old finished log does not restart the UI again");
        UT_CHECK(strcmp(UP.install_txt, "Update FreeToon") == 0 && !UP.install_spinner && !UP.install_dis && !UP.seg_dis,
                 "and does not lock the screen ('%s')", UP.install_txt);
        UT_CHECK(!ut_has(UP.status, "Restarting"), "no 'Restarting...' ('%s')", UP.status);
        ut_close();

        /* An install started here: when it reaches step 6, the screen helps the restart along, once. */
        ut_open("new");
        upd_write_log("");
        UT_CHECK(update_modal_test_click("install"), "Install pressed");
        upd_write_log(FULL_LOG);
        r0 = update_modal_test_restarts();
        pump(300);
        update_modal_probe(&UP);
        UT_CHECK(ut_has(UP.status, "Restarting"), "started here, at step 6: '%s'", UP.status);
        UT_CHECK(update_modal_test_restarts() == r0 + 1, "one restart request (%d)", update_modal_test_restarts() - r0);
        pump(300);
        UT_CHECK(update_modal_test_restarts() == r0 + 1, "and not another one");
        ut_close();

        /* A restart that does not cure its cause must not repeat: a second install finishing within
         * two minutes (a new process, a fresh log) does not restart again... */
        ut_open("new");
        upd_write_log("");
        update_modal_test_click("install");
        upd_write_log(FULL_LOG);
        pump(300);
        UT_CHECK(update_modal_test_restarts() == r0 + 1, "no second restart within the guard time (%d)", update_modal_test_restarts() - r0);
        ut_close();
        /* ...but after it, it does. */
        ut_age_file(UPD_GUARD_FILE, 200);
        ut_open("new");
        upd_write_log("");
        update_modal_test_click("install");
        upd_write_log(FULL_LOG);
        pump(300);
        UT_CHECK(update_modal_test_restarts() == r0 + 2, "restarts again once the guard time has passed (%d)", update_modal_test_restarts() - r0);
        ut_close();
    }

    fprintf(stderr, "[updtest] an installer that died, or never started\n");
    {
        ut_open("inst");                            /* a log at step 3, written just now */
        UT_CHECK(ut_busy_txt(UP.install_txt), "a fresh running log: busy");
        ut_age_log(60);                             /* quiet for a minute, and the installer's script is gone */
        ut_close();
        ut_reopen("new");
        UT_CHECK(strcmp(UP.install_txt, "Update FreeToon") == 0 && !UP.install_spinner && !UP.install_dis,
                 "a dead installer does not lock the screen ('%s')", UP.install_txt);
        ut_close();
        FILE * sf = fopen(UPD_SCRIPT_FILE, "w");    /* the installer's script is there: it is only quiet (a long download) */
        if (sf) fclose(sf);
        ut_reopen("new");
        UT_CHECK(ut_busy_txt(UP.install_txt) && UP.install_spinner, "a quiet installer that is still there: busy");
        unlink(UPD_SCRIPT_FILE);
        ut_close();

        ut_open("new");                             /* pressed, and nothing ever shows up in the log */
        upd_write_log("");
        UT_CHECK(update_modal_test_click("install"), "Update pressed");
        ut_probe();
        UT_CHECK(strcmp(UP.status, "Starting the install...") == 0, "waiting for the installer: '%s'", UP.status);
        update_modal_test_age_install(40);
        ut_probe();
        UT_CHECK(ut_has(UP.status, "did not start"), "after the grace time: '%s'", UP.status);
        UT_CHECK(strcmp(UP.install_txt, "Update FreeToon") == 0 && !UP.install_spinner && !UP.install_dis && !UP.seg_dis,
                 "and the buttons are back");
        UT_CHECK(update_modal_test_click("install"), "pressed again");
        ut_probe();
        UT_CHECK(strcmp(UP.status, "Starting the install...") == 0 && UP.install_spinner, "the message is gone while it tries again ('%s')", UP.status);
        ut_close();
    }

    fprintf(stderr, "[updtest] a skipped release that is now the running one\n");
    {
        ut_open("new");
        ut_close();
        snprintf(settings.update_skipped_version, sizeof settings.update_skipped_version, "%s", BUILD_VERSION);
        ut_reopen("new");
        UT_CHECK(strcmp(update_modal_get_skipped_version(), "") == 0, "the skip of the running version is forgotten ('%s')", update_modal_get_skipped_version());
        UT_CHECK(!UP.latest_is_skipped && strcmp(UP.install_txt, "Update FreeToon") == 0, "and the next release is a plain update");
        ut_close();
        snprintf(settings.update_skipped_version, sizeof settings.update_skipped_version, "9.9.9");
        ut_reopen("new");
        UT_CHECK(strcmp(update_modal_get_skipped_version(), "9.9.9") == 0, "another release stays skipped");
        ut_close();
    }

    fprintf(stderr, "[updtest] a dev build\n");
    {
        ut_open("dev");
        UT_CHECK(UP.install_vis && !UP.skip_vis, "Install release, no Skip");
        UT_CHECK(ut_release_txt(UP.install_txt), "'%s'", UP.install_txt);
        UT_CHECK(strcmp(UP.latest, "6.3.0") == 0 && !UP.latest_is_skipped && strcmp(UP.latest_lbl, "Latest version") == 0,
                 "the Latest row shows the release ('%s' '%s')", UP.latest_lbl, UP.latest);
        UT_CHECK(ut_has(UP.notes_title, "6.3.0") && ut_has(UP.notes_body, "Update screen is full screen"), "and its notes");
        ut_layout("dev build");
        UT_CHECK(update_modal_test_click("install"), "Install release pressed");
        ut_probe();
        UT_CHECK(ut_busy_txt(UP.install_txt) && UP.install_spinner && UP.seg_dis, "then it is a busy button like any update");
        ut_close();
        settings.language = 0;
        ut_open("dev");
        UT_CHECK(ut_release_txt(UP.install_txt), "Dutch: '%s'", UP.install_txt);
        settings.language = 1;
        ut_close();
        /* a skip left over from earlier does not touch a dev build's button */
        ut_open("dev");
        ut_close();
        snprintf(settings.update_skipped_version, sizeof settings.update_skipped_version, "6.3.0");
        ut_reopen("dev");
        UT_CHECK(!UP.latest_is_skipped && ut_release_txt(UP.install_txt), "an old skip changes nothing ('%s')", UP.install_txt);
        ut_close();
    }

    fprintf(stderr, "[updtest] apps updating\n");
    ut_open("appsbusy");
    UT_CHECK(strcmp(UP.apps_txt, "Updating apps") == 0 && UP.apps_spinner, "'%s' with a spinner", UP.apps_txt);
    UT_CHECK(UP.seg_dis && UP.sw_freetoon_dis && UP.sw_apps_dis && !UP.apps_dis, "channel and switches greyed out, apps button bright");
    UT_CHECK(ut_has(UP.status, "Updating apps"), "status '%s'", UP.status);
    ut_open("appsbusy_new");
    UT_CHECK(UP.install_dis && !UP.apps_dis, "Install greyed out while apps update");
    UT_CHECK(!update_modal_test_click("install"), "it does not react");
    update_modal_test_hooks(1, 0, 1);
    ut_probe();
    UT_CHECK(strcmp(UP.apps_txt, "Update all apps (2)") == 0 && !UP.apps_spinner && !UP.seg_dis, "done: back to normal");
    ut_close();

    fprintf(stderr, "[updtest] pressing the buttons\n");
    ut_open("new");
    UT_CHECK(!update_modal_test_click("skip"), "there is no Skip button");
    update_modal_set_skipped_version("6.3.0");          /* what the crash guard does after a rollback */
    ut_close();
    ut_reopen("new");
    UT_CHECK(UP.latest_is_skipped && ut_anyway_txt(UP.install_txt), "a release the crash guard skipped: '%s'", UP.install_txt);
    ut_close();
    snprintf(g_update_state.latest_version, sizeof g_update_state.latest_version, "6.4.0");
    ut_reopen("new");
    UT_CHECK(!UP.latest_is_skipped && strcmp(UP.install_txt, "Update FreeToon") == 0, "a newer release is offered again");
    update_modal_set_skipped_version("");
    ut_close();

    ut_open("new");
    UT_CHECK(update_modal_test_click("install"), "Install pressed");
    ut_probe();
    UT_CHECK(ut_busy_txt(UP.install_txt) && UP.install_spinner, "at once: Updating FreeToon ('%s')", UP.install_txt);
    UT_CHECK(strcmp(UP.status, "Starting the install...") == 0, "status '%s'", UP.status);
    UT_CHECK(UP.seg_dis && UP.sw_freetoon_dis, "the rest is locked");
    upd_write_log("@@STEP 1/6: a\n@@STEP 2/6: b\n");
    ut_probe();
    UT_CHECK(strcmp(UP.status, "Step 2/6: Download binary") == 0, "log read: '%s'", UP.status);
    ut_close();
    UT_CHECK(!UP.open, "the screen can be closed during the install");
    upd_write_log("@@STEP 1/6: a\n@@STEP 2/6: b\n@@STEP 3/6: c\n@@SUB 4/12 x\n");
    ut_reopen("new");
    UT_CHECK(ut_busy_txt(UP.install_txt) && UP.install_spinner, "reopened: still Updating FreeToon");
    UT_CHECK(strcmp(UP.status, "Step 3/6: Verify download  4/12") == 0, "reopened: right step ('%s')", UP.status);
    upd_write_log("@@STEP 1/6: a\n@@STEP 2/6: b\n@@FAIL Kon nieuwste versie niet opvragen\n");
    ut_probe();
    UT_CHECK(ut_has(UP.status, "Failed at step 2") && strcmp(UP.install_txt, "Update FreeToon") == 0, "failure while open: '%s'", UP.status);
    UT_CHECK(update_modal_test_click("install"), "Install again");
    ut_probe();
    UT_CHECK(!ut_has(UP.status, "Failed") && ut_busy_txt(UP.install_txt), "the old failure is gone: '%s'", UP.status);
    ut_close();

    ut_open("apps");
    UT_CHECK(update_modal_test_click("apps"), "Update all apps pressed");
    ut_probe();
    UT_CHECK(strcmp(UP.apps_txt, "Updating apps") == 0 && UP.apps_spinner && UP.seg_dis, "Updating apps with a spinner, rest locked");
    ut_close();
    update_modal_test_hooks(1, 0, 1);

    fprintf(stderr, "[updtest] channel and switches\n");
    ut_open("ok");
    settings.update_channel = 0;
    ut_probe();
    UT_CHECK(!UP.ch_beta, "Stable is selected");
    {
        int before = update_modal_test_checks();
        g_update_state.available = 1;
        snprintf(g_update_state.latest_version, sizeof g_update_state.latest_version, "6.3.0");
        UT_CHECK(update_modal_test_click("beta"), "Beta pressed");
        ut_probe();
        UT_CHECK(settings.update_channel == 1 && UP.ch_beta, "channel is Beta, shown selected");
        UT_CHECK(update_modal_test_checks() == before + 1, "switching channel starts a new check");
        UT_CHECK(!UP.install_vis, "what the other channel found is hidden until the new check answers");
        UT_CHECK(update_modal_test_click("stable") && settings.update_channel == 0, "Stable pressed again");
        UT_CHECK(update_modal_test_checks() == before + 2, "and checks again");
        UT_CHECK(!update_modal_test_click("stable") || settings.update_channel == 0, "pressing the selected one changes nothing");
        UT_CHECK(update_modal_test_checks() == before + 2, "...and does not check");
    }
    {
        int ft = settings.auto_update_enabled, ap = settings.auto_update_apps;
        UT_CHECK(update_modal_test_click("sw_ft") && settings.auto_update_enabled == !ft, "freetoon switch changes the setting");
        UT_CHECK(update_modal_test_click("sw_apps") && settings.auto_update_apps == !ap, "apps switch changes the setting");
        settings_load();
        UT_CHECK(settings.auto_update_enabled == !ft && settings.auto_update_apps == !ap, "both are saved");
    }
    ut_close();
    ut_channel_default();

    fprintf(stderr, "[updtest] second pages\n");
    ut_open("new");
    snprintf(g_update_state.changelog + strlen(g_update_state.changelog), sizeof g_update_state.changelog - strlen(g_update_state.changelog), "\n");
    for (int i = 0; i < 40; i++) {
        size_t l = strlen(g_update_state.changelog);
        snprintf(g_update_state.changelog + l, sizeof g_update_state.changelog - l, "\n5.%d.0\n- an older fix with a line of text that is long enough to be cut or wrapped somewhere\n- another one\n", 40 - i);
    }
    int kids = (int)lv_obj_get_child_cnt(lv_layer_top());
    UT_CHECK(update_modal_test_click("more"), "More pressed");
    pump(10);
    UT_CHECK((int)lv_obj_get_child_cnt(lv_layer_top()) == kids + 1, "a full-screen notes page opens");
    lv_obj_t * notes_page = lv_obj_get_child(lv_layer_top(), lv_obj_get_child_cnt(lv_layer_top()) - 1);
    UT_CHECK(ut_find_span(notes_page, "Update screen is full screen"), "it holds the notes of 6.3.0");
    {   /* one release at a time: no way to newer ones from the newest, a button to the older 6.2.1 */
        lv_obj_t * nl = ut_find_label(notes_page, LV_SYMBOL_RIGHT), * pl = ut_find_label(notes_page, LV_SYMBOL_LEFT);
        UT_CHECK(nl && !lv_obj_has_flag(lv_obj_get_parent(nl), LV_OBJ_FLAG_HIDDEN) && ut_has(lv_label_get_text(nl), "6.2.1"),
                 "a button to the older release ('%s')", nl ? lv_label_get_text(nl) : "");
        UT_CHECK(!pl || lv_obj_has_flag(lv_obj_get_parent(pl), LV_OBJ_FLAG_HIDDEN), "no button to a newer release on the newest");
        if (nl) lv_event_send(lv_obj_get_parent(nl), LV_EVENT_CLICKED, NULL);
        pump(10);
        UT_CHECK(ut_find_span(notes_page, "Dim screen") && !ut_find_span(notes_page, "Update screen is full screen"), "the button shows 6.2.1, alone");
        pl = ut_find_label(notes_page, LV_SYMBOL_LEFT);
        UT_CHECK(pl && !lv_obj_has_flag(lv_obj_get_parent(pl), LV_OBJ_FLAG_HIDDEN) && ut_has(lv_label_get_text(pl), "6.3.0"), "and a button back to 6.3.0");
    }
    lv_obj_del(notes_page);
    pump(5);
    ut_close();

    /* A long release is not cut off: it is shown in parts, the last line is on the last part, and no part is taller than
     * LVGL can lay out. */
    ut_open("new");
    {
        size_t o = (size_t)snprintf(g_update_state.changelog, sizeof g_update_state.changelog, "6.3.0\n## New\n");
        for (int i = 0; i < 400 && o + 200 < sizeof g_update_state.changelog; i++)
            o += (size_t)snprintf(g_update_state.changelog + o, sizeof g_update_state.changelog - o,
                                  "- **Point %03d** with a line of text that is long enough to wrap on the screen of a Toon 1 at least once\n", i);
        snprintf(g_update_state.changelog + o, sizeof g_update_state.changelog - o, "- THE LAST POINT\n\n6.2.1\n- old\n");
    }
    ut_probe();
    kids = (int)lv_obj_get_child_cnt(lv_layer_top());
    UT_CHECK(update_modal_test_click("more"), "Release-notes... pressed (a release of 400 points)");
    pump(10);
    notes_page = lv_obj_get_child(lv_layer_top(), lv_obj_get_child_cnt(lv_layer_top()) - 1);
    {
        int parts = 1, found_last = 0, tallest = 0;
        for (int guard = 0; guard < 30; guard++) {
            lv_obj_update_layout(notes_page);
            for (uint32_t i = 0; i < lv_obj_get_child_cnt(notes_page); i++) {
                lv_obj_t * c = lv_obj_get_child(notes_page, i);
                if (!lv_obj_has_flag(c, LV_OBJ_FLAG_SCROLLABLE)) continue;
                int h = (int)lv_obj_get_height(c) + (int)lv_obj_get_scroll_bottom(c) + (int)lv_obj_get_scroll_top(c);
                if (h > tallest) tallest = h;
            }
            if (ut_find_span(notes_page, "THE LAST POINT")) { found_last = 1; break; }
            lv_obj_t * nl = ut_find_label(notes_page, LV_SYMBOL_RIGHT);
            if (!nl || lv_obj_has_flag(lv_obj_get_parent(nl), LV_OBJ_FLAG_HIDDEN) || ut_has(lv_label_get_text(nl), "6.2.1")) break;
            lv_event_send(lv_obj_get_parent(nl), LV_EVENT_CLICKED, NULL);
            pump(5);
            parts++;
        }
        UT_CHECK(parts > 1, "it is split in parts (%d)", parts);
        UT_CHECK(found_last, "the last point is there, on part %d", parts);
        UT_CHECK(tallest < 8000, "no part is taller than LVGL can lay out (%d px)", tallest);
        lv_obj_t * nl = ut_find_label(notes_page, LV_SYMBOL_RIGHT);
        UT_CHECK(nl && ut_has(lv_label_get_text(nl), "6.2.1"), "after the last part: the button to the older release");
    }
    lv_obj_del(notes_page);
    pump(5);
    ut_close();

    /* The install button's text fits it on one line: a long version gets a shorter text. */
    ut_open("dev");
    UT_CHECK(UP.install_fits, "'%s' fits its button", UP.install_txt);
    snprintf(g_update_state.latest_version, sizeof g_update_state.latest_version, "16.12.345-beta.12");
    ut_probe();
    UT_CHECK(UP.install_fits && UP.install_vis, "a long version: '%s' fits too", UP.install_txt);
    ut_close();
    ut_open("skip");
    UT_CHECK(UP.install_fits, "skipped by the crash guard: '%s' fits", UP.install_txt);
    ut_close();

    ut_open("apps");
    kids = (int)lv_obj_get_child_cnt(lv_layer_top());
    UT_CHECK(update_modal_test_click("appscard"), "the apps card pressed");
    pump(10);
    UT_CHECK((int)lv_obj_get_child_cnt(lv_layer_top()) == kids + 1, "the list of apps opens");
    lv_obj_t * list_page = lv_obj_get_child(lv_layer_top(), lv_obj_get_child_cnt(lv_layer_top()) - 1);
    UT_CHECK(ut_find_label(list_page, "Sonos Player") && ut_find_label(list_page, "1.0.8  >  1.0.9"), "with names and old > new version");
    UT_CHECK(ut_find_label(list_page, "NOS Teletekst") && ut_find_label(list_page, "1.0.6  >  1.0.7"), "for every app");
    lv_obj_t * bl = ut_find_label(list_page, "Update all apps (2)");
    UT_CHECK(bl != NULL, "with the button");
    if (bl) lv_event_send(lv_obj_get_parent(bl), LV_EVENT_CLICKED, NULL);
    pump(20);
    update_modal_probe(&UP);
    UT_CHECK((int)lv_obj_get_child_cnt(lv_layer_top()) == kids, "the list closes");
    UT_CHECK(strcmp(UP.apps_txt, "Updating apps") == 0 && UP.apps_spinner, "and the screen shows Updating apps");
    update_modal_test_hooks(1, 0, 1);
    ut_close();
    ut_open("ok");
    kids = (int)lv_obj_get_child_cnt(lv_layer_top());
    update_modal_test_click("appscard");
    pump(10);
    UT_CHECK((int)lv_obj_get_child_cnt(lv_layer_top()) == kids, "no apps to update: the card opens nothing");
    ut_close();

    fprintf(stderr, "[updtest] Dutch\n");
    settings.language = 0;
    ut_open("new");
    UT_CHECK(strcmp(UP.install_txt, "Update FreeToon") == 0, "'%s'", UP.install_txt);
    UT_CHECK(strncmp(UP.status, "Gecontroleerd vandaag ", 22) == 0, "'%s'", UP.status);
    UT_CHECK(strcmp(UP.current_lbl, "Je draait") == 0 && strcmp(UP.latest_lbl, "Nieuwste versie") == 0, "'%s' / '%s'", UP.current_lbl, UP.latest_lbl);
    ut_open("skip");
    UT_CHECK(ut_anyway_txt(UP.install_txt) && strcmp(UP.latest_lbl, "Overgeslagen versie") == 0, "'%s' / '%s'", UP.install_txt, UP.latest_lbl);
    ut_open("apps");
    UT_CHECK(strcmp(UP.apps_txt, "Alle apps bijwerken (2)") == 0, "'%s'", UP.apps_txt);
    settings.language = 1;

    fprintf(stderr, "[updtest] opening and closing leaks nothing\n");
    ut_close();
    pump(10);
    for (int i = 0; i < 6; i++) { ut_open("apps_new"); ut_close(); pump(5); }
    int timers = 0;
    for (lv_timer_t * t = lv_timer_get_next(NULL); t; t = lv_timer_get_next(t)) timers++;
    UT_CHECK(timers == base_timers, "timers: %d before, %d after", base_timers, timers);
    UT_CHECK((int)lv_obj_get_child_cnt(lv_layer_top()) == base_children, "top layer: %d objects before, %d after", base_children, (int)lv_obj_get_child_cnt(lv_layer_top()));
    UT_CHECK(!update_modal_probe(&UP), "closed means closed");
    fprintf(stderr, "[updtest] %d checks, %s\n", ut_checks, ut_fails ? "FAILED" : "all passed");
    return ut_fails ? 1 : 0;
}
static lv_obj_t * soak_ha_picker(void) { screen_ha_picker_open("light", NULL); return NULL; }
static lv_obj_t * soak_ext_picker_homey(void) { screen_ext_picker_open_tile(TILE_SLOT_P1_0, 2); return NULL; }   /* Integratie tile: a Homey device */

/* Page frame demos (ui_page.h): title only, and title + subtitle + three header buttons.
 * They are in the registry so the checker, the sheets and the soak cover the frame. */
#include "ui_page.h"
#include "theme.h"
#include "i18n.h"
static lv_obj_t * sim_page_body(ui_page_t * p, const char * text) {
    lv_obj_t * l = lv_label_create(p->content);
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(l, SF(18), 0);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(l, DISP_HOR - 48);
    lv_label_set_text(l, text);
    lv_obj_align(l, LV_ALIGN_TOP_LEFT, 24, 12);
    return l;
}
static lv_obj_t * sim_page_create(void) {
    ui_page_t p = ui_page_create(tr("Voorbeeldpagina", "Example page"), 0);
    sim_page_body(&p, tr("De inhoud staat onder de kop. Het kruisje rechtsboven sluit de pagina.",
                         "The content sits below the header. The cross at the top right closes the page."));
    return p.root;
}
static lv_obj_t * sim_page_btns_create(void) {
    ui_page_t p = ui_page_create(tr("Philips Hue", "Philips Hue"), 0);
    ui_page_set_subtitle(&p, tr("Verbonden met Hue Bridge (3 lampen)", "Connected to Hue Bridge (3 lamps)"));
    /* The first button added sits next to the X: this reads "All on | All off | Scan | X". */
    ui_page_add_button(&p, tr("Scan", "Scan"), NULL, NULL);
    ui_page_add_button(&p, tr("Alles uit", "All off"), NULL, NULL);
    ui_page_add_button(&p, tr("Alles aan", "All on"), NULL, NULL);
    sim_page_body(&p, tr("Drie knoppen links van het kruisje; de titel stopt voor de eerste.",
                         "Three buttons left of the cross; the title stops before the first one."));
    return p.root;
}

/* Overlay pages (screen_waste_show / screen_calendar_show) sit on lv_layer_top(): show one over a blank screen. */
extern void screen_waste_show(void);
extern void screen_calendar_show(void);
static lv_obj_t * sim_waste_overlay(void) { lv_obj_t * s = lv_obj_create(NULL); screen_waste_show(); return s; }
static lv_obj_t * sim_calendar_overlay(void) { lv_obj_t * s = lv_obj_create(NULL); screen_calendar_show(); return s; }

/* Settings windows (modal_open): the Settings screen with one window open on the top layer.
 * Flag SCR_WINDOW: `all` renders them only with SIM_WINDOWS=1 (so the CI layout matrix keeps
 * its scope); `toonui-sim win_<name> out.ppm` always works. render_one() closes them again. */
/* SIM_WIN_SCROLL=<px>: scroll the open window's body down, to see rows below the fold. */
extern lv_obj_t * cur_modal;
static void sim_win_scroll(void) {
    const char * v = getenv("SIM_WIN_SCROLL");
    if (!v || !cur_modal) return;
    lv_obj_t * body = lv_obj_get_child(cur_modal, 0);
    if (body) { lv_obj_update_layout(body); lv_obj_scroll_to_y(body, atoi(v), LV_ANIM_OFF); }
}
#define SIM_WIN(fn) extern void fn(lv_event_t * e); \
    static lv_obj_t * sim_win_##fn(void) { lv_obj_t * s = screen_settings_create(); fn(NULL); sim_win_scroll(); return s; }
#include "ui_form.h"
extern lv_obj_t * modal_open(const char * title, int panel_h);
static lv_obj_t * sim_win_formgrid(void) {   /* the gallery of the ui_form parts */
    lv_obj_t * s = screen_settings_create();
    ui_form_gallery(modal_open("formgrid", 0));
    sim_win_scroll();
    return s;
}
SIM_WIN(open_web_modal)          SIM_WIN(open_pin_settings_modal)  SIM_WIN(open_anim_modal)
SIM_WIN(open_calendar_modal)     SIM_WIN(open_boiler_remote_modal) SIM_WIN(open_client_modal)
SIM_WIN(open_domoticz)           SIM_WIN(open_homey)               SIM_WIN(open_hue)
SIM_WIN(open_display_modal)      SIM_WIN(open_weather_modal)       SIM_WIN(open_waste_modal)
SIM_WIN(open_ketel_modal)         SIM_WIN(open_vent_homey_modal)
SIM_WIN(open_cameras_modal)      SIM_WIN(open_stekkers_modal) SIM_WIN(open_ventilatie_modal) SIM_WIN(open_ha_entities_modal)   SIM_WIN(open_mqtt_modal)
SIM_WIN(open_meters_modal)       SIM_WIN(open_water_modal)          SIM_WIN(open_zon_modal)
SIM_WIN(open_news_modal)         SIM_WIN(open_news_add_modal)   SIM_WIN(open_news_known_modal)   SIM_WIN(open_notify_modal)        SIM_WIN(open_sound_modal)
SIM_WIN(open_telegram_modal)
SIM_WIN(open_uimode_modal)         SIM_WIN(open_vnc_modal)           SIM_WIN(open_info_modal)
SIM_WIN(open_restart_confirm)
SIM_WIN(open_restart_after_change)
extern void settings_restart_sim_ask(void);
static lv_obj_t * sim_win_restart_ask(void) {   /* the question before a reboot */
    lv_obj_t * s = screen_settings_create(); open_restart_confirm(NULL); settings_restart_sim_ask(); return s;
}
/* The Agenda add and edit windows, on top of the Agenda window (as from its buttons). Edit: a link calendar. */
extern void open_cal_add_modal(lv_event_t * e);
extern void open_cal_edit_modal(int feed);
static lv_obj_t * sim_win_cal_add(void) {
    lv_obj_t * s = screen_settings_create(); open_calendar_modal(NULL); open_cal_add_modal(NULL); sim_win_scroll(); return s;
}
static void prep_cal_feed(void) {
    if (calendar_ics_count() < 1) calendar_ics_add("https://calendar.example.org/werk/basic.ics");
}
static lv_obj_t * sim_win_cal_edit(void) {
    lv_obj_t * s = screen_settings_create(); open_calendar_modal(NULL); open_cal_edit_modal(1); sim_win_scroll(); return s;
}
extern void settings_weather_sim_tab(int i);
extern void open_weather_picker(lv_event_t * e);
static lv_obj_t * sim_win_weather_place(void) {
    lv_obj_t * s = screen_settings_create(); open_weather_modal(NULL); settings_weather_sim_tab(1); return s;
}
static lv_obj_t * sim_win_weather_picker(void) {
    lv_obj_t * s = screen_settings_create();
    snprintf(settings.weather_location, sizeof settings.weather_location, "Utrecht");
    open_weather_modal(NULL); settings_weather_sim_tab(1); open_weather_picker(NULL); return s;
}
/* WiFi: the share window (QR) and the guest network windows. */
#include "tile_wifiqr.h"
extern void settings_wifiguest_sim_pick(int row);
/* The share window is no Settings window: nothing saves what these set up, so they save it themselves (savetest). */
static lv_obj_t * sim_wifi_share_own(void)   { settings.wifiqr_mode = 0; settings_save(); lv_obj_t * s = screen_settings_create(); wq_show_big(); return s; }
static lv_obj_t * sim_wifi_share_guest(void) {
    snprintf(settings.wifiqr_ssid, sizeof settings.wifiqr_ssid, "Huis-Gast");
    snprintf(settings.wifiqr_pass, sizeof settings.wifiqr_pass, "welkom2024");
    settings.wifiqr_sec = 0; settings.wifiqr_mode = 1;
    settings_save();
    lv_obj_t * s = screen_settings_create(); wq_show_big(); return s;
}
static lv_obj_t * sim_wifi_share_none(void) {
    settings.wifiqr_ssid[0] = 0; settings.wifiqr_mode = 1;
    settings_save();
    lv_obj_t * s = screen_settings_create(); wq_show_big(); return s;
}
extern void settings_wifiguest_sim_open_pick(void);
extern void settings_wifiguest_sim_fill(const char * pass);
static lv_obj_t * sim_win_wifi_guest(void) {
    settings.wifiqr_ssid[0] = 0; settings.wifiqr_pass[0] = 0; settings.wifiqr_sec = 0; settings.wifiqr_hidden = 0;
    lv_obj_t * s = screen_settings_create(); screen_settings_open_wifiqr_modal(); return s;
}
static lv_obj_t * sim_win_wifi_guest_set(void) {          /* a network picked from the list, with a password */
    lv_obj_t * s = sim_win_wifi_guest();
    settings_wifiguest_sim_open_pick(); settings_wifiguest_sim_pick(0); settings_wifiguest_sim_fill("welkom2024");
    return s;
}
static lv_obj_t * sim_win_wifi_guest_hidden(void) {       /* "my network is hidden": the security is chosen by hand */
    lv_obj_t * s = sim_win_wifi_guest();
    settings_wifiguest_sim_open_pick(); settings_wifiguest_sim_pick(-1);
    return s;
}
static lv_obj_t * sim_win_wifi_pick(void) {
    lv_obj_t * s = sim_win_wifi_guest(); settings_wifiguest_sim_open_pick(); return s;
}
/* The small windows with the function switched on (the plain win_* shows them off, so dimmed), and Ventilatie via Homey with
 * a few fake Homey switches. */
#include "homey.h"
extern void open_vent_homey_modal(lv_event_t * e);
static lv_obj_t * sim_win_sound_on(void)  { settings.sound_enabled = 1; lv_obj_t * s = screen_settings_create(); open_sound_modal(NULL); return s; }
static lv_obj_t * sim_win_notify_on(void) {
    settings.notify_enabled = 1; snprintf(settings.notify_token, sizeof settings.notify_token, "k7Qp2xN9vB3m");
    lv_obj_t * s = screen_settings_create(); open_notify_modal(NULL); return s;
}
/* The first label under obj with exactly this text (ext-color-test). */
static lv_obj_t * ect_find_label(lv_obj_t * obj, const char * text) {
    if (lv_obj_check_type(obj, &lv_label_class) && !strcmp(lv_label_get_text(obj), text)) return obj;
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(obj); i++) {
        lv_obj_t * f = ect_find_label(lv_obj_get_child(obj, (int32_t)i), text);
        if (f) return f;
    }
    return NULL;
}
/* The dropdown under obj whose choices start with `pre` (hue-tile-test). */
static lv_obj_t * htt_find_dd(lv_obj_t * obj, const char * pre) {
    if (lv_obj_check_type(obj, &lv_dropdown_class)) return strncmp(lv_dropdown_get_options(obj), pre, strlen(pre)) ? NULL : obj;
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(obj); i++) {
        lv_obj_t * f = htt_find_dd(lv_obj_get_child(obj, (int32_t)i), pre);
        if (f) return f;
    }
    return NULL;
}
static double nt_now_ms(void);
/* "stats-sun-test [dir]": Statistieken > Elektriciteit > Uren with Lijn, for a house with solar panels (#146): the house's
 * own use with the sun, for every kind of meter; and the chart as before without panels, with a home battery or with a
 * meter that does not measure what goes back. 0 = pass. */
static int sst_n, sst_fail;
static void sst_check(int ok, const char * where, const char * what) {
    sst_n++;
    if (!ok) { sst_fail++; printf("[stats-sun] FAIL %s: %s\n", where, what); }
}
static lv_obj_t * sst_prefix(lv_obj_t * o, const char * pre) {      /* the visible label that starts with pre */
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return NULL;
    if (lv_obj_check_type(o, &lv_label_class) && !strncmp(lv_label_get_text(o), pre, strlen(pre))) return o;
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); i++) { lv_obj_t * r = sst_prefix(lv_obj_get_child(o, (int32_t)i), pre); if (r) return r; }
    return NULL;
}
static void sst_open(int kind, int winter, int metric, int back) {
    static lv_obj_t * scr;                 /* the page is kept: a new one after deleting it */
    prep_stats_sun();
    g_sun_kind = kind; g_sun_winter = winter;
    stats_sim_uren(metric, back);
    lv_obj_t * tmp = lv_obj_create(NULL);
    lv_scr_load(tmp);
    if (scr) lv_obj_del(scr);
    scr = screen_stats_create();
    lv_scr_load(scr); pump(20);
    lv_obj_del(tmp);
}
static int sim_stats_sun_test(const char * dir) {
    char first[160] = "";
    const char * huis = tr("Huis ", "Home "), * nu = tr("Huis nu", "Home now");
    ui_init();
    static const struct { const char * name; int kind, winter; } M[] = {
        { "a P1 meter (one net value)", SUN_NET, 0 }, { "import and export apart", SUN_SPLIT, 0 }, { "a winter day", SUN_NET, 1 },
    };
    for (int i = 0; i < 3; i++) {
        sst_open(M[i].kind, M[i].winter, 0, 0);
        lv_obj_t * s = lv_scr_act(), * c = stats_sim_curve(), * leg = sst_prefix(s, tr("Huis 1", "Home 1"));
        sst_check(c && !lv_obj_has_flag(c, LV_OBJ_FLAG_HIDDEN) && lv_obj_get_height(c) == SY(280) + SC_KEY_H, M[i].name, "the curve with its key");
        sst_check(ect_find_label(s, nu) != NULL, M[i].name, "the value is the house's");
        sst_check(leg != NULL && strstr(lv_label_get_text(leg), tr("zelf gebruikt: ", "used at home: ")), M[i].name, "the totals of the day");
        if (!leg) continue;
        lv_area_t a, b; lv_obj_get_coords(leg, &a);
        lv_obj_t * chk = sst_prefix(s, tr("Grafiek nakijken", "Check the chart"));
        if (chk) { lv_obj_get_coords(lv_obj_get_parent(chk), &b); sst_check(a.y2 < b.y1, M[i].name, "the totals stay above the button"); }
        if (!i) snprintf(first, sizeof first, "%s", lv_label_get_text(leg));
        if (i == 1) sst_check(!strcmp(first, lv_label_get_text(leg)), M[i].name, "the same totals as with one net value");
        if (i == 2) sst_check(strcmp(first, lv_label_get_text(leg)) != 0, M[i].name, "other totals");
        if (dir) { char p[300]; snprintf(p, sizeof p, "%s/statssun_%d.ppm", dir, i); dump_ppm(p); }
        /* a tap on the curve, on the left and on the right */
        lv_obj_get_coords(c, &a);
        for (int k = 1; k <= 3; k += 2) {
            tap_x = a.x1 + lv_area_get_width(&a) * k / 4; tap_y = (a.y1 + a.y2) / 2; tap_pressed = 1; pump(4); tap_pressed = 0; pump(8);
            if (dir && !i) { char p[300]; snprintf(p, sizeof p, "%s/statssun_tap%d.ppm", dir, k); dump_ppm(p); }
        }
        sst_check(lv_scr_act() == s, M[i].name, "a tap stays on the page");
    }
    sst_open(SUN_NET, 0, 0, 2);
    sst_check(ect_find_label(lv_scr_act(), tr("Piek van het huis", "Peak of the home")) != NULL, "two days back", "the house's peak");
    /* the other charts are as they were */
    static const struct { const char * name; int kind, metric; } O[] = {
        { "no panels", SUN_NO_PANELS, 0 }, { "a meter without export", SUN_NO_EXPORT, 0 }, { "the tab Zon", SUN_NET, 1 }, { "a home battery", SUN_NET, 0 },
    };
    for (int i = 0; i < 4; i++) {
        if (i == 3) snprintf(settings.eflow_bat, sizeof settings.eflow_bat, "ha:sensor.battery_power");
        sst_open(O[i].kind, 0, O[i].metric, 0);
        lv_obj_t * s = lv_scr_act(), * c = stats_sim_curve();
        sst_check(c && !lv_obj_has_flag(c, LV_OBJ_FLAG_HIDDEN) && lv_obj_get_height(c) == SY(280), O[i].name, "the curve without a key");
        sst_check(ect_find_label(s, tr("Huidig", "Current")) != NULL && !ect_find_label(s, nu) && !sst_prefix(s, huis), O[i].name, "nothing about the house");
    }
    settings.eflow_bat[0] = 0;
    /* the drawing time, next to the chart as before (no check: it depends on the computer) */
    double ms[2];
    for (int k = 0; k < 2; k++) {
        sst_open(k ? SUN_NET : SUN_NO_PANELS, 0, 0, 0);
        double t = nt_now_ms();
        for (int i = 0; i < 50; i++) { lv_obj_invalidate(stats_sim_curve()); lv_refr_now(NULL); }
        ms[k] = (nt_now_ms() - t) / 50;
    }
    printf("[stats-sun] drawing: %.2f ms, %.2f ms without the sun\n", ms[1], ms[0]);
    sst_open(SUN_NET, 0, 0, 0);
    sst_check(ect_find_label(lv_scr_act(), nu) != NULL, "the battery is gone", "the house again");
    stats_sim_flow = NULL;
    printf("[stats-sun] %d checks, %d failed\n", sst_n, sst_fail);
    return sst_fail ? 1 : 0;
}
/* "day-totals-test [dir]": today's totals of the house and the panels on the Energie tile (#147), in tiles of several
 * sizes, with and without the gas line, the price and the bars. The line is there when it fits, and then it touches
 * nothing: not the title, the round buttons, the price, the bars or the gas line. 0 = pass. */
static int dtt_n, dtt_fail;
static void dtt_check(int ok, const char * where, const char * what) {
    dtt_n++;
    if (!ok) { dtt_fail++; printf("[day-totals] FAIL %s: %s\n", where, what); }
}
static int dtt_shown(lv_obj_t * o) { return o && !lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN); }
/* the visible label on the tile whose text has `part` */
static lv_obj_t * dtt_label(lv_obj_t * tile, const char * part) {
    for (uint32_t i = 0; tile && i < lv_obj_get_child_cnt(tile); i++) {
        lv_obj_t * o = lv_obj_get_child(tile, (int32_t)i);
        if (lv_obj_check_type(o, &lv_label_class) && dtt_shown(o) && strstr(lv_label_get_text(o), part)) return o;
    }
    return NULL;
}
static lv_obj_t * dtt_home(const char * tile, int bars, int gas, int price, const char * tot) {
    const char * dd = getenv("TOONUI_DATA_DIR");
    char p[300];
    snprintf(p, sizeof p, "%s/toonui_layout.cfg", dd && dd[0] ? dd : ".");
    FILE * f = fopen(p, "w");
    if (f) { fprintf(f, "tile=1,0,0,0,4,6,1,-1\ntile=%d,0,%s,1,-1\ntile=2,0,0,6,12,2,1,-1\n", LT_ENERGY, tile); fclose(f); }
    layout_load_named("");
    settings.energy_tile_bars = bars;
    settings.dyn_elec = price;
    settings.energy_source = 1;
    settings.enable_p1_elec = 1;
    hw_state.connected_p1 = 1;
    hw_state.power_w = 1412.0f;
    hw_state.gas_m3 = gas ? 1234.5f : 0;
    setenv("SIM_DAYTOT", tot, 1);
    screen_home_destroy();
    lv_scr_load(screen_home_create()); pump(80);
    lv_obj_t * t = ect_find_label(lv_scr_act(), tr("Energie", "Energy"));
    return t ? lv_obj_get_parent(t) : NULL;
}
static int dtt_hit(lv_obj_t * a, int cut, lv_obj_t * b) {       /* a (without its top `cut` px) and b share a pixel */
    if (!dtt_shown(a) || !dtt_shown(b)) return 0;
    lv_area_t x, y;
    lv_obj_get_coords(a, &x); lv_obj_get_coords(b, &y);
    x.y1 += cut;
    return x.x1 <= y.x2 && y.x1 <= x.x2 && x.y1 <= y.y2 && y.y1 <= x.y2;
}
static int sim_daytot_test(const char * dir) {
#ifdef TOON1
#define T1T2(a, b) (a)
#else
#define T1T2(a, b) (b)
#endif
    static const struct { const char * name, * tile; int bars, gas, price, want; } C[] = {
        { "3x2 with gas",            "9,0,3,2", 1, 1, 0, T1T2(0, 1) },     /* the default place, under the round buttons */
        { "3x2 without gas",         "9,0,3,2", 1, 0, 0, 1 },
        { "3x2 gas and price",       "9,0,3,2", 1, 1, 1, 0 },
        { "3x2 in the second row",   "9,2,3,2", 1, 1, 0, 1 },
        { "3x3 with gas",            "9,0,3,3", 1, 1, 0, 1 },
        { "2x2",                     "9,2,2,2", 0, 0, 0, 0 },
        { "4x3 with everything",     "8,0,4,3", 1, 1, 1, 1 },
        { "4x3 without bars",        "8,3,4,3", 0, 1, 0, 1 },
        { "6x4 with everything",     "6,0,6,4", 1, 1, 1, 1 },
        { "6x1",                     "6,0,6,1", 1, 1, 0, 0 },
    };
    const char * word = tr("zon ", "sun ");
    extern void ep_sim_seed(int extreme);
    ep_sim_seed(0);
    settings.energy_tile_totals = 1;
    settings.energy_nilm_label = 0;
    float u[24], pr[24];
    for (int h = 0; h < 24; h++) { u[h] = 0.4f; pr[h] = h > 8 && h < 17 ? 1.2f : 0; }
    hb_sim_set(HB_V_USE, u); hb_sim_set(HB_V_PROD, pr);
    ui_init();
    for (size_t i = 0; i < sizeof C / sizeof C[0]; i++) {
        lv_obj_t * t = dtt_home(C[i].tile, C[i].bars, C[i].gas, C[i].price, "28.4,15.1");
        dtt_check(t != NULL, C[i].name, "the Energie tile is there");
        if (!t) continue;
        if (dir) { char p[300]; snprintf(p, sizeof p, "%s/daytot_%d.ppm", dir, (int)i); dump_ppm(p); }
        lv_obj_t * tot = dtt_label(t, word), * watts = dtt_label(t, " W"), * gas = dtt_label(t, "Gas "), * price = dtt_label(t, "\u20ac");
        dtt_check(!!tot == C[i].want, C[i].name, C[i].want ? "today's totals are on the tile" : "no room: no totals");
        dtt_check(watts != NULL && !!gas == C[i].gas && !!price == C[i].price, C[i].name, "the watts, gas and price as set");
        if (!tot || !watts) continue;
        lv_area_t a, c, w;
        lv_obj_get_coords(tot, &a); lv_obj_get_content_coords(t, &c); lv_obj_get_coords(watts, &w);
        dtt_check(a.x1 >= c.x1 - 6 && a.x2 <= c.x2 + 6 && a.y1 >= c.y1 && a.y2 <= c.y2, C[i].name, "the totals are inside the tile");
        lv_obj_t * title = ect_find_label(t, tr("Energie", "Energy")), * chart = NULL;
        for (uint32_t k = 0; k < lv_obj_get_child_cnt(t); k++) {
            lv_obj_t * o = lv_obj_get_child(t, (int32_t)k);
            if (!lv_obj_check_type(o, &lv_label_class) && dtt_shown(o) && lv_obj_get_style_align(o, 0) == LV_ALIGN_BOTTOM_MID) { chart = o; break; }
        }
        int blank = lv_font_get_line_height(lv_obj_get_style_text_font(watts, 0)) / 5;       /* above the digits */
        dtt_check(!dtt_hit(tot, 0, gas) && !dtt_hit(tot, 0, price) && !dtt_hit(tot, 0, title), C[i].name, "the totals touch no other line");
        dtt_check(!dtt_hit(tot, 0, chart), C[i].name, "the bars do not run through the totals");
        dtt_check(!dtt_hit(watts, blank, title) && w.y1 + blank >= (w.x2 > DISP_HOR - 240 ? 58 : 0), C[i].name, "the watts are clear of the title and the round buttons");
        pump(60);
        lv_area_t a2; lv_obj_get_coords(tot, &a2);
        dtt_check(dtt_shown(tot) && !memcmp(&a, &a2, sizeof a), C[i].name, "they stay where they are");
    }
    /* what is said when not everything is known, and off */
    lv_obj_t * t = dtt_home("6,0,6,4", 1, 1, 0, "8.4,5.1");
    dtt_check(dtt_label(t, tr("Vandaag: huis 8,4 kWh, zon 5,1 kWh", "Today: home 8.4 kWh, sun 5.1 kWh")) != NULL, "a big tile", "the full text");
    setenv("SIM_DAYTOT", "-1,5.1", 1); pump(60);
    dtt_check(dtt_label(t, tr("Zon vandaag 5,1 kWh", "Sun today 5.1 kWh")) != NULL && !dtt_label(t, tr("huis", "home")), "the house is not known", "only the panels");
    setenv("SIM_DAYTOT", "-1,-1", 1); pump(60);
    dtt_check(!dtt_label(t, word) && !dtt_label(t, tr("Zon ", "Sun ")), "nothing known", "no line");
    setenv("SIM_DAYTOT", "8.4,5.1", 1); pump(60);
    dtt_check(dtt_label(t, word) != NULL, "known again", "the line is back");
    hw_state.connected_p1 = 0; pump(60);
    dtt_check(!dtt_label(t, word), "the meter is offline", "no line");
    hw_state.connected_p1 = 1; pump(60);
    dtt_check(dtt_label(t, word) != NULL, "the meter is back", "the line too");
    /* the switch: Scherm > Verbruik */
    extern lv_obj_t * settings_display_sim_obj(int which);
    extern void settings_display_sim_tab(int i);
    extern void settings_display_sim_click(int which);
    open_display_modal(NULL); pump(5);
    settings_display_sim_tab(3); pump(5);
    if (dir) { char p[300]; snprintf(p, sizeof p, "%s/daytot_settings.ppm", dir); dump_ppm(p); }
    settings_display_sim_click(14);
    dtt_check(!settings.energy_tile_totals, "Scherm > Verbruik", "the switch turns it off");
    t = dtt_home("6,0,6,4", 1, 1, 0, "8.4,5.1");
    dtt_check(t && !dtt_label(t, word), "off", "no line on the tile");
    settings.energy_tile_totals = 1; settings_save(); settings.energy_tile_totals = 0; settings_load();
    dtt_check(settings.energy_tile_totals == 1, "the settings file", "the choice is kept");
#undef T1T2
    printf("[day-totals] %d checks, %d failed\n", dtt_n, dtt_fail);
    return dtt_fail ? 1 : 0;
}
/* "dim-bars-test [dir]": the usage bars of the dim screen, lying and standing (#189): delivering back, the day totals of
 * the panels and the water, and the line for a normal day. 0 = pass. */
extern lv_obj_t * screen_dim_sim_bar(int i, int what);
extern void screen_dim_sim_forget(void);
static int dbt_n, dbt_fail;
#define DBT(c, ...) do { dbt_n++; if (!(c)) { dbt_fail++; printf("[dim-bars] FAIL %s: ", vert ? "standing" : "lying"); printf(__VA_ARGS__); printf("\n"); } } while (0)
/* where the line stands on the bar, in thousandths; -1 = not shown */
static int dbt_mark(int i, int vert) {
    lv_obj_t * m = screen_dim_sim_bar(i, vert ? 5 : 2);
    if (lv_obj_has_flag(m, LV_OBJ_FLAG_HIDDEN)) return -1;
    lv_area_t a, b, t;
    lv_obj_get_coords(m, &a);
    lv_obj_get_coords(screen_dim_sim_bar(i, vert ? 4 : 0), &b);
    lv_obj_get_coords(screen_dim_sim_bar(i, vert ? 8 : 0), &t);
    if (vert) return (b.y2 + 1 - (a.y1 + 2)) * 1000 / (b.y2 + 1 - t.y1);
    return (a.x1 + 2 - b.x1) * 1000 / lv_area_get_width(&b);
}
static int dbt_near(int a, int b) { return a >= b - 12 && a <= b + 12; }
static int dbt_says(int i, int vert, const char * val, const char * unit) {
    char both[40];
    const char * t = lv_label_get_text(screen_dim_sim_bar(i, vert ? 6 : 3)), * u = vert && screen_dim_sim_bar(i, 7) ? lv_label_get_text(screen_dim_sim_bar(i, 7)) : NULL;
    snprintf(both, sizeof both, "%s %s", val, unit);
    int ok = u ? !strcmp(t, val) && !strncmp(u, unit, strlen(unit)) : strstr(t, both) != NULL;
    if (!ok) printf("[dim-bars]   \"%s\" \"%s\" is not %s %s\n", t, u ? u : "", val, unit);
    return ok;
}
static uint32_t dbt_col(int i, int vert) { return lv_color_to32(lv_obj_get_style_bg_color(screen_dim_sim_bar(i, vert ? 4 : 1), 0)) & 0xffffff; }
static int sim_dimbars_test(const char * dir) {
    enum { PWR, GAS, SOL, EDAY, SDAY, WATER };
    static const int BL[6] = { DB_ENERGY, DB_GAS, DB_SOLAR, DB_EDAY, DB_SDAY, DB_WATER };
    setenv("SIM_DAYTOT", "8.4,5.1,4.4,1.1", 1);
    setenv("SIM_DAYAVG", "9,7.5,3.1,0.24", 1);              /* a new variable before the thread of the water starts: it reads TZ */
    { int vert = 0; DBT(settings.dim_avg_mark == 0, "the line for a normal day is off at first"); }
    settings.show_dim_bars = 1; settings.dim_avg_mark = 1;
    settings.dim_gas_max_m3 = 5; settings.dim_elec_max_kwh = 15;
    settings.energy_source = 0;
    hw_state.connected_p1 = 0;
    meter_state.connected = 1;
    settings.water_src = 1; settings.enable_p1_water = 1; hw_state.connected_water = 1; hw_state.water_total_m3 = 100;
    (void)energy_water_today_m3();                          /* the counter at 00:00 */
    for (int vert = 0; vert < 2; vert++) {
        settings.dim_bars_vertical = vert;
        for (int i = 0; i < DB_COUNT; i++) g_dim_blocks[i].visible = 0;
        for (int i = 0; i < 6; i++) g_dim_blocks[BL[i]] = vert ? (dim_block_t){ i * 2, 2, i == 5 ? 2 : 1, 4, 1 } : (dim_block_t){ (i % 3) * 4, 3 + i / 3 * 2, 3, 1, 1 };
        setenv("SIM_DAYAVG", "9,7.5,3.1,0.24", 1);
        meter_state.power_w = -1850; meter_state.elec_today_kwh = 4.5f; meter_state.gas_today_m3 = 3.0f;
        screen_dim_sim_forget();
        lv_scr_load(screen_dim_create()); pump(70);
        if (dir) { char p[300]; snprintf(p, sizeof p, "%s/dimbars_%d.ppm", dir, vert); dump_ppm(p); }
        DBT(dbt_says(PWR, vert, "-1.85", "kW"), "delivering back 1850 W");
        DBT(dbt_col(PWR, vert) == (lv_color_to32(lv_color_hex(0x3ccf7a)) & 0xffffff), "delivering back: green, not %06x", (unsigned)dbt_col(PWR, vert));
        if (!vert) DBT(lv_obj_get_width(screen_dim_sim_bar(PWR, 1)) > 20, "delivering back: a bar");
        DBT(dbt_says(EDAY, vert, "4.50", "kWh") && dbt_says(GAS, vert, "3.00", "m\u00b3") && dbt_says(SDAY, vert, "5.10", "kWh"), "the day totals");
        DBT(dbt_mark(PWR, vert) < 0 && dbt_mark(SOL, vert) < 0, "no line on the power of now");
        DBT(dbt_near(dbt_mark(EDAY, vert), 600), "normal 9 of 15 kWh: %d", dbt_mark(EDAY, vert));
        DBT(dbt_near(dbt_mark(GAS, vert), 800), "normal 7.5 m3, more than the bar of 5: the bar is longer: %d", dbt_mark(GAS, vert));
        if (!vert) DBT(dbt_near(lv_obj_get_width(screen_dim_sim_bar(GAS, 1)) * 1000 / lv_obj_get_width(screen_dim_sim_bar(GAS, 0)), 320), "3 m3 on that bar");
        DBT(dbt_near(dbt_mark(SDAY, vert), 500) && dbt_near(dbt_mark(WATER, vert), 500), "panels and water: normal is halfway: %d %d", dbt_mark(SDAY, vert), dbt_mark(WATER, vert));
        int l = (int)(energy_water_today_m3() * 1000 + 0.5f); char lt[16]; snprintf(lt, sizeof lt, "%d", l);
        DBT(l >= 0 && dbt_says(WATER, vert, lt, "L"), "water of today");
        for (int i = 0; i < 6; i++) {                       /* nothing sticks out of its block */
            lv_area_t m, p;
            lv_obj_t * o = screen_dim_sim_bar(i, vert ? 5 : 2);
            lv_obj_get_coords(o, &m); lv_obj_get_coords(lv_obj_get_parent(o), &p);
            DBT(lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN) || (m.x1 >= p.x1 && m.x2 <= p.x2 && m.y1 >= p.y1 && m.y2 <= p.y2), "bar %d: the line is inside the block", i);
        }
        settings.dim_avg_mark = 0; pump(70);                /* the line switched off (#198) */
        DBT(dbt_mark(EDAY, vert) < 0 && dbt_mark(GAS, vert) < 0 && dbt_mark(SDAY, vert) < 0 && dbt_mark(WATER, vert) < 0, "the line is off: none");
        if (!vert) {
            DBT(dbt_near(lv_obj_get_width(screen_dim_sim_bar(GAS, 1)) * 1000 / lv_obj_get_width(screen_dim_sim_bar(GAS, 0)), 600), "the line is off: 3 m3 on the bar of 5 that was chosen");
            DBT(dbt_near(lv_obj_get_width(screen_dim_sim_bar(SDAY, 1)) * 1000 / lv_obj_get_width(screen_dim_sim_bar(SDAY, 0)), 822), "the line is off: a full bar of the panels is still twice a normal day");
        }
        if (dir) { char p[300]; snprintf(p, sizeof p, "%s/dimbars_%d_off.ppm", dir, vert); dump_ppm(p); }
        settings.dim_avg_mark = 1; pump(70);
        DBT(dbt_mark(EDAY, vert) > 0 && dbt_mark(GAS, vert) > 0, "the line is on again");
        meter_state.power_w = -30; pump(70);
        DBT(dbt_says(PWR, vert, "-30", "W"), "delivering back 30 W");
        meter_state.power_w = 850; pump(70);
        DBT(dbt_says(PWR, vert, "850", "W") && dbt_col(PWR, vert) == (lv_color_to32(lv_color_hex(vert ? 0x689F38 : 0xffffff)) & 0xffffff), "using 850 W: as before");
        setenv("SIM_DAYAVG", "-1,-1,-1,-1", 1); setenv("SIM_DAYTOT", "-1,-1", 1); pump(70);
        DBT(dbt_mark(EDAY, vert) < 0 && dbt_mark(GAS, vert) < 0 && dbt_mark(SDAY, vert) < 0 && dbt_mark(WATER, vert) < 0, "a normal day is not known: no lines");
        DBT(dbt_says(SDAY, vert, "--", "kWh"), "the panels are not known");
        setenv("SIM_DAYAVG", "9,7.5,3.1,0.24", 1); pump(70);
        DBT(dbt_mark(SDAY, vert) < 0 && dbt_mark(EDAY, vert) > 0, "no value: no line either");
        setenv("SIM_DAYTOT", "8.4,5.1,4.4,1.1", 1);
        settings.show_dim_bars = 0; pump(70);
        for (int i = 0; i < 6; i++) for (int k = 0; k < 9; k++) {
            lv_obj_t * o = screen_dim_sim_bar(i, k);
            if (k != 1 && o) DBT(lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN), "bars off: %d %d is hidden", i, k);
        }
        settings.show_dim_bars = 1;
    }
    printf("[dim-bars] %d checks, %d failed\n", dbt_n, dbt_fail);
    return dbt_fail ? 1 : 0;
}
/* Two fake Homey devices for the Integratie tiles' colour by state (SIM_EXT_COLOR, ext-color-test):
 * "gd" Garagedeur, a contact sensor (open = 1), and "lamp" Lamp keuken (on). Homey is not polled. */
static void sim_ext_color_devices(int open) {
    memset(&homey_state, 0, sizeof homey_state);
    hy_dev_t * d = &homey_state.dev[0];
    snprintf(d->id, sizeof d->id, "gd"); snprintf(d->name, sizeof d->name, "Garagedeur");
    d->available = 1; d->ncap = 1; snprintf(d->cap[0].id, sizeof d->cap[0].id, "alarm_contact");
    d->cap[0].type = HY_V_BOOL; d->cap[0].getable = 1; d->cap[0].num = open;
    d = &homey_state.dev[1];
    snprintf(d->id, sizeof d->id, "lamp"); snprintf(d->name, sizeof d->name, "Lamp keuken");
    d->available = 1; d->ncap = 1; snprintf(d->cap[0].id, sizeof d->cap[0].id, "onoff");
    d->cap[0].type = HY_V_BOOL; d->cap[0].getable = d->cap[0].setable = 1; d->cap[0].num = 1;
    homey_state.ndev = 2;
    settings.enable_homey = 1;
}
static lv_obj_t * sim_win_vent_homey_on(void) {
    static const char * const nm[5] = { "Boiler", "Tuinverlichting", "Ventilatie laag", "Ventilatie hoog", "Wasmachine" };
    memset(&homey_state, 0, sizeof homey_state);
    for (int i = 0; i < 5; i++) {
        hy_dev_t * d = &homey_state.dev[i];
        snprintf(d->id, sizeof d->id, "dev%d", i); snprintf(d->name, sizeof d->name, "%s", nm[i]);
        d->ncap = 1; snprintf(d->cap[0].id, sizeof d->cap[0].id, "onoff"); d->cap[0].setable = 1; d->cap[0].getable = 1;
    }
    homey_state.ndev = 5;
    settings.enable_homey = 1; settings.vent_homey = 1;
    snprintf(settings.vent_hy_r1, sizeof settings.vent_hy_r1, "dev2"); snprintf(settings.vent_hy_r2, sizeof settings.vent_hy_r2, "dev3");
    settings.vent_hy_low = 1; settings.vent_hy_high = 3;
    lv_obj_t * s = screen_settings_create(); open_vent_homey_modal(NULL); return s;
}
extern void open_vh_pick_sim(void);
static lv_obj_t * sim_win_vent_homey_pick(void) {
    lv_obj_t * s = sim_win_vent_homey_on(); open_vh_pick_sim(); return s;
}
static lv_obj_t * sim_tile_content(void) {
    /* the layout editor on what a tile shows; SIM_SLOT=n: another slot (4 = page 2's first tile, 20 = the dim Integratie block) */
    lv_obj_t * s = screen_settings_create();
    screen_layout_editor_show_slot(getenv("SIM_SLOT") ? atoi(getenv("SIM_SLOT")) : 0); return s;
}
/* Indeling kiezen (hold the page dots) with n saved layouts, and the window for the name of a new one */
static lv_obj_t * sim_layout_pick_n(int n) {
    static const char * const nm[] = { "Nacht", "Gasten", "Vakantie", "Dag", "Energie", "Verjaardag-van-de-kat", "Kinderen", "Winter", "Zomer", "Thuiswerken", "Weekend", "Test" };
    for (int i = 0; i < n; i++) layout_save_named(nm[i]);
    snprintf(settings.active_layout, sizeof settings.active_layout, "%s", n > 1 ? "Gasten" : "");
    layout_pick_close();
    lv_obj_t * s = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(s, lv_color_hex(THEME_BG), 0);
    layout_pick_open(s);
    settings.active_layout[0] = 0;
    for (int i = 0; i < n; i++) layout_delete_preset(nm[i]);
    return s;
}
static lv_obj_t * sim_layout_pick(void)     { return sim_layout_pick_n(3); }
static lv_obj_t * sim_layout_pick_all(void) { return sim_layout_pick_n(12); }
static lv_obj_t * sim_layout_pick_one(void) { return sim_layout_pick_n(0); }
static lv_obj_t * sim_page_examples(void) {
    extern lv_obj_t * ui_page_examples_open(int page, int need_thermostat, void (*pick)(int topic));
    lv_obj_t * s = lv_obj_create(NULL);
    lv_scr_load(s);
    ui_page_examples_open(2, 0, NULL);
    for (int i = 0; i < 1500 && ui_tile_add_pending_sim(); i++) pump(1);
    return s;
}
static lv_obj_t * sim_layout_name(void) {
    lv_obj_t * s = screen_layout_editor_create();
    screen_layout_editor_sim_preset(4, ""); return s;
}
/* Made-up news: four sources, one of them without articles. longn: names as long as some feeds have. */
static void sim_news_sources(int longn) {
    extern void news_set_count(int n);
    extern void news_set_item_data(int i, const char * title, const char * link, const char * body, int feed);
    extern void news_set_feed_name(int f, const char * name);
    static const char * const nm[2][4] = { { "NOS Nieuws", "NOS Sport", "Leeg", "Tweakers" },
        { "NOS Nieuws Algemeen", "NU.nl - Het laatste nieuws het eerst", "Leeg", "Tweakers Mixed RSS Feed" } };
    static const int cnt[4] = { 12, 3, 0, 5 };
    int n = 0;
    for (int f = 0; f < 4; f++) {
        news_set_feed_name(f, nm[longn][f]);
        for (int k = 0; k < cnt[f]; k++) {
            char t[120];
            snprintf(t, sizeof t, "%s kop %d", nm[0][f], k + 1);
            news_set_item_data(n++, t, "https://example.org/artikel", "Een korte samenvatting van het artikel.", f);
        }
    }
    news_set_count(n);
}
static lv_obj_t * sim_news_src(void)   { lv_obj_t * s = lv_obj_create(NULL); sim_news_sources(0); nw_tap(NULL); return s; }
static lv_obj_t * sim_news_long(void)  { lv_obj_t * s = lv_obj_create(NULL); sim_news_sources(1); nw_tap(NULL); return s; }
static lv_obj_t * sim_news_artsrc(void){ lv_obj_t * s = lv_obj_create(NULL); sim_news_sources(0); nw_sim_article(12, 0); return s; }
/* The news reader (an overlay on lv_layer_top) over a blank screen; no feeds in the sim, so
 * it shows its "nothing loaded" text. */
static lv_obj_t * sim_news_overlay(void) { lv_obj_t * s = lv_obj_create(NULL); nw_tap(NULL); return s; }
static lv_obj_t * sim_news_art(void) { extern void news_set_count(int n); lv_obj_t * s = lv_obj_create(NULL); news_set_count(0); nw_sim_article(0, 0); return s; }
static lv_obj_t * sim_news_qr(void) { lv_obj_t * s = lv_obj_create(NULL); nw_sim_article(0, 1); return s; }
/* The messages page sits on the current screen: load a blank one first, with two fake
 * messages (one unread). */
extern void screen_inbox_show(void);
static lv_obj_t * sim_inbox_overlay(void) {
    lv_obj_t * s = lv_obj_create(NULL);
    lv_scr_load(s);
    memset(inbox_msgs, 0, 2 * sizeof inbox_msgs[0]);
    snprintf(inbox_msgs[0].uuid, sizeof inbox_msgs[0].uuid, "sim-1");
    snprintf(inbox_msgs[0].type, sizeof inbox_msgs[0].type, "energy");
    snprintf(inbox_msgs[0].sub_type, sizeof inbox_msgs[0].sub_type, "usage");
    snprintf(inbox_msgs[0].text, sizeof inbox_msgs[0].text, "Je stroomverbruik was gisteren hoger dan normaal.");
    snprintf(inbox_msgs[1].uuid, sizeof inbox_msgs[1].uuid, "sim-2");
    snprintf(inbox_msgs[1].type, sizeof inbox_msgs[1].type, "system");
    snprintf(inbox_msgs[1].sub_type, sizeof inbox_msgs[1].sub_type, "update");
    snprintf(inbox_msgs[1].text, sizeof inbox_msgs[1].text, "Er is een nieuwe versie beschikbaar.");
    inbox_msgs[1].read = 1;
    memset(&inbox_msgs[2], 0, sizeof inbox_msgs[2]);      /* a long one: its row grows */
    snprintf(inbox_msgs[2].uuid, sizeof inbox_msgs[2].uuid, "sim-3");
    snprintf(inbox_msgs[2].type, sizeof inbox_msgs[2].type, "system");
    snprintf(inbox_msgs[2].sub_type, sizeof inbox_msgs[2].sub_type, "app");
    snprintf(inbox_msgs[2].text, sizeof inbox_msgs[2].text, "De tegel van de app Voorbeeld: huis met weer liet FreeToon vastlopen en staat nu uit. "
             "Tik op de tegel om het opnieuw te proberen, of werk de app bij in de Marktplaats.");
    inbox_count = 3;
    screen_inbox_show();
    return s;
}

/* SIM_DIM_WALL=<id>: with this photo of the gallery (TOONUI_WALL_URL=file:///...) behind it */
static lv_obj_t * sim_dim_create(void) {
    extern void wallpaper_choose(int slot, const char * id, const char * name);
    extern void wallpaper_poll(void);
    extern int wallpaper_state(int slot);
    if (getenv("SIM_DIM_WALL")) {
        wallpaper_choose(0, getenv("SIM_DIM_WALL"), "");
        for (int i = 0; i < 1500 && wallpaper_state(0) == 1; i++) { usleep(20000); wallpaper_poll(); }
    }
    return screen_dim_create();
}
/* SIM_WALL_TAB=<n>: with the gallery of TOONUI_WALL_URL, this tab open */
static lv_obj_t * sim_win_wallpaper(void) {
    extern void open_wallpaper_modal(int slot, void (*closed)(void));
    extern ui_tabs_t * settings_wallpaper_sim_tabs(void);
    lv_obj_t * s = screen_settings_create();
    open_wallpaper_modal(0, NULL);
    if (getenv("SIM_WALL_TAB")) {
        int t = atoi(getenv("SIM_WALL_TAB"));
        for (int i = 0; i < 150; i++) {
            usleep(20000); lv_tick_inc(20); lv_timer_handler();
            ui_tabs_t * tb = settings_wallpaper_sim_tabs();
            if (i == 75 && tb->bar && t < tb->n) lv_event_send(lv_obj_get_child(tb->bar, t), LV_EVENT_CLICKED, NULL);
        }
    }
    sim_win_scroll();
    return s;
}
static const sim_screen_t SCREENS[] = {
    { "wxicons",       sim_wxicons_create,                0,         NULL },
    { "wxblocks",      sim_wxblocks_create,               0,         NULL },
    { "home",          screen_home_create,                0,         NULL },
    { "home_stock",    screen_home_stock_create,          0,         NULL },
    { "dim",           sim_dim_create,                    0,         NULL },
    { "thermostat",    screen_thermostat_create,          0,         NULL },
    { "boiler",        screen_boiler_create,              SCR_OWNED, NULL },
    { "vacation",      screen_vacation_create,            SCR_OWNED, NULL },
    { "settings",      screen_settings_create,            0,         prep_wifi_link },
    { "schedule",      screen_schedule_create,            0,         NULL },
    { "stats",         screen_stats_create,               0,         prep_stats },
    { "stats_sun",      sim_stats_sun_create,             0,         prep_stats_sun },
    { "stats_dd",       screen_stats_create,              0,         prep_stats_dd },
    { "stats_dd_more",  screen_stats_create,              0,         prep_stats_dd_more },
    { "stats_ddw",      screen_stats_create,              0,         prep_stats_ddw },
    { "stats_dd_short", screen_stats_create,              0,         prep_stats_dd_short },
    { "stats_dd_first", screen_stats_create,              0,         prep_stats_dd_first },
    { "stats_dd_none",  screen_stats_create,              0,         prep_stats_dd_none },
    { "stats_sl",       screen_stats_create,              0,         prep_stats_sl },
    { "stats_sl_last",  screen_stats_create,              0,         prep_stats_sl_last },
    { "stats_sl_less",  screen_stats_create,              0,         prep_stats_sl_less },
    { "stats_sl_back",  screen_stats_create,              0,         prep_stats_sl_back },
    { "stats_sl_year",  screen_stats_create,              0,         prep_stats_sl_year },
    { "stats_sl_y2",    screen_stats_create,              0,         prep_stats_sl_y2 },
    { "stats_sl_new",   screen_stats_create,              0,         prep_stats_sl_new },
    { "stats_sl_bat",   screen_stats_create,              0,         prep_stats_sl_bat },
    { "stats_sl_fail",  screen_stats_create,              0,         prep_stats_sl_fail },
    { "prices",        screen_prices_create,              SCR_OWNED, NULL },
    { "eflow",         eflow_sim_page,                    SCR_OWNED, NULL },
    { "clockfaces",    sim_clockfaces_create,             0,         NULL },
    { "forecast",      screen_forecast_create,            0,         NULL },
    { "weather14",     screen_weather14_create,           0,         NULL },
    { "heater",        screen_heater_advanced_create,     SCR_OWNED, NULL },
    { "vent_remote",   screen_vent_remote_create,         0,         NULL },
    { "vent_adv",      screen_vent_advanced_create,       SCR_OWNED, NULL },
    { "lights",        screen_lights_create,              0,         NULL },
    { "devices",       screen_devices_create,             SCR_OWNED, NULL },
    { "homey",         screen_homey_create,               SCR_OWNED, NULL },
    { "tilelights",    screen_tile_lights_create,         SCR_OWNED, NULL },
    { "tileflows",     screen_tile_flows_create,          SCR_OWNED, NULL },
    { "plugin",        sim_plugin_create,                 0,         NULL },
    { "schedule_sw",   screen_switch_schedule_create,     SCR_OWNED, NULL },
    { "marketplace",   screen_marketplace_create,         0,         NULL },
    { "zwave",         screen_zwave_create,               0,         NULL },
    { "zwave_repeater", screen_zwave_sim_repeater,        0,         NULL },
    { "zwave_dlg",     screen_zwave_sim_dlg,              0,         NULL },
    { "ble",           screen_ble_create,                 SCR_OWNED, NULL },
    { "wifi",          screen_wifi_create,                0,         prep_wifi },
    /* Before ha_devices: that screen hides lv_layer_top() and nothing in `all` shows it
     * again, so a top-layer overlay after it renders blank (waste and calendar do today). */
    { "news",          sim_news_overlay,                  0,         NULL },
    { "news_src",      sim_news_src,                      0,         NULL },
    { "news_long",     sim_news_long,                     0,         NULL },
    { "news_artsrc",   sim_news_artsrc,                   0,         NULL },
    { "news_art",      sim_news_art,                      0,         NULL },
    { "news_qr",       sim_news_qr,                       0,         NULL },
    { "inbox",         sim_inbox_overlay,                 0,         NULL },
    { "win_web",          sim_win_open_web_modal,          SCR_WINDOW, NULL },
    { "win_pin",          sim_win_open_pin_settings_modal, SCR_WINDOW, NULL },
    { "win_anim",         sim_win_open_anim_modal,         SCR_WINDOW, NULL },
    { "win_calendar",     sim_win_open_calendar_modal,     SCR_WINDOW, NULL },
    { "win_cal_add",      sim_win_cal_add,                 SCR_WINDOW, NULL },
    { "win_cal_edit",     sim_win_cal_edit,                SCR_WINDOW, prep_cal_feed },
    { "win_boiler",       sim_win_open_boiler_remote_modal, SCR_WINDOW, NULL },
    { "win_client",       sim_win_open_client_modal,       SCR_WINDOW, NULL },
    { "win_domoticz",     sim_win_open_domoticz,           SCR_WINDOW, NULL },
    { "win_homey",        sim_win_open_homey,              SCR_WINDOW, NULL },
    { "win_hue",          sim_win_open_hue,                SCR_WINDOW, NULL },
    { "win_display",      sim_win_open_display_modal,      SCR_WINDOW, NULL },
    { "win_wallpaper",    sim_win_wallpaper,               SCR_WINDOW, NULL },
    { "win_vnc",          sim_win_open_vnc_modal,          SCR_WINDOW, NULL },
    { "win_info",         sim_win_open_info_modal,         SCR_WINDOW, NULL },
    { "win_restart",      sim_win_open_restart_confirm,    SCR_WINDOW, NULL },
    { "win_restart_change", sim_win_open_restart_after_change, SCR_WINDOW, NULL },
    { "win_restart_ask",  sim_win_restart_ask,             SCR_WINDOW, NULL },
    { "win_weather",      sim_win_open_weather_modal,      SCR_WINDOW, NULL },
    { "win_weather_place", sim_win_weather_place,           SCR_WINDOW, NULL },
    { "win_sound_on",     sim_win_sound_on,                SCR_WINDOW, NULL },
    { "win_notify_on",    sim_win_notify_on,               SCR_WINDOW, NULL },
    { "win_vent_homey_on", sim_win_vent_homey_on,          SCR_WINDOW, NULL },
    { "win_vent_homey_pick", sim_win_vent_homey_pick,      SCR_WINDOW, NULL },
    { "win_weather_picker", sim_win_weather_picker,         SCR_WINDOW, NULL },
    { "win_waste",        sim_win_open_waste_modal,        SCR_WINDOW, NULL },
    { "win_wifi_guest",   sim_win_wifi_guest,              SCR_WINDOW, NULL },
    { "win_wifi_guest_set", sim_win_wifi_guest_set,        SCR_WINDOW, NULL },
    { "win_wifi_guest_hidden", sim_win_wifi_guest_hidden,  SCR_WINDOW, NULL },
    { "win_wifi_pick",    sim_win_wifi_pick,               SCR_WINDOW, NULL },
    { "win_wifi_share",   sim_wifi_share_own,              SCR_WINDOW, NULL },
    { "win_wifi_share_guest", sim_wifi_share_guest,        SCR_WINDOW, NULL },
    { "win_wifi_share_none", sim_wifi_share_none,          SCR_WINDOW, NULL },
    { "win_ketel",        sim_win_open_ketel_modal,        SCR_WINDOW, NULL },
    { "win_vent_homey",   sim_win_open_vent_homey_modal,   SCR_WINDOW, NULL },
    { "win_stekkers", sim_win_open_stekkers_modal, SCR_WINDOW, NULL },
    { "win_ventilatie", sim_win_open_ventilatie_modal, SCR_WINDOW, NULL },
    { "win_meters",       sim_win_open_meters_modal,       SCR_WINDOW, NULL },
    { "win_water",        sim_win_open_water_modal,        SCR_WINDOW, NULL },
    { "win_zon",          sim_win_open_zon_modal,          SCR_WINDOW, NULL },
    { "win_ha",           sim_win_open_ha_entities_modal,  SCR_WINDOW, NULL },
    { "win_cameras",      sim_win_open_cameras_modal,      SCR_WINDOW, NULL },
    { "win_mqtt",         sim_win_open_mqtt_modal,         SCR_WINDOW, NULL },
    { "win_formgrid",     sim_win_formgrid,                SCR_WINDOW, NULL },
    { "win_news",         sim_win_open_news_modal,         SCR_WINDOW, NULL },
    { "win_news_add",     sim_win_open_news_add_modal,     SCR_WINDOW, NULL },
    { "win_news_known",   sim_win_open_news_known_modal,   SCR_WINDOW, NULL },
    { "win_notify",       sim_win_open_notify_modal,       SCR_WINDOW, NULL },
    { "win_sound",        sim_win_open_sound_modal,        SCR_WINDOW, NULL },
    { "win_telegram",     sim_win_open_telegram_modal,     SCR_WINDOW, NULL },
    { "win_uimode",       sim_win_open_uimode_modal,       SCR_WINDOW, NULL },
    { "meteradapters", screen_meteradapters_create,       0,         NULL },
    { "domoticz",      screen_domoticz_create,            0,         NULL },
    { "ha_devices",    screen_ha_devices_create,          0,         NULL },
    { "layout",        screen_layout_editor_create,       0,         NULL },
    { "dim_layout",    screen_dim_layout_editor_create,   0,         NULL },
    { "tile_content",  sim_tile_content,                  0,         NULL },
    { "layout_pick",     sim_layout_pick,                 0,         NULL },
    { "layout_pick_all", sim_layout_pick_all,             0,         NULL },
    { "layout_pick_one", sim_layout_pick_one,             0,         NULL },
    { "layout_name",     sim_layout_name,                 0,         NULL },
    { "page_examples",   sim_page_examples,               0,         NULL },
    { "dim_grid",      screen_dim_create,                 0,         NULL },   /* old name of "dim", kept for scripts */
    { "bootpick",      screen_bootpick_create,            0,         NULL },
    { "bootpick_chosen", screen_bootpick_chosen_create,   0,         NULL },
    { "crypto_pick",   screen_crypto_picker_create,       SCR_OWNED, NULL },
    { "crypto",        screen_crypto_create,              0,         NULL },
    { "templogger",    screen_templogger_create,          0,         NULL },
    { "hue",           screen_hue_create,                 SCR_OWNED, NULL },
    { "efanlamp",      screen_efanlamp_create,            SCR_OWNED, NULL },
    { "chart_24h",     soak_chart,                        SCR_OWNED, NULL },
    { "calendar",      sim_calendar_create,               0,         NULL },
    { "update",        sim_update_create,                 0,         NULL },
    { "ha_picker",     soak_ha_picker,                    SCR_OWNED | SCR_SELF_PUSH, NULL },
    { "homey_picker",  soak_ext_picker_homey,             SCR_OWNED | SCR_SELF_PUSH, NULL },
    { "page",          sim_page_create,                   SCR_OWNED, NULL },
    { "page_btns",     sim_page_btns_create,              SCR_OWNED, NULL },
    { "waste",         sim_waste_overlay,                 0,         NULL },
    { "calendar",      sim_calendar_overlay,              0,         NULL },
};
#define N_SCREENS ((int)(sizeof SCREENS / sizeof SCREENS[0]))

/* ---- soak test --------------------------------------------------------
 * `toonui-sim soak [rounds]`: opens and closes every per-open ("owned")
 * screen many times, via the back path (ui_pop), via auto-home, and via
 * auto-home while the dim screen is up, then checks that the number of
 * LVGL screens and timers stays flat from round to round. Leaked screens
 * stay reachable through LVGL's screen list, so LeakSanitizer can't see
 * them; these counts can. Build with SAN=-fsanitize=address (see Makefile)
 * to also catch use-after-free in timers / delete handlers. Exit code 0 =
 * stable, 1 = growth. */
static int count_timers(void) {
    int n = 0;
    for (lv_timer_t * t = lv_timer_get_next(NULL); t; t = lv_timer_get_next(t)) n++;
    return n;
}

static void soak_advance(uint32_t ms) {          /* let idle time pass */
    lv_tick_inc(ms);
    lv_timer_handler();
}

/* Producer thread for the calendar race check: publishes new events while
 * the UI thread applies them (ui_idle_tick) and draws them. Build with
 * SAN=-fsanitize=thread to have TSan verify calendar_state is only touched
 * under the documented rules. */
static int soak_cal_stop = 0;   /* accessed with __atomic_* */
static void * soak_cal_thread(void * arg) {
    (void)arg;
    static calendar_event_t ev[8];
    for (int k = 0; !__atomic_load_n(&soak_cal_stop, __ATOMIC_RELAXED); k++) {
        for (int i = 0; i < 8; i++) {
            snprintf(ev[i].date, sizeof ev[i].date, "2026-11-%02d", 10 + i);
            snprintf(ev[i].time, sizeof ev[i].time, "%02d:00", (k + i) % 24);
            snprintf(ev[i].summary, sizeof ev[i].summary,
                     (k & 1) ? "short %d" : "a much longer event summary text %d", k);
        }
        calendar_publish(ev, 8, 1);
        calendar_lock();                       /* a non-UI reader, like the PWA */
        volatile int c = calendar_state.count; (void)c;
        calendar_unlock();
        usleep(500);
    }
    return NULL;
}

/* Usage-weighted day prices (the worker's run_weight job). Needs
 * TOONUI_SIM_PRICES=1 for the prices; without it nothing is requested, so a
 * plain soak makes no network calls. The UI thread polls ep_day_market() and
 * calls ep_tick() while the worker merges, the same sharing as screen_stats.
 * ep_day_market() answers 1 only for a weighted day, so it proves the path
 * ran. Returns 1 when the weighted prices did not show up. */
static int soak_weighted_prices(void) {
    if (!getenv("TOONUI_SIM_PRICES")) return 0;
    long today = (long)time(NULL) / 86400;
    ep_request_days(EP_K_ELEC, "elec_quantity_nt", "elec_quantity_lt", today - 3, today);
    ep_request_days(EP_K_GAS, "gas_quantity", NULL, today - 3, today);
    double mk;
    int elec = 0, gas = 0;
    for (int i = 0; i < 3000 && !(elec == 1 && gas == 1); i++) {    /* about 4 s at most */
        pump(1);
        ep_tick();
        elec = ep_day_market(EP_K_ELEC, today - 1, &mk);
        gas  = ep_day_market(EP_K_GAS,  today - 1, &mk);
    }
    printf("[soak] weighted day prices: elec=%d gas=%d (1 = weighted)\n", elec, gas);
    if (elec != 1 || gas != 1) {
        printf("[soak] FAIL: the weighted day prices never arrived\n");
        return 1;
    }
    return 0;
}

static int sim_soak(int rounds) {
    settings.auto_dim_enabled  = 0;
    settings.auto_home_enabled = 0;
    ui_init();
    pump(5);
    int wfail = soak_weighted_prices();
    lv_disp_t * d = lv_disp_get_default();
    int base_scr = -1, base_tmr = -1, grew = 0;

    for (int r = 1; r <= rounds; r++) {
        /* 1. open + back, every screen */
        for (int i = 0; i < N_SCREENS; i++) {
            if (!(SCREENS[i].flags & SCR_OWNED)) continue;
            if (SCREENS[i].prep) SCREENS[i].prep();
            lv_obj_t * s = SCREENS[i].fn();
            if (s) ui_push_owned(s);
            pump(3);
            ui_pop();
            pump(2);
        }
        /* 2. two stacked screens dropped by auto-home (no back button) */
        settings.auto_home_enabled = 1; settings.auto_home_seconds = 1;
        settings.auto_dim_enabled  = 0;
        ui_mark_activity();
        ui_push_owned(screen_efanlamp_create());
        ui_push_owned(screen_vent_advanced_create());
        pump(3);
        soak_advance(1200);
        ui_idle_tick();
        pump(2);
        /* 3. dim first, then auto-home collapses the screen under the dim */
        settings.auto_dim_enabled = 1;  settings.auto_dim_seconds  = 1;
        settings.auto_home_seconds = 3;
        ui_mark_activity();
        ui_push_owned(screen_heater_advanced_create());
        pump(3);
        soak_advance(1200); ui_idle_tick();      /* dims */
        soak_advance(2500); ui_idle_tick();      /* auto-home under the dim */
        ui_wake_now(); ui_idle_tick();           /* wake -> home */
        pump(2);
        settings.auto_dim_enabled = 0; settings.auto_home_enabled = 0;
        ui_mark_activity();

        int scr = (int)d->screen_cnt, tmr = count_timers();
        if (r == 2) { base_scr = scr; base_tmr = tmr; }
        printf("[soak] round %3d: screens=%d timers=%d\n", r, scr, tmr);
        if (r > 2 && (scr > base_scr || tmr > base_tmr)) grew = 1;
    }
    printf("[soak] %s (baseline after round 2: screens=%d timers=%d)\n",
           grew ? "FAIL: screens/timers keep growing" : "OK: stable", base_scr, base_tmr);

    /* Calendar handover: worker publishes, UI thread applies + draws home. */
    pthread_t ct;
    __atomic_store_n(&soak_cal_stop, 0, __ATOMIC_RELAXED);
    if (pthread_create(&ct, NULL, soak_cal_thread, NULL) == 0) {
        for (int i = 0; i < 300; i++) { ui_idle_tick(); pump(1); }
        __atomic_store_n(&soak_cal_stop, 1, __ATOMIC_RELAXED);
        pthread_join(ct, NULL);
        ui_idle_tick();
        printf("[soak] calendar handover: %d events applied on the UI thread\n", calendar_state.count);
    }
    return (grew || wfail) ? 1 : 0;
}

int ui_check_run(lv_obj_t * root, const char * name);
static const char * g_check_name = NULL;
/* Layout check of a screen and, when a modal is open on it, of the top layer
 * (the full-screen agenda is a modal on lv_layer_top()). */
static void sim_check(lv_obj_t * scr, const char * name) {
    ui_check_run(scr, name);
    if (lv_obj_get_child_cnt(lv_layer_top()) > 0) ui_check_run(lv_layer_top(), name);
}

static void sim_close_overlays(void) {
    screen_calendar_close();
    screen_waste_close();
    screen_layout_editor_close();
    screen_dim_layout_editor_close();
    update_modal_close();
    nw_modal_dismiss();                        /* the news reader (on lv_layer_top too) */
    screen_settings_close_modals();            /* a Settings window (win_*) */
}

static void render_one(create_fn fn, const char * out) {
    /* Some screens hide the top layer while they show (ha_devices, the HA picker); in the app
     * ui_stack shows it again on the way back, in `all` nothing did, so every overlay after
     * them (layout editors, waste, calendar) came out as a blank screen. */
    lv_obj_clear_flag(lv_layer_top(), LV_OBJ_FLAG_HIDDEN);
    lv_obj_t * scr = fn();
    lv_scr_load(scr);
    pump(150);
    if (getenv("SIM_CHECK")) sim_check(scr, g_check_name ? g_check_name : out);
    dump_ppm(out);
    /* A top-layer overlay must not cover the next screen of `all` or a closetest run. */
    sim_close_overlays();
}

/* `wintest [dir]`: self-test of the Settings windows (modal_open, ui_page overlays).
 *   1. Nested: Ventilatie, then Home Assistant from it. The second window lies above the
 *      first; its X closes only itself and Ventilatie is the current window again; the
 *      X of Ventilatie then leaves the top layer as it was.
 *   2. Light mode switched inside the open Scherm window: the window, its header, the X
 *      and the title take the light colours at once (settings_apply_theme()).
 * With a dir, it writes the shots wintest_*.ppm there. Exit 1 when a check fails. */
extern lv_obj_t * cur_modal;
static int wt_n, wt_fail;
static void wt_check(int ok, const char * what) {
    wt_n++;
    if (!ok) wt_fail++;
    fprintf(stderr, "[wintest] %s %s\n", ok ? "ok  " : "FAIL", what);
}
static void wt_shot(const char * dir, const char * name) {
    if (!dir) return;
    char p[300];
    snprintf(p, sizeof p, "%s/wintest_%s.ppm", dir, name);
    dump_ppm(p);
}
/* The X of a window: the ui_page header is child 1 of the window, the X its first child. */
static lv_obj_t * wt_x(lv_obj_t * win) {
    lv_obj_t * hdr = win ? lv_obj_get_child(win, 1) : NULL;
    return hdr ? lv_obj_get_child(hdr, 0) : NULL;
}
static lv_obj_t * wt_find_label(lv_obj_t * o, const char * text) {
    if (lv_obj_check_type(o, &lv_label_class) && !strcmp(lv_label_get_text(o), text)) return o;
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); i++) {
        lv_obj_t * f = wt_find_label(lv_obj_get_child(o, i), text);
        if (f) return f;
    }
    return NULL;
}
static int wt_same(lv_color_t a, uint32_t hex) { return lv_color_to32(a) == lv_color_to32(lv_color_hex(hex)); }
extern void open_ha_entities_modal(lv_event_t * e);

static int sim_wintest(const char * dir) {
    settings.home_light_mode = 0;
    lv_obj_t * s = screen_settings_create();
    lv_scr_load(s);
    pump(20);
    uint32_t top0 = lv_obj_get_child_cnt(lv_layer_top());

    /* 1. nested windows */
    open_ventilatie_modal(NULL);
    pump(20);
    lv_obj_t * a = cur_modal;
    wt_check(a && lv_obj_get_parent(a) == lv_layer_top(), "Ventilatie opens as a window on the top layer");
    open_ha_entities_modal(NULL);
    pump(20);
    lv_obj_t * b = cur_modal;
    wt_check(b && b != a, "Home Assistant opens as a second window");
    wt_check(b && a && lv_obj_get_index(b) > lv_obj_get_index(a), "the second window lies above the first");
    wt_shot(dir, "nested");
    lv_obj_t * xb = wt_x(b);
    wt_check(xb && lv_obj_check_type(xb, &lv_btn_class), "the second window has its X");
    if (xb) lv_event_send(xb, LV_EVENT_CLICKED, NULL);
    pump(20);
    wt_check(cur_modal == a, "its X closes it; Ventilatie is the current window again");
    wt_check(!lv_obj_is_valid(b) && lv_obj_is_valid(a), "only the second window is gone");
    wt_shot(dir, "nested_back");
    lv_obj_t * xa = wt_x(a);
    if (xa) lv_event_send(xa, LV_EVENT_CLICKED, NULL);
    pump(20);
    wt_check(cur_modal == NULL && !lv_obj_is_valid(a), "the X of Ventilatie closes it too");
    wt_check(lv_obj_get_child_cnt(lv_layer_top()) == top0, "the top layer is as before");

    /* 2. the Licht theme picked while the Scherm window is open */
    int theme0 = settings.ui_theme;
    settings.ui_theme = UI_THEME_BLUE;
    open_display_modal(NULL);
    pump(20);
    lv_obj_t * w = cur_modal;
    wt_shot(dir, "display_dark");
    /* Kleurthema row: a box of swatch buttons, each holding a chip with the theme name */
    lv_obj_t * name = w ? wt_find_label(w, tr("Licht", "Light")) : NULL;
    lv_obj_t * chip = name ? lv_obj_get_parent(name) : NULL;
    lv_obj_t * swatch = chip ? lv_obj_get_parent(chip) : NULL;
    wt_check(swatch && lv_obj_has_flag(swatch, LV_OBJ_FLAG_CLICKABLE), "Scherm has the Licht theme button");
    if (swatch) lv_event_send(swatch, LV_EVENT_CLICKED, NULL);
    pump(20);
    wt_check(settings.ui_theme == UI_THEME_LIGHT && settings.home_light_mode == 1, "the button turns the light theme on");
    /* The form parts take the colours of the theme when they are built, so the window is built again in the new theme
     * (on the same tab): a new window object, open at once. */
    w = cur_modal;
    wt_check(w && lv_obj_is_valid(w), "the window is open again, built in the new theme");
    if (w && lv_obj_is_valid(w)) {
        lv_obj_t * hdr = lv_obj_get_child(w, 1);
        lv_obj_t * x = wt_x(w);
        lv_obj_t * title = hdr ? lv_obj_get_child(hdr, 1) : NULL;
        wt_check(wt_same(lv_obj_get_style_bg_color(w, LV_PART_MAIN), THEME_BG), "window background is the light page colour");
        wt_check(hdr && wt_same(lv_obj_get_style_bg_color(hdr, LV_PART_MAIN), THEME_BG), "header background is the light page colour");
        wt_check(x && wt_same(lv_obj_get_style_bg_color(x, LV_PART_MAIN), THEME_BTN_BG), "the X is a light button");
        wt_check(title && wt_same(lv_obj_get_style_text_color(title, LV_PART_MAIN), THEME_TEXT_HI), "the title is dark text");
    }
    wt_shot(dir, "display_light");
    screen_settings_close_modals();
    pump(20);
    settings.ui_theme = theme0;
    settings.home_light_mode = 0;

    fprintf(stderr, "[wintest] %d checks, %d failed\n", wt_n, wt_fail);
    return wt_fail ? 1 : 0;
}

/* `settingstest [dir]`: self-test of the Settings sidebar page (screen_settings.c).
 * The tiles of the open group are measured after LVGL laid them out, and the pixels in the frame
 * buffer are read, so a tile of width 0 (the first open showed headings only) fails here.
 *   1. Open it the way the gear does (home, then ui_push), the first group as it first appears.
 *   2. Every group through its sidebar button; the open one is highlighted.
 *   3. Back to the first group; close Settings and open it again (the group is remembered).
 *   4. Light mode on: the screen is built again and its first view is right, in light colours.
 * Per view: at least one tile; each tile at least a fifth of the pane wide and 60 px high,
 * inside the pane, not overlapping another tile, with a title that has text; a heading is
 * followed by a tile below it; the top of a tile that is on screen shows the card colour;
 * title and caption are centred as one block in each tile; the first sidebar button starts level
 * with the first row of tiles.
 * With a dir, it writes the shots settingstest_*.ppm there. Exit 1 when a check fails. */
extern lv_obj_t * screen_settings_sim_pane(void);
extern lv_obj_t * screen_settings_sim_side_btn(int g);
extern int        screen_settings_sim_group(void);
extern int        screen_settings_sim_ngroups(void);
static int st_n, st_fail;
static void st_check(int ok, const char * what, const char * view) {
    st_n++;
    if (!ok) st_fail++;
    if (!ok || getenv("SIM_TEST_VERBOSE")) fprintf(stderr, "[settingstest] %s %s: %s\n", ok ? "ok  " : "FAIL", view, what);
}
static void st_shot(const char * dir, const char * name) {
    if (!dir) return;
    char p[300];
    snprintf(p, sizeof p, "%s/settingstest_%s.ppm", dir, name);
    dump_ppm(p);
}
/* 1 when a label cuts its text (shows "..." or is clipped): a title, a caption or a block text that shows "scherm en ..."
 * instead of the whole text. Used by settingstest (the tiles) and formstest (every window). */
static int label_text_cut(lv_obj_t * l) {
    if (!lv_obj_check_type(l, &lv_label_class)) return 0;
    lv_label_t * lb = (lv_label_t *)l;
    if (lb->long_mode == LV_LABEL_LONG_DOT)             /* LVGL keeps the length of the whole text in dot_end while the dots are shown */
        return lb->dot_end != 0xFFFFFFFF;
    if (lb->long_mode != LV_LABEL_LONG_CLIP) return 0;
    const char * txt = lv_label_get_text(l);
    if (!txt || !txt[0]) return 0;
    lv_point_t sz;
    const lv_font_t * fnt = lv_obj_get_style_text_font(l, LV_PART_MAIN);
    lv_txt_get_size(&sz, txt, fnt, lv_obj_get_style_text_letter_space(l, LV_PART_MAIN), lv_obj_get_style_text_line_space(l, LV_PART_MAIN),
                    LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return sz.x > lv_obj_get_width(l);
}

static void st_check_view(const char * view) {
    lv_obj_t * pane = screen_settings_sim_pane();
    st_check(pane && lv_obj_is_valid(pane), "the pane exists", view);
    if (!pane || !lv_obj_is_valid(pane)) return;
    lv_obj_update_layout(lv_scr_act());
    lv_area_t pa;
    lv_obj_get_coords(pane, &pa);
    lv_coord_t pw = lv_area_get_width(&pa);
    uint32_t n = lv_obj_get_child_cnt(pane);
    int tiles = 0, bad_size = 0, outside = 0, overlap = 0, no_title = 0, lone_head = 0, unpainted = 0;
    int off_centre = 0, cut_text = 0;
    lv_coord_t first_tile_y = -1;
    for (uint32_t i = 0; i < n; i++) {
        lv_obj_t * o = lv_obj_get_child(pane, i);
        lv_area_t a;
        lv_obj_get_coords(o, &a);
        if (lv_obj_check_type(o, &lv_label_class)) {                 /* a heading */
            lv_obj_t * next = (i + 1 < n) ? lv_obj_get_child(pane, i + 1) : NULL;
            lv_area_t b;
            if (!next || !lv_obj_check_type(next, &lv_btn_class)) { lone_head++; continue; }
            lv_obj_get_coords(next, &b);
            if (b.y1 < a.y2) lone_head++;
            continue;
        }
        if (!lv_obj_check_type(o, &lv_btn_class)) continue;
        tiles++;
        lv_coord_t w = lv_area_get_width(&a), h = lv_area_get_height(&a);
        if (w < pw / 5 || h < SY(60)) bad_size++;
        if (a.x1 < pa.x1 || a.x2 > pa.x2) outside++;
        for (uint32_t j = i + 1; j < n; j++) {
            lv_obj_t * p = lv_obj_get_child(pane, j);
            if (!lv_obj_check_type(p, &lv_btn_class)) continue;
            lv_area_t b, c;
            lv_obj_get_coords(p, &b);
            if (_lv_area_intersect(&c, &a, &b)) overlap++;
        }
        lv_obj_t * t = lv_obj_get_child_cnt(o) > 0 ? lv_obj_get_child(o, 0) : NULL;
        if (!t || !lv_obj_check_type(t, &lv_label_class) || !lv_label_get_text(t)[0] || lv_obj_get_width(t) <= 0) no_title++;
        if (first_tile_y < 0) first_tile_y = a.y1;
        for (uint32_t k = 0; k < lv_obj_get_child_cnt(o) && k < 2; k++) {       /* title, caption: whole, no \"...\" */
            lv_obj_t * lb = lv_obj_get_child(o, k);
            if (label_text_cut(lb)) {
                cut_text++;
                fprintf(stderr, "[settingstest] cut off in %s: '%s'\n", view, lv_label_get_text(lb));
            }
        }
        /* title and caption sit as one block in the middle: as much space above as below */
        lv_obj_t * cap = lv_obj_get_child_cnt(o) > 1 ? lv_obj_get_child(o, 1) : NULL;
        if (t && cap) {
            lv_area_t ta, ca;
            lv_obj_get_coords(t, &ta);
            lv_obj_get_coords(cap, &ca);
            lv_coord_t above = ta.y1 - a.y1, below = a.y2 - ca.y2;
            if (above - below > 2 || below - above > 2 || ca.y1 < ta.y2) off_centre++;
        }
        /* drawn: the strip just under the tile's top edge, in the middle, is the card colour */
        lv_coord_t px = (a.x1 + a.x2) / 2, py = a.y1 + 3;
        if (a.y1 >= pa.y1 && a.y2 <= pa.y2 && px >= 0 && px < DISP_HOR && py >= 0 && py < DISP_VER &&
            !wt_same(fb[py * DISP_HOR + px], THEME_CARD_BG)) unpainted++;
    }
    char m[96];
    st_check(tiles > 0, "the open group has tiles", view);
    snprintf(m, sizeof m, "every tile has a usable size (%d too small)", bad_size);
    st_check(bad_size == 0, m, view);
    snprintf(m, sizeof m, "every tile lies inside the pane (%d outside)", outside);
    st_check(outside == 0, m, view);
    snprintf(m, sizeof m, "no two tiles overlap (%d overlaps)", overlap);
    st_check(overlap == 0, m, view);
    snprintf(m, sizeof m, "every tile has a title (%d without)", no_title);
    st_check(no_title == 0, m, view);
    snprintf(m, sizeof m, "every heading has a tile below it (%d alone)", lone_head);
    st_check(lone_head == 0, m, view);
    snprintf(m, sizeof m, "every tile on screen is drawn (%d not)", unpainted);
    st_check(unpainted == 0, m, view);
    snprintf(m, sizeof m, "no title or caption of a tile is cut off with dots (%d cut)", cut_text);
    st_check(cut_text == 0, m, view);
    snprintf(m, sizeof m, "title and caption are centred in every tile (%d not)", off_centre);
    st_check(off_centre == 0, m, view);
    {   /* the first sidebar button starts level with the first row of tiles */
        lv_obj_t * b0 = screen_settings_sim_side_btn(0);
        lv_area_t ba;
        if (b0) lv_obj_get_coords(b0, &ba);
        lv_coord_t d = (b0 && first_tile_y >= 0) ? ba.y1 - first_tile_y : 999;
        snprintf(m, sizeof m, "the first sidebar button lines up with the first tile row (off by %d px)", (int)d);
        st_check(d >= -1 && d <= 1, m, view);
    }
    int g = screen_settings_sim_group();
    for (int k = 0; k < screen_settings_sim_ngroups(); k++) {
        lv_obj_t * b = screen_settings_sim_side_btn(k);
        uint32_t want = (k == g) ? THEME_BTN_ACCENT : THEME_CARD_BG;
        snprintf(m, sizeof m, "sidebar button %d is %s", k, k == g ? "highlighted" : "not highlighted");
        st_check(b && wt_same(lv_obj_get_style_bg_color(b, LV_PART_MAIN), want), m, view);
    }
    {   /* the names start at one x in all buttons, and nothing moves when another group opens */
        static int base_x = -9999, base_y[8];
        int bad_x = 0, moved = 0;
        for (int k = 0; k < screen_settings_sim_ngroups() && k < 8; k++) {
            lv_obj_t * b = screen_settings_sim_side_btn(k);
            if (!b || lv_obj_get_child_cnt(b) < 2) { bad_x++; continue; }
            lv_area_t ba, la, sa;
            lv_obj_get_coords(b, &ba);
            lv_obj_get_coords(lv_obj_get_child(b, 1), &la);
            lv_obj_get_coords(lv_obj_get_child(b, 0), &sa);
            int dx = la.x1 - ba.x1;
            if (base_x == -9999) base_x = dx;
            if (dx != base_x) bad_x++;
            int sig = (la.y1 - ba.y1) * 1000 + (sa.x1 - ba.x1);
            if (!base_y[k]) base_y[k] = sig + 1;
            if (base_y[k] != sig + 1) moved++;
        }
        snprintf(m, sizeof m, "every sidebar name starts at the same x (%d not)", bad_x);
        st_check(bad_x == 0, m, view);
        snprintf(m, sizeof m, "sidebar text does not move when another group opens (%d moved)", moved);
        st_check(moved == 0, m, view);
    }
}

static int sim_settingstest(const char * dir) {
    settings.home_light_mode = 0;
    char view[48];

    /* 1. the way the gear opens it */
    ui_init();
    pump(60);
    ui_push(screen_settings_create());
    pump(60);
    st_check(lv_scr_act() == screen_settings_create(), "Settings is the screen on show", "first open");
    st_check_view("first open");
    st_shot(dir, "first_open");

    /* 2. every group through its sidebar button */
    for (int g = 0; g < screen_settings_sim_ngroups(); g++) {
        lv_obj_t * b = screen_settings_sim_side_btn(g);
        if (b) lv_event_send(b, LV_EVENT_CLICKED, NULL);
        pump(40);
        snprintf(view, sizeof view, "group %d", g);
        st_check(screen_settings_sim_group() == g, "its button opens the group", view);
        st_check_view(view);
        snprintf(view, sizeof view, "group_%d", g);
        st_shot(dir, view);
    }

    /* 3. back to the first group; close and open again: the group is remembered */
    lv_obj_t * b0 = screen_settings_sim_side_btn(0);
    if (b0) lv_event_send(b0, LV_EVENT_CLICKED, NULL);
    pump(40);
    st_check_view("back to group 0");
    lv_obj_t * b2 = screen_settings_sim_side_btn(2);
    if (b2) lv_event_send(b2, LV_EVENT_CLICKED, NULL);
    pump(40);
    ui_pop();
    pump(40);
    ui_push(screen_settings_create());
    pump(60);
    st_check(screen_settings_sim_group() == 2, "the group is remembered", "open again");
    st_check_view("open again");
    st_shot(dir, "open_again");
    ui_pop();
    pump(40);

    /* 4. light mode: the screen is built again; its first view is right */
    settings.home_light_mode = 1;
    ui_push(screen_settings_create());
    pump(60);
    st_check_view("light, rebuilt");
    st_shot(dir, "light");
    ui_pop();
    pump(40);
    settings.home_light_mode = 0;

    fprintf(stderr, "[settingstest] %d checks, %d failed\n", st_n, st_fail);
    return st_fail ? 1 : 0;
}

/* `layouttest`: self-test of the two layout editors (home tiles, dim blocks), driven with taps on the
 * real widgets. Moving with steps and jumps (where the tile can walk and where it cannot), Formaat with
 * + and -, delete, the tabs, the one editing session over both editors, the close popup, Opslaan grey or
 * not, "Kies app" and "Geen app gekozen" on the dim editor. Exit 1 when a check fails.
 * Run it with TOONUI_DATA_DIR pointing at an empty directory: it saves layouts. */
#include "layout_edit_ui.h"
#include "tile_rot.h"
#include "layout_content.h"
#include <sys/wait.h>
static int lt_n, lt_fail;
static const char * lt_dir;                   /* when given: a picture of the main states goes here */
static void lt_dump(const char * ed, const char * what) {
    if (!lt_dir) return;
    char p[300]; snprintf(p, sizeof p, "%s/layouttest_%s_%s.ppm", lt_dir, ed, what);
    dump_ppm(p);
}
static void lt_check(int ok, const char * what, const char * view) {
    lt_n++;
    if (!ok) lt_fail++;
    if (!ok || getenv("SIM_TEST_VERBOSE")) fprintf(stderr, "[layouttest] %s %s: %s\n", ok ? "ok  " : "FAIL", view, what);
}
static void lt_tap_obj(lv_obj_t * o) {
    if (!o) return;
    lv_area_t a; lv_obj_get_coords(o, &a);
    sim_tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2);
}
typedef struct { int col, row, w, h; } lt_box;
typedef struct {
    const char * name;
    int (*geo)(int *, int *, int *, int *);
    lv_obj_t * (*obj)(int);
    int rect0;                                             /* obj() number of the rect of tile 0 */
    int (*pos)(int, int *, int *, int *, int *);           /* 1 when tile i exists / is visible */
    void (*show)(void);
    void (*close)(void);
    int (*changed)(void);
    const char * (*sub)(void);
    lv_obj_t * (*popup)(int);
    void (*set)(const lt_box *, int);
    int tab_home, tab_dim;                                 /* obj() numbers of the Hoofdscherm and Dimscherm tabs */
} lt_ed_t;
static int lt_home_pos(int i, int * c, int * r, int * w, int * h) { return screen_layout_editor_sim_tile(i, c, r, w, h); }
static int lt_dim_pos(int i, int * c, int * r, int * w, int * h) { return screen_dim_layout_editor_sim_block(i, c, r, w, h) > 0; }
static void lt_home_set(const lt_box * b, int n) {
    g_layout.count = n;
    for (int i = 0; i < n; i++)
        g_layout.tiles[i] = (layout_tile_t){ .type = LT_SLOT, .page = 0, .col = b[i].col, .row = b[i].row, .w = b[i].w, .h = b[i].h, .visible = 1, .slot = -1 };
}
static void lt_dim_set(const lt_box * b, int n) {
    for (int i = 0; i < DB_COUNT; i++) g_dim_blocks[i].visible = 0;
    for (int i = 0; i < n; i++) g_dim_blocks[i] = (dim_block_t){ b[i].col, b[i].row, b[i].w, b[i].h, 1 };
}
static int lt_dim_changed(void) { return screen_dim_layout_editor_changed(); }
static const lt_ed_t LT_HOME = { "home", screen_layout_editor_sim_geo, screen_layout_editor_sim_obj, 10, lt_home_pos,
    screen_layout_editor_show, screen_layout_editor_close, screen_layout_editor_changed, screen_layout_editor_sim_subtitle,
    screen_layout_editor_sim_popup_btn, lt_home_set, 4, 7 };
static const lt_ed_t LT_DIM = { "dim", screen_dim_layout_editor_sim_geo, screen_dim_layout_editor_sim_obj, 20, lt_dim_pos,
    screen_dim_layout_editor_show, screen_dim_layout_editor_close, lt_dim_changed, screen_dim_layout_editor_sim_subtitle,
    screen_dim_layout_editor_sim_popup_btn, lt_dim_set, 4, 7 };

static int lt_x0, lt_y0, lt_cw, lt_ch;
static void lt_open(const lt_ed_t * e, const lt_box * b, int n) {
    screen_layout_editor_close(); screen_dim_layout_editor_close();     /* no session left from before */
    e->set(b, n);
    e->show();
    pump(30);
    e->geo(&lt_x0, &lt_y0, &lt_cw, &lt_ch);
}
static void lt_tap_cell(int c, int r) { sim_tap(lt_x0 + c * lt_cw + lt_cw / 2, lt_y0 + r * lt_ch + lt_ch / 2); }
static void lt_pick(const lt_ed_t * e, int i) { lt_tap_obj(e->obj(e->rect0 + i)); pump(5); }
static void lt_mode(const lt_ed_t * e, int m) { lt_tap_obj(e->obj(m)); pump(5); }     /* 0 Verplaats, 1 Formaat */
static int lt_at(const lt_ed_t * e, int i, int col, int row) {
    int c, r, w, h;
    return e->pos(i, &c, &r, &w, &h) && c == col && r == row;
}
static int lt_is(const lt_ed_t * e, int i, int col, int row, int w, int h) {
    int c, r, ww, hh;
    return e->pos(i, &c, &r, &ww, &hh) && c == col && r == row && ww == w && hh == h;
}
static int lt_off(lv_obj_t * o) { return o && lv_obj_has_state(o, LV_STATE_DISABLED); }
static int lt_clickable(lv_obj_t * o) { return o && lv_obj_has_flag(o, LV_OBJ_FLAG_CLICKABLE); }
/* tap the cell next to tile i: dir 0 right, 1 left, 2 below, 3 above */
static void lt_tap_side(const lt_ed_t * e, int i, int dir) {
    int c, r, w, h;
    e->pos(i, &c, &r, &w, &h);
    if (dir == 0) lt_tap_cell(c + w, r);
    else if (dir == 1) lt_tap_cell(c - 1, r);
    else if (dir == 2) lt_tap_cell(c, r + h);
    else lt_tap_cell(c, r - 1);
    pump(5);
}

/* The scenarios of the mockups (and of layout_move_test): the tile `sel` is the one that moves. */
typedef struct { const char * name; const lt_box * b; int n, sel; } lt_scn_t;
static const lt_box S1[] = { {0,0,4,2}, {8,0,4,2}, {4,3,3,2}, {0,6,4,2}, {8,6,4,2} };
static const lt_box S2[] = { {0,0,4,3}, {4,0,4,3}, {8,0,4,4}, {0,3,3,2}, {4,3,4,2}, {0,6,5,2}, {5,6,3,2}, {8,4,4,2} };
static const lt_box S3[] = { {4,0,3,3}, {0,3,4,2}, {7,3,5,2}, {4,3,3,2}, {4,5,3,3}, {0,5,4,1} };
static const lt_box S4[] = { {0,0,12,3}, {0,3,4,2}, {7,3,5,2}, {4,3,3,2}, {0,5,4,3}, {4,5,3,3}, {7,5,5,3} };
static const lt_box S5[] = { {0,0,3,2}, {3,0,1,8}, {0,2,3,1}, {4,0,8,3} };
static const lt_box S6[] = { {0,0,4,3}, {7,0,5,3}, {4,0,3,3}, {0,3,4,2}, {7,3,5,2}, {4,3,3,2}, {4,5,3,3}, {0,5,4,1}, {0,7,3,1}, {8,5,4,2}, {8,7,2,1} };

static void lt_moves(const lt_ed_t * e) {
    char v[40]; snprintf(v, sizeof v, "%s moves", e->name);
    char m[160];

    /* 1: room to walk: four steps, and back */
    lt_open(e, S1, 5);
    lt_check(!e->changed() && lt_off(e->obj(3)), "nothing changed: Opslaan is grey", v);
    lt_check(!lt_clickable(e->obj(0)) && !lt_clickable(e->obj(1)), "no tile chosen: the switch is grey and dead", v);
    lt_check(lt_clickable(e->obj(-1)) && !e->obj(-2), "no tile chosen: Inhoud works, its panel is not open", v);
    lt_check(lt_off(e->obj(2)), "no tile chosen: the trash can is grey", v);
    lt_pick(e, 2);
    lt_check(lt_clickable(e->obj(0)) && lt_clickable(e->obj(1)), "tile chosen: the switch works", v);
    lt_mode(e, 0);
    lt_tap_side(e, 2, 0); lt_check(lt_at(e, 2, 5, 3), "step right", v);
    lt_check(e->changed() && !lt_off(e->obj(3)), "after a step: changed, Opslaan is active", v);
    lt_tap_side(e, 2, 1); lt_check(lt_at(e, 2, 4, 3), "step left, back where it was", v);
    lt_check(!e->changed() && lt_off(e->obj(3)), "back at the start: not changed, Opslaan grey again", v);
    lt_tap_side(e, 2, 2); lt_check(lt_at(e, 2, 4, 4), "step down", v);
    lt_tap_side(e, 2, 3); lt_check(lt_at(e, 2, 4, 3), "step up", v);
    lt_tap_side(e, 2, 3); lt_check(lt_at(e, 2, 4, 2), "step up again (free cells above)", v);
    lt_tap_side(e, 2, 2); lt_check(lt_at(e, 2, 4, 3) && !e->changed(), "step down: unchanged again", v);
    for (int k = 0; k < 4; k++) lt_tap_side(e, 2, 1);
    lt_check(lt_at(e, 2, 0, 3), "four steps left reach the edge", v);
    lt_tap_obj(e->obj(e->rect0 + 2)); pump(5);
    {   /* at the left edge there is no step left: the cell beside it does not exist; the tile stays */
        int c, r, w, h; e->pos(2, &c, &r, &w, &h);
        lt_check(c == 0, "the tile stays inside the grid", v);
    }
    lt_check(e->changed(), "moved away from the start: changed", v);
    for (int k = 0; k < 4; k++) lt_tap_side(e, 2, 0);
    lt_check(lt_at(e, 2, 4, 3) && !e->changed(), "four steps right: back at the start", v);

    /* 2: one free place further on is a jump, not reachable by steps */
    lt_open(e, S2, 8);
    lt_pick(e, 3); lt_mode(e, 0);
    lt_dump(e->name, "S2_steps_and_jump");
    lt_tap_side(e, 3, 0); lt_check(lt_at(e, 3, 1, 3), "S2: step right", v);
    lt_tap_side(e, 3, 1); lt_check(lt_at(e, 3, 0, 3), "S2: step left", v);
    lt_tap_cell(8, 6); pump(5);
    lt_check(lt_at(e, 3, 8, 6), "S2: the jump to the free corner at the bottom right", v);
    lt_tap_side(e, 3, 0); lt_check(lt_at(e, 3, 9, 6), "S2: from there it can step right", v);
    lt_tap_side(e, 3, 1); lt_check(lt_at(e, 3, 8, 6), "S2: and left again", v);
    lt_tap_cell(0, 3); pump(5);
    lt_check(lt_at(e, 3, 0, 3), "S2: the way back is a jump too (the old place is a region of its own)", v);
    lt_check(!e->changed(), "S2: back at the start: not changed", v);

    /* 3: boxed in: only jumps, one per free region */
    lt_open(e, S3, 6);
    lt_pick(e, 3); lt_mode(e, 0);
    lt_check(strcmp(e->sub(), tr("Geen vrije plek voor deze tegel", "No free place for this tile")) != 0, "S3: boxed in but with jumps: no 'no room' hint", v);
    lt_tap_cell(0, 0); pump(5); lt_check(lt_at(e, 3, 0, 0), "S3: jump to the top left corner", v);
    lt_tap_cell(4, 3); pump(5); lt_check(lt_at(e, 3, 4, 3), "S3: and back to the box", v);
    lt_tap_cell(7, 0); pump(5); lt_check(lt_at(e, 3, 7, 0), "S3: jump to the top right corner", v);
    lt_tap_cell(4, 3); pump(5); lt_check(lt_at(e, 3, 4, 3), "S3: back", v);
    lt_tap_cell(7, 5); pump(5); lt_check(lt_at(e, 3, 7, 5), "S3: jump to the bottom right corner", v);
    lt_tap_cell(4, 3); pump(5); lt_check(lt_at(e, 3, 4, 3), "S3: back", v);
    lt_tap_cell(0, 6); pump(5); lt_check(lt_at(e, 3, 0, 6), "S3: jump to the bottom left corner", v);
    lt_tap_cell(4, 3); pump(5); lt_check(lt_at(e, 3, 4, 3) && !e->changed(), "S3: back, unchanged", v);

    /* 4: full: nowhere to go, and it says so */
    lt_open(e, S4, 7);
    lt_pick(e, 3); lt_mode(e, 0);
    snprintf(m, sizeof m, "S4: full: the hint says there is no room (got '%s')", e->sub());
    lt_check(!strcmp(e->sub(), tr("Geen vrije plek voor deze tegel", "No free place for this tile")), m, v);
    lt_dump(e->name, "S4_no_room");
    lt_tap_obj(e->obj(e->rect0 + 3)); pump(5);
    lt_check(lt_at(e, 3, 4, 3) && !e->changed() && lt_off(e->obj(3)), "S4: nothing moves, Opslaan stays grey", v);
    lt_mode(e, 1);
    lt_check(strcmp(e->sub(), tr("Geen vrije plek voor deze tegel", "No free place for this tile")) != 0, "S4: in Formaat mode the hint is the Formaat one", v);

    /* 5: two separate free regions: a jump to each */
    lt_open(e, S5, 4);
    lt_pick(e, 0); lt_mode(e, 0);
    lt_tap_cell(4, 3); pump(5); lt_check(lt_at(e, 0, 4, 3), "S5: jump to the big region", v);
    lt_tap_side(e, 0, 0); lt_check(lt_at(e, 0, 5, 3), "S5: it can walk in there", v);
    lt_tap_side(e, 0, 1); lt_tap_side(e, 0, 1);
    lt_check(lt_at(e, 0, 4, 3), "S5: and not further left than the wall (the second tap selects the wall's neighbour or nothing)", v);
    lt_pick(e, 0);
    lt_tap_cell(0, 3); pump(5); lt_check(lt_at(e, 0, 0, 3), "S5: jump to the small region", v);
    lt_tap_cell(0, 0); pump(5); lt_check(lt_at(e, 0, 0, 0), "S5: and back to the first place", v);
    lt_check(lt_at(e, 0, 0, 0), "S5: unchanged place", v);

    /* 6: the free places are too small: no jumps, no steps */
    lt_open(e, S6, 11);
    lt_pick(e, 5); lt_mode(e, 0);
    lt_check(!strcmp(e->sub(), tr("Geen vrije plek voor deze tegel", "No free place for this tile")), "S6: free places too small: 'no room'", v);
}

static void lt_resize(const lt_ed_t * e) {
    char v[40]; snprintf(v, sizeof v, "%s resize", e->name);
    int inset = le_ctl_d() / 2 + 4;
    lt_open(e, S1, 5);
    lt_pick(e, 2); lt_mode(e, 1);                       /* tile 2 is 3x2 at 4,3 */
    lt_check(lt_is(e, 2, 4, 3, 3, 2), "start 4,3 3x2", v);
    int c, r, w, h;
    #define TX() (lt_x0 + c * lt_cw + 3)
    #define TY() (lt_y0 + r * lt_ch + 3)
    #define TW() (w * lt_cw - 6)
    #define TH() (h * lt_ch - 6)
    e->pos(2, &c, &r, &w, &h); sim_tap(lt_x0 + (c + w) * lt_cw + lt_cw / 2 - 3, TY() + TH() / 2); pump(5);
    lt_check(lt_is(e, 2, 4, 3, 4, 2), "+ on the right: wider", v);
    e->pos(2, &c, &r, &w, &h); sim_tap(lt_x0 + (c - 1) * lt_cw + lt_cw / 2 + 3, TY() + TH() / 2); pump(5);
    lt_check(lt_is(e, 2, 3, 3, 5, 2), "+ on the left: wider, the tile moves one cell left", v);
    e->pos(2, &c, &r, &w, &h); sim_tap(TX() + TW() / 2, lt_y0 + (r + h) * lt_ch + lt_ch / 2 - 3); pump(5);
    lt_check(lt_is(e, 2, 3, 3, 5, 3), "+ below: higher", v);
    e->pos(2, &c, &r, &w, &h); sim_tap(TX() + TW() / 2, lt_y0 + (r - 1) * lt_ch + lt_ch / 2 + 3); pump(5);
    lt_check(lt_is(e, 2, 3, 2, 5, 4), "+ above: higher, the tile moves one cell up", v);
    lt_check(e->changed() && !lt_off(e->obj(3)), "resized: changed, Opslaan active", v);
    e->pos(2, &c, &r, &w, &h); sim_tap(TX() + TW() - inset, TY() + TH() / 2); pump(5);
    lt_check(lt_is(e, 2, 3, 2, 4, 4), "- right: narrower", v);
    e->pos(2, &c, &r, &w, &h); sim_tap(TX() + inset, TY() + TH() / 2); pump(5);
    lt_check(lt_is(e, 2, 4, 2, 3, 4), "- left: narrower, the tile moves one cell right", v);
    e->pos(2, &c, &r, &w, &h); sim_tap(TX() + TW() / 2, TY() + TH() - inset); pump(5);
    lt_check(lt_is(e, 2, 4, 2, 3, 3), "- bottom: lower", v);
    e->pos(2, &c, &r, &w, &h); sim_tap(TX() + TW() / 2, TY() + inset); pump(5);
    lt_check(lt_is(e, 2, 4, 3, 3, 2) && !e->changed(), "- top: lower: back at the start, not changed", v);
    /* the minimum: no - at 2x2 (the minimum of a tile and of a block), so a tap there does nothing to the size */
    e->pos(2, &c, &r, &w, &h); sim_tap(TX() + TW() / 2, TY() + TH() - inset); pump(5);
    lt_check(lt_is(e, 2, 4, 3, 3, 2), "no - below the minimum height", v);
    e->pos(2, &c, &r, &w, &h); sim_tap(TX() + TW() - inset, TY() + TH() / 2); pump(5);
    e->pos(2, &c, &r, &w, &h); sim_tap(TX() + TW() - inset, TY() + TH() / 2); pump(5);
    e->pos(2, &c, &r, &w, &h);
    lt_check(w >= 2, "- never goes below the minimum width", v);
    /* no + where the next cells are taken: the tile at the grid edge and next to another tile */
    lt_open(e, S3, 6);
    lt_pick(e, 3); lt_mode(e, 1);
    e->pos(3, &c, &r, &w, &h);
    sim_tap(lt_x0 + (c + w) * lt_cw + lt_cw / 2 - 3, TY() + TH() / 2); pump(5);   /* lands on the neighbour: selects it */
    lt_check(lt_is(e, 3, 4, 3, 3, 2), "boxed in: nothing grows into a taken cell", v);
    #undef TX
    #undef TY
    #undef TW
    #undef TH
}

static void lt_misc(const lt_ed_t * e) {
    char v[40]; snprintf(v, sizeof v, "%s misc", e->name);
    int c, r, w, h;
    /* the trash can */
    lt_open(e, S1, 5);
    lt_pick(e, 2);
    lt_check(!lt_off(e->obj(2)), "a tile is chosen: the trash can works", v);
    lt_tap_obj(e->obj(2)); pump(10);
    lt_check(e->changed(), "after the trash can: changed", v);
    lt_check(!lt_off(e->obj(3)), "after the trash can: Opslaan active", v);
    lt_check(lt_off(e->obj(2)), "nothing chosen any more: the trash can is grey", v);
    /* the X closes at once when nothing changed */
    lt_open(e, S1, 5);
    lt_tap_obj(e->obj(8)); pump(20);
    lt_check(e->obj(8) == NULL, "X without changes closes at once (no popup)", v);
    /* the X with changes asks; each of the answers */
    lt_open(e, S1, 5);
    lt_pick(e, 2); lt_mode(e, 0); lt_tap_side(e, 2, 0);
    lt_tap_obj(e->obj(8)); pump(20);
    lt_check(e->obj(8) != NULL && e->popup(0) != NULL && e->popup(1) != NULL && e->popup(2) != NULL, "X with changes: the popup with three buttons", v);
    lt_tap_obj(e->popup(1)); pump(20);
    lt_check(e->obj(8) != NULL && e->popup(0) == NULL, "Verder bewerken: the popup is gone, the editor stays", v);
    lt_check(lt_at(e, 2, 5, 3), "Verder bewerken: the change is still there", v);
    lt_tap_obj(e->obj(8)); pump(20);
    lt_tap_obj(e->popup(2)); pump(20);
    lt_check(e->obj(8) == NULL, "Behoud oude indeling: the editor closes", v);
    lt_check(!screen_layout_editor_changed() && !screen_dim_layout_editor_changed(), "Behoud oude indeling: the working copies are dropped", v);
    (void)c; (void)r; (void)w; (void)h;
}

static void lt_session(void) {
    const char * v = "session";
    int x, y;
    /* home -> dim -> home keeps the edits of both, without a popup */
    lt_open(&LT_HOME, S1, 5);
    lt_pick(&LT_HOME, 2); lt_mode(&LT_HOME, 0); lt_tap_side(&LT_HOME, 2, 0);
    lt_check(lt_at(&LT_HOME, 2, 5, 3), "home: tile moved", v);
    lt_tap_obj(screen_layout_editor_sim_obj(7)); pump(30);                      /* the Dimscherm tab */
    lt_check(screen_layout_editor_sim_obj(8) == NULL, "Dimscherm tab: the home editor is gone", v);
    lt_check(screen_dim_layout_editor_sim_obj(8) != NULL, "Dimscherm tab: the dim editor is open", v);
    lt_check(screen_dim_layout_editor_sim_obj(9) == NULL, "Dimscherm tab: no popup", v);
    {   /* of the tabs only Dimscherm is lit */
        lv_obj_t * dt = screen_dim_layout_editor_sim_obj(7), * row = lv_obj_get_parent(dt);
        lv_color_t lit = lv_obj_get_style_bg_color(dt, 0);
        int same = 0;
        for (uint32_t i = 0; i < lv_obj_get_child_cnt(row); i++) same += lv_obj_get_style_bg_color(lv_obj_get_child(row, (int32_t)i), 0).full == lit.full;
        lt_check(same == 1, "Dimscherm tab: that tab is lit, the others are not", v);
    }
    lt_check(screen_layout_editor_changed(), "the home edit is kept while the dim editor is open", v);
    lt_check(!lt_off(screen_dim_layout_editor_sim_obj(3)), "the dim editor's Opslaan is active (the home edit counts)", v);
    lt_check(!screen_dim_layout_editor_changed(), "nothing changed in the dim layout itself", v);
    screen_dim_layout_editor_sim_geo(&lt_x0, &lt_y0, &lt_cw, &lt_ch);
    lt_tap_obj(screen_dim_layout_editor_sim_obj(4)); pump(30);                  /* the Hoofdscherm tab */
    lt_check(screen_layout_editor_sim_obj(8) != NULL && screen_dim_layout_editor_sim_obj(8) == NULL, "Hoofdscherm tab: back in the home editor", v);
    lt_check(screen_layout_editor_sim_obj(9) == NULL, "Hoofdscherm tab: no popup", v);
    lt_check(lt_at(&LT_HOME, 2, 5, 3), "back in the home editor: the moved tile is still moved", v);
    /* a change in the dim editor is kept too, and counts in the home editor */
    lt_tap_obj(screen_layout_editor_sim_obj(7)); pump(30);
    lt_check(screen_dim_layout_editor_sim_obj(8) != NULL, "to the dim editor again", v);
    lt_tap_obj(screen_dim_layout_editor_sim_obj(4)); pump(30);
    lt_check(screen_layout_editor_sim_obj(8) != NULL, "and back", v);
    lt_tap_obj(screen_layout_editor_sim_obj(5)); pump(30);                      /* Pagina 2 */
    lt_check(screen_layout_editor_sim_page() == 1, "Pagina 2 tab: the editor shows page 2", v);
    lt_check(screen_layout_editor_sim_obj(10 + 2) == NULL, "page 2: the tiles of page 1 are not there", v);
    lt_check(screen_layout_editor_changed(), "page 2: the edit of page 1 is kept", v);
    lt_tap_obj(screen_layout_editor_sim_obj(4)); pump(30);
    lt_check(screen_layout_editor_sim_page() == 0 && lt_at(&LT_HOME, 2, 5, 3), "Hoofdscherm: page 1, the move is still there", v);
    /* the X asks, and Behoud oude indeling drops both */
    lt_tap_obj(screen_layout_editor_sim_obj(8)); pump(20);
    lt_check(screen_layout_editor_sim_obj(9) != NULL, "X: the popup", v);
    lt_tap_obj(screen_layout_editor_sim_popup_btn(2)); pump(20);
    lt_check(screen_layout_editor_sim_obj(8) == NULL && !screen_layout_editor_changed(), "Behoud oude indeling: closed, the move is dropped", v);
    lt_check(g_layout.tiles[2].col == 4, "the saved layout is unchanged", v);
    (void)x; (void)y;

    /* a change in the dim layout only: the home editor offers Opslaan and the X asks */
    lt_open(&LT_DIM, S1, 5);
    lt_pick(&LT_DIM, 2); lt_mode(&LT_DIM, 0); lt_tap_side(&LT_DIM, 2, 0);
    lt_check(lt_at(&LT_DIM, 2, 5, 3), "dim: block moved", v);
    lt_tap_obj(screen_dim_layout_editor_sim_obj(4)); pump(30);
    lt_check(screen_layout_editor_sim_obj(8) != NULL, "dim -> home: the home editor", v);
    lt_check(!lt_off(screen_layout_editor_sim_obj(3)), "home: Opslaan active because of the dim change", v);
    lt_check(!screen_layout_editor_changed() && screen_dim_layout_editor_changed(), "only the dim layout changed", v);
    lt_tap_obj(screen_layout_editor_sim_obj(8)); pump(20);
    lt_check(screen_layout_editor_sim_obj(9) != NULL, "the X in the home editor asks (the dim change counts)", v);
    lt_tap_obj(screen_layout_editor_sim_popup_btn(2)); pump(20);
    lt_check(!screen_dim_layout_editor_changed() && g_dim_blocks[2].col == 4, "Behoud oude indeling drops the dim change", v);

    /* Wijzigingen toepassen saves both and restarts: run it in a child (the sim exits with 42 on a restart) */
    lt_open(&LT_HOME, S1, 5);
    for (int i = 0; i < DB_COUNT; i++) g_dim_blocks[i].visible = 0;
    g_dim_blocks[2] = (dim_block_t){ 4, 3, 3, 2, 1 };
    pid_t pid = fork();
    if (pid == 0) {
        lt_open(&LT_HOME, S1, 5);
        lt_pick(&LT_HOME, 2); lt_mode(&LT_HOME, 0); lt_tap_side(&LT_HOME, 2, 0);          /* home tile 2 to col 5 */
        lt_tap_obj(screen_layout_editor_sim_obj(7)); pump(30);
        screen_dim_layout_editor_sim_geo(&lt_x0, &lt_y0, &lt_cw, &lt_ch);
        lt_tap_obj(screen_dim_layout_editor_sim_obj(20 + 2)); pump(5);
        lt_mode(&LT_DIM, 0); lt_tap_side(&LT_DIM, 2, 1);                                  /* dim block 2 to col 3 */
        lt_tap_obj(screen_dim_layout_editor_sim_obj(8)); pump(20);
        lt_tap_obj(screen_dim_layout_editor_sim_popup_btn(0)); pump(20);                  /* Wijzigingen toepassen */
        _exit(7);                                                                         /* not reached: the restart exits 42 */
    }
    int st = 0;
    if (pid > 0) waitpid(pid, &st, 0);
    lt_check(pid > 0 && WIFEXITED(st) && WEXITSTATUS(st) == 42, "Wijzigingen toepassen asks for a restart", v);
    layout_load_named(settings.active_layout);
    dim_layout_load();
    lt_check(g_layout.count == 5 && g_layout.tiles[2].col == 5 && g_layout.tiles[2].row == 3, "Wijzigingen toepassen saved the home layout", v);
    lt_check(g_dim_blocks[2].col == 3 && g_dim_blocks[2].row == 3, "Wijzigingen toepassen saved the dim layout too", v);
    screen_layout_editor_close(); screen_dim_layout_editor_close();

    /* Opslaan answers at once: the note "Indeling wordt toegepast" is up before the saving and the restart start.
     * (a child process again: the restart exits it) */
    pid = fork();
    if (pid == 0) {
        lt_open(&LT_HOME, S1, 5);
        lt_pick(&LT_HOME, 2); lt_mode(&LT_HOME, 0); lt_tap_side(&LT_HOME, 2, 0);
        int before = le_applying();
        lv_area_t a; lv_obj_get_coords(screen_layout_editor_sim_obj(3), &a);
        tap_x = (a.x1 + a.x2) / 2; tap_y = (a.y1 + a.y2) / 2; tap_pressed = 1; pump(4);
        tap_pressed = 0; pump(4);                                                         /* about 130 ms: the note is up, the restart is not */
        lt_dump("home", "applying");
        _exit(before ? 52 : le_applying() ? 50 : 51);
    }
    st = 0;
    if (pid > 0) waitpid(pid, &st, 0);
    lt_check(pid > 0 && WIFEXITED(st) && WEXITSTATUS(st) == 50, "Opslaan: the note 'Indeling wordt toegepast' is up at once, before the restart", v);
}

/* "+ Tegel" of the dim screen: in the place that came free, at the largest size that fits, never on another block. */
static void lt_dim_add_gas(void) {
    lt_tap_obj(screen_dim_layout_editor_sim_obj(11)); pump(10);
    lv_obj_t * first = screen_dim_layout_editor_sim_obj(14), * l = first ? ect_find_label(lv_obj_get_parent(first), "Gas") : NULL;
    lt_check(l != NULL, "+ Tegel offers Gas", "dim add");
    if (l) { lv_obj_scroll_to_view(lv_obj_get_parent(l), LV_ANIM_OFF); pump(5); lt_tap_obj(lv_obj_get_parent(l)); pump(10); }
}
static int lt_dim_gas_at(int col, int row, int w, int h) {
    int c = -1, r = -1, a = 0, b = 0, over = 0, on[LAYOUT_ROWS][LAYOUT_COLS] = {{0}};
    for (int i = 0; i < DB_COUNT; i++)
        if (screen_dim_layout_editor_sim_block(i, &c, &r, &a, &b) == 1)
            for (int y = r; y < r + b; y++) for (int x = c; x < c + a; x++) over |= on[y][x]++;
    int vis = screen_dim_layout_editor_sim_block(DB_GAS, &c, &r, &a, &b) == 1;
    int ok = !over && (w ? vis && c == col && r == row && a == w && b == h : !vis);
    if (!ok) fprintf(stderr, "[layouttest]   Gas is at %d,%d %dx%d visible %d, overlap %d\n", c, r, a, b, vis, over);
    return ok;
}
static void lt_dim_add(void) {
    const char * v = "dim add";
    int was = settings.dim_bars_vertical;
    for (int k = 0; k < 5; k++) {
        screen_layout_editor_close(); screen_dim_layout_editor_close();
        settings.dim_bars_vertical = k != 3;
        for (int i = 0; i < DB_COUNT; i++) g_dim_blocks[i].visible = 0;
        g_dim_blocks[DB_THERMO] = (dim_block_t){ 2, 0, 4, 6, 1 };        /* the layout of a user */
        g_dim_blocks[DB_FORECAST] = (dim_block_t){ 0, 6, 8, 2, 1 };
        g_dim_blocks[DB_WASTE] = (dim_block_t){ 10, 0, 2, 4, 1 };
        g_dim_blocks[DB_AGENDA] = (dim_block_t){ 9, 4, 3, 4, 1 };
        g_dim_blocks[DB_RAINFALL] = (dim_block_t){ 0, 3, 2, 3, 1 };
        g_dim_blocks[DB_CLOCKSTUDIO] = (dim_block_t){ 6, 0, 4, 4, 1 };
        g_dim_blocks[DB_BOILER] = (dim_block_t){ 6, 4, 2, 2, 1 };
        g_dim_blocks[DB_ENERGY] = (dim_block_t){ 8, 4, 1, 4, 1 };
        g_dim_blocks[DB_WEATHER] = (dim_block_t){ 0, 0, 2, 3, k != 1 };
        if (k == 3) { g_dim_blocks[DB_AGENDA] = (dim_block_t){ 8, 5, 4, 3, 1 }; g_dim_blocks[DB_ENERGY] = (dim_block_t){ 8, 4, 4, 1, 1 }; }
        screen_dim_layout_editor_show(); pump(30);
        int out = k == 2 ? DB_WEATHER : DB_ENERGY;
        if (k != 4) { lt_tap_obj(screen_dim_layout_editor_sim_obj(20 + out)); pump(5); lt_tap_obj(screen_dim_layout_editor_sim_obj(2)); pump(10); }
        lt_dim_add_gas();
        if (k == 0) lt_dump("dim", "add_gas");
        switch (k) {
        case 0: lt_check(lt_dim_gas_at(8, 4, 1, 4), "a full screen: Gas gets the place and the size of the Stroom bar", v); break;
        case 1: lt_check(lt_dim_gas_at(8, 4, 1, 4), "also with a free place more to the top left", v); break;
        case 2: lt_check(lt_dim_gas_at(0, 0, 1, 3), "a lower hole: as high as it is", v); break;
        case 3: lt_check(lt_dim_gas_at(8, 4, 4, 1), "lying bars too", v); break;
        default:
            lt_dump("dim", "add_full");
            lt_check(lt_dim_gas_at(0, 0, 0, 0), "no room at all: nothing is placed on another block", v);
            lt_check(!strncmp(screen_dim_layout_editor_sim_subtitle(), tr("Geen ruimte", "No room"), 7), "and the line at the top says so", v);
        }
    }
    screen_dim_layout_editor_close();
    settings.dim_bars_vertical = was;
}

static void lt_dim_only(void) {
    const char * v = "dim extra";
    /* Inhoud: the Integratie block gets its choices, the others say that their content is fixed */
    for (int i = 0; i < DB_COUNT; i++) g_dim_blocks[i].visible = 0;
    g_dim_blocks[DB_INTEG] = (dim_block_t){ 0, 3, 3, 2, 1 };
    g_dim_blocks[DB_THERMO] = (dim_block_t){ 4, 3, 4, 2, 1 };
    tile_slots_bind(TILE_SLOT_DIM, "");
    screen_layout_editor_close(); screen_dim_layout_editor_close();
    screen_dim_layout_editor_show(); pump(30);
    lt_dump("dim", "integratie_none_chosen");
    lv_obj_t * integ = screen_dim_layout_editor_sim_obj(20 + DB_INTEG);
    lt_check(integ && ect_find_label(integ, tr("Nog niets gekozen", "Nothing chosen yet")), "no app chosen: the block says so", v);
    lt_tap_obj(screen_dim_layout_editor_sim_obj(-1)); pump(10);
    lv_obj_t * pan = screen_dim_layout_editor_sim_obj(-2);
    lt_check(pan != NULL, "Inhoud: the panel", v);
    lt_tap_obj(screen_dim_layout_editor_sim_obj(20 + DB_THERMO)); pump(5);
    lt_check(pan && ect_find_label(pan, tr("Dit blok heeft een vaste inhoud.", "This block has fixed content.")), "the thermostat block: fixed content", v);
    lt_tap_obj(screen_dim_layout_editor_sim_obj(20 + DB_INTEG)); pump(5);
    lv_obj_t * dd = pan ? htt_find_dd(pan, tr("Geen", "None")) : NULL;
    lt_check(dd != NULL && !ect_find_label(pan, tr("Wisselen", "Rotate")), "the Integratie block: a list, and no Wisselen", v);
    lt_dump("dim", "integratie_chosen");
    if (dd && lv_dropdown_get_option_cnt(dd) > 1) {
        char nm[64];
        lv_dropdown_set_selected(dd, 1); lv_dropdown_get_selected_str(dd, nm, sizeof nm);
        lv_event_send(dd, LV_EVENT_VALUE_CHANGED, NULL); pump(5);
        lt_check(ect_find_label(screen_dim_layout_editor_sim_obj(20 + DB_INTEG), nm) != NULL, "an app is chosen: its name shows in the block", v);
        lt_check(screen_dim_layout_editor_changed() && !screen_dim_layout_editor_restarts(), "that is a change that needs no restart", v);
        lt_check(!settings.tile_slot_dim[0], "and it is not kept before Opslaan", v);
        lt_tap_obj(screen_dim_layout_editor_sim_obj(3)); pump(20);
        lt_check(settings.tile_slot_dim[0] && !screen_dim_layout_editor_sim_obj(8), "Opslaan: kept, the editor is closed", v);
    }
    tile_slots_bind(TILE_SLOT_DIM, "");
    screen_dim_layout_editor_close();

    /* hide with the trash can, bring back with + Tegel */
    static const lt_box S[] = { {0,0,3,2}, {4,0,3,2}, {8,0,3,2} };
    lt_open(&LT_DIM, S, 3);
    int c, r, w, h;
    lt_pick(&LT_DIM, 1);
    lt_tap_obj(screen_dim_layout_editor_sim_obj(2)); pump(10);
    lt_check(screen_dim_layout_editor_sim_block(1, &c, &r, &w, &h) == 0, "the trash can hides the block", v);
    lt_check(screen_dim_layout_editor_changed(), "hiding is a change", v);
    lt_tap_obj(screen_dim_layout_editor_sim_obj(11)); pump(10);
    lv_obj_t * first = screen_dim_layout_editor_sim_obj(14);
    lt_check(first != NULL, "+ Tegel lists the hidden blocks", v);
    lt_tap_obj(first); pump(10);
    int back = 0;
    for (int i = 0; i < DB_COUNT; i++) if (screen_dim_layout_editor_sim_block(i, &c, &r, &w, &h) == 1) back++;
    lt_check(back == 3, "choosing one brings a block back (three visible again)", v);
    /* Gebruik standaard asks first; Annuleer does nothing */
    lt_tap_obj(screen_dim_layout_editor_sim_obj(12)); pump(10);
    lt_check(screen_dim_layout_editor_sim_obj(13) != NULL, "Gebruik standaard asks first", v);
    lt_tap_obj(screen_dim_layout_editor_sim_popup_btn(0)); pump(10);
    lt_check(screen_dim_layout_editor_sim_obj(13) == NULL && screen_dim_layout_editor_sim_obj(8) != NULL, "Annuleer: the popup is gone, the editor stays", v);
    lt_tap_obj(screen_dim_layout_editor_sim_obj(12)); pump(10);
    lt_tap_obj(screen_dim_layout_editor_sim_obj(8)); pump(10);
    lt_check(screen_dim_layout_editor_sim_obj(13) == NULL && screen_dim_layout_editor_sim_obj(9) != NULL && screen_dim_layout_editor_changed(),
             "the X over that question: unsaved changes are asked about, not dropped", v);
    screen_dim_layout_editor_close();
}

/* "+ Tegel" with "Passend": the type gets the size it needs at a free place. Energiestroom (3x3 at
 * least) goes into the one free 3x3 hole; a clock on an almost empty page gets the usual 3x2. */
static void lt_fit(void) {
    const lt_box full[] = { { 0, 0, 12, 5 }, { 0, 5, 9, 3 } };      /* free: columns 9-11, rows 5-7 */
    lt_open(&LT_HOME, full, 2);
    screen_layout_editor_sim_add(); pump(10);
    screen_layout_editor_sim_pick(LT_ENERGYFLOW); pump(10);
    int c = -1, r = -1, w = 0, h = 0;
    int ok = lt_home_pos(2, &c, &r, &w, &h);
    lt_check(ok && c == 9 && r == 5 && w == 3 && h == 3, "Passend: Energiestroom fills the free 3x3 hole", "home");
    lt_check(lt_home_pos(0, &c, &r, &w, &h) && c == 0 && r == 0 && w == 12 && h == 5, "Passend: the other tiles stay where they are", "home");
    LT_HOME.close(); pump(10);
    lt_dim_add();

    const lt_box corner[] = { { 9, 6, 3, 2 } };    /* one small tile, bottom right (0 tiles = the default layout) */
    lt_open(&LT_HOME, corner, 1);
    screen_layout_editor_sim_add(); pump(10);
    screen_layout_editor_sim_pick(LT_CLOCK); pump(10);
    ok = lt_home_pos(1, &c, &r, &w, &h);
    lt_check(ok && c == 0 && r == 0 && w == 3 && h == 2, "Passend: a clock on an almost empty page is 3x2", "home");
    LT_HOME.close(); pump(10);

    /* "Type wijzigen": a selected Integratie tile becomes Energiestroom, at its place and size. */
    const lt_box big[] = { { 0, 0, 6, 4 }, { 6, 0, 6, 4 } };
    lt_open(&LT_HOME, big, 2);
    lt_pick(&LT_HOME, 0);
    screen_layout_editor_sim_change_type(); pump(10);
    screen_layout_editor_sim_pick(LT_ENERGYFLOW); pump(10);
    ok = lt_home_pos(0, &c, &r, &w, &h);
    lt_check(screen_layout_editor_sim_type(0) == LT_ENERGYFLOW && ok && c == 0 && r == 0 && w == 6 && h == 4,
             "Type wijzigen: the selected tile becomes Energiestroom in its place", "home");
    lt_check(screen_layout_editor_sim_type(1) == LT_SLOT, "Type wijzigen: the other tile stays an Integratie tile", "home");
    LT_HOME.close(); pump(10);
}

/* The "Tegel toevoegen" window: free places, tabs, pictures made one by one, the sizes step and the way back. */
static int lt_wait_pictures(void) {                         /* pump until every picture is made; frames used, -1 = never */
    for (int k = 0; k < 800; k++) { pump(2); if (!ui_tile_add_pending_sim()) return k; }
    return -1;
}
static void lt_addwin(void) {
    const char * v = "home";
    /* the page of the mockups: free places 4x2 (bottom right), 8x1 and 1x2 */
    const lt_box part[] = { { 0, 0, 4, 3 }, { 4, 0, 4, 3 }, { 8, 0, 4, 4 }, { 0, 3, 3, 2 }, { 4, 3, 4, 2 },
                            { 8, 4, 4, 2 }, { 0, 6, 5, 2 }, { 5, 6, 3, 2 } };
    lt_open(&LT_HOME, part, 8);
    screen_layout_editor_sim_add(); pump(10);
    lt_check(ui_tile_add_is_open(), "the add window opens", v);
    int w0 = 0, h0 = 0;
    lt_check(ui_tile_add_sim_spots(&w0, &h0) == 3 && w0 == 4 && h0 == 2, "three free places, the squarest first (4x2)", v);
    lt_check(ui_tile_add_sim_step() == 1, "it starts on step 1", v);
    lt_check(lt_wait_pictures() >= 0, "the pictures of the first tab get made", v);
    int n0 = ui_tile_add_sim_items();
    lt_check(n0 > 0, "the first tab has tiles", v);
    /* only tiles that fit 4x2: Nieuws (ticker) 4x1 yes, Energiestroom 3x3 no */
    int ticker = -1, eflow = -1, placed_grey = 0;
    for (int t = 0; t < 5; t++) {
        ui_tile_add_sim_tab(t); lt_wait_pictures();
        for (int i = 0; i < ui_tile_add_sim_items(); i++) {
            if (ui_tile_add_sim_item_type(i) == LT_NEWS_TICKER) ticker = ui_tile_add_sim_item_grey(i);
            if (ui_tile_add_sim_item_type(i) == LT_ENERGYFLOW) eflow = ui_tile_add_sim_item_grey(i);
            if (ui_tile_add_sim_item_grey(i) == 2) placed_grey++;
        }
    }
    lt_check(ticker == 0, "a tile that fits the place (the 4x1 ticker) can be picked", v);
    lt_check(eflow == 1, "a tile that does not fit the place (Energiestroom 3x3) is there, grey", v);
    lt_check(placed_grey == 0, "no tile of this page is grey for being placed twice here (the mock page uses Integratie tiles only)", v);
    /* switching tabs drops the pictures of the tab that is gone */
    ui_tile_add_sim_tab(1); pump(3);
    ui_tile_add_sim_tab(2); pump(3);
    lt_check(ui_tile_add_pending_sim() <= ui_tile_add_sim_items(), "after a tab switch only the shown tab is waiting for pictures", v);
    lt_wait_pictures();
    /* a tile with more sizes: step 2, back, and Toevoegen puts it on the place */
    int cnt = screen_layout_editor_sim_count();
    int found = 0;
    for (int t = 0; t < 5 && !found; t++) {
        ui_tile_add_sim_tab(t); lt_wait_pictures();
        for (int i = 0; i < ui_tile_add_sim_items(); i++)
            if (ui_tile_add_sim_item_type(i) == LT_WEATHER_NOW) { lv_event_send(ui_tile_add_sim_item(i), LV_EVENT_CLICKED, NULL); found = 1; break; }
    }
    pump(5);
    lt_check(found && ui_tile_add_sim_step() == 2, "Weer nu has more sizes: step 2", v);
    lt_check(lt_wait_pictures() >= 0, "the pictures of the sizes get made", v);
    lt_check(ui_tile_add_sim_back() != NULL && ui_tile_add_sim_add() != NULL, "step 2 has its two buttons", v);
    lv_event_send(ui_tile_add_sim_back(), LV_EVENT_CLICKED, NULL); pump(5);
    lt_check(ui_tile_add_is_open() && ui_tile_add_sim_step() == 1, "Andere tegel kiezen goes back to step 1", v);
    lt_wait_pictures();
    found = 0;
    for (int t = 0; t < 5 && !found; t++) {
        ui_tile_add_sim_tab(t); lt_wait_pictures();
        for (int i = 0; i < ui_tile_add_sim_items(); i++)
            if (ui_tile_add_sim_item_type(i) == LT_WEATHER_NOW) { lv_event_send(ui_tile_add_sim_item(i), LV_EVENT_CLICKED, NULL); found = 1; break; }
    }
    pump(5);
    lv_event_send(ui_tile_add_sim_add(), LV_EVENT_CLICKED, NULL); pump(10);
    int c = -1, r = -1, w = 0, h = 0;
    lt_check(!ui_tile_add_is_open(), "Toevoegen closes the window", v);
    lt_check(screen_layout_editor_sim_count() == cnt + 1 && lt_home_pos(cnt, &c, &r, &w, &h) && c == 8 && r == 6 && w == 3 && h == 2,
             "the tile lands on the chosen place (4x2 at the bottom right) at 3x2", v);
    lt_check(tile_thumb_pending() == 0, "no picture is waiting after the window closed", v);
    lt_check(tile_thumb_cached() == 0, "no picture is kept after the window closed (the next time shows today's data)", v);
    screen_layout_editor_sim_add(); pump(10); lt_wait_pictures();
    lt_check(tile_thumb_cached() > 0, "the window makes its pictures again", v);
    lv_event_send(ui_tile_add_sim_back(), LV_EVENT_CLICKED, NULL); pump(5);
    lt_check(tile_thumb_cached() == 0, "Terug drops the pictures it showed", v);
    /* Terug closes without adding */
    screen_layout_editor_sim_add(); pump(10);
    lv_event_send(ui_tile_add_sim_back(), LV_EVENT_CLICKED, NULL); pump(5);
    lt_check(!ui_tile_add_is_open() && screen_layout_editor_sim_count() == cnt + 1, "Terug closes the window and adds nothing", v);
    LT_HOME.close(); pump(10);

    /* a full page: no free place, the window says so and still offers tiles at their smallest size */
    const lt_box full[] = { { 0, 0, 12, 8 } };
    lt_open(&LT_HOME, full, 1);
    screen_layout_editor_sim_add(); pump(10);
    lt_check(ui_tile_add_sim_spots(&w0, &h0) == 0, "a full page has no free place", v);
    lt_check(lt_wait_pictures() >= 0, "its pictures get made too", v);
    LT_HOME.close(); pump(10);
}

/* `tiletest [dir [allow-list]]`: the home tiles one by one (tile_preview.c builds each of them on its own, the way the
 * "Tegel toevoegen" window does).
 *   1. every tile type at every size from its minimum up (layout_type_min), checked by the layout checker (ui_check.c):
 *      cut or overlapping text, text outside the tile, missing glyphs. A finding is compared by name + kind + text, as
 *      scripts/ui_check_matrix.sh does, with the allow-list scripts/ui_check_allow_tiles.txt (it may only shrink).
 *      Run it with SIM_DATA=normal / full / empty / long / extreme for the other data (see mock_state()).
 *   2. the home screen stays whole: building and deleting every picture changes nothing on the home screen (same
 *      objects, same places, no memory kept), and the home tile still follows its data afterwards (each preview puts
 *      the tile's own widget pointers back: one that is left out makes a home tile dead, or crashes).
 * Exit 1 when a check fails. */
#include <malloc.h>
#include "tile_preview.h"

static int tt_n, tt_fail;
static void tt_check(int ok, const char * what) {
    tt_n++;
    if (!ok) tt_fail++;
    if (!ok || getenv("SIM_TEST_VERBOSE")) fprintf(stderr, "[tiletest] %s %s\n", ok ? "ok  " : "FAIL", what);
}

/* [check] <name> <KIND> "<text>" x,y WxH  detail   ->   [check] <name> <KIND> "<text>"   (and single spaces) */
static void tt_norm(const char * in, char * out, size_t n) {
    size_t len = strlen(in), cut = len;
    for (size_t i = 0; i + 1 < len; i++) {
        int a, b, c, d;
        if (in[i] == '"' && in[i + 1] == ' ' && sscanf(in + i + 2, "%d,%d %dx%d", &a, &b, &c, &d) == 4) cut = i + 1;
    }
    size_t k = 0;
    for (size_t i = 0; i < cut && k + 1 < n; i++) {
        if (in[i] == ' ' && k && out[k - 1] == ' ') continue;
        if (in[i] == '\n') continue;
        out[k++] = in[i];
    }
    out[k] = 0;
}

static char (*tt_allow)[200];
static int tt_nallow;
static void tt_load_allow(const char * path) {
    if (!path) return;
    FILE * f = fopen(path, "r");
    if (!f) { fprintf(stderr, "[tiletest] allow-list %s not found\n", path); return; }
    tt_allow = calloc(400, sizeof *tt_allow);
    char line[400];
    while (tt_nallow < 400 && fgets(line, sizeof line, f)) {
        if (line[0] == '#' || line[0] == '\n') continue;
        tt_norm(line, tt_allow[tt_nallow], sizeof tt_allow[0]);
        /* an allow-list line has no coordinates: keep it as it is, single-spaced */
        size_t k = 0; char * o = tt_allow[tt_nallow];
        for (char * p = line; *p && k + 1 < sizeof tt_allow[0]; p++) {
            if (*p == '\n') continue;
            if (*p == ' ' && k && o[k - 1] == ' ') continue;
            o[k++] = *p;
        }
        o[k] = 0;
        tt_nallow++;
    }
    fclose(f);
}
static int tt_allowed(const char * norm) {
    for (int i = 0; i < tt_nallow; i++) if (!strcmp(tt_allow[i], norm)) return 1;
    return 0;
}

/* A label whose box sticks out of the tile is cut by the tile's edge (ui_check.c compares with the label's parent, which is
 * wider than the tile's inside, so it let "Kies apparaten" through on a 2x2 tile). Prints like ui_check.c (kind CUT). */
static void tt_cut_check(lv_obj_t * o, const char * name, const lv_area_t * card) {
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return;
    if (lv_obj_check_type(o, &lv_label_class)) {
        lv_area_t a;
        lv_obj_get_coords(o, &a);
        const char * t = lv_label_get_text(o);
        if (t && t[0] && (a.x1 < card->x1 - 1 || a.x2 > card->x2 + 1 || a.y1 < card->y1 - 1 || a.y2 > card->y2 + 1)) {
            char buf[48]; size_t k = 0;
            for (; t[k] && k < sizeof buf - 1; k++) buf[k] = t[k] == '\n' ? ' ' : t[k];
            if (t[k]) while (k > 0 && ((unsigned char)t[k] & 0xC0) == 0x80) k--;
            buf[k] = 0;
            printf("[check] %-12s %-8s \"%s\" %d,%d %dx%d  the label sticks out of the tile\n", name, "CUT", buf,
                   (int)a.x1, (int)a.y1, (int)lv_area_get_width(&a), (int)lv_area_get_height(&a));
        }
    }
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); i++) tt_cut_check(lv_obj_get_child(o, i), name, card);
}

/* run the checker on `card`, with what it prints (stdout) caught in a file; returns the findings that are not on the
 * allow-list (each printed as a [tiletest] line) */
static int tt_run_check(lv_obj_t * card, const char * name, int is_min) {
    fflush(stdout);
    int saved = dup(1);
    FILE * tf = tmpfile();
    if (!tf || saved < 0) return 0;
    dup2(fileno(tf), 1);
    ui_check_run(card, name);
    lv_area_t ca;
    lv_obj_get_coords(card, &ca);
    tt_cut_check(card, name, &ca);
    fflush(stdout);
    dup2(saved, 1);
    close(saved);
    rewind(tf);
    char line[600], norm[200];
    int bad = 0;
    while (fgets(line, sizeof line, tf)) {
        if (strncmp(line, "[check]", 7)) continue;
        tt_norm(line, norm, sizeof norm);
        if (tt_allowed(norm)) continue;
        bad++;
        fprintf(stderr, "[tiletest] NEW%s %s", is_min ? " (at the minimum size)" : "", line);
    }
    fclose(tf);
    return bad;
}

static const char * tt_type_id(int t) {
    static const char * const id[LT_COUNT] = {
        [LT_NONE] = "none", [LT_THERMOSTAT] = "thermostat", [LT_FORECAST] = "forecast", [LT_NEWS_TICKER] = "ticker",
        [LT_NEWS_SUMMARY] = "newssum", [LT_CALENDAR] = "calendar", [LT_ENERGY] = "energy", [LT_WATER] = "water",
        [LT_VENT] = "vent", [LT_FAMILY] = "family", [LT_WASTE] = "waste", [LT_LIGHTS] = "lights", [LT_SLOT] = "slot",
        [LT_SONOS] = "sonos", [LT_CLOCK] = "clock", [LT_RAINFALL] = "rain", [LT_SMARTPLUG] = "plug",
        [LT_CLIMATE] = "climate", [LT_CLOCKSTUDIO] = "clockstudio", [LT_HOMEY_FLOWS] = "flows", [LT_THERMO_DIAL] = "dial",
        [LT_WIFIQR] = "wifiqr", [LT_WEATHER_NOW] = "wxnow", [LT_RADAR] = "radar", [LT_CAMERA] = "camera",
        [LT_PINNED] = "pinned", [LT_ENERGYFLOW] = "eflow", [LT_CAMERA2] = "camera2", [LT_CAMERA3] = "camera3", [LT_CAMERA4] = "camera4",
    };
    return id[t] ? id[t] : "?";
}

/* The objects of the home screen as text, a line per object: class, place, size, hidden, children, and of a label its
 * text and the height of its font (a text with a ':' is a time or a date and moves on: left out). */
typedef struct { char * s; size_t n, cap; } tt_snap_t;
static void tt_snap_obj(tt_snap_t * b, lv_obj_t * o, int depth) {
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    int label = lv_obj_check_type(o, &lv_label_class);
    const char * t = label ? lv_label_get_text(o) : "";
    if (b->n + 400 > b->cap) { b->cap = b->cap * 2 + 65536; b->s = realloc(b->s, b->cap); if (!b->s) abort(); }
    b->n += (size_t)snprintf(b->s + b->n, 400, "%d %p %d,%d-%d,%d hid%d ch%d font%d ", depth, (void *)lv_obj_get_class(o),
                             (int)a.x1, (int)a.y1, (int)a.x2, (int)a.y2, lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN) ? 1 : 0,
                             (int)lv_obj_get_child_cnt(o), label ? (int)lv_font_get_line_height(lv_obj_get_style_text_font(o, LV_PART_MAIN)) : 0);
    if (!strchr(t, ':'))
        for (int i = 0; t[i] && i < 200; i++) b->s[b->n++] = t[i] == '\n' ? '|' : t[i];
    b->s[b->n++] = '\n'; b->s[b->n] = 0;
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); i++) tt_snap_obj(b, lv_obj_get_child(o, i), depth + 1);
}
static char * tt_snap(lv_obj_t * o) { tt_snap_t b = {0}; tt_snap_obj(&b, o, 0); return b.s; }
/* the same? else print the first lines that differ */
static int tt_snap_same(const char * a, const char * b) {
    if (!strcmp(a, b)) return 1;
    for (int shown = 0; *a && *b && shown < 6; ) {
        size_t la = strcspn(a, "\n"), lb = strcspn(b, "\n");
        if (la != lb || memcmp(a, b, la)) { fprintf(stderr, "[tiletest]   was: %.*s\n[tiletest]   now: %.*s\n", (int)la, a, (int)lb, b); shown++; }
        a += la + 1; b += lb + 1;
    }
    return 0;
}
static int tt_find_text(lv_obj_t * o, const char * txt) {
    if (lv_obj_check_type(o, &lv_label_class) && strstr(lv_label_get_text(o), txt)) return 1;
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); i++) if (tt_find_text(lv_obj_get_child(o, i), txt)) return 1;
    return 0;
}

static int sim_tiletest(const char * dir, const char * allow) {
    (void)dir;
    tt_load_allow(allow);
    /* the default layout plus a Weer nu tile: the home tile whose data the last check follows */
    layout_reset_default();
    g_layout.tiles[g_layout.count++] = (layout_tile_t){ .type = LT_WEATHER_NOW, .page = 0, .col = 0, .row = 6, .w = 3, .h = 2, .visible = 1, .slot = -1 };
    ui_init();
    pump(60);

    /* TILETEST_SHEET=<prefix>: every tile at its minimum size on two sheets (<prefix>1.ppm, <prefix>2.ppm), to look at */
    if (getenv("TILETEST_SHEET")) {
        for (int sheet = 0; sheet < 2; sheet++) {
            int x = 0, y = 0, rowh = 0;
            lv_obj_t * cards[LT_COUNT];
            int nc = 0;
            lv_obj_t * back = lv_obj_create(lv_layer_top());           /* the home screen is not part of the picture */
            lv_obj_remove_style_all(back);
            lv_obj_set_size(back, DISP_HOR, DISP_VER);
            lv_obj_set_style_bg_color(back, lv_color_hex(THEME_BG), 0);
            lv_obj_set_style_bg_opa(back, LV_OPA_COVER, 0);
            for (int type = 1 + sheet * 13; type < LT_COUNT && type < 14 + sheet * 13; type++) {
                int mw = 2, mh = 2;
                layout_type_min(type, &mw, &mh);
                lv_obj_t * c = tile_preview_sim_build(type, mw < 1 ? 1 : mw, mh < 1 ? 1 : mh);
                if (!c) continue;
                int w, h;
                tile_preview_px(mw < 1 ? 1 : mw, mh < 1 ? 1 : mh, &w, &h);
                if (x + w > DISP_HOR) { x = 0; y += rowh + 6; rowh = 0; }
                lv_obj_set_pos(c, x, y);
                x += w + 6; if (h > rowh) rowh = h;
                cards[nc++] = c;
            }
            pump(5);
            char p[300];
            snprintf(p, sizeof p, "%s%d.ppm", getenv("TILETEST_SHEET"), sheet + 1);
            dump_ppm(p);
            for (int i = 0; i < nc; i++) lv_obj_del(cards[i]);
            lv_obj_del(back);
            pump(2);
        }
    }

    /* The clock tile of the home screen shows the minutes: a run over a minute change would see "17" become "18". The
     * comparison takes a few seconds, so in the last 20 seconds of a minute wait for the next one. */
    int left = 60 - (int)(time(NULL) % 60);
    if (left <= 20) sleep((unsigned)left + 1);
    lv_obj_t * home = lv_scr_act();
    pump(80);                                                    /* the home refresh has run */
    char * snap0 = tt_snap(home);

    /* 1. every tile at every size */
    int builds = 0, tiles_bad = 0, bad_min = 0;
    for (int type = 1; type < LT_COUNT; type++) {
        int mw = 2, mh = 2;
        layout_type_min(type, &mw, &mh);
        if (mw < 1) mw = 1;
        if (mh < 1) mh = 1;
        int wl[7] = { mw, mw + 1, 3, 4, 6, 8, 12 }, hl[7] = { mh, mh + 1, 2, 3, 4, 6, 8 };
        int done[13][9] = {{0}};
        for (int iw = 0; iw < 7; iw++)
            for (int ih = 0; ih < 7; ih++) {
                int w = wl[iw], h = hl[ih];
                if (w < mw || h < mh || w > 12 || h > 8 || done[w][h]) continue;
                done[w][h] = 1;
                lv_obj_t * card = tile_preview_sim_build(type, w, h);
                char name[40];
                snprintf(name, sizeof name, "tile_%s_%dx%d", tt_type_id(type), w, h);
                tt_n++;
                builds++;
                if (!card) { tt_fail++; fprintf(stderr, "[tiletest] FAIL %s: no card\n", name); continue; }
                int min = (w == mw && h == mh);
                int bad = tt_run_check(card, name, min);
                lv_obj_del(card);
                if (bad) { tt_fail++; tiles_bad++; if (min) bad_min++; }
                pump(1);
            }
    }
    fprintf(stderr, "[tiletest] %d tile builds, %d with findings that are not allow-listed (%d at the minimum size), %d allow-listed lines\n",
            builds, tiles_bad, bad_min, tt_nallow);

    /* 2. the home screen stays whole */
    pump(80);                                                    /* the home refresh has run */
    char * snap1 = tt_snap(home);
    tt_check(tt_snap_same(snap0, snap1), "the home screen is the same after every tile at every size (also the fonts)");
    struct mallinfo2 mi0 = mallinfo2();
    for (int round = 0; round < 3; round++) {
        for (int type = 1; type < LT_COUNT; type++) {
            int mw = 2, mh = 2;
            layout_type_min(type, &mw, &mh);
            lv_obj_t * card = tile_preview_sim_build(type, mw < 3 ? 3 : mw, mh < 2 ? 2 : mh);
            if (card) lv_obj_del(card);
        }
    }
    /* and through the window's own path: thumbnails, the pictures made one by one, then everything dropped */
    lv_obj_t * box = lv_obj_create(lv_layer_top());
    for (int type = 1; type < LT_COUNT; type++) tile_thumb_create(box, type, 3, 2, tile_thumb_zoom(60), NULL);
    for (int k = 0; k < 2000 && tile_thumb_pending(); k++) pump(1);
    tt_check(tile_thumb_pending() == 0, "all pictures get made");
    lv_obj_del(box);
    tile_thumb_cancel_all();
    tile_thumb_cache_clear();
    pump(80);                                                    /* the home refresh runs again */
    struct mallinfo2 mi1 = mallinfo2();
    char * snap2 = tt_snap(home);
    tt_check(tt_snap_same(snap1, snap2), "the home screen is the same after every picture (objects, places, sizes, texts)");
    free(snap0); free(snap1); free(snap2);
    long grew = (long)mi1.uordblks - (long)mi0.uordblks;
    char b[120];
    snprintf(b, sizeof b, "no memory is kept by the pictures (%ld bytes more in use)", grew);
    tt_check(grew < 262144, b);
    /* the home tile still follows its data: the Weer nu title is rewritten by the home refresh when the place changes */
    char keep[sizeof settings.weather_location];
    memcpy(keep, settings.weather_location, sizeof keep);
    snprintf(settings.weather_location, sizeof settings.weather_location, "Teststad");
    pump(120);
    tt_check(tt_find_text(home, "Teststad"), "a home tile still follows its data after the pictures (Weer nu: the place)");
    memcpy(settings.weather_location, keep, sizeof keep);
    pump(40);

    fprintf(stderr, "[tiletest] %d checks, %d failed\n", tt_n, tt_fail);
    return tt_fail ? 1 : 0;
}


static int sim_layouttest(const char * dir) {
    lt_dir = dir;
    ui_init();
    pump(60);
    lt_moves(&LT_HOME);
    lt_moves(&LT_DIM);
    lt_resize(&LT_HOME);
    lt_resize(&LT_DIM);
    lt_misc(&LT_HOME);
    lt_misc(&LT_DIM);
    lt_session();
    lt_dim_only();
    lt_fit();
    lt_addwin();
    fprintf(stderr, "[layouttest] %d checks, %d failed\n", lt_n, lt_fail);
    return lt_fail ? 1 : 0;
}

/* `pages-test [dir]`: five home pages, every kind of tile on each of them (#155).
 *   1. layouts that put every kind on several pages, each time with another size: on every page the tiles of that
 *      page are there, at the place and size of that page, round and round, and no memory is kept;
 *   2. the layout file: the same kind once per page, no page past the last, files from before as they were shown;
 *   3. the Integratie tiles of pages 4 and 5: their slots, and what is bound to them through a save and a load;
 *   4. the editor: its tabs, what "+ Tegel" offers, and a device, its colour and its app that stay with their tile
 *      when a tile before it is deleted.
 * Exit 1 when a check fails. Run it with TOONUI_DATA_DIR pointing at an empty directory: it saves layouts. */
#include <stdarg.h>
extern void modal_close(lv_event_t * e);
extern lv_obj_t * screen_home_sim_kind(int type, int * page);
extern lv_obj_t * screen_home_sim_update(int which);
static void sim_ext_color_devices(int open);
#ifdef __SANITIZE_ADDRESS__           /* the exact number of bytes in use; mallinfo counts glibc's own cache too, so without ASan it is not looked at */
size_t __sanitizer_get_current_allocated_bytes(void);
#define PT_LIVE() ((long)__sanitizer_get_current_allocated_bytes())
#else
#define PT_LIVE() 0L
#endif
static int pt_n, pt_fail;
static void pt_check(int ok, const char * fmt, ...) __attribute__((format(printf, 2, 3)));
static void pt_check(int ok, const char * fmt, ...) {
    pt_n++;
    if (!ok) pt_fail++;
    if (ok && !getenv("SIM_TEST_VERBOSE")) return;
    va_list a; va_start(a, fmt);
    fprintf(stderr, "[pages] %s ", ok ? "ok  " : "FAIL");
    vfprintf(stderr, fmt, a); fputc('\n', stderr);
    va_end(a);
}
static void pt_dump(const char * dir, const char * name) {
    if (!dir) return;
    char p[300]; snprintf(p, sizeof p, "%s/pages_%s.ppm", dir, name);
    pump(40); dump_ppm(p);
}
static void pt_add(int type, int page, int c, int r, int w, int h) {
    if (g_layout.count < LAYOUT_MAX_TILES)
        g_layout.tiles[g_layout.count++] = (layout_tile_t){ .type = type, .page = page, .col = c, .row = r, .w = w, .h = h, .visible = 1, .slot = -1 };
}
/* Every kind but the Integratie tile, over the pages: 1, 3 and 5 have nine tiles of 4 wide, 2 and 4 four of 6x4. */
static void pt_layout(int s) {
    int k[LT_COUNT], n = 0;
    for (int t = 1; t < LT_COUNT; t++) if (t != LT_SLOT) k[n++] = t;
    g_layout.count = 0;
    for (int i = 0; i < 9; i++) {
        int c = (i % 3) * 4, r = (i / 3) * 3, h = i < 6 ? 3 : 2;
        pt_add(k[(s + i) % n], 0, c, r, 4, h);
        pt_add(k[(s + 9 + i) % n], 2, c, r, 4, h);
        pt_add(k[(s + 18 + i) % n], 4, c, r, 4, h);
    }
    for (int i = 0; i < 4; i++) {
        pt_add(k[(s + i * 7) % n], 1, (i % 2) * 6, (i / 2) * 4, 6, 4);
        pt_add(k[(s + 3 + i * 7) % n], 3, (i % 2) * 6, (i / 2) * 4, 6, 4);
    }
}
static void pt_home(void) {                                /* the home screen again, from g_layout */
    screen_home_destroy();
    lv_scr_load(screen_home_create());
    pump(10);
}
static void pt_page_ok(int pg, const char * what) {
    for (int i = 0; i < g_layout.count; i++) {
        const layout_tile_t * L = &g_layout.tiles[i];
        if (L->page != pg || L->type == LT_SLOT) continue;
        int on = -1, x, y, w, h;
        lv_obj_t * o = screen_home_sim_kind(L->type, &on);
        layout_cell_px(L->col, L->row, L->w, L->h, &x, &y, &w, &h);
        lv_area_t a = { 0, 0, 0, 0 };
        if (o) { lv_obj_update_layout(o); lv_obj_get_coords(o, &a); }
        int hid = 0;
        for (lv_obj_t * p = o ? lv_obj_get_parent(o) : NULL; p; p = lv_obj_get_parent(p)) hid |= lv_obj_has_flag(p, LV_OBJ_FLAG_HIDDEN);
        pt_check(o && on == pg && !hid, "%s: '%s' is on page %d (it is on %d)", what, layout_type_name(L->type), pg + 1, on + 1);
        pt_check(o && a.x1 >= x && a.y1 >= y && a.x2 <= x + w && a.y2 <= y + h &&
                 lv_area_get_width(&a) >= w - 24 && lv_area_get_height(&a) >= h - 24,
                 "%s: '%s' has its place and size of page %d: %d,%d %dx%d in %d,%d %dx%d", what, layout_type_name(L->type), pg + 1,
                 (int)a.x1, (int)a.y1, (int)lv_area_get_width(&a), (int)lv_area_get_height(&a), x, y, w, h);
    }
}
/* No button of a tile lies under the gear, which is on every page. */
static int pt_under_gear(lv_obj_t * o, const lv_area_t * g) {
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return 0;
    if (lv_obj_check_type(o, &lv_btn_class)) {
        lv_area_t a; lv_obj_get_coords(o, &a);
        int cx = (g->x1 + g->x2) / 2, cy = (g->y1 + g->y2) / 2, r = (g->x2 - g->x1) / 2;
        int dx = cx < a.x1 ? a.x1 - cx : cx > a.x2 ? cx - a.x2 : 0, dy = cy < a.y1 ? a.y1 - cy : cy > a.y2 ? cy - a.y2 : 0;
        if (dx * dx + dy * dy < r * r) return 1;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); i++) if (pt_under_gear(lv_obj_get_child(o, (int32_t)i), g)) return 1;
    return 0;
}
static void pt_gear_ok(int pg, const char * what) {
    lv_obj_t * gear = screen_home_sim_update(3);
    if (!gear) { pt_check(0, "%s: a gear", what); return; }
    lv_area_t g; lv_obj_get_coords(gear, &g);
    for (int i = 0; i < g_layout.count; i++) {
        const layout_tile_t * L = &g_layout.tiles[i];
        lv_obj_t * o = L->page == pg && L->type != LT_SLOT ? screen_home_sim_kind(L->type, NULL) : NULL;
        if (L->type == LT_THERMO_DIAL && L->h <= 3 && DISP_VER < 600) continue;   /* too low on a Toon 1 to move its stands below the gear */
        if (o) pt_check(!pt_under_gear(o, &g), "%s: '%s' %dx%d on page %d has no button under the gear", what, layout_type_name(L->type), L->w, L->h, pg + 1);
    }
}
static void pt_load(const char * txt) {
    char p[300]; snprintf(p, sizeof p, "%s/toonui_layout_pt.cfg", getenv("TOONUI_DATA_DIR") ? getenv("TOONUI_DATA_DIR") : ".");
    FILE * f = fopen(p, "w");
    if (f) { fputs(txt, f); fclose(f); }
    layout_load_named("pt");
}
/* What a tile shows, in the editor: nothing is kept before Opslaan, and then without a restart. */
static lv_obj_t * pt_dd(void) { lv_obj_t * p = screen_layout_editor_sim_obj(-2); return p ? htt_find_dd(p, "") : NULL; }
static int pt_choose(lv_obj_t * dd, const char * name) {
    char b[64];
    for (int i = 0; dd && i < lv_dropdown_get_option_cnt(dd); i++) {
        lv_dropdown_set_selected(dd, (uint16_t)i); lv_dropdown_get_selected_str(dd, b, sizeof b);
        if (!strcmp(b, name)) { lv_event_send(dd, LV_EVENT_VALUE_CHANGED, NULL); pump(5); return 1; }
    }
    return 0;
}
static lv_obj_t * pt_box(lv_obj_t * o, const char * t) {
    if (lv_obj_check_type(o, &lv_checkbox_class)) return strcmp(lv_checkbox_get_text(o), t) ? NULL : o;
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); i++) { lv_obj_t * r = pt_box(lv_obj_get_child(o, (int32_t)i), t); if (r) return r; }
    return NULL;
}
static void pt_press(const char * t) {                     /* a button of the panel, by its text */
    lv_obj_t * p = screen_layout_editor_sim_obj(-2), * l = p ? ect_find_label(p, t) : NULL;
    pt_check(l != NULL, "the panel has '%s'", t);
    if (l) { lt_tap_obj(lv_obj_get_parent(l)); pump(5); }
}
static void pt_panel_fits(const char * what) {             /* nothing of the panel sticks out, and nothing overlaps */
    lv_obj_t * p = screen_layout_editor_sim_obj(-2);
    if (!p) { pt_check(0, "%s: a panel", what); return; }
    lv_obj_update_layout(p);
    lv_area_t pa, a, b; lv_obj_get_coords(p, &pa);
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(p); i++) {
        lv_obj_t * o = lv_obj_get_child(p, (int32_t)i);
        if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) continue;
        lv_obj_get_coords(o, &a);
        pt_check(a.x1 >= pa.x1 && a.y1 >= pa.y1 && a.x2 <= pa.x2 && a.y2 <= pa.y2, "%s: part %d is inside the panel", what, (int)i);
        for (uint32_t k = i + 1; k < lv_obj_get_child_cnt(p); k++) {
            lv_obj_t * q = lv_obj_get_child(p, (int32_t)k);
            if (lv_obj_has_flag(q, LV_OBJ_FLAG_HIDDEN)) continue;
            lv_obj_get_coords(q, &b);
            pt_check(a.y2 < b.y1 || b.y2 < a.y1 || a.x2 < b.x1 || b.x2 < a.x1, "%s: parts %d and %d do not overlap", what, (int)i, (int)k);
        }
        if (lv_obj_check_type(o, &lv_btn_class)) {
            lv_obj_get_coords(lv_obj_get_child(o, 0), &b);
            pt_check(b.x1 >= a.x1 && b.x2 <= a.x2, "%s: '%s' fits its button", what, lv_label_get_text(lv_obj_get_child(o, 0)));
        }
    }
}
static void pt_content(const char * dir) {
    int ha = settings.enable_ha, dz = settings.enable_domoticz, hy = settings.enable_homey;
    char dh[sizeof settings.domoticz_host], hh[sizeof settings.homey_host];
    memcpy(dh, settings.domoticz_host, sizeof dh); memcpy(hh, settings.homey_host, sizeof hh);
    settings.enable_ha = settings.enable_domoticz = settings.enable_homey = 1;      /* the longest panel */
    snprintf(settings.domoticz_host, sizeof settings.domoticz_host, "192.0.2.1");
    snprintf(settings.homey_host, sizeof settings.homey_host, "192.0.2.2");
    lv_obj_t * home = lv_scr_act();

    /* a tile with a device, from the home screen: page 5, that tile, its panel */
    screen_layout_editor_show_slot(48); pump(20); pt_dump(dir, "content_5");
    pt_check(screen_layout_editor_sim_page() == 4 && screen_layout_editor_sim_obj(-2), "a long press on a tile of page 5: the editor there, in Inhoud");
    pt_check(!screen_layout_editor_changed() && lt_off(screen_layout_editor_sim_obj(3)), "nothing changed yet");
    pt_panel_fits("a device");
    pt_press(tr("Aan = rood", "On = red"));
    pt_check(screen_layout_editor_changed() && !screen_layout_editor_restarts(), "a colour is a change, without a restart");
    pt_check(tile_ext_color_mode(48) == TILE_EXT_COL_NONE, "not kept before Opslaan");
    lt_tap_obj(screen_layout_editor_sim_obj(8)); pump(10);
    pt_check(screen_layout_editor_sim_obj(9) != NULL, "the X asks");
    lt_tap_obj(screen_layout_editor_sim_popup_btn(2)); pump(10);
    pt_check(!screen_layout_editor_sim_obj(8) && tile_ext_color_mode(48) == TILE_EXT_COL_NONE, "Behoud oude indeling: closed, no colour");

    /* another tile in the same window, another app, Opslaan */
    screen_layout_editor_show_slot(48); pump(10);
    pt_press(tr("Ontkoppel", "Unlink"));
    pt_check(pt_choose(pt_dd(), tr("Weer nu", "Weather now")), "the list has Weer nu");
    pt_panel_fits("Weer nu");
    pt_check(ect_find_label(screen_layout_editor_sim_obj(10 + 6), tr("Weer nu", "Weather now")) != NULL, "the tile in the editor says what it shows");
    lt_tap_obj(screen_layout_editor_sim_obj(10 + 7)); pump(10);          /* Energie, on the same page */
    pt_check(pt_dd() && !strncmp(lv_dropdown_get_options(pt_dd()), tr("Ingebouwd", "Built-in"), 5), "a tap on Energie: its own list");
    pt_press(tr("Wisselen", "Rotate"));
    lv_obj_t * p = screen_layout_editor_sim_obj(-2), * box = p ? pt_box(p, tr("Agenda", "Calendar")) : NULL;
    pt_check(box && pt_box(p, tr("Ingebouwd", "Built-in")) && lv_obj_has_state(pt_box(p, tr("Ingebouwd", "Built-in")), LV_STATE_CHECKED), "Wisselen starts with what it shows now");
    if (box) { lv_obj_add_state(box, LV_STATE_CHECKED); lv_event_send(box, LV_EVENT_VALUE_CHANGED, NULL); }
    pt_press("20 s");
    pt_dump(dir, "content_rot");
    pt_panel_fits("Wisselen");
    pt_check(!tile_slots_rotating(TILE_SLOT_ENERGY), "Energie does not rotate before Opslaan");
    settings_save();                                                       /* something else saves meanwhile */
    lt_tap_obj(screen_layout_editor_sim_obj(3)); pump(20);
    pt_check(!screen_layout_editor_sim_obj(8) && lv_scr_act() == home && !le_applying(), "Opslaan: the editor is closed, without a restart");
    const char * b = tile_slots_binding_raw(48);
    pt_check(b && !strcmp(b, "local:weathernow") && !settings.tile_slot_ext_p45[12][0], "Weer nu is on the tile, the device is gone");
    pt_check(tile_slots_rotating(TILE_SLOT_ENERGY) && tile_rot_secs(TILE_SLOT_ENERGY) == 20 && tile_rot_has(TILE_SLOT_ENERGY, "local:agenda"), "Energie rotates with the calendar, every 20 s");
    tile_rot_clear(TILE_SLOT_ENERGY);
    settings_load();
    b = tile_slots_binding_raw(48);
    pt_check(b && !strcmp(b, "local:weathernow") && tile_slots_rotating(TILE_SLOT_ENERGY) && !tile_rot_count(TILE_ROT_SCRATCH), "and it is in the settings file, without the editor's own notes");

    /* a tile with fixed content, and nothing selected */
    screen_layout_editor_show_slot(TILE_SLOT_ENERGY); pump(5);
    lt_tap_obj(screen_layout_editor_sim_obj(4)); pump(10);
    pt_dump(dir, "content_none");
    lt_tap_obj(screen_layout_editor_sim_obj(10)); pump(10);
    p = screen_layout_editor_sim_obj(-2);
    pt_check(p && ect_find_label(p, tr("Deze tegel heeft een vaste inhoud.", "This tile has fixed content.")), "the clock: fixed content");
    pt_panel_fits("fixed");
    pt_dump(dir, "content_fixed");
    /* back to Formaat: the big grid again; a change of size does need a restart */
    lt_tap_obj(screen_layout_editor_sim_obj(1)); pump(10);
    pt_check(!screen_layout_editor_sim_obj(-2) && !screen_layout_editor_changed(), "Formaat: no panel");
    screen_layout_editor_close(); pump(10);
    /* the screen goes back to home: an editor without changes closes, one with changes stays */
    screen_layout_editor_show_slot(48); pump(5);
    screen_layout_editor_close_unchanged(); pump(5);
    pt_check(!screen_layout_editor_sim_obj(8), "without changes the editor closes by itself");
    screen_layout_editor_show_slot(48); pump(5);
    pt_choose(pt_dd(), tr("Agenda", "Calendar"));
    screen_layout_editor_close_unchanged(); pump(5);
    pt_check(screen_layout_editor_sim_obj(8) != NULL, "with changes it stays");
    screen_layout_editor_close(); pump(5);

    /* page 1 copied to page 2: the real tiles, with what they show */
    layout_t keep = g_layout;
    g_layout.count = 0;
    pt_add(LT_CLOCK, 0, 0, 0, 4, 2); pt_add(LT_THERMOSTAT, 0, 0, 2, 4, 3); pt_add(LT_SLOT, 0, 4, 0, 4, 3); pt_add(LT_ENERGY, 0, 8, 0, 4, 3);
    pt_add(LT_WASTE, 1, 0, 0, 6, 4);
    tile_slots_bind(TILE_SLOT_HOME_0, "local:clock");
    screen_layout_editor_show(); pump(5);
    screen_layout_editor_sim_copy(); pump(10);
    pt_check(screen_layout_editor_sim_page() == 1 && screen_layout_editor_sim_count() == 8, "page 2 is a copy: four tiles (%d)", screen_layout_editor_sim_count());
    pt_check(screen_layout_editor_sim_type(4) == LT_SLOT && screen_layout_editor_sim_type(5) == LT_CLOCK && screen_layout_editor_sim_type(6) == LT_THERMOSTAT &&
             screen_layout_editor_sim_type(7) == LT_ENERGY, "the same kinds of tiles");
    pt_check(screen_layout_editor_restarts(), "that needs a restart");
    screen_layout_editor_commit(); screen_layout_editor_close(); pump(5);
    b = tile_slots_binding_raw(layout_tile_slot(&g_layout, 4));
    pt_check(b && !strcmp(b, "local:clock"), "and the Integratie tile shows the same (%s)", b ? b : "-");
    tile_slots_bind(TILE_SLOT_HOME_0, ""); tile_slots_bind(TILE_SLOT_P1_0, "");

    /* page 2 without tiles: an edit of page 1 leaves its four fixed places alone; a long press on one makes them tiles */
    g_layout.count = 4;
    tile_slots_bind(TILE_SLOT_P1_0 + 1, "local:clock");
    screen_layout_editor_show(); screen_layout_editor_commit(); screen_layout_editor_close(); pump(5);
    b = tile_slots_binding_raw(TILE_SLOT_P1_0 + 1);
    pt_check(b && !strcmp(b, "local:clock"), "page 2 without tiles keeps what its places show");
    screen_layout_editor_show_slot(TILE_SLOT_P1_0 + 1); pump(5);
    pt_check(screen_layout_editor_sim_page() == 1 && screen_layout_editor_sim_count() == 8 && !screen_layout_editor_changed(), "a long press on one: four tiles to edit, nothing changed yet");
    screen_layout_editor_close(); pump(5);
    tile_slots_bind(TILE_SLOT_P1_0 + 1, "");

    g_layout = keep;
    layout_save_named(settings.active_layout);
    settings.enable_ha = ha; settings.enable_domoticz = dz; settings.enable_homey = hy;
    memcpy(settings.domoticz_host, dh, sizeof dh); memcpy(settings.homey_host, hh, sizeof hh);
    tile_rot_clear(TILE_SLOT_ENERGY);
    tile_ext_bind(36, TEXT_HY, "gd", "Garagedeur");                        /* as it was, for the checks below */
    tile_slots_bind(37, "local:clock");
    tile_ext_bind(38, TEXT_HY, "lamp", "Lamp keuken");
    tile_ext_set_color_mode(38, TILE_EXT_COL_ON_GREEN);
    tile_ext_bind(48, TEXT_HY, "gd", "Garagedeur");
    pt_home();
}
/* Saved layouts with what their tiles show (layout_content.c). */
static const char * pt_bound(int slot) { const char * b = tile_slots_binding_raw(slot); return b ? b : ""; }
static void pt_file(const char * name, const char * txt) {
    char p[300]; snprintf(p, sizeof p, "%s/toonui_layout_%s.cfg", getenv("TOONUI_DATA_DIR") ? getenv("TOONUI_DATA_DIR") : ".", name);
    FILE * f = fopen(p, "w");
    if (f) { fputs(txt, f); fclose(f); }
}
static int pt_file_has(const char * name, const char * txt) {
    char p[300], b[16384]; snprintf(p, sizeof p, "%s/toonui_layout%s%s.cfg", getenv("TOONUI_DATA_DIR") ? getenv("TOONUI_DATA_DIR") : ".", name[0] ? "_" : "", name);
    FILE * f = fopen(p, "r");
    if (!f) return 0;
    b[fread(b, 1, sizeof b - 1, f)] = 0;
    fclose(f);
    return strstr(b, txt) != NULL;
}
static int pt_same_l(const layout_t * L) { return L->count == g_layout.count && !memcmp(L->tiles, g_layout.tiles, (size_t)L->count * sizeof L->tiles[0]); }
static void pt_saved(const char * dir) {
    layout_t keep = g_layout;
    char act[sizeof settings.active_layout]; snprintf(act, sizeof act, "%s", settings.active_layout);
    lc_t * was = calloc(1, sizeof *was);
    lc_from_slots(was, &keep);

    /* the layout in use: two Integratie tiles on page 1, one on page 3, page 2 without tiles, Energie that rotates */
    settings.active_layout[0] = 0;
    g_layout.count = 0;
    pt_add(LT_CLOCK, 0, 0, 0, 4, 2); pt_add(LT_THERMOSTAT, 0, 0, 2, 4, 3); pt_add(LT_ENERGY, 0, 0, 5, 4, 3);
    pt_add(LT_SLOT, 0, 4, 0, 4, 3); pt_add(LT_SLOT, 0, 8, 0, 4, 3); pt_add(LT_SLOT, 2, 0, 0, 4, 3);
    lc_t * none = calloc(1, sizeof *none);
    lc_to_slots(none, &g_layout);
    tile_slots_bind(TILE_SLOT_HOME_0, "local:clock");
    tile_ext_bind(TILE_SLOT_HOME_0 + 1, TEXT_HY, "gd", "Garagedeur");
    tile_ext_set_color_mode(TILE_SLOT_HOME_0 + 1, TILE_EXT_COL_ON_RED);
    tile_slots_bind(TILE_SLOT_P3_0, "local:weathernow");
    tile_slots_bind(TILE_SLOT_P1_0 + 2, "local:agenda");
    tile_rot_set_member(TILE_SLOT_ENERGY, "-", 1); tile_rot_set_member(TILE_SLOT_ENERGY, "local:waste", 1);
    tile_rot_set_secs(TILE_SLOT_ENERGY, 20); tile_rot_set_on(TILE_SLOT_ENERGY, 1);
    lc_t * mine = calloc(1, sizeof *mine);
    lc_from_slots(mine, &g_layout);
    layout_t my_l = g_layout;

    /* a file from before: nothing it does not know changes */
    pt_file("oud", "pages=5\ntile=14,0,0,0,4,2,1,-1\ntile=1,0,0,2,4,3,1,-1\ntile=12,0,4,0,4,3,1,-1\n");
    pt_check(lc_switch("oud") && !strcmp(settings.active_layout, "oud") && g_layout.count == 3, "to a layout from before");
    pt_check(!strcmp(pt_bound(TILE_SLOT_HOME_0), "local:clock") && !strcmp(pt_bound(TILE_SLOT_P3_0), "local:weathernow"), "its places show what they showed");
    pt_check(pt_file_has("", "content=1") && pt_file_has("", "c.rot.m1=local:waste") && !pt_file_has("oud", "content=1"), "the one that went is stored with its content");
    tile_slots_bind(TILE_SLOT_HOME_0, "local:water");
    tile_slots_bind(TILE_SLOT_P1_0 + 2, "");
    tile_rot_clear(TILE_SLOT_ENERGY);

    /* and back: everything as it was */
    pt_check(lc_switch("") && !settings.active_layout[0], "back to the first");
    pt_check(pt_same_l(&my_l) && lc_same_slots(mine, &g_layout), "its tiles and what they show are back");
    pt_check(tile_slots_rotating(TILE_SLOT_ENERGY) && tile_rot_secs(TILE_SLOT_ENERGY) == 20, "Energie rotates again");
    pt_check(tile_ext_color_mode(TILE_SLOT_HOME_0 + 1) == TILE_EXT_COL_ON_RED && !strcmp(pt_bound(TILE_SLOT_P1_0 + 2), "local:agenda"), "the colour, and a fixed place of page 2");
    pt_check(!lc_switch(""), "the one in use: nothing to do");
    settings_load();                                   /* all of it is in the settings file */
    pt_check(!settings.active_layout[0] && lc_same_slots(mine, &g_layout), "also after a start");
    for (int i = 0; i < 6; i++) lc_switch(i & 1 ? "" : "oud");
    pt_check(lc_same_slots(mine, &g_layout), "six times to and fro: still the same");
    pt_check(lc_switch("oud") && !strcmp(pt_bound(TILE_SLOT_HOME_0), "local:water") && !tile_slots_rotating(TILE_SLOT_ENERGY), "the other one has its own content now");
    lc_switch("");

    /* a file with bad lines, a tile of a newer version, and an app that is gone */
    pt_file("raar", "pages=5\ncontent=1\nc.bind=local:water\ntile=14,0,0,0,4,2,1,-1\nc.bind=local:water\ntile=999,0,4,0,1,1,1,-1\nc.bind=local:water\n"
            "tile=12,9,4,0,4,3,1,-1\nc.bind=local:water\ntile=12,0,4,0,4,3,1,-1\nc.bind=weg-app\ntile=12,0,8,0,4,3,1,-1\nc.bind=local:agenda\nc.onzin=1\nc.\nrommel\n"
            "slot=99\nc.bind=local:water\nslot=3\nc.bind=local:agenda\n");
    lc_switch("raar");
    pt_check(g_layout.count == 3 && !pt_bound(TILE_SLOT_HOME_0)[0] && !strcmp(pt_bound(TILE_SLOT_HOME_0 + 1), "local:agenda"), "a bad file: each tile its own, the app that is gone is left out");
    pt_check(!strcmp(pt_bound(TILE_SLOT_WATER), "local:agenda") && !pt_bound(TILE_SLOT_ENERGY)[0] && !pt_bound(TILE_SLOT_P3_0)[0], "slot= lines, and what has no tile is empty");
    lc_switch("");

    /* the editor: Bewerk and the X change nothing */
    pt_home();
    screen_layout_editor_show(); pump(5);
    screen_layout_editor_sim_preset(0, "raar"); pump(5);
    pt_check(screen_layout_editor_sim_count() == 3 && !screen_layout_editor_changed() && !lt_off(screen_layout_editor_sim_obj(3)), "Bewerk: the other layout, and Opslaan puts it on the screen");
    pt_check(!settings.active_layout[0] && lc_same_slots(mine, &g_layout), "nothing has changed yet");
    lt_tap_obj(screen_layout_editor_sim_obj(8)); pump(10);
    pt_check(!screen_layout_editor_sim_obj(8) && !settings.active_layout[0] && pt_same_l(&my_l), "the X: closed, the old layout stays");
    /* Bewerk and Opslaan */
    screen_layout_editor_show(); pump(5);
    screen_layout_editor_sim_preset(0, "raar"); pump(5);
    pt_check(screen_layout_editor_restarts(), "that needs a restart");
    screen_layout_editor_commit(); screen_layout_editor_close(); pump(5);
    pt_check(!strcmp(settings.active_layout, "raar") && !strcmp(pt_bound(TILE_SLOT_HOME_0 + 1), "local:agenda") && g_layout.count == 3, "Opslaan: the other layout is in use");
    /* Opslaan als nieuwe: a copy; the one in use stays until Opslaan */
    screen_layout_editor_show(); pump(5);
    screen_layout_editor_sim_preset(2, "kopie"); pump(5);
    pt_check(pt_file_has("kopie", "c.bind=local:agenda") && !strcmp(settings.active_layout, "raar") && !lt_off(screen_layout_editor_sim_obj(3)), "Opslaan als nieuwe: the file is there, with the content");
    screen_layout_editor_sim_preset(1, "raar"); pump(5);
    pt_check(pt_file_has("raar", "tile="), "the layout in use cannot be removed");
    screen_layout_editor_sim_preset(1, "oud"); pump(5);
    pt_check(!pt_file_has("oud", "tile="), "another one can");
    screen_layout_editor_commit(); screen_layout_editor_close(); pump(5);
    pt_check(!strcmp(settings.active_layout, "kopie") && g_layout.count == 3, "then Opslaan: the copy is in use");
    /* Standaard terugzetten asks; Annuleer changes nothing */
    extern int sim_no_restart, sim_restarts;
    int nr = sim_no_restart, r0 = sim_restarts;
    sim_no_restart = 1;
    screen_layout_editor_show(); pump(5);
    screen_layout_editor_sim_preset(3, ""); pump(10);
    pt_check(screen_layout_editor_sim_popup_btn(0) && screen_layout_editor_sim_popup_btn(1), "Standaard terugzetten: a question");
    pt_dump(dir, "reset");
    lt_tap_obj(screen_layout_editor_sim_popup_btn(0)); pump(10);
    pt_check(!screen_layout_editor_sim_popup_btn(0) && g_layout.count == 3 && pt_file_has("kopie", "c.bind=local:agenda"), "Annuleer: nothing changed");
    screen_layout_editor_sim_copy(); pump(5);
    pt_check(screen_layout_editor_changed(), "a change that is not saved");
    screen_layout_editor_sim_preset(3, ""); pump(10);
    lt_tap_obj(screen_layout_editor_sim_obj(8)); pump(10);
    pt_check(screen_layout_editor_sim_popup_btn(2) && screen_layout_editor_changed(), "the X over that question: the change is asked about, not dropped");
    lt_tap_obj(screen_layout_editor_sim_obj(8)); pump(10);
    pt_check(!screen_layout_editor_sim_obj(8) && g_layout.count == 3, "a second X closes, nothing is saved");
    screen_layout_editor_show(); pump(5);
    screen_layout_editor_sim_preset(3, ""); pump(10);
    lt_tap_obj(screen_layout_editor_sim_popup_btn(1)); pump(60);
    pt_check(sim_restarts == r0 + 1 && g_layout.count == 14 && !strcmp(settings.active_layout, "kopie"), "yes: the default tiles in this layout, and a restart");
    sim_no_restart = nr;
    screen_layout_editor_close(); pump(5);
    pt_check(!pt_file_has("kopie.cfg.new", ""), "no half file left");
    lc_switch("");
    pt_check(lc_same_slots(mine, &g_layout) && pt_same_l(&my_l), "and the first one is still as it was");

    g_layout = keep;
    lc_to_slots(was, &g_layout);
    snprintf(settings.active_layout, sizeof settings.active_layout, "%s", act);
    lc_store_active(); settings_save();
    layout_delete_preset("raar"); layout_delete_preset("kopie");
    lc_clear(was); free(was); lc_clear(mine); free(mine); free(none);
    pt_home();
}
/* Another saved layout on the screen without a restart (layout_pick.c): hold the page dots, and Gebruik in the editor. */
static int sim_overlaps(lv_obj_t * root, char * what, size_t wn);
static int pt_timers(void) { int n = 0; for (lv_timer_t * t = lv_timer_get_next(NULL); t; t = lv_timer_get_next(t)) n++; return n; }
static void pt_hold_dots(void) {
    lv_area_t a; lv_obj_get_coords(screen_home_sim_update(4), &a);
    tap_x = (a.x1 + a.x2) / 2; tap_y = (a.y1 + a.y2) / 2; tap_pressed = 1; pump(60);
    tap_pressed = 0; pump(10);
}
static void pt_pick(const char * dir) {
    extern int sim_no_restart, sim_restarts;
    layout_t keep = g_layout;
    int nr = sim_no_restart, r0 = sim_restarts;
    sim_no_restart = 1;
    char w[160];
    pt_layout(0);  layout_save_named("een");
    pt_layout(13); layout_save_named("Twee");
    pt_file("drie", "pages=5\ncontent=1\ntile=14,0,0,0,4,2,1,-1\ntile=1,0,0,2,4,3,1,-1\ntile=12,0,4,0,4,3,1,-1\nc.bind=local:agenda\ntile=12,3,4,0,4,3,1,-1\nc.bind=local:clock\n");
    g_layout = keep;
    pt_home();
    /* the window */
    int pg = screen_home_page();
    pt_hold_dots();
    pt_check(layout_pick_sim_obj(-1) && screen_home_page() == pg, "hold the dots: the window, and the same page");
    pt_check(layout_pick_sim_obj(3) && !layout_pick_sim_obj(5), "every saved layout is in it");
    pt_check(layout_pick_sim_obj(-1) && sim_overlaps(layout_pick_sim_obj(-1), w, sizeof w) == 0, "nothing overlaps in it");
    pt_dump(dir, "pick");
    sim_tap(5, 5); pump(5);
    pt_check(!layout_pick_sim_obj(-1), "a tap beside it closes");
    lt_tap_obj(screen_home_sim_update(4)); pump(5);
    pt_check(!layout_pick_sim_obj(-1) && screen_home_page() != pg, "a short tap on the dots is still the next page");
    pt_hold_dots(); lt_tap_obj(layout_pick_sim_obj(-3)); pump(5);
    pt_check(!layout_pick_sim_obj(-1), "Sluiten");
    pt_hold_dots(); screen_home_dismiss_modals(); pump(5);
    pt_check(!layout_pick_sim_obj(-1), "the screen dims: closed");
    pt_hold_dots(); lt_tap_obj(layout_pick_sim_obj(0)); pump(20);
    pt_check(!layout_pick_sim_obj(-1) && !settings.active_layout[0], "the one in use: only closes");
    /* the switch. In the window: Standaard, drie, een, [oud,] Twee */
    pt_hold_dots(); lv_event_send(layout_pick_sim_obj(1), LV_EVENT_CLICKED, NULL); screen_home_dismiss_modals(); pump(20);
    pt_check(!settings.active_layout[0], "chosen, and the screen dims just then: nothing happens");
    pt_hold_dots(); lt_tap_obj(layout_pick_sim_obj(1)); pump(20);
    pt_check(!strcmp(settings.active_layout, "drie") && g_layout.count == 4 && !layout_pick_sim_obj(-1), "a tap: the other layout");
    pt_check(lv_scr_act() == screen_home_create() && screen_home_page() == 0 && sim_restarts == r0, "its page 1 is on the screen, without a restart");
    pt_check(!strcmp(pt_bound(TILE_SLOT_HOME_0), "local:agenda"), "with what its tiles show");
    pt_page_ok(0, "after the switch"); pt_dump(dir, "pick_after");
    /* every kind of tile, every page, to and fro: nothing stays behind */
    long m0 = 0; int t0 = 0;
    for (int i = 0; i < 12; i++) {
        pt_check(layout_use(i & 1 ? "Twee" : "een"), "switch %d", i);
        pump(3);
        for (int p = 0; p < LAYOUT_PAGES; p++) { screen_home_force_page(p); pump(2); if (i > 9) pt_page_ok(p, "after twelve switches"); }
        screen_home_force_page(0); pump(3);
        if (i == 5) { m0 = PT_LIVE(); t0 = pt_timers(); }
    }
    long grown = PT_LIVE() - m0;
    pt_check(pt_timers() == t0, "no timer stays behind (%d, %d)", t0, pt_timers());
    pt_check(grown < 2000, "no memory stays behind: %ld bytes in six switches", grown);
    pt_check(sim_restarts == r0, "no restart");
    /* Gebruik in the editor, opened from Settings */
    ui_push(screen_settings_create()); pump(10);
    screen_layout_editor_show(); pump(10);
    screen_layout_editor_sim_preset(5, "drie"); pump(40);
    pt_check(!strcmp(settings.active_layout, "drie") && !screen_layout_editor_sim_obj(8) && lv_scr_act() == screen_home_create() && sim_restarts == r0,
             "Gebruik: the home screen with that layout, without a restart");
    /* the window for a name: the buttons stand under the field */
    screen_layout_editor_show(); pump(10);
    screen_layout_editor_sim_preset(4, ""); pump(10);
    lv_obj_t * nc = screen_layout_editor_sim_obj(-6);              /* title, field, Opslaan, Annuleer, keyboard */
    lv_area_t fa = { 0, 0, 0, 0 }, oa = fa, ca = fa, ka = fa;
    if (nc) { lv_obj_get_coords(lv_obj_get_child(nc, 1), &fa); lv_obj_get_coords(lv_obj_get_child(nc, 2), &oa); lv_obj_get_coords(lv_obj_get_child(nc, 3), &ca); lv_obj_get_coords(lv_obj_get_child(nc, 4), &ka); }
    pt_check(nc && oa.y1 >= fa.y2 + 8 && ca.y1 >= fa.y2 + 8 && ka.y1 >= oa.y2 + 8 && ka.y1 >= ca.y2 + 8,
             "the name of a layout: field to %d, buttons %d..%d, keyboard from %d", (int)fa.y2, (int)oa.y1, (int)oa.y2, (int)ka.y1);
    pt_dump(dir, "name");
    screen_layout_editor_close(); pump(5);
    layout_use("");
    layout_delete_preset("een"); layout_delete_preset("Twee"); layout_delete_preset("drie");
    sim_no_restart = nr;
    g_layout = keep;
    pt_home();
}
/* Example pages and filling the free places (page_examples.c), and both in the editor. */
#include "page_examples.h"
#include "ui_page_examples.h"
/* The tiles of a page: inside the grid, big enough, no two on one place, each kind once, one thermostat, one clock. Returns the cells they cover. */
static int pt_tiles_ok(const layout_tile_t * t, int n, int page, const char * what) {
    unsigned char g[LAYOUT_ROWS][LAYOUT_COLS] = {{0}};
    int kind[LT_COUNT] = {0}, cells = 0, ok = 1;
    for (int i = 0; i < n; i++) {
        int mw, mh;
        if (t[i].page != page || !t[i].visible) continue;
        layout_type_min(t[i].type, &mw, &mh);
        if (t[i].col < 0 || t[i].row < 0 || t[i].col + t[i].w > LAYOUT_COLS || t[i].row + t[i].h > LAYOUT_ROWS || t[i].w < mw || t[i].h < mh) { ok = 0; continue; }
        for (int r = t[i].row; r < t[i].row + t[i].h; r++) for (int c = t[i].col; c < t[i].col + t[i].w; c++) { if (g[r][c]++) ok = 0; cells++; }
        if (t[i].type != LT_SLOT && kind[t[i].type]++) ok = 0;
    }
    if (kind[LT_THERMOSTAT] + kind[LT_THERMO_DIAL] > 1 || kind[LT_CLOCK] + kind[LT_CLOCKSTUDIO] > 1) ok = 0;
    pt_check(ok, "%s: every tile on a place of its own, big enough, once", what);
    return cells;
}
static void pt_examples_rules(const char * set, int least) {
    layout_tile_t t[12];
    char w[80];
    int offered = 0;
    for (int k = 0; k < pe_count(); k++)
        for (int th = 0; th < 2; th++) {
            int n = pe_make(k, 3, th, t, 12), has = 0, works = 1;
            if (!n) continue;
            if (!th) offered++;
            snprintf(w, sizeof w, "%s, example %s%s", set, pe_name(k), th ? " with a thermostat" : "");
            pt_check(pt_tiles_ok(t, n, 3, w) == LAYOUT_COLS * LAYOUT_ROWS, "%s: the page is full", w);
            for (int i = 0; i < n; i++) { has |= t[i].type == LT_THERMOSTAT || t[i].type == LT_THERMO_DIAL; works &= pe_works(t[i].type); }
            pt_check(works, "%s: only tiles that have something to show", w);
            pt_check(has || !th, "%s: it is there", w);
        }
    pt_check(offered >= least && offered <= 6, "%s: %d examples", set, offered);
    unsigned rnd = 7;
    for (int i = 0; i < 60; i++) {                            /* pages with holes of every shape */
        layout_t L = { 0 };
        int page = i % LAYOUT_PAGES;
        for (int k = 0; k < i % 7; k++) {
            int mw, mh, ty = 1 + (int)((rnd = rnd * 1103515245u + 12345u) >> 16) % (LT_COUNT - 1);
            layout_type_min(ty, &mw, &mh);
            int c = (int)((rnd = rnd * 1103515245u + 12345u) >> 16) % (LAYOUT_COLS - mw + 1), r = (int)((rnd = rnd * 1103515245u + 12345u) >> 16) % (LAYOUT_ROWS - mh + 1), hit = 0;
            for (int j = 0; j < L.count; j++) {
                const layout_tile_t * o = &L.tiles[j];
                hit |= (c < o->col + o->w && o->col < c + mw && r < o->row + o->h && o->row < r + mh) || o->type == ty ||
                       ((ty == LT_THERMOSTAT || ty == LT_THERMO_DIAL) && (o->type == LT_THERMOSTAT || o->type == LT_THERMO_DIAL)) ||
                       ((ty == LT_CLOCK || ty == LT_CLOCKSTUDIO) && (o->type == LT_CLOCK || o->type == LT_CLOCKSTUDIO));
            }
            if (!hit) L.tiles[L.count++] = (layout_tile_t){ .type = ty, .page = page, .col = c, .row = r, .w = mw, .h = mh, .visible = 1, .slot = -1 };
        }
        layout_tile_t a[LAYOUT_MAX_TILES];
        int n = pe_fill(&L, page, 0, a, LAYOUT_MAX_TILES);
        for (int k = 0; k < n; k++) { pt_check(pe_works(a[k].type), "%s, filled page %d: '%s' works", set, i, layout_type_name(a[k].type)); L.tiles[L.count++] = a[k]; }
        snprintf(w, sizeof w, "%s, filled page %d", set, i);
        int cells = pt_tiles_ok(L.tiles, L.count, page, w);
        pt_check(n > 0 && cells > LAYOUT_COLS * LAYOUT_ROWS * 6 / 10, "%s: %d added, %d of 96 cells", w, n, cells);
        pt_check(!pe_fill(&L, page, 0, a, LAYOUT_MAX_TILES), "%s: a second time adds nothing", w);
    }
}
static void pt_examples(const char * dir) {
    static settings_t kept;
    layout_t keep = g_layout;
    kept = settings;
    /* nothing set up; then a lot */
    settings.calendar_enabled = 0; settings.calendar_ics_url[0] = settings.calendar_ha_entity[0] = 0; settings.client_mode = 0;
    settings.waste_postcode[0] = settings.waste_icsid[0] = settings.waste_street[0] = settings.waste_ics_url[0] = 0;
    settings.enable_vent = settings.enable_ha = settings.enable_homey = settings.enable_domoticz = 0;
    settings.sonos_host[0] = 0;
    pt_examples_rules("bare", 4);
    settings.calendar_enabled = 1; snprintf(settings.calendar_ics_url, sizeof settings.calendar_ics_url, "http://127.0.0.1:9/a.ics");
    snprintf(settings.waste_postcode, sizeof settings.waste_postcode, "1234AB");
    settings.enable_vent = settings.enable_ha = 1;
    snprintf(settings.sonos_host, sizeof settings.sonos_host, "127.0.0.1");
    pt_examples_rules("much", 5);
    settings = kept;

    /* in the editor: an empty page 5 */
    g_layout.count = 0;
    pt_add(LT_CLOCK, 0, 0, 0, 4, 2); pt_add(LT_THERMOSTAT, 0, 0, 2, 4, 3);
    pt_add(LT_SLOT, 2, 0, 0, 4, 3); pt_add(LT_ENERGY, 2, 4, 0, 4, 3); pt_add(LT_SLOT, 2, 8, 0, 4, 3);
    tile_slots_bind(TILE_SLOT_P3_0, "local:clock"); tile_slots_bind(TILE_SLOT_P3_0 + 1, "local:agenda");
    pt_home();
    screen_layout_editor_show(); pump(5);
    pt_check(!screen_layout_editor_sim_obj(-8), "page 1 has tiles: no button in the middle");
    lt_tap_obj(screen_layout_editor_sim_obj(-5)); pump(5);
    pt_check(screen_layout_editor_sim_obj(-8) != NULL, "an empty page: the button Voorbeeldpagina's");
    pt_dump(dir, "ex_empty");
    lt_tap_obj(screen_layout_editor_sim_obj(-8)); pump(5);
    int n = ui_page_examples_sim_count(), topic = -1;
    pt_check(n >= 4, "the window with %d examples", n);
    for (int i = 0; i < 1500 && ui_tile_add_pending_sim(); i++) pump(1);
    pt_dump(dir, "examples");
    lv_obj_t * c0 = ui_page_examples_sim_card(0, &topic);
    lt_tap_obj(c0); pump(5);
    pt_check(ui_page_examples_sim_count() == -1 && screen_layout_editor_sim_count() > 9 && !screen_layout_editor_sim_obj(-8), "a tap: its tiles are on the page");
    pt_check(screen_layout_editor_sim_obj(-7) != NULL && screen_layout_editor_changed() && g_layout.count == 5, "Ongedaan maken is there, and nothing is saved yet");
    pt_dump(dir, "ex_done");
    lt_tap_obj(screen_layout_editor_sim_obj(-7)); pump(5);
    pt_check(screen_layout_editor_sim_count() == 5 && !screen_layout_editor_changed() && !screen_layout_editor_sim_obj(-7) && screen_layout_editor_sim_obj(-8), "Ongedaan maken: as it was");
    /* page 3 has tiles: filled, taken back, and with an example in their place */
    lt_tap_obj(screen_layout_editor_sim_obj(6)); pump(5);
    screen_layout_editor_sim_add(); pump(5);
    pt_dump(dir, "ex_add");
    lt_tap_obj(ui_tile_add_sim_extra(0)); pump(5);
    n = screen_layout_editor_sim_count();
    pt_check(n > 6 && screen_layout_editor_sim_type(2) == LT_SLOT && !ui_tile_add_is_open(), "Vul lege plekken: %d tiles, the old ones stay", n);
    int twice = 0;
    for (int i = 5; i < n; i++) twice += screen_layout_editor_sim_type(i) == LT_CLOCK || screen_layout_editor_sim_type(i) == LT_CALENDAR;
    pt_check(!twice, "no second clock or agenda: two Integratie tiles show them");
    pt_dump(dir, "ex_fill");
    lt_tap_obj(screen_layout_editor_sim_obj(-7)); pump(5);
    pt_check(screen_layout_editor_sim_count() == 5 && !screen_layout_editor_changed(), "taken back, with what the tiles show");
    screen_layout_editor_sim_add(); pump(5);
    lt_tap_obj(ui_tile_add_sim_extra(1)); pump(5);
    lt_tap_obj(ui_page_examples_sim_card(1, NULL)); pump(5);
    pt_check(screen_layout_editor_sim_count() > 4 && screen_layout_editor_changed(), "an example in the place of the tiles of page 3");
    lt_tap_obj(screen_layout_editor_sim_obj(-7)); pump(5);
    pt_check(screen_layout_editor_sim_count() == 5 && !screen_layout_editor_changed(), "and back, with what they showed");
    /* page 1 has the only thermostat: it keeps one */
    lt_tap_obj(screen_layout_editor_sim_obj(4)); pump(5);
    screen_layout_editor_sim_add(); pump(5);
    lt_tap_obj(ui_tile_add_sim_extra(1)); pump(5);
    lt_tap_obj(ui_page_examples_sim_card(0, NULL)); pump(5);
    screen_layout_editor_commit(); screen_layout_editor_close(); pump(5);
    int th = 0;
    for (int i = 0; i < g_layout.count; i++) th += g_layout.tiles[i].page == 0 && (g_layout.tiles[i].type == LT_THERMOSTAT || g_layout.tiles[i].type == LT_THERMO_DIAL);
    pt_check(th == 1, "page 1 with an example has a thermostat (%d)", th);
    pt_check(!strcmp(pt_bound(TILE_SLOT_P3_0), "local:clock") && !strcmp(pt_bound(TILE_SLOT_P3_0 + 1), "local:agenda"), "the tiles of page 3 kept what they show");
    pt_home(); pt_page_ok(0, "the example on the home screen"); pt_dump(dir, "ex_home");
    /* each example as a page on the home screen */
    for (int k = 0; k < pe_count(); k++) {
        g_layout.count = pe_make(k, 0, 1, g_layout.tiles, 12);
        if (!g_layout.count) continue;
        pt_home(); pt_page_ok(0, pe_name(k)); pt_gear_ok(0, pe_name(k));
        char nm[32]; snprintf(nm, sizeof nm, "ex_topic_%d", k); pt_dump(dir, nm);
    }
    tile_slots_bind(TILE_SLOT_P3_0, ""); tile_slots_bind(TILE_SLOT_P3_0 + 1, "");
    settings = kept;
    g_layout = keep;
    lc_store_active(); settings_save();
    pt_home();
}
static int sim_pagestest(const char * dir) {
    ui_init();
    pump(40);
    sim_ext_color_devices(1);
    char nm[40];

    /* 1. the pages */
    for (int s = 0; s < 27; s += 4) {
        char what[24]; snprintf(what, sizeof what, "layout %d", s);
        pt_layout(s);
        pt_home();
        static const int order[] = { 0, 1, 2, 3, 4, 0, 3, 1, 4, 2, 0 };
        for (unsigned i = 0; i < sizeof order / sizeof order[0]; i++) {
            screen_home_force_page(order[i]); pump(2);
            pt_check(screen_home_page() == order[i], "%s: page %d is on show", what, order[i] + 1);
            pt_page_ok(order[i], what);
            pt_gear_ok(order[i], what);
            if (i < 5) { snprintf(nm, sizeof nm, "%02d_%d", s, order[i] + 1); pt_dump(dir, nm); }
        }
        if (s) continue;
        long m0 = 0;
        for (int r = 0; r < 24; r++) {                     /* round and round: nothing stays behind */
            if (r == 8) m0 = PT_LIVE();
            for (int p = 0; p < LAYOUT_PAGES; p++) { screen_home_force_page(p); pump(1); }
        }
        long grown = PT_LIVE() - m0;
        pt_check(grown < 2048, "80 page changes keep no memory (%ld bytes)", grown);
    }
    /* the page button goes past all five, and back to the first */
    for (int i = 1; i <= LAYOUT_PAGES; i++) {
        sim_tap(DISP_HOR - SX(20), DISP_VER - SY(10)); pump(20);
        pt_check(screen_home_page() == i % LAYOUT_PAGES, "the page button: page %d", i % LAYOUT_PAGES + 1);
    }
    /* the two tiles with something to press in that corner, in the sizes that have it */
    static const struct { int type, w, h; } corner[] = { { LT_RAINFALL, 4, 3 }, { LT_RAINFALL, 6, 4 }, { LT_THERMO_DIAL, 4, 4 }, { LT_THERMO_DIAL, 6, 5 }, { LT_THERMO_DIAL, 8, 7 } };
    for (unsigned i = 0; i < sizeof corner / sizeof corner[0]; i++) {
        g_layout.count = 0;
        pt_add(LT_CLOCK, 0, 0, 0, 4, 2); pt_add(LT_THERMOSTAT, 0, 0, 2, 4, 3);
        pt_add(corner[i].type, 2, 12 - corner[i].w, 0, corner[i].w, corner[i].h);
        pt_home();
        screen_home_force_page(2); pump(3);
        pt_page_ok(2, "corner"); pt_gear_ok(2, "corner");
        snprintf(nm, sizeof nm, "gear_%u", i); pt_dump(dir, nm);
    }
    /* page 2 without tiles lies over page 1: what page 1 and page 3 share is back on page 1 then */
    g_layout.count = 0;
    pt_add(LT_THERMOSTAT, 0, 0, 2, 6, 4); pt_add(LT_CLOCK, 0, 0, 0, 6, 2); pt_add(LT_ENERGY, 0, 6, 0, 6, 4);
    pt_add(LT_THERMOSTAT, 2, 4, 4, 4, 4); pt_add(LT_CLOCK, 2, 0, 0, 4, 2);
    pt_home();
    screen_home_force_page(2); pump(3); pt_page_ok(2, "empty page 2");
    screen_home_force_page(1); pump(3);
    int on = -1;
    pt_check(screen_home_sim_kind(LT_THERMOSTAT, &on) && on == 0, "page 2 without tiles, from page 3: the thermostat beside it");
    pt_check(screen_home_sim_kind(LT_CLOCK, &on) && on == 0, "page 2 without tiles, from page 3: the clock beside it");
    pt_dump(dir, "fixed2");

    /* 2. the layout file */
    pt_load("pages=5\ntile=14,0,0,0,4,2,1,-1\ntile=1,0,0,2,4,3,1,-1\ntile=6,0,9,0,3,2,1,-1\n"
            "tile=6,1,0,0,6,4,1,-1\ntile=6,4,0,0,4,3,1,-1\ntile=6,4,4,0,4,3,1,-1\n"      /* Energie: pages 1, 2 and 5; twice on 5 */
            "tile=1,3,0,0,7,5,1,-1\n"                                                       /* a big thermostat on page 4 */
            "tile=5,5,0,0,4,3,1,-1\ntile=5,-1,0,0,4,3,1,-1\n");                           /* pages that do not exist */
    pt_check(g_layout.count == 6, "the file keeps 6 of its 9 tiles (%d)", g_layout.count);
    layout_set_page(4);
    const layout_tile_t * L = layout_find(LT_ENERGY);
    pt_check(L && L->page == 4 && L->w == 4, "Energie on page 5: the tile of page 5");
    layout_set_page(2);
    L = layout_find(LT_ENERGY);
    pt_check(L && L->page == 0 && L->w == 3, "Energie on a page without it: the first one");
    layout_set_page(0);
    pt_check(g_layout.count == 6 && g_layout.tiles[5].w == 7 && g_layout.tiles[5].h == 5, "the big thermostat of page 4 keeps its size");
    layout_save_named("pt");
    layout_t was = g_layout;
    layout_load_named("pt");
    pt_check(!memcmp(&was, &g_layout, sizeof was), "saved and loaded: the same layout");
    /* a file from before: what was never on the screen does not come up, and the apps keep their tiles */
    pt_load("tile=14,0,0,0,4,2,1,-1\ntile=1,0,0,2,4,3,1,-1\ntile=15,0,4,0,4,3,1,-1\n"
            "tile=3,1,0,0,12,1,1,-1\ntile=15,1,0,1,4,3,1,-1\ntile=12,1,4,1,4,3,1,-1\ntile=12,2,0,0,4,3,1,-1\ntile=5,2,4,0,4,3,1,-1\n");
    pt_check(g_layout.count == 5 && g_layout.tiles[3].type == LT_SLOT && layout_tile_slot(&g_layout, 3) == TILE_SLOT_P1_0 &&
             layout_tile_slot(&g_layout, 4) == TILE_SLOT_P3_0, "a file from before the five pages: as it was shown (%d tiles)", g_layout.count);

    /* 3. the Integratie tiles of pages 4 and 5 */
    g_layout.count = 0;
    pt_add(LT_CLOCK, 0, 0, 0, 4, 2);
    pt_add(LT_THERMOSTAT, 0, 0, 2, 4, 3);
    for (int i = 0; i < 3; i++) pt_add(LT_SLOT, 3, i * 4, 0, 4, 3);      /* tiles 2, 3, 4 */
    pt_add(LT_WASTE, 4, 0, 0, 4, 3);
    pt_add(LT_SLOT, 4, 4, 0, 4, 3);                                     /* tile 6 */
    pt_add(LT_ENERGY, 4, 8, 0, 4, 3);
    pt_check(layout_tile_slot(&g_layout, 2) == 36 && layout_tile_slot(&g_layout, 4) == 38, "page 4: slots 36..38");
    pt_check(layout_tile_slot(&g_layout, 6) == 48 && layout_tile_slot(&g_layout, 7) == TILE_SLOT_ENERGY, "page 5: slot 48, and Energie has its own");
    tile_ext_bind(36, TEXT_HY, "gd", "Garagedeur");
    tile_slots_bind(37, "local:clock");
    tile_ext_bind(38, TEXT_HY, "lamp", "Lamp keuken");
    tile_ext_set_color_mode(38, TILE_EXT_COL_ON_GREEN);
    tile_ext_bind(48, TEXT_HY, "gd", "Garagedeur");
    settings_save();
    static settings_t kept;
    kept = settings;
    memset(settings.tile_slot_page45, 0, sizeof settings.tile_slot_page45);
    memset(settings.tile_slot_ext_p45, 0, sizeof settings.tile_slot_ext_p45);
    memset(settings.tile_ext_color_p45, 0, sizeof settings.tile_ext_color_p45);
    settings_load();
    int same = !strcmp(kept.tile_ext_color_p45, settings.tile_ext_color_p45);
    for (int i = 0; i < 24; i++)
        same = same && !strcmp(kept.tile_slot_page45[i], settings.tile_slot_page45[i]) && !strcmp(kept.tile_slot_ext_p45[i], settings.tile_slot_ext_p45[i]);
    pt_check(same && settings.tile_slot_page45[12][0], "pages 4 and 5 through a save and a load");
    tile_ext_t x;
    pt_check(tile_ext_get(48, &x) && x.have, "the device of page 5's tile is found");
    pt_home();
    screen_home_force_page(3); pump(20); pt_dump(dir, "slots_4");
    screen_home_force_page(4); pump(20); pt_dump(dir, "slots_5");
    screen_home_force_page(0); pump(5);
    pt_content(dir);
    pt_saved(dir);
    pt_pick(dir);
    pt_examples(dir);

    /* 4. the editor */
    screen_layout_editor_show(); pump(30); pt_dump(dir, "editor");
    static const int tab[LAYOUT_PAGES] = { 4, 5, 6, -4, -5 };
    for (int p = 0; p < LAYOUT_PAGES; p++) {
        lt_tap_obj(screen_layout_editor_sim_obj(tab[p])); pump(20);
        pt_check(screen_layout_editor_sim_page() == p, "the editor's tab of page %d", p + 1);
    }
    lv_obj_t * row = lv_obj_get_parent(screen_layout_editor_sim_obj(4));
    lv_area_t ra, ba, la; lv_obj_get_coords(row, &ra);
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(row); i++) {
        lv_obj_t * b = lv_obj_get_child(row, i);
        lv_obj_get_coords(b, &ba); lv_obj_get_coords(lv_obj_get_child(b, 0), &la);
        pt_check(ba.x2 <= ra.x2 && la.x1 >= ba.x1 && la.x2 <= ba.x2 && lv_area_get_width(&ba) >= 44, "the bottom row: button %d fits", (int)i);
    }
    /* page 5 has Afval and Energie: grey there; the clock and the thermostat of page 1 are not */
    screen_layout_editor_sim_add(); pump(10);
    int seen = 0;
    for (int t = 0; t < 5; t++) {
        ui_tile_add_sim_tab(t); pump(3);
        for (int i = 0; i < ui_tile_add_sim_items(); i++) {
            int ty = ui_tile_add_sim_item_type(i), grey = ui_tile_add_sim_item_grey(i);
            if (ty == LT_WASTE || ty == LT_ENERGY) { seen++; pt_check(grey == 2, "'%s' is on page 5 already", layout_type_name(ty)); }
            if (ty == LT_CLOCK || ty == LT_THERMOSTAT) { seen++; pt_check(grey == 0, "'%s' of page 1 can go on page 5 too", layout_type_name(ty)); }
        }
    }
    pt_check(seen == 4, "all four are in the window (%d)", seen);
    ui_tile_add_close(); pump(5);
    /* page 4: delete the first of its three tiles; the clock app and the lamp with its colour stay where they are */
    lt_tap_obj(screen_layout_editor_sim_obj(-4)); pump(20);
    lt_tap_obj(screen_layout_editor_sim_obj(10 + 2)); pump(10);
    lt_tap_obj(screen_layout_editor_sim_obj(2)); pump(10);
    pt_check(screen_layout_editor_sim_count() == 7, "the trash can took one tile (%d left)", screen_layout_editor_sim_count());
    screen_layout_editor_commit();
    screen_layout_editor_close(); pump(10);
    const char * b36 = tile_slots_binding_raw(36), * b37 = tile_slots_binding_raw(37), * b38 = tile_slots_binding_raw(38);
    pt_check(b36 && !strcmp(b36, "local:clock"), "the clock app moved along (%s)", b36 ? b36 : "-");
    pt_check(b37 && !strcmp(b37, "local:ext") && !strcmp(settings.tile_slot_ext_p45[1], "hy:lamp"), "the lamp moved along");
    pt_check(tile_ext_color_mode(37) == TILE_EXT_COL_ON_GREEN && tile_ext_color_mode(38) == TILE_EXT_COL_NONE, "and its colour");
    pt_check((!b38 || !b38[0]) && !settings.tile_slot_ext_p45[2][0], "the last slot is free");
    pt_check(!strcmp(settings.tile_slot_ext_p45[12], "hy:gd"), "page 5 kept its door");

    fprintf(stderr, "[pages] %d checks, %d failed\n", pt_n, pt_fail);
    return pt_fail ? 1 : 0;
}

/* `formstest [dir]`: self-test of the settings forms built on ui_form (Webtoegang, Pincode, Homey, Philips Hue,
 * Clientmodus, Home Assistant). Per window: nothing sticks out of its block, of the screen or of the window;
 * no two controls overlap; the window fits the screen without scrolling. Per screen the logic: what the switches
 * and buttons do (Web access: the password choice, the reset button), and that an address stored as one string
 * is split over the fields and joined again the same (IP / port / protocol). Exit 1 when a check fails. */
#include "hostparse.h"
extern lv_obj_t * settings_access_sim_obj(int which);
extern void       settings_access_sim_click(int which);
#include "waste_providers.h"
#include "wastecollection.h"
extern int  settings_integ_sim_count(void);
extern void integ_vent_homey_changed(void);
extern int  settings_integ_sim_rename(int slot, const char * name);
extern void settings_integ_sim_remove_socket(int slot);
extern lv_obj_t * settings_waste_sim_obj(int which);
extern void       settings_waste_sim_tab(int i);
extern lv_obj_t * settings_waste_sim_bin(int i);
extern void       settings_waste_sim_apply(void);
extern void       settings_waste_sim_picker(void);
extern void       settings_waste_sim_choose(int idx);
extern void       settings_waste_sim_choose_own(void);
extern const char * settings_waste_sim_sel(void);
extern void       settings_waste_sim_status(void);
extern void       settings_waste_sim_hour_step(int d);
extern int        settings_waste_sim_letter(char from, char to);
extern void       settings_waste_sim_poll(void);
extern lv_obj_t * settings_calendar_sim_obj(int which);
extern void       settings_calendar_sim_add_ok(void);
extern void       settings_calendar_sim_edit_apply(void);
extern void       settings_calendar_sim_confirm_remove(int feed);
extern void       settings_calendar_sim_remove(int feed);
extern void       settings_calendar_sim_tab(int i);
extern void       open_cal_add_modal(lv_event_t * e);
extern void       open_cal_edit_modal(int feed);
extern lv_obj_t * settings_vnc_sim_obj(int which);
extern lv_obj_t * settings_info_sim_obj(int which);
extern void       settings_info_sim_click(int which);
extern void       settings_info_sim_toggle(int which);
extern void       open_info_modal(lv_event_t * e);
extern lv_obj_t * settings_wifiguest_sim_obj(int which);
extern void       settings_wifiguest_sim_click(int which);
extern void       settings_wifiguest_sim_open_pick(void);
extern void       settings_wifiguest_sim_pick(int row);
extern void       settings_wifiguest_sim_fill(const char * pass);
extern void       settings_wifiguest_sim_confirm_test(void);
extern int        settings_wifiguest_sim_has_dialog(void);
extern int        settings_wifiguest_sim_state(void);
extern int        settings_wifiguest_sim_ok(void);
extern void       settings_wifiguest_sim_set_link(const char * ssid, const char * ip, int q);
extern void       settings_wifiguest_sim_tick(void);
extern void       settings_wifiguest_sim_age(int secs);
extern int        wq_sim_open(void);
extern void       wq_sim_seg(int mode);
extern int        wq_sim_hit_ok(int mode);
extern int        wq_sim_shows_qr(void);
extern void       screen_wifi_sim_link(const char * ssid, int quality, const char * ip, int internet);
static void open_wifiqr_cb(lv_event_t * e) { (void)e; screen_settings_open_wifiqr_modal(); }
extern lv_obj_t * settings_notify_sim_obj(int which);
extern void       settings_weather_sim_tab(int i);
extern void       open_weather_picker(lv_event_t * e);
extern void       open_vent_homey_modal(lv_event_t * e);
extern void       open_sound_modal(lv_event_t * e);
extern void       open_notify_modal(lv_event_t * e);
extern void       open_weather_modal(lv_event_t * e);
extern void       open_uimode_modal(lv_event_t * e);
extern int        notify_ext_quiet_now(void);
extern lv_obj_t * settings_uimode_sim_obj(int which);
extern void       settings_vnc_sim_click(int which);
extern lv_obj_t * settings_display_sim_obj(int which);
extern void       settings_display_sim_tab(int i);
extern void       settings_display_sim_click(int which);
extern void       settings_display_sim_choice(int which, int i);
extern void       settings_display_sim_stops(int which, int idx);
extern void       settings_display_sim_style(int stock);
extern lv_obj_t * settings_devices_sim_obj(int which);
extern void       settings_devices_sim_homey_host(char * out, size_t n);
extern lv_obj_t * settings_devices_sim_hue_obj(int which);
extern void       settings_devices_sim_hue_save(void);
extern lv_obj_t * settings_clients_sim_obj(int which);
extern lv_obj_t * settings_integrations_sim_ha_obj(int which);
static lv_obj_t * ct_top_x(int * pages);   /* closetest: the X of the topmost page */
extern lv_obj_t * cur_modal;
static int fo_n, fo_fail;
static void fo_check(int ok, const char * what, const char * view) {
    fo_n++;
    if (!ok) fo_fail++;
    if (!ok || getenv("SIM_TEST_VERBOSE")) fprintf(stderr, "[formstest] %s %s: %s\n", ok ? "ok  " : "FAIL", view, what);
}
static int fo_is_ctl(lv_obj_t * o) {
    return lv_obj_check_type(o, &lv_label_class) || lv_obj_check_type(o, &lv_textarea_class) ||
           lv_obj_check_type(o, &lv_btn_class) || lv_obj_check_type(o, &lv_switch_class);
}
static int fo_hidden(lv_obj_t * o) { return lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN); }
static int g_fo_cards, g_fo_tight, g_fo_cut;
static int g_fo_scroll_ok;         /* this window scrolls by design (OT Bridge: the result lines under the button) */     /* blocks seen / with too little room under their lowest control */
static int g_fo_cut_ok;            /* this window cuts text by design (the ui_form gallery shows a label that must be cut) */
static void fo_walk(lv_obj_t * o, lv_obj_t * body, int * outside, int * overlap, lv_coord_t * maxy, lv_coord_t * maxx,
                    const char * view) {
    if (fo_hidden(o)) return;
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    /* a block (group card): room under its lowest control, as above its heading. Not a photo with its name under it. */
    extern lv_obj_t * settings_wallpaper_sim_obj(int which);
    if (o != body && lv_obj_get_parent(o) != settings_wallpaper_sim_obj(0) && o->class_p == &lv_obj_class && lv_obj_get_child_cnt(o) > 1 &&
        !(lv_obj_get_child_cnt(o) == 2 && lv_obj_check_type(lv_obj_get_child(o, 1), &lv_switch_class)) &&   /* not a switch row */
        wt_same(lv_obj_get_style_bg_color(o, LV_PART_MAIN), THEME_ROW_BG) &&
        lv_obj_get_style_bg_opa(o, LV_PART_MAIN) == LV_OPA_COVER) {
        lv_coord_t low = a.y1;
        for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); i++) {
            lv_obj_t * c = lv_obj_get_child(o, i);
            if (fo_hidden(c)) continue;
            if (lv_obj_has_flag(c, LV_OBJ_FLAG_FLOATING)) continue;     /* the invisible cover of a dimmed block */
            lv_area_t b;
            lv_obj_get_coords(c, &b);
            if (lv_obj_check_type(c, &lv_label_class)) {    /* a label: its text, not its box */
                lv_point_t sz;
                const lv_font_t * fnt = lv_obj_get_style_text_font(c, LV_PART_MAIN);
                lv_txt_get_size(&sz, lv_label_get_text(c), fnt, 0, 0, lv_area_get_width(&b), LV_TEXT_FLAG_NONE);
                if (!lv_label_get_text(c)[0]) continue;
                b.y2 = b.y1 + sz.y - 1;
            }
            if (b.y2 > low) low = b.y2;
        }
        int pad = a.y2 - low;
        g_fo_cards++;
        if (pad < SY(12)) {
            g_fo_tight++;
            fprintf(stderr, "[formstest] tight block %s: %d px under the lowest control (block %d,%d-%d,%d)\n",
                    view, pad, a.x1, a.y1, a.x2, a.y2);
        }
    }
    if (o != body && !(o->class_p == &lv_obj_class && lv_obj_get_child_cnt(o) == 0)) {   /* (a childless plain object is the dimming overlay of a switched-off window) */
        if (a.y2 > *maxy) *maxy = a.y2;
        if (a.y2 > DISP_VER && getenv("SIM_TEST_VERBOSE")) fprintf(stderr, "[formstest] below the screen %s: %d,%d-%d,%d (%s)\n", view, a.x1, a.y1, a.x2, a.y2, o->class_p == &lv_label_class ? "label" : o->class_p == &lv_btn_class ? "button" : "object");
        if (a.x2 > *maxx) *maxx = a.x2;
    }
    if (o != body && (lv_obj_has_flag(o, LV_OBJ_FLAG_SCROLLABLE) || lv_obj_check_type(o, &lv_roller_class))) return;   /* a list or wheel that scrolls: its rows run past it by design */
    uint32_t n = lv_obj_get_child_cnt(o);
    for (uint32_t i = 0; i < n; i++) {
        lv_obj_t * c = lv_obj_get_child(o, i);
        if (fo_hidden(c)) continue;
        lv_area_t b;
        lv_obj_get_coords(c, &b);
        if (o != body && (b.x1 < a.x1 - 3 || b.x2 > a.x2 + 3 || b.y1 < a.y1 - 3 || b.y2 > a.y2 + 3)) {
            (*outside)++;
            if (getenv("SIM_TEST_VERBOSE")) fprintf(stderr, "[formstest] sticks out %s: child %d,%d-%d,%d of %d,%d-%d,%d\n",
                                                    view, b.x1, b.y1, b.x2, b.y2, a.x1, a.y1, a.x2, a.y2);
        }
        if (label_text_cut(c) && !fo_hidden(c)) {
            g_fo_cut++;
            fprintf(stderr, "[formstest] text cut off in %s: '%s'\n", view, lv_label_get_text(c));
        }
        if (fo_is_ctl(c)) {
            for (uint32_t j = i + 1; j < n; j++) {
                lv_obj_t * d = lv_obj_get_child(o, j);
                if (fo_hidden(d) || !fo_is_ctl(d)) continue;
                lv_area_t e, x;
                lv_obj_get_coords(d, &e);
                if (_lv_area_intersect(&x, &b, &e) && lv_area_get_width(&x) > 3 && lv_area_get_height(&x) > 3) {
                    (*overlap)++;
                    if (getenv("SIM_TEST_VERBOSE")) fprintf(stderr, "[formstest] overlap %s: %d,%d-%d,%d and %d,%d-%d,%d\n", view,
                                                            b.x1, b.y1, b.x2, b.y2, e.x1, e.y1, e.x2, e.y2);
                }
            }
        }
        fo_walk(c, body, outside, overlap, maxy, maxx, view);
    }
}
/* A control that starts above the bottom of the window's header is hidden behind it (a tab strip at y 66 instead of 70). */
static int fo_hidden_visible(lv_obj_t * o, lv_obj_t * body) {
    for (lv_obj_t * p = o; p && p != body; p = lv_obj_get_parent(p)) if (lv_obj_has_flag(p, LV_OBJ_FLAG_HIDDEN)) return 0;
    return 1;
}
static int fo_under_header(lv_obj_t * o, lv_obj_t * body, lv_coord_t hdr_y2, const char * view) {
    int n = 0;
    if (!fo_hidden_visible(o, body)) return 0;
    int ctl = lv_obj_check_type(o, &lv_btn_class) || lv_obj_check_type(o, &lv_switch_class) || lv_obj_check_type(o, &lv_textarea_class) ||
              lv_obj_check_type(o, &lv_label_class) || lv_obj_check_type(o, &lv_bar_class) || lv_obj_check_type(o, &lv_slider_class);
    if (ctl && lv_obj_get_width(o) > 0) {
        lv_area_t a; lv_obj_get_coords(o, &a);
        int shown = 1;                 /* what is left of it inside its parents (a list scrolled up clips its rows) */
        for (lv_obj_t * p = lv_obj_get_parent(o); p && shown; p = lv_obj_get_parent(p)) {
            lv_area_t pa; lv_obj_get_coords(p, &pa);
            shown = _lv_area_intersect(&a, &a, &pa);
            if (p == body) break;
        }
        if (shown && a.y1 < hdr_y2 - 1) {
            n++;
            if (getenv("SIM_TEST_VERBOSE")) fprintf(stderr, "[formstest] behind the header %s: %d,%d-%d,%d (header ends at %d)\n", view, (int)a.x1, (int)a.y1, (int)a.x2, (int)a.y2, (int)hdr_y2);
        }
    }
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); i++) n += fo_under_header(lv_obj_get_child(o, i), body, hdr_y2, view);
    return n;
}
static void fo_layout(const char * view) {
    lv_obj_t * body = cur_modal ? lv_obj_get_child(cur_modal, 0) : NULL;
    fo_check(body != NULL, "the window is open", view);
    if (!body) return;
    lv_obj_update_layout(lv_scr_act());
    int outside = 0, overlap = 0;
    lv_coord_t maxy = 0, maxx = 0;
    g_fo_cards = g_fo_tight = g_fo_cut = 0;
    fo_walk(body, body, &outside, &overlap, &maxy, &maxx, view);
    if (getenv("SIM_TEST_VERBOSE")) {
        lv_area_t ba; lv_obj_get_coords(body, &ba);
        fprintf(stderr, "[formstest] %s body y %d..%d (h %d), content lowest %d, scroll_bottom %d\n", view, (int)ba.y1, (int)ba.y2,
                (int)lv_obj_get_height(body), (int)maxy, (int)lv_obj_get_scroll_bottom(body));
    }
    char m[96];
    snprintf(m, sizeof m, "every block has room under its lowest control (%d of %d tight)", g_fo_tight, g_fo_cards);
    fo_check(g_fo_tight == 0, m, view);
    snprintf(m, sizeof m, "no text is cut off with dots (%d cut)", g_fo_cut);
    fo_check(g_fo_cut == 0 || g_fo_cut_ok, m, view);
    snprintf(m, sizeof m, "nothing sticks out of its block (%d)", outside);
    fo_check(outside == 0, m, view);
    snprintf(m, sizeof m, "no two controls overlap (%d)", overlap);
    fo_check(overlap == 0, m, view);
    {   /* nothing starts behind the header (and the X) of the window: the controls start under it */
        lv_coord_t hy2 = 0;
        for (uint32_t i = 0; cur_modal && i < lv_obj_get_child_cnt(cur_modal); i++) {
            lv_obj_t * c = lv_obj_get_child(cur_modal, i);
            if (lv_obj_has_flag(c, UI_PAGE_HEADER_FLAG)) { lv_area_t a; lv_obj_get_coords(c, &a); hy2 = a.y2; }
        }
        int behind = (hy2 > 0 && lv_obj_get_scroll_y(body) == 0) ? fo_under_header(body, body, hy2, view) : 0;
        snprintf(m, sizeof m, "nothing is hidden behind the header (%d)", behind);
        fo_check(behind == 0, m, view);
    }
    snprintf(m, sizeof m, "it fits the screen%s (lowest %d of %d, widest %d of %d)", g_fo_scroll_ok ? " in width (it may scroll)" : " without scrolling",
             (int)maxy, DISP_VER, (int)maxx, DISP_HOR);
    fo_check((g_fo_scroll_ok || maxy <= DISP_VER) && maxx <= DISP_HOR, m, view);
}
/* Every label under o that cuts its text with dots or a clip (window, all its tabs). */
static int fo_count_cut(lv_obj_t * o, const char * view) {
    int n = 0;
    if (label_text_cut(o)) { n++; fprintf(stderr, "[formstest] text cut off in %s: '%s'\n", view, lv_label_get_text(o)); }
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); i++) n += fo_count_cut(lv_obj_get_child(o, i), view);
    return n;
}
static void fo_cut_check(const char * view) {
    lv_obj_t * body = cur_modal ? lv_obj_get_child(cur_modal, 0) : NULL;
    if (!body) { fo_check(0, "the window is open", view); return; }
    lv_obj_update_layout(lv_scr_act());
    pump(5);
    char m[96];
    int n = fo_count_cut(body, view);
    snprintf(m, sizeof m, "no text is cut off with dots (%d cut)", n);
    fo_check(n == 0, m, view);
}
static void fo_open(void (*fn)(lv_event_t *)) {
    screen_settings_close_modals();
    pump(20);
    fn(NULL);
    pump(30);
}
static const char * fo_text(lv_obj_t * ta) { return ta ? lv_textarea_get_text(ta) : "?"; }
static int fo_find_text(lv_obj_t * o, const char * part) {     /* a label in `o` with `part` in its text */
    if (!o) return 0;
    if (lv_obj_check_type(o, &lv_label_class) && strstr(lv_label_get_text(o), part)) return 1;
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); i++) if (fo_find_text(lv_obj_get_child(o, i), part)) return 1;
    return 0;
}
static int fo_off(lv_obj_t * o) { return o && (lv_obj_has_state(o, LV_STATE_DISABLED) || ui_form_is_off(o)); }

static int sim_overlaps(lv_obj_t * root, char * what, size_t wn);   /* below, with the Ingangen test */
/* ---- the window Ketel (settings_ketel.c, settings_heating.c) ---- */
static lv_obj_t * kt_stepper_value_label(lv_obj_t * st) {    /* the label of a ui_form_stepper: its last child is the value box */
    lv_obj_t * vb = st ? lv_obj_get_child(st, lv_obj_get_child_cnt(st) - 1) : NULL;
    return vb ? lv_obj_get_child(vb, 0) : NULL;
}
static int kt_text_is(lv_obj_t * l, const char * t) { return l && !strcmp(lv_label_get_text(l), t); }
static int kt_text_has(lv_obj_t * l, const char * t) { return l && strstr(lv_label_get_text(l), t) != NULL; }
static void kt_tap_mode(lv_obj_t * strip, int idx) {          /* a tap on button idx of a choice strip */
    ui_form_modes_set(strip, idx);
    lv_event_send(strip, LV_EVENT_VALUE_CHANGED, NULL);
    pump(5);
}
static void kt_click(lv_obj_t * b) { if (b) lv_event_send(b, LV_EVENT_CLICKED, NULL); pump(10); }
static void kt_shot(const char * dir, const char * name) {
    if (!dir) return;
    char p[300]; snprintf(p, sizeof p, "%s/formstest_ketel_%s.ppm", dir, name); dump_ppm(p);
}

static void ketel_verbinding_checks(const char * dir, const char * v) {
    extern lv_obj_t * settings_ketel_sim_obj(int which);
    fo_open(open_ketel_modal);          fo_layout("ketel, Verbinding");
    lv_obj_t * ch = settings_ketel_sim_obj(0), * ap = settings_ketel_sim_obj(5);
    pump(20);
    fo_check(ui_form_check_get(settings_ketel_sim_obj(1), 0) == UI_CHECK_OK, "Verbinding: the Toon-keteladapter check ran by itself and is green", v);
    fo_check(ui_form_is_off(ap), "Verbinding: Toepassen is off while nothing changed", v);
    ui_form_modes_set(ch, 1); lv_event_send(ch, LV_EVENT_VALUE_CHANGED, NULL); pump(10);
    fo_check(lv_obj_has_flag(settings_ketel_sim_obj(7), LV_OBJ_FLAG_HIDDEN) && !lv_obj_has_flag(settings_ketel_sim_obj(8), LV_OBJ_FLAG_HIDDEN),
             "Verbinding: OTGW-kastje shows the OTGW blocks, not the Toon-keteladapter block", v);
    fo_check(ui_form_is_off(ap), "Verbinding: OTGW without an address: Toepassen stays off", v);
    lv_textarea_set_text(settings_ketel_sim_obj(3), "192.168.1.20");   /* sends VALUE_CHANGED: the check follows in 1.5 s */
    pump(10);
    fo_check(ui_form_check_get(settings_ketel_sim_obj(2), 0) == UI_CHECK_WARN, "Verbinding: right after typing: not checked yet", v);
    for (int i = 0; i < 40 && ui_form_check_get(settings_ketel_sim_obj(2), 0) != UI_CHECK_BAD; i++) pump(10);
    fo_check(ui_form_check_get(settings_ketel_sim_obj(2), 0) == UI_CHECK_BAD, "Verbinding: 1.5 s after typing the box is checked (no box here: red)", v);
    fo_check(ui_form_is_off(ap) && lv_label_get_text(settings_ketel_sim_obj(6))[0],
             "Verbinding: the box does not answer: Toepassen stays off and the message says why", v);
    fo_layout("ketel, Verbinding, OTGW");
    kt_shot(dir, "verbinding_otgw");
    /* the box answers, but its port for commands is off (new OTGW firmware): the boiler would never get a heat demand */
    static const struct { const char * sim; int l0, l1, can; const char * msg, * what, * shot; } ck[] = {
        { "port",  UI_CHECK_OK,  UI_CHECK_BAD,  0, "25238", "Verbinding: the box answers but port 25238 is off: Toepassen stays off, the message names the port", "verbinding_poort" },
        { "login", UI_CHECK_BAD, UI_CHECK_HIDE, 0, "admin", "Verbinding: name or password wrong: Toepassen stays off, the message says so", "verbinding_login" },
        { "ok",    UI_CHECK_OK,  UI_CHECK_OK,   1, "",      "Verbinding: the box answers and takes commands: Toepassen is on", "verbinding_ok" },
    };
    for (size_t k = 0; k < sizeof ck / sizeof *ck; k++) {
        setenv("SIM_OTGW", ck[k].sim, 1);
        kt_click(settings_ketel_sim_obj(4));
        for (int i = 0; i < 40 && ui_form_check_get(settings_ketel_sim_obj(2), 0) == UI_CHECK_WAIT; i++) pump(10);
        fo_check(ui_form_check_get(settings_ketel_sim_obj(2), 0) == ck[k].l0 && ui_form_check_get(settings_ketel_sim_obj(2), 1) == ck[k].l1 &&
                 ui_form_is_off(ap) == !ck[k].can && kt_text_has(settings_ketel_sim_obj(6), ck[k].msg), ck[k].what, v);
        fo_layout("ketel, Verbinding, OTGW check");
        kt_shot(dir, ck[k].shot);
    }
    unsetenv("SIM_OTGW");
    ui_form_modes_set(ch, 0); lv_event_send(ch, LV_EVENT_VALUE_CHANGED, NULL); pump(10);
    fo_check(ui_form_is_off(ap), "Verbinding: back to the running mode: Toepassen off again", v);
    settings.otgw_host[0] = 0;
}

/* A tap on a stepper is sent 1 s later; a window that closes before that must still send it. Also when the window opens again
 * at once, before the old one is really gone. */
static void ch_close_check(const char * v) {
    extern lv_obj_t * settings_heat_sim_obj(int which);
    toon_state.ch_heating_type = CH_INST_MANUAL; toon_state.ch_max_temp = 70; toon_state.ch_max_rate = 3;
    screen_settings_close_modals(); pump(20);
    open_ketel_modal_tab(1); pump(40);
    for (int i = 0; i < 10; i++) ui_form_stepper_step(settings_heat_sim_obj(3), -1);
    pump(5);
    screen_settings_close_modals(); pump(20);
    fo_check((int)toon_state.ch_max_temp == 60, "Regeling: closed right after ten taps on -: 60 degrees is sent", v);
    open_ketel_modal_tab(1); pump(40);
    ui_form_stepper_step(settings_heat_sim_obj(3), -1);
    screen_settings_close_modals(); open_ketel_modal_tab(1); pump(20);
    fo_check((int)toon_state.ch_max_temp == 59 && ui_form_stepper_get(settings_heat_sim_obj(3)) == 59,
             "Regeling: closed and opened again at once: 59 degrees is sent and shown", v);
    screen_settings_close_modals(); pump(20);
}

static void ketel_regeling_checks(const char * dir, const char * v) {
    extern lv_obj_t * settings_heat_sim_obj(int which);
    screen_settings_close_modals(); pump(20);
    toon_state.boiler_type = 1;                                  /* Aan/Uit, as a Toon without OpenTherm */
    toon_state.ot_comm_error = 0;
    toon_state.ch_inst_valid = 0;                                /* the sim answers GetChSettings with Standaard, 90, 3 */
    open_ketel_modal_tab(1); pump(30);
    fo_layout("ketel, Regeling");
    lv_obj_t * mode = settings_heat_sim_obj(0), * water = settings_heat_sim_obj(2);
    lv_obj_t * st = settings_heat_sim_obj(3), * sr = settings_heat_sim_obj(4);
    fo_check(ui_form_modes_get(mode) == 1 && kt_text_is(settings_heat_sim_obj(1), tr("Nu: Aan/Uit.", "Now: On/Off.")),
             "Regeling: the boiler is Aan/Uit and the line under the choice says so", v);
    fo_check(ui_form_modes_get(water) == 0 && !lv_obj_has_flag(settings_heat_sim_obj(5), LV_OBJ_FLAG_HIDDEN) &&
             lv_obj_has_flag(st, LV_OBJ_FLAG_HIDDEN) && lv_obj_has_flag(sr, LV_OBJ_FLAG_HIDDEN),
             "Regeling: Standaard shows its text, not the steppers", v);
    fo_check(kt_text_has(settings_heat_sim_obj(5), "90") && kt_text_has(settings_heat_sim_obj(5), "3"),
             "Regeling: the Standaard text says 90 and 3 degrees per hour", v);
    fo_check(lv_obj_has_flag(settings_heat_sim_obj(7), LV_OBJ_FLAG_HIDDEN), "Regeling: no OTGW note without an OTGW", v);

    /* Aangepast: the steppers come, the values are sent, a tap on - or + is sent 1 s after the last one */
    kt_tap_mode(water, 1);
    fo_check(toon_state.ch_heating_type == CH_INST_MANUAL && (int)toon_state.ch_max_temp == 80 && (int)toon_state.ch_max_rate == 3,
             "Regeling: Aangepast is sent at once, starting at 80 degrees and 3 per hour", v);
    fo_check(!lv_obj_has_flag(st, LV_OBJ_FLAG_HIDDEN) && !lv_obj_has_flag(sr, LV_OBJ_FLAG_HIDDEN) &&
             lv_obj_has_flag(settings_heat_sim_obj(5), LV_OBJ_FLAG_HIDDEN),
             "Regeling: Aangepast shows the two steppers, not the Standaard text", v);
    fo_layout("ketel, Regeling, Aangepast");
    kt_shot(dir, "regeling_aangepast");
    for (int i = 0; i < 5; i++) ui_form_stepper_step(st, -1);
    ui_form_stepper_step(sr, 1);
    fo_check((int)toon_state.ch_max_temp == 80, "Regeling: a tap is not sent yet (it waits 1 s for the next tap)", v);
    pump(100);
    fo_check((int)toon_state.ch_max_temp == 75 && (int)toon_state.ch_max_rate == 4, "Regeling: 1 s after the last tap 75 degrees and 4 per hour are sent", v);
    fo_check(kt_text_is(kt_stepper_value_label(st), "75\xc2\xb0") && kt_text_has(kt_stepper_value_label(sr), "4"), "Regeling: the steppers show the values", v);
    /* the own values would be lost: it asks first */
    kt_tap_mode(water, 0);
    fo_check(settings_heat_sim_obj(8) != NULL && toon_state.ch_heating_type == CH_INST_MANUAL && ui_form_modes_get(water) == 1,
             "Regeling: Standaard asks first, the own values are still there", v);
    {
        char w0[160];
        lv_obj_t * q = settings_heat_sim_obj(8);
        fo_check(q && sim_overlaps(lv_obj_get_child(q, 0), w0, sizeof w0) == 0, "Regeling: the question about the own values has no button over text", v);
        fo_check(q && kt_text_has(lv_obj_get_child(lv_obj_get_child(q, 0), 1), "75") && kt_text_has(lv_obj_get_child(lv_obj_get_child(q, 0), 1), "90"),
                 "Regeling: the question names the own maximum (75) and the new one (90)", v);
    }
    kt_shot(dir, "vraag_standaard");
    kt_click(settings_heat_sim_obj(9));
    fo_check(settings_heat_sim_obj(8) == NULL && toon_state.ch_heating_type == CH_INST_MANUAL && (int)toon_state.ch_max_temp == 75 &&
             ui_form_modes_get(water) == 1, "Regeling: Behoud Aangepast changes nothing", v);
    kt_tap_mode(water, 0);
    kt_click(settings_heat_sim_obj(10));
    fo_check(toon_state.ch_heating_type == CH_INST_STANDARD && (int)toon_state.ch_max_temp == 90 && (int)toon_state.ch_max_rate == 3 &&
             ui_form_modes_get(water) == 0, "Regeling: Gebruik Standaard sends 90 degrees and 3 per hour again", v);
    /* ReToon's heating curve: each of the two would replace it, so each asks */
    for (int k = 0; k < 2; k++) {
        toon_state.ch_heating_type = CH_INST_CURVE; pump(40);
        fo_check(ui_form_modes_get(water) == -1, "Regeling: with ReToon's heating curve neither Standaard nor Aangepast is lit", v);
        kt_tap_mode(water, k);
        fo_check(settings_heat_sim_obj(8) != NULL && toon_state.ch_heating_type == CH_INST_CURVE && ui_form_modes_get(water) == -1,
                 "Regeling: a heating curve is only replaced after a question", v);
        if (k) kt_shot(dir, "vraag_stooklijn");
        kt_click(settings_heat_sim_obj(k ? 10 : 9));
        fo_check(toon_state.ch_heating_type == (k ? CH_INST_MANUAL : CH_INST_CURVE), "Regeling: the curve stays, or goes after the red button", v);
    }
    /* closed within the second after a tap: the change is sent, not lost */
    ch_close_check(v);
    toon_state.ch_heating_type = CH_INST_STANDARD; toon_state.ch_max_temp = 90; toon_state.ch_max_rate = 3;
    open_ketel_modal_tab(1); pump(30);
    mode = settings_heat_sim_obj(0); water = settings_heat_sim_obj(2);

    /* the question before the boiler type changes */
    kt_tap_mode(mode, 0);                                        /* a tap on OpenTherm */
    lv_obj_t * dlg = settings_heat_sim_obj(8);
    fo_check(dlg != NULL, "Regeling: a tap on OpenTherm opens the question", v);
    fo_check(toon_state.boiler_type == 1 && ui_form_modes_get(mode) == 1, "Regeling: nothing changed before the answer, the choice stays on Aan/Uit", v);
    lv_obj_t * no = settings_heat_sim_obj(9), * yes = settings_heat_sim_obj(10);
    fo_check(no && yes && kt_text_is(lv_obj_get_child(no, 0), tr("Behoud Aan/Uit", "Keep On/Off")) &&
             kt_text_is(lv_obj_get_child(yes, 0), tr("Gebruik OpenTherm", "Use OpenTherm")),
             "Regeling: the buttons say Behoud Aan/Uit and Gebruik OpenTherm", v);
    fo_check(dlg && kt_text_is(lv_obj_get_child(lv_obj_get_child(dlg, 0), 3), tr("Aan/Uit", "On/Off")),
             "Regeling: the question names Aan/Uit in the language of the screen", v);
    char w[160];
    fo_check(dlg && sim_overlaps(lv_obj_get_child(dlg, 0), w, sizeof w) == 0, "Regeling: the question has no button over text", v);
    kt_shot(dir, "vraag_opentherm");
    kt_click(no);
    fo_check(settings_heat_sim_obj(8) == NULL && toon_state.boiler_type == 1, "Regeling: Behoud Aan/Uit closes the question and changes nothing", v);
    kt_tap_mode(mode, 0);
    kt_click(settings_heat_sim_obj(10));
    fo_check(toon_state.boiler_type == 0 && ui_form_modes_get(mode) == 0, "Regeling: Gebruik OpenTherm switches to OpenTherm", v);
    fo_check(kt_text_has(settings_heat_sim_obj(1), tr("OpenTherm-ketel zoeken", "Looking for an OpenTherm boiler")),
             "Regeling: the line says it is looking for the boiler", v);
    /* no answer from the boiler: after about 35 s the Toon goes back to Aan/Uit and says so */
    toon_state.ot_comm_error = 1;
    for (int i = 0; i < 90 && toon_state.boiler_type == 0; i++) pump(40);
    fo_check(toon_state.boiler_type == 1, "Regeling: no answer from the boiler: back to Aan/Uit by itself", v);
    fo_check(kt_text_has(settings_heat_sim_obj(1), tr("teruggezet naar Aan/Uit", "set back to On/Off")), "Regeling: the line says why", v);
    for (int i = 0; i < 12; i++) pump(40);                       /* the message stays 6 s */
    toon_state.ot_comm_error = 0;
    /* with an answer it stays on OpenTherm */
    kt_tap_mode(mode, 0);
    kt_click(settings_heat_sim_obj(10));
    pump(40);                                                    /* the line follows on the next tick */
    for (int i = 0; i < 90 && kt_text_has(settings_heat_sim_obj(1), tr("zoeken", "Looking")); i++) pump(40);
    fo_check(toon_state.boiler_type == 0 && kt_text_has(settings_heat_sim_obj(1), tr("Nu: OpenTherm", "Now: OpenTherm")),
             "Regeling: the boiler answers: it stays on OpenTherm and the line says so", v);
    /* the way back: the question has the other texts */
    kt_tap_mode(mode, 1);
    yes = settings_heat_sim_obj(10); no = settings_heat_sim_obj(9);
    fo_check(yes && no && kt_text_is(lv_obj_get_child(yes, 0), tr("Gebruik Aan/Uit", "Use On/Off")) &&
             kt_text_is(lv_obj_get_child(no, 0), tr("Behoud OpenTherm", "Keep OpenTherm")),
             "Regeling: the question for Aan/Uit says Behoud OpenTherm and Gebruik Aan/Uit", v);
    kt_shot(dir, "vraag_aan_uit");
    kt_click(yes);
    fo_check(toon_state.boiler_type == 1, "Regeling: Gebruik Aan/Uit switches back", v);
}

static void ketel_otgw_client_checks(const char * dir, const char * v) {
    extern lv_obj_t * settings_heat_sim_obj(int which);
    /* with an OTGW: always OpenTherm */
    screen_settings_close_modals(); pump(20);
    snprintf(settings.ot_bridge_mode, sizeof settings.ot_bridge_mode, "wireless");
    toon_state.boiler_type = 0;
    open_ketel_modal_tab(1); pump(40);
    fo_layout("ketel, Regeling, OTGW");
    lv_obj_t * mode = settings_heat_sim_obj(0);
    lv_obj_t * off = lv_obj_get_child(mode, 1);
    fo_check(off && !lv_obj_has_flag(off, LV_OBJ_FLAG_CLICKABLE) && lv_obj_get_style_opa(off, LV_PART_MAIN) < LV_OPA_COVER,
             "Regeling, OTGW: the Aan/Uit button is dim and takes no tap", v);
    fo_check(kt_text_has(settings_heat_sim_obj(1), "OTGW"), "Regeling, OTGW: the line explains that it is always OpenTherm", v);
    fo_check(!lv_obj_has_flag(settings_heat_sim_obj(7), LV_OBJ_FLAG_HIDDEN) && kt_text_has(settings_heat_sim_obj(7), "OTGW"),
             "Regeling, OTGW: the amber note says the maximum is not passed on separately", v);
    kt_tap_mode(mode, 1);
    fo_check(settings_heat_sim_obj(8) == NULL && toon_state.boiler_type == 0, "Regeling, OTGW: a tap on Aan/Uit does nothing", v);
    kt_tap_mode(settings_heat_sim_obj(2), 1);
    fo_check(!lv_obj_has_flag(settings_heat_sim_obj(7), LV_OBJ_FLAG_HIDDEN), "Regeling, OTGW: the amber note stays under Aangepast", v);
    fo_layout("ketel, Regeling, OTGW, Aangepast");
    kt_shot(dir, "regeling_otgw");
    kt_tap_mode(settings_heat_sim_obj(2), 0);
    snprintf(settings.ot_bridge_mode, sizeof settings.ot_bridge_mode, "off");

    /* a client of a stock master: the values are shown, not changed */
    screen_settings_close_modals(); pump(20);
    settings.client_mode = 1;
    toon_state.ch_inst_valid = 0; toon_state.temp_offset_valid = 0;   /* a master that sends no heating values: read only */
    open_ketel_modal_tab(1); pump(30);
    fo_check(kt_text_is(settings_heat_sim_obj(5), tr("Beheerd door Master", "Managed by Master")) && ui_form_is_off(settings_heat_sim_obj(2)),
             "Regeling, client: the installation is read only, the text says who manages it", v);
    settings.client_mode = 0;
    toon_state.temp_offset_valid = 1;
}

static void ketel_comfort_checks(const char * dir, const char * v) {
    extern lv_obj_t * settings_heat_sim_obj(int which);
    screen_settings_close_modals(); pump(20);
    toon_state.indoor_temp = 20.5f; toon_state.temp_offset = 0.0f; toon_state.temp_offset_valid = 1; toon_state.preheating_enabled = 0;
    open_ketel_modal_tab(2); pump(40);
    fo_layout("ketel, Comfort");
    lv_obj_t * pre = settings_heat_sim_obj(20), * cs = settings_heat_sim_obj(21), * cst = settings_heat_sim_obj(22);
    lv_obj_t * meet = settings_heat_sim_obj(23), * show = settings_heat_sim_obj(24);
    kt_shot(dir, "comfort_uit");
    {   /* the step of - and +: three choices, 0.5 at first */
        static const char * const N[3] = { "0,1\xc2\xb0", "0,5\xc2\xb0", "1\xc2\xb0" }, * const E[3] = { "0.1\xc2\xb0", "0.5\xc2\xb0", "1\xc2\xb0" };
        static const int T[3] = { 1, 5, 10 };
        fo_check(settings.setpoint_step == 5, "Comfort: - and + go by half a degree at first", v);
        for (int k = 0; k < 4; k++) {
            int i = k == 3 ? 1 : k == 0 ? 2 : k == 1 ? 0 : 1;
            lv_obj_t * l = ect_find_label(lv_layer_top(), settings.language == LANG_EN ? E[i] : N[i]);
            if (!l) l = ect_find_label(lv_scr_act(), settings.language == LANG_EN ? E[i] : N[i]);
            fo_check(l != NULL, "Comfort: the choice of the step is there", v);
            if (!l) break;
            lv_obj_scroll_to_view_recursive(l, LV_ANIM_OFF); pump(5);
            lv_area_t a; lv_obj_get_coords(l, &a); sim_tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2); pump(5);
            fo_check(settings.setpoint_step == T[i], "Comfort: a tap on a step chooses it", v);
        }
        lv_obj_scroll_to_view_recursive(pre, LV_ANIM_OFF); pump(5);
    }
    fo_check(!lv_obj_has_state(pre, LV_STATE_CHECKED) && !lv_obj_has_state(cs, LV_STATE_CHECKED), "Comfort: pre-heating and the correction are off", v);
    fo_check(ui_form_is_off(cst), "Comfort: the correction stays in view, dimmed, while it is off", v);
    fo_check(kt_text_is(meet, "20.5\xc2\xb0") && kt_text_is(show, "20.5\xc2\xb0"), "Comfort: off, what the Toon measures is what the screen shows", v);
    lv_obj_add_state(pre, LV_STATE_CHECKED); lv_event_send(pre, LV_EVENT_VALUE_CHANGED, NULL); pump(5);
    fo_check(toon_state.preheating_enabled == 1, "Comfort: the pre-heating switch turns pre-heating on", v);
    lv_obj_clear_state(pre, LV_STATE_CHECKED); lv_event_send(pre, LV_EVENT_VALUE_CHANGED, NULL); pump(5);
    fo_check(toon_state.preheating_enabled == 0, "Comfort: and off again", v);

    lv_obj_add_state(cs, LV_STATE_CHECKED); lv_event_send(cs, LV_EVENT_VALUE_CHANGED, NULL); pump(5);
    fo_check(!ui_form_is_off(cst) && ui_form_stepper_get(cst) == 0, "Comfort: the switch on: the buttons work, the value is still 0.0", v);
    for (int i = 0; i < 3; i++) ui_form_stepper_step(cst, 1);
    pump(2);
    fo_check(kt_text_is(kt_stepper_value_label(cst), "+0.3\xc2\xb0"), "Comfort: three taps on + give +0.3 (a tap is 0.1)", v);
    fo_check(kt_text_is(meet, "20.5\xc2\xb0") && kt_text_is(show, "20.8\xc2\xb0"),
             "Comfort: the Toon measures 20.5, the screen will show 20.8 (the correction is added)", v);
    fo_check(toon_state.temp_offset == 0.0f, "Comfort: a tap is not sent yet", v);
    pump(100);
    fo_check(toon_state.temp_offset > 0.29f && toon_state.temp_offset < 0.31f, "Comfort: 1 s after the last tap +0.3 is sent", v);
    for (int i = 0; i < 50; i++) pump(40);                       /* past the hold (30 s): what the Toon measures stays 20.5 */
    fo_check(kt_text_is(meet, "20.5\xc2\xb0") && kt_text_is(show, "20.8\xc2\xb0"), "Comfort: after the send the measured value is still 20.5", v);
    fo_layout("ketel, Comfort, correction on");
    kt_shot(dir, "comfort_aan");
    for (int i = 0; i < 5; i++) ui_form_stepper_step(cst, -1);
    pump(2);
    fo_check(kt_text_is(kt_stepper_value_label(cst), "-0.2\xc2\xb0") && kt_text_is(show, "20.3\xc2\xb0"), "Comfort: below zero: -0.2, the screen shows 20.3", v);
    pump(100);
    fo_check(toon_state.temp_offset < -0.19f && toon_state.temp_offset > -0.21f, "Comfort: the negative value is sent", v);
    lv_obj_clear_state(cs, LV_STATE_CHECKED); lv_event_send(cs, LV_EVENT_VALUE_CHANGED, NULL); pump(5);
    fo_check(toon_state.temp_offset == 0.0f && ui_form_is_off(cst), "Comfort: the switch off sets the correction back to 0.0 and dims the buttons", v);
    lv_obj_add_state(cs, LV_STATE_CHECKED); lv_event_send(cs, LV_EVENT_VALUE_CHANGED, NULL); pump(5);
    fo_check(ui_form_stepper_get(cst) == -2, "Comfort: the switch on again brings the last value back (-0.2)", v);
    lv_obj_clear_state(cs, LV_STATE_CHECKED); lv_event_send(cs, LV_EVENT_VALUE_CHANGED, NULL); pump(5);

    /* ReToon still reports the old correction for some seconds after a change: the window keeps what the user chose */
    screen_settings_close_modals(); pump(20);
    toon_state.temp_offset = 1.0f; toon_state.indoor_temp = 21.5f;
    open_ketel_modal_tab(2); pump(40);
    cs = settings_heat_sim_obj(21); cst = settings_heat_sim_obj(22);
    lv_obj_clear_state(cs, LV_STATE_CHECKED); lv_event_send(cs, LV_EVENT_VALUE_CHANGED, NULL); pump(5);
    toon_state.temp_offset = 1.0f; pump(100);
    fo_check(!lv_obj_has_state(cs, LV_STATE_CHECKED), "Comfort: switched off, a late report of the old correction does not switch it on again", v);
    lv_obj_add_state(cs, LV_STATE_CHECKED); lv_event_send(cs, LV_EVENT_VALUE_CHANGED, NULL); pump(5);
    toon_state.temp_offset = 0.0f; pump(100);                    /* on again (+1.0), the report is still 0.0 */
    fo_check(ui_form_stepper_get(cst) == 10, "Comfort: on again: a late report of 0.0 does not change the +1.0", v);
    lv_obj_clear_state(cs, LV_STATE_CHECKED); lv_event_send(cs, LV_EVENT_VALUE_CHANGED, NULL); pump(5);
    toon_state.temp_offset = 1.0f;                               /* now a report that stays: the off never arrived */
    for (int i = 0; i < 50; i++) pump(40);
    fo_check(lv_obj_has_state(cs, LV_STATE_CHECKED) && ui_form_stepper_get(cst) == 10, "Comfort: after 30 s the window shows what the Toon says", v);
    /* closed within the second after a tap: sent, not lost */
    for (int i = 0; i < 5; i++) ui_form_stepper_step(cst, 1);
    pump(5);
    screen_settings_close_modals(); pump(20);
    fo_check(toon_state.temp_offset > 1.49f && toon_state.temp_offset < 1.51f, "Comfort: closed right after five taps on +: +1.5 is sent", v);

    /* a correction that is already set shows with the switch on */
    screen_settings_close_modals(); pump(20);
    toon_state.temp_offset = 1.0f; toon_state.indoor_temp = 21.5f;
    open_ketel_modal_tab(2); pump(40);
    fo_check(lv_obj_has_state(settings_heat_sim_obj(21), LV_STATE_CHECKED) && ui_form_stepper_get(settings_heat_sim_obj(22)) == 10 &&
             kt_text_is(settings_heat_sim_obj(23), "20.5\xc2\xb0") && kt_text_is(settings_heat_sim_obj(24), "21.5\xc2\xb0"),
             "Comfort: a correction of +1.0 on a screen value of 21.5: the Toon measures 20.5", v);
    toon_state.temp_offset = 0.0f; toon_state.indoor_temp = 20.5f;
}

/* Stroom en gas with two Toon meter adapters: one button to the page with a card for each, no bin or Ingangen that would
 * pick one by itself. One adapter: the list "Meter toevoegen" offers another one. */
static lv_obj_t * kt_find(lv_obj_t * o, const char * t) {       /* the first visible label that starts with t */
    if (!o || lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return NULL;
    if (lv_obj_check_type(o, &lv_label_class) && !strncmp(lv_label_get_text(o), t, strlen(t))) return o;
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); i++) {
        lv_obj_t * r = kt_find(lv_obj_get_child(o, i), t);
        if (r) return r;
    }
    return NULL;
}
static void adapters2_checks(void) {
    extern void settings_meters_sim_adapter(void);
    extern void settings_meters_sim_adapter2(int up);
    extern int  screen_meteradapters_sim_flow(void);
    extern void screen_meteradapters_sim_back(void);
    const char * v = "meters, two adapters";
    settings_meters_sim_adapter();
    fo_open(open_meters_modal); pump(10);
    fo_check(kt_find(cur_modal, LV_SYMBOL_TRASH) && kt_find(cur_modal, tr("Ingangen...", "Inputs...")) && !kt_find(cur_modal, "Adapters ("),
             "one adapter: a bin and Ingangen on the card", v);
    extern void settings_meters_sim_dialog(const char * what);
    settings_meters_sim_dialog("add"); pump(10);
    fo_check(kt_find(cur_modal, tr("Nog een Toon-meteradapter", "Another Toon meter adapter")) != NULL, "one adapter: Meter toevoegen offers another one", v);
    fo_layout("meters, add another adapter"); fo_cut_check("meters, add another adapter");
    screen_settings_close_modals(); pump(20);
    fo_open(open_meters_modal); pump(10);
    settings_meters_sim_adapter2(0);
    for (int i = 0; i < 3; i++) pump(40);                        /* the card follows within a second */
    fo_check(kt_find(cur_modal, "Adapters (2)") != NULL && !kt_find(cur_modal, tr("Ingangen...", "Inputs...")), "two adapters: one button to their page, no Ingangen", v);
    fo_check(kt_find(cur_modal, tr("2 adapters, 1 zonder verbinding", "2 adapters, 1 not connected")) != NULL, "two adapters: the card says one of them does not answer", v);
    fo_layout(v); fo_cut_check(v);
    settings_meters_sim_adapter2(1);
    for (int i = 0; i < 3; i++) pump(40);
    fo_check(kt_find(cur_modal, tr("2 adapters, verbonden", "2 adapters, connected")) != NULL, "two adapters: the card follows when it answers again", v);
    lv_obj_t * win = cur_modal, * before = lv_scr_act();
    lv_obj_t * bl = kt_find(cur_modal, "Adapters (2)");
    if (bl) lv_event_send(lv_obj_get_parent(bl), LV_EVENT_CLICKED, NULL);
    pump(40);
    fo_check(lv_scr_act() != before && lv_obj_has_flag(win, LV_OBJ_FLAG_HIDDEN) && screen_meteradapters_sim_flow() == 0 &&
             kt_find(lv_scr_act(), "Meetmodule 1") && kt_find(lv_scr_act(), "Meetmodule 2"), "the button opens the page with a card for each", v);
    /* a flow of one of them ends on the page, not in the window */
    lv_obj_t * n2 = kt_find(lv_scr_act(), "Meetmodule 2");
    if (n2) lv_event_send(lv_obj_get_child(lv_obj_get_parent(n2), 1), LV_EVENT_CLICKED, NULL);   /* its Verwijderen */
    pump(10);
    fo_check(screen_meteradapters_sim_flow() != 0 && kt_find(lv_scr_act(), tr("Meetmodule 2 verwijderen", "Remove Meetmodule 2")),
             "Verwijderen on the second card names the second adapter", v);
    screen_meteradapters_sim_back(); pump(20);
    fo_check(lv_scr_act() != before && lv_obj_has_flag(win, LV_OBJ_FLAG_HIDDEN), "Terug stays on the page with the adapters", v);
    lv_obj_t * x = kt_find(lv_scr_act(), LV_SYMBOL_CLOSE);
    if (x) lv_event_send(lv_obj_get_parent(x), LV_EVENT_CLICKED, NULL);
    pump(40);
    fo_check(lv_scr_act() == before && lv_obj_is_valid(win) && !lv_obj_has_flag(win, LV_OBJ_FLAG_HIDDEN), "the X of the page comes back to Stroom en gas", v);
    screen_settings_close_modals(); pump(20);
    settings_meters_sim_adapter();
}

/* Home Assistant (or a P1) as the only meter, while the values still come from an adapter that is gone (user report). */
static void only_meter_checks(void) {
    extern int  settings_meters_adopt(void);
    extern void settings_meters_adapter_removed(void);
    extern void settings_meters_sim_adapter(void), settings_meters_sim_data(int on);
    const char * v = "meters, the only meter";
    settings_t keep = settings; meter_state_t mk = meter_state;
    enum { AD, HW, ESP, HA };
    ma_info_t none; memset(&none, 0, sizeof none);
    settings.client_mode = 0;
    settings.enable_p1_elec = 0; settings.p1_elec_host[0] = settings.p1esp_host[0] = 0;
    settings.enable_ha = 1;
    snprintf(settings.ha_power_entity, sizeof settings.ha_power_entity, "sensor.power");
    snprintf(settings.ha_gas_entity, sizeof settings.ha_gas_entity, "sensor.gas");
    settings.ha_elec_t1_entity[0] = settings.ha_elec_t2_entity[0] = 0;
    /* the adapter is there: nothing moves by itself */
    settings.energy_source = AD; settings.src_power = settings.src_elec = 1 + AD; settings.src_gas = 1 + HA;
    settings_meters_sim_adapter();
    setenv("SIM_UP_S", "61", 1);
    fo_check(!settings_meters_adopt() && settings.src_power == 1 + AD, "the adapter is there: a new meter takes nothing over", v);
    /* it is gone: the only meter has a button */
    ma_own_set_info(&none);
    meter_state.connected = 0; meter_state.last_flow_s = 0;
    fo_open(open_meters_modal); pump(10);
    lv_obj_t * b = kt_find(cur_modal, tr("Gebruiken", "Use"));
    fo_check(b != NULL, "partly in use: a button Gebruiken", v);
    fo_layout(v); fo_cut_check(v);
    if (b) lv_event_send(lv_obj_get_parent(b), LV_EVENT_CLICKED, NULL);
    pump(20);
    fo_check(settings.src_power == 1 + HA && settings.src_gas == 1 + HA && settings.src_elec == 1 + AD,
             "Gebruiken: power and gas from Home Assistant, the reading it does not have stays", v);
    fo_check(!kt_find(cur_modal, tr("Gebruiken", "Use")), "all it has is in use: no button any more", v);
    screen_settings_close_modals(); pump(20);
    /* added while there is no adapter: used at once; not in the first minute */
    settings.energy_source = AD; settings.src_power = settings.src_elec = settings.src_gas = 0;
    setenv("SIM_UP_S", "10", 1);
    fo_check(!settings_meters_adopt() && settings.src_power == 0, "just started: the adapter may still come, nothing moves", v);
    setenv("SIM_UP_S", "61", 1);
    fo_check(settings_meters_adopt() && settings.src_power == 1 + HA && settings.src_gas == 1 + HA, "a meter added without an adapter is used at once", v);
    /* the adapter removed on its own page: its values go to the meter that is left */
    settings.energy_source = AD; settings.src_power = settings.src_elec = 1 + AD; settings.src_gas = 1 + HA;
    settings_meters_sim_adapter();
    meter_state.connected = 1; meter_state.last_flow_s = (long)time(NULL); meter_state.power_w = 1105;
    settings_meters_adapter_removed();
    fo_check(settings.src_power == 1 + HA && settings.src_gas == 1 + HA && !meter_state.connected,
             "the adapter removed: the power goes to Home Assistant, no old value stays", v);
    unsetenv("SIM_UP_S");
    settings_meters_sim_adapter();
    settings = keep; meter_state = mk;
}

static void ketel_checks(const char * dir) {
    const char * v = "ketel";
    int keep_ot = toon_state.boiler_type;
    snprintf(settings.ot_bridge_mode, sizeof settings.ot_bridge_mode, "off");
    settings.client_mode = 0;
    ketel_verbinding_checks(dir, v);
    ketel_regeling_checks(dir, v);
    ketel_otgw_client_checks(dir, v);
    ketel_comfort_checks(dir, v);

    toon_state.boiler_type = keep_ot;
}

/* The window Telegram stays open while the token goes in on the phone (web page /telegram, the QR code): it follows. */
static void telegram_checks(const char * dir) {
    extern lv_obj_t * settings_telegram_sim_switch(int i);
    extern void settings_telegram_sim_tab(int i), open_telegram_modal(lv_event_t * e);
    extern void telegram_set_token(const char * t), telegram_set_enabled(int on);
    const char * v = "telegram";
    char keep[sizeof settings.telegram_token];
    int keep_on = settings.telegram_enabled, keep_al = settings.telegram_alerts;
    snprintf(keep, sizeof keep, "%s", settings.telegram_token);
    settings.telegram_token[0] = 0; settings.telegram_enabled = 0; settings.telegram_alerts = 7;
    fo_open(open_telegram_modal); pump(20);
    fo_check(kt_find(cur_modal, tr("Nog geen token ingesteld", "No token set yet")) != NULL, "no token yet", v);
    settings.telegram_alerts = 5;                                       /* as handle_telegram_post() */
    telegram_set_token("123456789:AAHnotarealtokenk3Qz");
    telegram_set_enabled(1);
    for (int i = 0; i < 4; i++) pump(40);
    fo_check(kt_find(cur_modal, tr("Token ingesteld: 123456789:****k3Qz", "Token set: 123456789:****k3Qz")) != NULL, "the token of the phone is shown", v);
    fo_check(lv_obj_has_state(settings_telegram_sim_switch(-1), LV_STATE_CHECKED), "the switch follows", v);
    fo_check(lv_obj_has_state(settings_telegram_sim_switch(0), LV_STATE_CHECKED) && !lv_obj_has_state(settings_telegram_sim_switch(1), LV_STATE_CHECKED),
             "the alert switches follow", v);
    for (int k = 0; k < 3; k++) {
        settings_telegram_sim_tab(k); pump(10); fo_layout(v);
        if (dir) { char p[300]; snprintf(p, sizeof p, "%s/formstest_telegram%d.ppm", dir, k + 1); dump_ppm(p); }
    }
    screen_settings_close_modals(); pump(10);
    snprintf(settings.telegram_token, sizeof settings.telegram_token, "%s", keep);
    settings.telegram_enabled = keep_on; settings.telegram_alerts = keep_al;
}

/* A stand-in hcb_netcon config for the wifi share tests: in the run's own data folder, so the NL and EN formstest that CI
 * runs side by side (scripts/ci_par.sh) do not write the same file. Before, both used /tmp/ft_wifiqr_netcon*.xml and one
 * run could read the other's file ("guest chosen but not set up: the QR code of the own network is shown" then failed). */
static const char * fo_netcon_path(const char * name) {
    static char p[2][320];
    static int k;
    const char * d = getenv("TOONUI_DATA_DIR");
    k ^= 1;
    snprintf(p[k], sizeof p[k], "%s/%s", d && d[0] ? d : "/tmp", name);
    return p[k];
}
/* CO2 / TVOC in Binnenklimaat and on the dim screen: only what is measured (#149) */
static void fo_air_text(void) {
    int c = toon_state.eco2, v = toon_state.tvoc;
    char t[48];
    toon_state.eco2 = 650; toon_state.tvoc = 120; cl_air_text(t, sizeof t, "CO2 %d", "  ", "TVOC %d");
    fo_check(!strcmp(t, "CO2 650  TVOC 120"), "both values", "climate");
    toon_state.tvoc = 0; cl_air_text(t, sizeof t, "CO2 %d ppm", "  ", "TVOC %d ppb");
    fo_check(!strcmp(t, "CO2 650 ppm"), "only CO2", "climate");
    toon_state.eco2 = 0; toon_state.tvoc = 120; cl_air_text(t, sizeof t, "CO2 %d", "  ", "TVOC %d");
    fo_check(!strcmp(t, "TVOC 120"), "only TVOC", "climate");
    toon_state.tvoc = 0; cl_air_text(t, sizeof t, "CO2 %d", "  ", "TVOC %d");
    fo_check(!t[0], "no sensor: nothing", "climate");
    toon_state.eco2 = 650; toon_state.tvoc = 120; cl_air_text(t, 12, "CO2 %d", "  ", "TVOC %d");
    fo_check(strlen(t) == 11, "a short buffer is not overrun", "climate");
    toon_state.eco2 = c; toon_state.tvoc = v;
}

static int sim_formstest(const char * dir) {
    fo_air_text();
    ui_init();
    pump(60);
    ui_push(screen_settings_create());
    pump(60);
    char m[200];

    /* ---- Web access ---- */
    settings.pwa_login_enabled = 1;
    snprintf(settings.pwa_login_user, sizeof settings.pwa_login_user, "%s", "admin");
    snprintf(settings.pwa_login_pass, sizeof settings.pwa_login_pass, "%s", "geheim");
    fo_open(open_web_modal);
    g_fo_scroll_ok = 1; fo_layout("web, password set"); g_fo_scroll_ok = 0;   /* the Toon API block is below the fold */
    if (dir) { char p[300]; snprintf(p, sizeof p, "%s/formstest_web.ppm", dir); dump_ppm(p); }
    fo_check(!lv_obj_has_state(settings_access_sim_obj(1), LV_STATE_CHECKED), "password set: 'choose at next visit' is off", "web");
    fo_check(!fo_off(settings_access_sim_obj(3)), "password set: the password field is usable", "web");
    fo_check(!fo_off(settings_access_sim_obj(4)), "password set: Wachtwoord resetten is usable", "web");
    fo_check(!strcmp(fo_text(settings_access_sim_obj(3)), "geheim"), "the stored password is in the field", "web");
    fo_check(lv_label_get_text(settings_access_sim_obj(6))[0] == 0, "no note while the password is chosen now", "web");
    {   /* the Toon API switch (#138) is there and stores settings.stock_api */
        lv_area_t sa;
        lv_obj_get_coords(settings_access_sim_obj(5), &sa);
        snprintf(m, sizeof m, "Opslaan is in view without scrolling (bottom %d of %d)", (int)sa.y2, DISP_VER);
        fo_check(sa.y2 <= DISP_VER, m, "web");
        int was = settings.stock_api;
        fo_check(settings_access_sim_obj(8) != NULL, "the Toon API switch is there", "web");
        settings_access_sim_click(8);
        pump(5);
        fo_check(settings.stock_api == !was, "a tap on the Toon API switch stores stock_api", "web");
        settings_access_sim_click(8);
        pump(5);
        fo_check(settings.stock_api == was, "a second tap sets it back", "web");
    }
    {   /* the QR code is there, big enough: 3 px per module at least */
        lv_obj_t * body = lv_obj_get_child(cur_modal, 0);
        int qr_w = 0;
        lv_obj_update_layout(body);
        lv_obj_t * stack[64]; int sp = 0; stack[sp++] = body;
        while (sp > 0) {
            lv_obj_t * o = stack[--sp];
            if (lv_obj_has_class(o, &lv_canvas_class)) { qr_w = lv_obj_get_width(o); break; }
            for (uint32_t i = 0; i < lv_obj_get_child_cnt(o) && sp < 60; i++) stack[sp++] = lv_obj_get_child(o, i);
        }
        int mods = 25;                             /* version 2: up to 26 characters; a longer address gives 29 */
        char ip[40]; ft_lan_ip(ip, sizeof ip);
        if (strlen(ip) + 13 > 26) mods = 29;       /* "http://" + ip + ":10081" */
        snprintf(m, sizeof m, "the QR code is drawn at 3 px or more per module (canvas %d px, %d modules)", qr_w, mods);
        fo_check(qr_w >= 3 * mods && qr_w % mods == 0, m, "web");
    }
    settings_access_sim_click(1);                  /* tap "choose at next visit": on */
    pump(10);
    fo_check(lv_obj_has_state(settings_access_sim_obj(1), LV_STATE_CHECKED), "tap: 'choose at next visit' is on", "web");
    fo_check(fo_off(settings_access_sim_obj(3)), "on: the password field is dimmed and disabled", "web");
    fo_check(fo_text(settings_access_sim_obj(3))[0] == 0, "on: the password field is empty", "web");
    fo_check(fo_off(settings_access_sim_obj(4)), "on: Wachtwoord resetten is dimmed and disabled", "web");
    fo_check(lv_label_get_text(settings_access_sim_obj(6))[0] != 0, "on: the note says the password is chosen at the next visit", "web");
    g_fo_scroll_ok = 1; fo_layout("web, choose later"); g_fo_scroll_ok = 0;   /* the Toon API block is below the fold */
    settings_access_sim_click(5);                  /* Opslaan */
    pump(10);
    fo_check(settings.pwa_login_pass[0] == 0, "Opslaan with 'choose at next visit': the stored password is empty", "web");
    fo_check(!strcmp(settings.pwa_login_user, "admin"), "Opslaan keeps the user", "web");
    settings_access_sim_click(1);                  /* off again, type a password */
    pump(10);
    fo_check(!fo_off(settings_access_sim_obj(3)), "off again: the password field is usable", "web");
    fo_check(!fo_off(settings_access_sim_obj(4)), "off again: Wachtwoord resetten is usable", "web");
    lv_textarea_set_text(settings_access_sim_obj(3), "nieuw1");
    settings_access_sim_click(5);
    pump(10);
    fo_check(!strcmp(settings.pwa_login_pass, "nieuw1"), "Opslaan with a typed password: it is stored", "web");
    settings_access_sim_click(4);                  /* Wachtwoord resetten */
    pump(10);
    fo_check(settings.pwa_login_pass[0] == 0, "Wachtwoord resetten: the stored password is empty at once", "web");
    fo_check(lv_obj_has_state(settings_access_sim_obj(1), LV_STATE_CHECKED), "Wachtwoord resetten: 'choose at next visit' goes on", "web");
    fo_check(fo_off(settings_access_sim_obj(4)), "Wachtwoord resetten: the button is dimmed afterwards", "web");
    fo_check(fo_text(settings_access_sim_obj(3))[0] == 0, "Wachtwoord resetten: the field is empty", "web");
    settings_access_sim_click(0);                  /* login off */
    pump(10);
    fo_check(!settings.pwa_login_enabled, "login switch off: stored", "web");
    fo_check(fo_off(settings_access_sim_obj(2)) && fo_off(settings_access_sim_obj(3)) && fo_off(settings_access_sim_obj(4)),
             "login off: user, password and reset are dimmed and disabled", "web");
    fo_check(lv_label_get_text(settings_access_sim_obj(6))[0] != 0, "login off: the note says the page opens without a password", "web");
    g_fo_scroll_ok = 1; fo_layout("web, login off"); g_fo_scroll_ok = 0;   /* the Toon API block is below the fold */
    settings_access_sim_click(0);                  /* login on again */
    pump(10);
    fo_check(!fo_off(settings_access_sim_obj(2)), "login on again: the user field is usable", "web");
    fo_check(fo_off(settings_access_sim_obj(3)), "login on again: password still dimmed (choose at next visit is on)", "web");
    /* the screen opens in the right state for an empty password */
    fo_open(open_web_modal);
    fo_check(lv_obj_has_state(settings_access_sim_obj(1), LV_STATE_CHECKED), "empty stored password: opens with 'choose at next visit' on", "web");
    fo_check(fo_off(settings_access_sim_obj(4)), "empty stored password: reset is dimmed", "web");

    /* ---- VNC ---- */
    settings.vnc_enabled = 1; settings.vnc_pass_off = 0;
    snprintf(settings.vnc_pass, sizeof settings.vnc_pass, "%s", "secret");
    fo_open(open_vnc_modal);
    fo_layout("vnc, password required");
    fo_check(lv_obj_has_state(settings_vnc_sim_obj(0), LV_STATE_CHECKED), "password set: Vereis wachtwoord is on", "vnc");
    fo_check(!strcmp(fo_text(settings_vnc_sim_obj(1)), "secret"), "the stored password is in the field", "vnc");
    fo_check(!fo_off(settings_vnc_sim_obj(1)), "password required: the field is usable", "vnc");
    char vnc_note_on[120];
    snprintf(vnc_note_on, sizeof vnc_note_on, "%s", lv_label_get_text(settings_vnc_sim_obj(2)));
    settings_vnc_sim_click(0);                     /* Vereis wachtwoord off */
    pump(10);
    fo_check(fo_off(settings_vnc_sim_obj(1)), "switch off: the password field is dimmed and disabled", "vnc");
    fo_check(strcmp(lv_label_get_text(settings_vnc_sim_obj(2)), vnc_note_on) != 0, "switch off: the note warns that anyone can connect", "vnc");
    fo_layout("vnc, password off");
    settings_vnc_sim_click(3);                     /* Opslaan */
    pump(10);
    fo_check(settings.vnc_pass_off == 1, "Opslaan with the switch off: no password is asked", "vnc");
    fo_check(!strcmp(settings.vnc_pass, "secret"), "Opslaan with the switch off: the stored password is kept", "vnc");
    settings_vnc_sim_click(0);                     /* on again, empty field */
    lv_textarea_set_text(settings_vnc_sim_obj(1), "");
    settings_vnc_sim_click(3);
    pump(10);
    fo_check(settings.vnc_pass_off == 1 && !strcmp(settings.vnc_pass, "secret"), "required but empty: nothing is saved", "vnc");
    lv_textarea_set_text(settings_vnc_sim_obj(1), "abc12345xyz");
    fo_check(lv_textarea_get_max_length(settings_vnc_sim_obj(1)) == 8, "the password field takes at most 8 characters (VNC reads 8)", "vnc");
    settings_vnc_sim_click(3);
    pump(10);
    fo_check(settings.vnc_pass_off == 0 && !strcmp(settings.vnc_pass, "abc12345"), "Opslaan with a password: it is stored and asked", "vnc");
    settings.vnc_pass_off = 1;
    fo_open(open_vnc_modal);
    fo_check(!lv_obj_has_state(settings_vnc_sim_obj(0), LV_STATE_CHECKED), "no password asked: the window opens with the switch off", "vnc");
    fo_check(fo_off(settings_vnc_sim_obj(1)), "no password asked: the field opens dimmed", "vnc");

    /* ---- Info: versions, network, space, three tiles; Logs full screen; Ontwikkelaar ---- */
    {
        char lf[160], ls[160], lm[160];
        const char *tmp = getenv("TMPDIR");
        if (!tmp || !*tmp) tmp = "/tmp";
        long pid = (long)getpid();
        snprintf(lf, sizeof lf, "%s/ft_info_freetoon.%ld.log", tmp, pid);
        snprintf(ls, sizeof ls, "%s/ft_info_start.%ld.log", tmp, pid);
        snprintf(lm, sizeof lm, "%s/ft_info_system.%ld.log", tmp, pid);
        FILE * lg = fopen(lf, "w");
        if (lg) { fputs("2026-12-30 11:02:14 [weather] fetched\n2026-12-30 11:04:01 [mqtt] connected\n2026-12-30 11:22:01 [mqtt] connection lost, retry\n"
                        "2026-12-30 11:25:00 [calendar] 3 events\n2026-12-30 11:26:00 [net] fetch FAILED (rc=-1)\n2026-12-30 11:27:00 [client_link] slave mode \xE2\x86\x92 master \xE2\x80\x94 caf\xC3\xA9 \xF0\x9F\x98\x80 \xE2\n", lg); fclose(lg); }   /* font-ok */
        lg = fopen(ls, "w"); if (lg) { fputs("start 1\nstart 2\n2026-12-30 11:00:00 intentional UI restart (marker) \xE2\x80\x94 crash counter reset\n"   /* font-ok */
                        "2026-12-30 11:01:00     <errorFound>255</errorFound>\n2026-12-30 11:01:00     <otCommError>0</otCommError>\n"
                        "2026-12-30 11:02:00     <otCommError>3</otCommError>\n2026-12-30 11:03:00 toonui crash-looped (3 fast exits)\n", lg); fclose(lg); }
        remove(lm);                                   /* the system log is missing: the tab says so */
        setenv("TOONUI_LOG_FREETOON", lf, 1); setenv("TOONUI_LOG_START", ls, 1); setenv("TOONUI_LOG_SYSTEM", lm, 1);
        update_modal_test_hooks(1, 0, 1);
        update_state_lock(); g_update_state.available = 0; g_update_state.latest_version[0] = 0; update_state_unlock();
        app_updates_set_mock(NULL, 0);
        fo_open(open_info_modal);
        fo_layout("info, nothing to update");
        {   /* opening Info asks GitHub, but not again within ten minutes (one minute after a check that failed) */
            int keep_on = settings.update_check_enabled, keep_ok = g_update_state.last_check_ok;
            long keep_ep = g_update_state.last_check_epoch, now = (long)time(NULL);
            settings.update_check_enabled = 1;
            static const struct { int age, ok, asks; const char * what; } CK[] = {
                { -1, 1, 1, "info: never checked: it asks" }, { 60, 1, 0, "info: checked a minute ago: it does not ask again" },
                { 700, 1, 1, "info: checked over ten minutes ago: it asks" }, { 20, 0, 0, "info: refused just now: it waits" },
                { 90, 0, 1, "info: refused over a minute ago: it asks" } };
            for (int i = 0; i < 5; i++) {
                update_state_lock();
                g_update_state.last_check_epoch = CK[i].age < 0 ? 0 : now - CK[i].age; g_update_state.last_check_ok = CK[i].ok;
                update_state_unlock();
                int before = update_modal_test_checks();
                update_modal_check_now();
                fo_check(update_modal_test_checks() == before + CK[i].asks, CK[i].what, "info");
            }
            update_state_lock(); g_update_state.last_check_epoch = keep_ep; g_update_state.last_check_ok = keep_ok; update_state_unlock();
            settings.update_check_enabled = keep_on;
        }
        fo_check(strstr(lv_label_get_text(settings_info_sim_obj(0)), BUILD_VERSION) != NULL, "info: the FreeToon line shows the running version", "info");
        fo_check(strstr(lv_label_get_text(settings_info_sim_obj(0)), "#") == NULL, "info: nothing to update: no amber text in the version line", "info");
        fo_check(strlen(lv_label_get_text(settings_info_sim_obj(3))) > 8, "info: Aan sinds shows a date and a duration", "info");
        fo_check(strstr(lv_label_get_text(settings_info_sim_obj(9)), "GB") || strstr(lv_label_get_text(settings_info_sim_obj(9)), "MB"), "info: the free space is shown", "info");
        fo_check(strstr(lv_label_get_text(settings_info_sim_obj(10)), "%") != NULL, "info: the total and the percentage are shown", "info");
        fo_check(strstr(lv_label_get_text(settings_info_sim_obj(11)), "updates") != NULL || strstr(lv_label_get_text(settings_info_sim_obj(11)), "Version") != NULL,
                 "info: no update: the tile says 'Versie en updates'", "info");
        fo_check(lv_obj_has_flag(settings_info_sim_obj(12), LV_OBJ_FLAG_HIDDEN), "info: no update: no number on the Updates tile", "info");
        /* a release waits: it stands in the FreeToon line, in amber, and on the tile with a number */
        update_state_lock(); g_update_state.available = 1; snprintf(g_update_state.latest_version, sizeof g_update_state.latest_version, "9.9.9"); update_state_unlock();
        pump(70);
        fo_check(strstr(lv_label_get_text(settings_info_sim_obj(0)), "9.9.9") != NULL, "info: a new release stands in the FreeToon line", "info");
        fo_check(strstr(lv_label_get_text(settings_info_sim_obj(0)), BUILD_VERSION) != NULL, "info: the running version stays in the line", "info");
        fo_check(strstr(lv_label_get_text(settings_info_sim_obj(11)), "9.9.9") != NULL, "info: the Updates tile names the new release", "info");
        fo_check(!lv_obj_has_flag(settings_info_sim_obj(12), LV_OBJ_FLAG_HIDDEN), "info: the Updates tile has a number", "info");
        fo_layout("info, update waits");
        update_state_lock(); g_update_state.available = 0; g_update_state.latest_version[0] = 0; update_state_unlock();
        /* the Updates tile opens the Update screen */
        settings_info_sim_click(100);
        pump(20);
        { update_modal_probe_t pr; fo_check(update_modal_probe(&pr) && pr.open, "info: the Updates tile opens the Update screen", "info"); }
        update_modal_close(); pump(20);

        /* Logs */
        fo_open(open_info_modal);
        settings_info_sim_click(101);
        pump(30);
        fo_layout("logs");
        fo_check(strstr(lv_label_get_text(settings_info_sim_obj(20)), "mqtt") != NULL, "logs: the FreeToon tab shows the log", "logs");
        fo_check(strstr(lv_label_get_text(settings_info_sim_obj(22)), "[") == NULL && lv_label_get_text(settings_info_sim_obj(22))[0] == '(', "logs: a missing log says so", "logs");
        fo_check(strstr(lv_label_get_text(settings_info_sim_obj(20)), "slave mode -> master - caf\xC3\xA9 ? ?\n") != NULL, "logs: characters the font does not have are shown as plain ones", "logs");
        settings_info_sim_click(111);                 /* Alleen fouten */
        pump(10);
        fo_check(strstr(lv_label_get_text(settings_info_sim_obj(20)), "FAILED") != NULL && strstr(lv_label_get_text(settings_info_sim_obj(20)), "lost") != NULL, "logs: errors only keeps the problem lines", "logs");
        fo_check(strstr(lv_label_get_text(settings_info_sim_obj(20)), "weather") == NULL, "logs: errors only drops the other lines", "logs");
        {   const char * st = lv_label_get_text(settings_info_sim_obj(21));      /* normal lines with "crash" or "error" in them */
            fo_check(!strstr(st, "counter reset") && !strstr(st, ">0<") && !strstr(st, ">255<"), "logs: errors only leaves out a restart on purpose and 'no error'", "logs");
            fo_check(strstr(st, ">3<") && strstr(st, "crash-looped"), "logs: errors only keeps a real crash and a real error number", "logs"); }
        settings_info_sim_click(111);                 /* all lines again */
        pump(10);
        fo_check(strstr(lv_label_get_text(settings_info_sim_obj(20)), "weather") != NULL, "logs: all lines again", "logs");
        settings_info_sim_click(113);                 /* Wissen... asks first */
        pump(20);
        { FILE * c = fopen(lf, "r"); char b[8] = ""; if (c) { if (!fgets(b, sizeof b, c)) b[0] = 0; fclose(c); } fo_check(b[0] != 0, "logs: Wissen... asks first: the log is still there", "logs"); }
        fo_layout("logs, clear asks");
        settings_info_sim_click(120);                 /* yes */
        pump(10);
        { FILE * c = fopen(lf, "r"); char b[8] = ""; if (c) { if (!fgets(b, sizeof b, c)) b[0] = 0; fclose(c); } fo_check(b[0] == 0, "logs: yes empties the log file", "logs"); }
        fo_check(lv_label_get_text(settings_info_sim_obj(20))[0] == '(', "logs: the tab says the log is empty", "logs");
        {   /* back in Info: its clock goes on (the window on top took the timer with it) */
            extern void modal_close(lv_event_t * e);
            modal_close(NULL); pump(20);
            char was[32]; snprintf(was, sizeof was, "%s", settings_info_sim_obj(8) ? lv_label_get_text(settings_info_sim_obj(8)) : "");
            usleep(1100 * 1000); pump(90);
            fo_check(was[0] && settings_info_sim_obj(8) && strcmp(was, lv_label_get_text(settings_info_sim_obj(8))) != 0, "info: the clock goes on after Logs closed", "info");
        }
        remove(lf); remove(ls);
        unsetenv("TOONUI_LOG_FREETOON"); unsetenv("TOONUI_LOG_START"); unsetenv("TOONUI_LOG_SYSTEM");

        /* Ontwikkelaar */
        settings.dev_cpu = settings.dev_mem = settings.dev_fps = settings.dev_touch = 0;
        settings.dev_enabled = 0;
        fo_open(open_info_modal);
        settings_info_sim_click(102);
        pump(20);
        fo_layout("developer, off");
        fo_check(!lv_obj_has_state(settings_info_sim_obj(35), LV_STATE_CHECKED), "developer: the switch of the window starts off", "dev");
        fo_check(lv_obj_has_flag(settings_info_sim_obj(36), LV_OBJ_FLAG_HIDDEN) && !lv_obj_has_flag(settings_info_sim_obj(37), LV_OBJ_FLAG_HIDDEN),
                 "developer: off: the options are hidden, a line says what this is", "dev");
        settings_info_sim_toggle(5);                  /* Inschakelen */
        pump(10);
        fo_check(settings.dev_enabled == 1 && !lv_obj_has_flag(settings_info_sim_obj(36), LV_OBJ_FLAG_HIDDEN) &&
                 lv_obj_has_flag(settings_info_sim_obj(37), LV_OBJ_FLAG_HIDDEN), "developer: on: the options show", "dev");
        fo_layout("developer");
        fo_check(!lv_obj_has_state(settings_info_sim_obj(30), LV_STATE_CHECKED), "developer: every option starts off", "dev");
        settings_info_sim_toggle(0); settings_info_sim_toggle(1);
        pump(10);
        fo_check(settings.dev_cpu == 1 && settings.dev_mem == 1 && settings.dev_fps == 0, "developer: the switches set the settings", "dev");
        devoverlay_sim_tick();
        fo_check(devoverlay_sim_strip() && !lv_obj_has_flag(devoverlay_sim_strip(), LV_OBJ_FLAG_HIDDEN), "developer: the strip is on screen", "dev");
        fo_check(devoverlay_sim_strip() && !lv_obj_has_flag(devoverlay_sim_strip(), LV_OBJ_FLAG_CLICKABLE), "developer: a tap goes through the strip", "dev");
        { lv_obj_t * lb = devoverlay_sim_strip() ? lv_obj_get_child(devoverlay_sim_strip(), 0) : NULL;
          const char * text = lb ? lv_label_get_text(lb) : "";
          fo_check(lb && strstr(text, "CPU") && strstr(text, "RAM") && strstr(text, tr("belasting:", "load:")) && !strstr(text, "FPS"), "developer: the strip shows what is on", "dev"); }
        settings_info_sim_toggle(2);                  /* FPS */
        pump(10);
        devoverlay_sim_tick();
        { lv_obj_t * lb = devoverlay_sim_strip() ? lv_obj_get_child(devoverlay_sim_strip(), 0) : NULL;
          const char * text = lb ? lv_label_get_text(lb) : "";
          const char * ram = strstr(text, "RAM:"), * cpu = strstr(text, "CPU:");
          fo_check(lb && ram && cpu && strstr(text, "FPS:") && ram < cpu, "developer: RAM/FPS above CPU when all three are on", "dev"); }
        {   /* a still screen: the strip's own redraw does not count, FPS reads 0 */
            lv_obj_update_layout(lv_scr_act());
            pump(20); devoverlay_sim_tick(); pump(20); devoverlay_sim_tick();
            lv_obj_t * lb = devoverlay_sim_strip() ? lv_obj_get_child(devoverlay_sim_strip(), 0) : NULL;
            fo_check(lb && strstr(lv_label_get_text(lb), "FPS: 0"), "developer: a still screen counts 0 frames", "dev");
            lv_area_t sa, xa;
            lv_obj_get_coords(devoverlay_sim_strip(), &sa);
            lv_obj_t * x = NULL;
            for (uint32_t i = 0; cur_modal && i < lv_obj_get_child_cnt(cur_modal); i++) {
                lv_obj_t * c = lv_obj_get_child(cur_modal, i);
                if (lv_obj_has_flag(c, UI_PAGE_HEADER_FLAG) && lv_obj_get_child_cnt(c)) x = lv_obj_get_child(c, 0);   /* the X is the header's first child */
            }
            if (x) lv_obj_get_coords(x, &xa);
            fo_check(x && !_lv_area_is_on(&sa, &xa), "developer: the strip leaves the X of the window free", "dev");
        }
        {   /* the loop measurement (kill -USR2) with FPS on: the two frame callbacks must not call each other without end */
            lv_disp_drv_t * dr = lv_disp_get_default()->driver;
            loopstat_request(1);
            int done = loopstat_pass_start(dr);
            devoverlay_sim_tick();
            lv_obj_invalidate(lv_scr_act()); lv_refr_now(NULL);
            for (int i = 0; i < 300 && !done; i++) { lv_timer_handler(); loopstat_after_handler(); lv_tick_inc(5); usleep(5000); done = loopstat_pass_start(dr); }
            fo_check(done && !loopstat_active(), "developer: a loop measurement with FPS on ends", "dev");
        }
        settings_info_sim_toggle(2);                  /* FPS off again */
        pump(10);
        settings_info_sim_toggle(3);                  /* touches */
        pump(10);
        fo_check(devoverlay_sim_dot() && !lv_obj_has_flag(devoverlay_sim_dot(), LV_OBJ_FLAG_CLICKABLE), "developer: the touch dot is there and lets taps through", "dev");
        settings_info_sim_toggle(0); settings_info_sim_toggle(1); settings_info_sim_toggle(3);
        pump(10);
        fo_check(devoverlay_sim_strip() && lv_obj_has_flag(devoverlay_sim_strip(), LV_OBJ_FLAG_HIDDEN), "developer: all off: the strip is gone", "dev");
        /* the switch of the window off: every option goes off, and stays off */
        settings_info_sim_toggle(0); settings_info_sim_toggle(3);
        pump(10);
        settings_info_sim_toggle(5);
        pump(10);
        fo_check(!settings.dev_enabled && !settings.dev_cpu && !settings.dev_mem && !settings.dev_fps && !settings.dev_touch,
                 "developer: the window's switch off switches every option off", "dev");
        fo_check(!lv_obj_has_state(settings_info_sim_obj(30), LV_STATE_CHECKED) && !lv_obj_has_state(settings_info_sim_obj(33), LV_STATE_CHECKED),
                 "developer: and their switches show off", "dev");
        fo_check((!devoverlay_sim_strip() || lv_obj_has_flag(devoverlay_sim_strip(), LV_OBJ_FLAG_HIDDEN)) &&
                 (!devoverlay_sim_dot() || lv_obj_has_flag(devoverlay_sim_dot(), LV_OBJ_FLAG_HIDDEN)), "developer: no strip, no dot", "dev");
        settings.dev_cpu = 1; devoverlay_apply();
        fo_check(!devoverlay_sim_strip() || lv_obj_has_flag(devoverlay_sim_strip(), LV_OBJ_FLAG_HIDDEN), "developer: an option left on in toonui.cfg does nothing while the switch is off", "dev");
        settings.dev_cpu = 0; devoverlay_apply();
        settings_save();
    }

    /* ---- Herstarten: two steps, the reboot asks first, Niet herstarten closes ---- */
    {
        extern lv_obj_t * settings_restart_sim_obj(int which);
        extern int platform_is_retoon(void);
        fo_open(open_restart_confirm);
        fo_layout("restart");
        lv_obj_t * rw = cur_modal;
        fo_check(rw && settings_restart_sim_obj(0) && settings_restart_sim_obj(3) && settings_restart_sim_obj(4), "restart: both steps and Niet herstarten are there", "restart");
        fo_check(strstr(lv_label_get_text(settings_restart_sim_obj(0)), "10") != NULL, "restart: step 1 says it takes about 10 seconds", "restart");
        fo_check((strstr(lv_label_get_text(settings_restart_sim_obj(1)), "ReToon") != NULL) == (platform_is_retoon() != 0),
                 "restart: the ReToon sentence is there on ReToon only", "restart");
        int kids = (int)lv_obj_get_child_cnt(rw);
        lv_event_send(settings_restart_sim_obj(3), LV_EVENT_CLICKED, NULL);   /* Toon herstarten... */
        pump(10);
        fo_check((int)lv_obj_get_child_cnt(rw) > kids && cur_modal == rw, "restart: Toon herstarten... asks first, the window stays", "restart");
        fo_open(open_restart_confirm);
        rw = cur_modal;
        lv_event_send(settings_restart_sim_obj(4), LV_EVENT_CLICKED, NULL);   /* Niet herstarten */
        pump(10);
        fo_check(cur_modal != rw, "restart: Niet herstarten closes the window", "restart");
        fo_open(open_restart_after_change);
        fo_layout("restart, after a change");
        fo_check(fo_find_text(cur_modal, tr("wijziging is bewaard", "change is saved")), "restart after a change: the first line says it is saved", "restart");
        if (dir) { char p[300]; snprintf(p, sizeof p, "%s/formstest_restart_change.ppm", dir); dump_ppm(p); }
    }

    /* ---- WiFi: the guest network window, the list, the test with connecting, the share window, the tile word ---- */
    settings.wifiqr_ssid[0] = 0; settings.wifiqr_pass[0] = 0; settings.wifiqr_sec = 0; settings.wifiqr_hidden = 0; settings.wifiqr_mode = 0;
    fo_open(open_wifiqr_cb);
    fo_layout("wifi guest, empty");
    settings_wifiguest_sim_click(6);                   /* Opslaan on an empty form */
    pump(10);
    fo_check(settings.wifiqr_ssid[0] == 0 && settings.wifiqr_mode == 0, "empty form: Opslaan stores nothing", "wifi");
    fo_check(lv_label_get_text(settings_wifiguest_sim_obj(4))[0] != 0, "empty form: the note asks for name and password", "wifi");
    settings_wifiguest_sim_open_pick(); pump(10);
    fo_layout("wifi guest, list");
    settings_wifiguest_sim_pick(0); pump(10);          /* Huis-Gast, WPA2 */
    fo_check(!strcmp(fo_text(settings_wifiguest_sim_obj(0)), "Huis-Gast"), "a pick fills in the whole name", "wifi");
    fo_check(ui_form_modes_get(settings_wifiguest_sim_obj(2)) == 0, "a WPA2 network lights WPA (nobody picks the security)", "wifi");
    fo_layout("wifi guest, picked");
    settings_wifiguest_sim_open_pick(); pump(5); settings_wifiguest_sim_pick(1); pump(10);     /* Gasten-Open */
    fo_check(ui_form_modes_get(settings_wifiguest_sim_obj(2)) == 2, "an open network lights Geen (open)", "wifi");
    fo_check(fo_off(settings_wifiguest_sim_obj(1)), "an open network: the password field is dimmed", "wifi");
    settings_wifiguest_sim_open_pick(); pump(5); settings_wifiguest_sim_pick(3); pump(10);     /* Oud-WEP */
    fo_check(ui_form_modes_get(settings_wifiguest_sim_obj(2)) == 1, "a WEP network lights WEP", "wifi");
    settings_wifiguest_sim_open_pick(); pump(5); settings_wifiguest_sim_pick(-1); pump(10);    /* hidden */
    fo_check(lv_obj_has_state(settings_wifiguest_sim_obj(3), LV_STATE_CHECKED), "'my network is hidden' switches Verborgen netwerk on", "wifi");
    fo_layout("wifi guest, hidden");
    settings_wifiguest_sim_open_pick(); pump(5); settings_wifiguest_sim_pick(0); pump(10);
    lv_textarea_set_text(settings_wifiguest_sim_obj(1), "welkom2024");
    settings_wifiguest_sim_click(6);                   /* Opslaan en tonen */
    pump(10);
    fo_check(!strcmp(settings.wifiqr_ssid, "Huis-Gast") && !strcmp(settings.wifiqr_pass, "welkom2024"), "Opslaan en tonen: name and password are stored", "wifi");
    fo_check(settings.wifiqr_sec == 0 && settings.wifiqr_mode == 1 && settings.wifiqr_hidden == 0, "Opslaan en tonen: WPA, and the QR code holds the guest network", "wifi");
    fo_check(wq_sim_open(), "Opslaan en tonen: the share window opens", "wifi");
    pump(10);
    fo_check(wq_sim_hit_ok(0) && wq_sim_hit_ok(1), "share window: a finger reaches both choice buttons (nothing lies over them)", "wifi");
    wq_sim_seg(0); pump(10); fo_check(settings.wifiqr_mode == 0, "share window: 'Dit netwerk' sets the Toon's own network", "wifi");
    fo_check(wq_sim_hit_ok(0) && wq_sim_hit_ok(1), "share window: after a tap the rebuilt buttons are reachable too", "wifi");
    wq_sim_seg(1); pump(10); fo_check(settings.wifiqr_mode == 1, "share window: 'Gastnetwerk' sets the guest network", "wifi");
    wq_close_big(); pump(10);
    /* the guest network chosen but not set up (as on a Toon that had it once): the own network is shown, not "no network" */
    snprintf(settings.wifiqr_ssid, sizeof settings.wifiqr_ssid, "%s", "");
    settings.wifiqr_mode = 1;
    const char * netcon2 = fo_netcon_path("ft_wifiqr_netcon2.xml");
    setenv("WIFIQR_NETCON", netcon2, 1);
    {
        FILE * nf = fopen(netcon2, "w");
        if (nf) { fputs("<Config><interfaceSettings><wifi_essid>smartsmart</wifi_essid><wifi_auth>WPA2-PSK</wifi_auth><wifi_key>k</wifi_key></interfaceSettings></Config>", nf); fclose(nf); }
    }
    wq_show_big(); pump(10);
    fo_check(wq_sim_shows_qr(), "share window: guest chosen but not set up: the QR code of the own network is shown", "wifi");
    wq_close_big(); pump(10);
    unsetenv("WIFIQR_NETCON");
    snprintf(settings.wifiqr_ssid, sizeof settings.wifiqr_ssid, "%s", "");
    wq_show_big(); pump(5); wq_sim_seg(1); pump(10);
    fo_check(!wq_sim_open(), "share window: the guest network is not set yet: the choice opens the window to set it up", "wifi");
    screen_settings_close_modals(); pump(10);

    /* the test with connecting: the Toon goes to the guest network and back (own network from a stand-in hcb_netcon config) */
    {
        const char * netcon = fo_netcon_path("ft_wifiqr_netcon.xml");
        FILE * nf = fopen(netcon, "w");
        if (nf) {
            fputs("<Config><interfaceSettings><iface>wlan0</iface><wifi_essid>Huis-5G</wifi_essid><wifi_enc>autodetect</wifi_enc>"
                  "<wifi_auth>WPA2-PSK</wifi_auth><wifi_key>thuis1234</wifi_key><wifi_bssid>BA:8B:A9:28:97:3E</wifi_bssid></interfaceSettings></Config>", nf);
            fclose(nf);
        }
        setenv("WIFIQR_NETCON", netcon, 1);
        settings.wifiqr_ssid[0] = 0;
        fo_open(open_wifiqr_cb);
        settings_wifiguest_sim_open_pick(); pump(5); settings_wifiguest_sim_pick(0); pump(10);
        lv_textarea_set_text(settings_wifiguest_sim_obj(1), "welkom2024");
        settings_wifiguest_sim_click(5);               /* Test met verbinden: asks first */
        pump(10);
        fo_check(settings_wifiguest_sim_state() == 0, "the test asks first: nothing is started before the dialog is answered", "wifi");
        settings_wifiguest_sim_confirm_test(); pump(5);
        fo_check(settings_wifiguest_sim_state() == 1, "the test: connecting to the guest network", "wifi");
        settings_wifiguest_sim_set_link("Huis-Gast", "192.168.20.14", 58); settings_wifiguest_sim_tick();
        fo_check(settings_wifiguest_sim_ok() && settings_wifiguest_sim_state() == 2, "the test: the guest network is joined, the way back starts", "wifi");
        settings_wifiguest_sim_tick();
        fo_check(settings_wifiguest_sim_state() == 2, "the test: still on the guest network: the way back goes on", "wifi");
        settings_wifiguest_sim_set_link("Huis-5G", "192.168.1.24", 80); settings_wifiguest_sim_tick(); pump(5);
        fo_check(settings_wifiguest_sim_state() == 0 && settings_wifiguest_sim_has_dialog(), "the test: back on the own network, the result is shown", "wifi");
        fo_layout("wifi guest, test result");
        /* a wrong password: the guest network never answers; after 45 s the Toon goes back anyway */
        fo_open(open_wifiqr_cb);
        settings_wifiguest_sim_open_pick(); pump(5); settings_wifiguest_sim_pick(0); pump(10);
        lv_textarea_set_text(settings_wifiguest_sim_obj(1), "fout");
        settings_wifiguest_sim_click(5); pump(10);
        settings_wifiguest_sim_confirm_test(); pump(5);
        settings_wifiguest_sim_age(50); settings_wifiguest_sim_tick();
        fo_check(settings_wifiguest_sim_state() == 2 && !settings_wifiguest_sim_ok(), "the test: no answer after 45 s: the Toon goes back", "wifi");
        settings_wifiguest_sim_set_link("Huis-5G", "192.168.1.24", 80); settings_wifiguest_sim_tick(); pump(5);
        fo_check(settings_wifiguest_sim_state() == 0 && !settings_wifiguest_sim_ok(), "the test: failed, and the Toon is back on its own network", "wifi");
        /* no own network known (ReToon): testing is refused with a reason, nothing is started */
        setenv("WIFIQR_NETCON", "/nonexistent/netcon.xml", 1);
        fo_open(open_wifiqr_cb);
        settings_wifiguest_sim_open_pick(); pump(5); settings_wifiguest_sim_pick(0); pump(10);
        lv_textarea_set_text(settings_wifiguest_sim_obj(1), "welkom2024");
        settings_wifiguest_sim_click(5); pump(10);
        fo_check(settings_wifiguest_sim_state() == 0, "own network not known: the test is not started", "wifi");
        fo_check(strstr(lv_label_get_text(settings_wifiguest_sim_obj(4)), "kan niet") != NULL || strstr(lv_label_get_text(settings_wifiguest_sim_obj(4)), "not possible") != NULL,
                 "own network not known: the note says why", "wifi");
        unsetenv("WIFIQR_NETCON");
        screen_settings_close_modals(); pump(10);
    }
    /* the WiFi tile of Settings: how the link is, in one word */
    {
        char cap[64], word[32];
        screen_wifi_sim_link("Huis-5G", 82, "192.168.1.24", 1);
        fo_check(wifi_tile_summary(cap, sizeof cap, word, sizeof word) == 1 && !strcmp(cap, "Huis-5G, 82 %"), "WiFi tile: connected shows the name and the signal", "wifi");
        screen_wifi_sim_link("Huis-5G", 18, "192.168.1.24", 1);
        fo_check(wifi_tile_summary(cap, sizeof cap, word, sizeof word) == 2, "WiFi tile: a weak signal is a warning", "wifi");
        screen_wifi_sim_link("Huis-5G", 74, "192.168.1.24", 0);
        fo_check(wifi_tile_summary(cap, sizeof cap, word, sizeof word) == 2, "WiFi tile: connected without internet is a warning", "wifi");
        screen_wifi_sim_link("", -1, "", -1);
        fo_check(wifi_tile_summary(cap, sizeof cap, word, sizeof word) == 3, "WiFi tile: not connected is red", "wifi");
    }

    /* ---- the gallery of the ui_form parts: every tab, with the list, the colour choice, the block button ---- */
    screen_settings_close_modals(); pump(20);
    ui_form_gallery(modal_open("formgrid", 0)); pump(30);
    {   /* ui_form_checks: a line keeps its state and text, a hidden line reads back as hidden */
        ui_form_t cf = ui_form_begin(lv_obj_get_child(cur_modal, 0), 4, 2000, 300);
        lv_obj_t * k = ui_form_checks(&cf, 1, 2);
        ui_form_check_set(k, 0, UI_CHECK_BAD, "x");
        fo_check(ui_form_check_get(k, 0) == UI_CHECK_BAD && !strcmp(ui_form_check_text(k, 0), "x") &&
                 ui_form_check_get(k, 1) == UI_CHECK_HIDE && !ui_form_check_text(k, 1)[0],
                 "checks: state and text of a line, an unused line is hidden", "formgrid");
        lv_obj_del(k);
    }
    for (int t = 0; t < 4; t++) {
        char v[40]; snprintf(v, sizeof v, "formgrid, tab %d", t);
        ui_form_gallery_tab(t); pump(5);
        g_fo_scroll_ok = g_fo_cut_ok = 1; fo_layout(v); g_fo_scroll_ok = g_fo_cut_ok = 0;   /* the gallery is longer than the screen, and shows a cut label, by design */
    }
    {   /* the question with a field: under the header, the field and two buttons, gone after a button */
        uint32_t n0 = lv_obj_get_child_cnt(cur_modal);
        lv_obj_t * bd = ui_form_gallery_prompt(); pump(5);
        fo_check(bd && lv_obj_get_parent(bd) == cur_modal && lv_obj_get_child_cnt(cur_modal) == n0 + 1, "the question with a field opens on the window", "formgrid");
        lv_obj_t * card = bd ? lv_obj_get_child(bd, 0) : NULL;
        lv_area_t a; if (card) lv_obj_get_coords(card, &a);
        fo_check(card && a.y2 <= DISP_VER - SY(240), "the question stays above the keyboard", "formgrid");
        if (card) lv_event_send(lv_obj_get_child(card, (int32_t)lv_obj_get_child_cnt(card) - 2), LV_EVENT_CLICKED, NULL);   /* the stay button */
        pump(10);
        fo_check(lv_obj_get_child_cnt(cur_modal) == n0, "the stay button closes the question", "formgrid");
    }
    {   /* the explaining popup: terms at the left (a hanging indent), the closing text, a stay and a red button, 700 x 330 */
        uint32_t n0 = lv_obj_get_child_cnt(cur_modal);
        lv_obj_t * bd = ui_form_gallery_terms(); pump(5);
        fo_check(bd && lv_obj_get_parent(bd) == cur_modal && lv_obj_get_child_cnt(cur_modal) == n0 + 1, "the explaining popup opens on the window", "formgrid");
        lv_obj_t * dlg = bd ? lv_obj_get_child(bd, 0) : NULL;
        lv_area_t a; if (dlg) lv_obj_get_coords(dlg, &a);
        fo_check(dlg && abs((a.x2 - a.x1 + 1) - SX(700)) <= 1 && abs((a.y2 - a.y1 + 1) - SY(330)) <= 1, "the explaining popup is 700 x 330", "formgrid");
        char w[160]; int bad = dlg ? sim_overlaps(dlg, w, sizeof w) : 1;
        fo_check(bad == 0, "the explaining popup: no button over text", "formgrid");
        uint32_t nc = dlg ? lv_obj_get_child_cnt(dlg) : 0;
        fo_check(nc >= 8, "the explaining popup: title, two terms with their text, the closing text and two buttons", "formgrid");
        if (nc >= 2) lv_event_send(lv_obj_get_child(dlg, nc - 2), LV_EVENT_CLICKED, NULL);   /* the stay button */
        pump(10);
        fo_check(lv_obj_get_child_cnt(cur_modal) == n0, "the stay button closes the explaining popup", "formgrid");
        /* the big stepper: a minus below zero, a plus above zero, none at zero; the buttons are the big height */
        ui_form_t sf = ui_form_begin(lv_obj_get_child(cur_modal, 0), 4, 2000, 300);
        lv_obj_t * st = ui_form_stepper_big(&sf, 1, NULL, -60, 60, 0, 0, "+%d.%d\xc2\xb0", NULL, NULL);
        ui_form_stepper_cfg(st, 1, 1);
        lv_obj_t * vb = lv_obj_get_child(st, lv_obj_get_child_cnt(st) - 1);
        lv_obj_t * vl = vb ? lv_obj_get_child(vb, 0) : NULL;
        pump(2);
        fo_check(vl && !strcmp(lv_label_get_text(vl), "0.0\xc2\xb0"), "big stepper: zero shows 0.0 without a sign", "formgrid");
        ui_form_stepper_step(st, 1); ui_form_stepper_step(st, 1); ui_form_stepper_step(st, 1);
        fo_check(vl && !strcmp(lv_label_get_text(vl), "+0.3\xc2\xb0"), "big stepper: above zero a plus", "formgrid");
        for (int i = 0; i < 5; i++) ui_form_stepper_step(st, -1);
        fo_check(vl && !strcmp(lv_label_get_text(vl), "-0.2\xc2\xb0") && ui_form_stepper_get(st) == -2, "big stepper: below zero a minus (-0.2)", "formgrid");
        lv_obj_t * b0 = lv_obj_get_child(st, 0);
        lv_area_t ba; if (b0) lv_obj_get_coords(b0, &ba);
        fo_check(b0 && (ba.y2 - ba.y1 + 1) >= SY(UI_FORM_STEPPER_BIG_H) - 1, "big stepper: the buttons are the big height", "formgrid");
        lv_obj_del(st);
    }
    {   /* ui_form_chosen: the standard button's size, nothing to press, a check mark before the text */
        lv_obj_t * ch = ui_form_chosen(lv_scr_act(), "Op de tegel", 200);
        lv_obj_update_layout(ch);
        lv_obj_t * cl = lv_obj_get_child(ch, 0);
        fo_check(!lv_obj_has_flag(ch, LV_OBJ_FLAG_CLICKABLE) && lv_obj_get_height(ch) == SY(UI_FORM_BTN_H) &&
                 cl && !strncmp(lv_label_get_text(cl), LV_SYMBOL_OK, strlen(LV_SYMBOL_OK)),
                 "ui_form_chosen: the standard height, a check mark, nothing to press", "formgrid");
        lv_obj_del(ch);
    }

    /* ---- Stekkers and Ventilatie (were Integraties; Water and Zon have their own windows, settings_zonwater.c) ---- */
    {
        settings.energy_source = 0; settings.water_src = -1; settings.toonwater_host[0] = 0;
        settings.enable_p1_water = 1; snprintf(settings.p1_water_host, sizeof settings.p1_water_host, "192.168.1.41");
        fo_check(water_choice() == 1, "an old config with a HomeWizard water IP reads HomeWizard", "integrations");
        snprintf(settings.toonwater_host, sizeof settings.toonwater_host, "192.168.1.50");
        fo_check(water_choice() == 2, "an old config with a ToonWater host reads ToonWater (as before)", "integrations");
        settings.water_src = 1;
        fo_check(water_choice() == 1 && water_enabled(), "chosen HomeWizard: the ToonWater host is kept but not read", "integrations");
        settings.water_src = 0;
        fo_check(!water_enabled(), "chosen Automatisch: no HomeWizard or ToonWater is read", "integrations");
        for (int i = 0; i < HW_SOCKET_MAX; i++) settings.hw_socket_host[i][0] = settings.hw_socket_name[i][0] = 0;
        snprintf(settings.hw_socket_host[1], sizeof settings.hw_socket_host[1], "192.168.1.51");
        snprintf(settings.hw_socket_name[1], sizeof settings.hw_socket_name[1], "Droger");
        fo_open(open_stekkers_modal); pump(5);
        fo_layout("stekkers");
        fo_check(settings_integ_sim_count() > 0, "Stekkers has its list", "stekkers");
        fo_check(settings_integ_sim_rename(1, "Wasdroger"), "Hernoem opens the question with the name", "integrations");
        pump(10);
        fo_check(!strcmp(settings.hw_socket_name[1], "Wasdroger") && !strcmp(settings.hw_socket_host[1], "192.168.1.51"),
                 "Bewaar nieuwe naam keeps the address and the slot", "integrations");
        settings_integ_sim_remove_socket(1); pump(10);
        fo_check(!settings.hw_socket_host[1][0], "Verwijderen empties the slot", "integrations");
        screen_settings_close_modals(); pump(20);
        settings.vent_homey = 0;
        fo_open(open_ventilatie_modal); pump(5);
        fo_layout("ventilatie");
        fo_check(tt_find_text(cur_modal, tr("Staat uit.", "Is off.")), "ventilation via Homey says off", "ventilatie");
        settings.vent_homey = 1; integ_vent_homey_changed();
        fo_check(tt_find_text(cur_modal, tr("Staat aan.", "Is on.")), "ventilation via Homey switched on: the window below says so", "ventilatie");
        settings.vent_homey = 0;
        screen_settings_close_modals(); pump(20);
        settings.water_src = -1; settings.toonwater_host[0] = 0; settings.energy_source = 0;
    }
    {   /* ---- Water and Zon (settings_zonwater.c): a card per meter like Stroom en gas, "Telt mee" per solar source ---- */
        extern void settings_zonwater_sim_data(int on);
        extern void settings_zonwater_sim_dialog(const char * what);
        extern void settings_zonwater_sim_water_cell(int m);
        extern int  settings_zonwater_sim_water_used(int m);
        extern void settings_zonwater_sim_water_src(int src, const char * host);
        extern void settings_zonwater_sim_ip(const char * ip);
        extern int  settings_zonwater_sim_ip_open(void);
        extern void settings_zonwater_sim_fix(const char * v);
        extern void settings_zonwater_sim_switch(int src_bit, int on);
        extern int  settings_zonwater_sim_zon_cards(void);
        extern int  settings_zonwater_sim_zon_used(int z);
        extern const char * settings_zonwater_sim_zon_sum(void);
        extern const char * settings_zonwater_sim_zon_total(void);
        extern void settings_zonwater_sim_remove(int z);
        enum { Z_KWH1, Z_KWH2, Z_HA };
        settings_t keep = settings;
        snprintf(settings.hw_kwh_host, sizeof settings.hw_kwh_host, "192.168.99.60");
        snprintf(settings.hw_kwh2_host, sizeof settings.hw_kwh2_host, "192.168.99.61");
        settings.enable_ha = 1;
        snprintf(settings.ha_solar_entity, sizeof settings.ha_solar_entity, "sensor.solar_power");
        snprintf(settings.p1_water_host, sizeof settings.p1_water_host, "192.168.99.41");
        settings.enable_p1_water = 1; settings.water_src = 1; settings.water_offset_m3 = 0.2; settings.water_tile_mode = 0;
        settings.solar_off = 0;
        settings_zonwater_sim_data(1);
        /* Water */
        fo_open(open_water_modal); pump(10);
        fo_layout("water, HomeWizard"); fo_cut_check("water, HomeWizard");
        fo_check(settings_zonwater_sim_water_used(0) == 1 && settings_zonwater_sim_water_used(1) == 0,
                 "water: the value on the tile has the blue frame", "water");
        settings_zonwater_sim_water_cell(1); pump(5);
        fo_check(settings.water_tile_mode == 1 && settings_zonwater_sim_water_used(1) == 1, "water: a tap on Verbruik vandaag puts it on the tile", "water");
        settings_zonwater_sim_water_cell(0); pump(5);
        settings_zonwater_sim_dialog("wsrc"); pump(5); fo_layout("water, Waar komt water vandaan?");
        screen_settings_close_modals(); pump(10);
        fo_open(open_water_modal); pump(5);
        settings_zonwater_sim_dialog("whw"); pump(5); fo_layout("water, popup HomeWizard");
        fo_check(settings_zonwater_sim_ip_open(), "water: HomeWizard asks the IP address in a popup", "water");
        settings_zonwater_sim_ip("192.168.99.42"); for (int k = 0; k < 20 && settings_zonwater_sim_ip_open(); k++) { usleep(50000); pump(2); }
        fo_check(!strcmp(settings.p1_water_host, "192.168.99.42") && settings.water_src == 1, "water: Gebruiken saves the address after an answer", "water");
        settings_zonwater_sim_dialog("whw"); pump(5);
        settings_zonwater_sim_ip("192.168.99.77"); for (int k = 0; k < 20; k++) { usleep(50000); pump(2); }
        fo_check(settings_zonwater_sim_ip_open() && !strcmp(settings.p1_water_host, "192.168.99.42"),
                 "water: no answer, the popup stays and the old address too", "water");
        screen_settings_close_modals(); pump(10);
        fo_open(open_water_modal); pump(5);
        settings_zonwater_sim_dialog("wfix"); pump(5); fo_layout("water, Meterstand corrigeren");
        screen_settings_close_modals(); pump(10);
        fo_open(open_water_modal); pump(5);
        settings_zonwater_sim_fix("142,500");
        fo_check(water_raw_m3() <= 0 || (settings.water_offset_m3 > 0.11 && settings.water_offset_m3 < 0.12),
                 "water: the typed reading becomes the correction", "water");
        settings_zonwater_sim_water_src(2, "192.168.1.50"); pump(10);
        fo_layout("water, ToonWater"); fo_cut_check("water, ToonWater");
        settings_zonwater_sim_water_src(0, NULL); pump(10);
        fo_layout("water, Automatisch"); fo_cut_check("water, Automatisch");
        screen_settings_close_modals(); pump(20);
        {   /* a client Toon shows the water of the master Toon: no "no water meter found", no source to choose */
            settings.client_mode = 1;
            fo_open(open_water_modal); pump(10);
            fo_layout("water, client"); fo_cut_check("water, client");
            fo_check(settings_zonwater_sim_water_used(0) == 1, "water on a client: the two values, one is on the tile", "water");
            screen_settings_close_modals(); pump(20);
            settings.client_mode = 0;
        }
        /* Zon */
        settings.solar_off = 1 << SOLAR_SRC_KWH2;
        fo_open(open_zon_modal); pump(10);
        fo_layout("zon, three sources"); fo_cut_check("zon, three sources");
        fo_check(settings_zonwater_sim_zon_cards() >= 3, "zon: a card per source", "zon");
        fo_check(settings_zonwater_sim_zon_used(Z_KWH1) == 1 && settings_zonwater_sim_zon_used(Z_KWH2) == 0,
                 "zon: a source that counts has the blue frame, one that does not has none", "zon");
        fo_check(strstr(settings_zonwater_sim_zon_sum(), tr("kWh-meter 1", "kWh meter 1")) && !strstr(settings_zonwater_sim_zon_sum(), tr("kWh-meter 2", "kWh meter 2")),
                 "zon: the sum names only the sources that count", "zon");
        fo_check(!solar_counts(SOLAR_SRC_KWH2) && solar_counts(SOLAR_SRC_KWH1), "zon: solar_counts follows the switch", "zon");
        float w1 = energy_solar_w();
        settings_zonwater_sim_switch(SOLAR_SRC_KWH2, 1); pump(5);
        fo_check(energy_solar_w() > w1 + 800, "zon: switched on, kWh-meter 2 adds to the Zon tile", "zon");
        fo_check(settings_zonwater_sim_zon_used(Z_KWH2) == 1, "zon: switched on, the cell gets the blue frame", "zon");
        fo_layout("zon, all count"); fo_cut_check("zon, all count");
        fo_check(!strcmp(settings_zonwater_sim_zon_total(), tr("nu 3.350 W", "now 3,350 W")), "zon: the total under the cards is the sum of the three", "zon");
        settings_zonwater_sim_switch(SOLAR_SRC_KWH1, 0); settings_zonwater_sim_switch(SOLAR_SRC_KWH2, 0); settings_zonwater_sim_switch(SOLAR_SRC_HA, 0); pump(5);
        fo_check(energy_solar_w() < 1 && !energy_have_solar(), "zon: nothing counts, the Zon tile has no source", "zon");
        fo_layout("zon, nothing counts");
        settings.solar_off = 0;
        settings_zonwater_sim_dialog("zadd"); pump(5); fo_layout("zon, Zonbron toevoegen");
        screen_settings_close_modals(); pump(10);
        fo_open(open_zon_modal); pump(5);
        settings_zonwater_sim_dialog("kwhedit"); pump(5); fo_layout("zon, kWh-meter aanpassen");
        screen_settings_close_modals(); pump(10);
        fo_open(open_zon_modal); pump(5);
        settings_zonwater_sim_dialog("hadel"); pump(5); fo_layout("zon, Home Assistant-sensor verwijderen?");
        screen_settings_close_modals(); pump(10);
        snprintf(settings.ha_power_entity, sizeof settings.ha_power_entity, "sensor.power");
        settings.solar_off = 1 << SOLAR_SRC_HA;
        settings_zonwater_sim_remove(Z_HA); pump(5);
        fo_check(!settings.ha_solar_entity[0] && !settings.ha_solar_total_entity[0] && settings.enable_ha &&
                 !strcmp(settings.ha_power_entity, "sensor.power") && solar_counts(SOLAR_SRC_HA),
                 "zon: the bin at Home Assistant empties only the two solar entities (and forgets its switch)", "zon");
        settings_zonwater_sim_remove(Z_KWH2); pump(5);
        fo_check(!settings.hw_kwh2_host[0] && !strcmp(settings.hw_kwh_host, "192.168.99.60"), "zon: the bin at kWh-meter 2 keeps kWh-meter 1", "zon");
        fo_open(open_zon_modal); pump(10);
        fo_layout("zon, one source"); fo_cut_check("zon, one source");
        settings.hw_kwh_host[0] = 0;
        screen_settings_close_modals(); pump(10);
        fo_open(open_zon_modal); pump(10);
        fo_layout("zon, empty"); fo_cut_check("zon, empty");
        fo_check(settings_zonwater_sim_zon_cards() <= 1, "zon: no source, no card (only the meter adapter of the sim)", "zon");
        screen_settings_close_modals(); pump(20);
        settings_zonwater_sim_data(0);
        settings = keep;
    }
    {   /* ---- Stroom en gas (settings_meters.c): a card per meter, voor alles, mixing, the bin ---- */
        extern void settings_meters_sim_data(int on);
        extern void settings_meters_sim_mix(int on);
        extern void settings_meters_sim_pick(int m, int v);
        extern void settings_meters_sim_save(void);
        extern void settings_meters_sim_for_all(int m);
        extern void settings_meters_sim_remove(int m);
        extern int  settings_meters_sim_cards(void);
        extern int  settings_meters_sim_cell(int m, int v);
        enum { C_PLAIN, C_USED, C_DASH, C_NONE };
        enum { M_AD, M_HW, M_ESP, M_HA };
        settings_t keep = settings;
        settings.enable_p1_elec = 1;
        snprintf(settings.p1_elec_host, sizeof settings.p1_elec_host, "192.168.1.40");
        snprintf(settings.p1esp_host, sizeof settings.p1esp_host, "slimmelezer.local");
        settings.enable_ha = 0;
        settings.ha_power_entity[0] = settings.ha_gas_entity[0] = settings.ha_elec_t1_entity[0] = settings.ha_elec_t2_entity[0] = 0;
        settings.energy_source = M_HW; settings.src_power = settings.src_elec = settings.src_gas = 1 + M_HW;
        settings_meters_sim_data(1);
        fo_open(open_meters_modal); pump(10);
        fo_layout("meters, two meters"); fo_cut_check("meters, two meters");
        fo_check(settings_meters_sim_cards() >= 2, "every added meter has a card", "meters");
        fo_check(settings_meters_sim_cell(M_HW, 0) == C_USED && settings_meters_sim_cell(M_ESP, 0) != C_USED,
                 "the values in use have the blue frame, the others none", "meters");
        settings_meters_sim_for_all(M_ESP); pump(10);
        fo_check(settings.energy_source == M_ESP && settings.src_power == 1 + M_ESP && settings.src_elec == 1 + M_ESP &&
                 settings.src_gas == 1 + M_ESP, "ESPHome P1 voor alles: all three values, fixed (no automatic)", "meters");
        settings_meters_sim_mix(1); pump(5);
        fo_check(settings_meters_sim_cell(M_HW, 0) == C_DASH, "mixing: the values of the other meter get a dashed frame", "meters");
        fo_layout("meters, mixing"); fo_cut_check("meters, mixing");
        settings_meters_sim_pick(M_HW, 0);
        settings_meters_sim_save(); pump(10);
        fo_check(settings.src_power == 1 + M_HW && settings.src_elec == 1 + M_ESP && settings.src_gas == 1 + M_ESP &&
                 settings.energy_source == M_ESP, "a picked value is saved, the others stay", "meters");
        fo_layout("meters, mixed"); fo_cut_check("meters, mixed");
        settings_meters_sim_remove(M_HW); pump(10);
        fo_check(!settings.enable_p1_elec && !settings.p1_elec_host[0] && settings.src_power == 1 + M_ESP,
                 "the bin removes the meter; its value goes to the meter that is left", "meters");
        setenv("SIM_SG_HA_NOELEC", "1", 1);
        settings.enable_ha = 1;
        snprintf(settings.ha_power_entity, sizeof settings.ha_power_entity, "sensor.power");
        snprintf(settings.ha_gas_entity, sizeof settings.ha_gas_entity, "sensor.gas");
        snprintf(settings.p1_elec_host, sizeof settings.p1_elec_host, "192.168.1.40"); settings.enable_p1_elec = 1;
        screen_settings_close_modals(); pump(10);
        fo_open(open_meters_modal); pump(10);
        fo_layout("meters, three or four meters"); fo_cut_check("meters, three or four meters");
        fo_check(settings_meters_sim_cell(M_HA, 1) == -1 || settings_meters_sim_cell(M_HA, 1) == C_NONE,
                 "Home Assistant without counters: that cell says so", "meters");
        settings_meters_sim_mix(1); pump(5);
        fo_layout("meters, mixing three or four meters"); fo_cut_check("meters, mixing three or four meters");
        settings_meters_sim_pick(M_HA, 1);            /* no sensor: can't be picked */
        fo_check(settings_meters_sim_cell(M_HA, 1) == C_NONE, "a value without a sensor can't be picked", "meters");
        settings_meters_sim_mix(0);
        unsetenv("SIM_SG_HA_NOELEC");
        settings_meters_sim_data(0);
        screen_settings_close_modals(); pump(20);
        settings = keep;
    }
    {   /* ---- Stroom en gas: the Toon meter adapter's own flows (bin, add / take over) ---- */
        extern void settings_meters_sim_adapter(void);
        extern void settings_meters_sim_data(int on);
        extern void settings_meters_sim_dialog(const char * what);
        extern int  screen_meteradapters_sim_flow(void);
        extern void screen_meteradapters_sim_back(void);
        extern lv_obj_t * screen_meteradapters_sim_obj(int what, int r);
        extern const char * screen_meteradapters_sim_text(int i);
        settings_t keep = settings;
        settings_meters_sim_adapter();
        settings_meters_sim_data(1);
        fo_open(open_meters_modal); pump(10);
        fo_layout("meters, the adapter card"); fo_cut_check("meters, the adapter card");
        lv_obj_t * win = cur_modal;
        settings_meters_sim_dialog("adapterdel"); pump(10);
        fo_check(screen_meteradapters_sim_flow() != 0 && win && lv_obj_has_flag(win, LV_OBJ_FLAG_HIDDEN),
                 "meters: the bin of the adapter card opens its remove popup, the window steps aside", "meters");
        screen_meteradapters_sim_back(); pump(10);
        fo_check(screen_meteradapters_sim_flow() == 0 && win && lv_obj_is_valid(win) && !lv_obj_has_flag(win, LV_OBJ_FLAG_HIDDEN),
                 "meters: Terug in the remove popup comes back to the window", "meters");
        settings_meters_sim_dialog("adapteradd"); pump(10);
        {   /* one popup for add and take over: Toevoegen, Overnemen and Terug */
            lv_obj_t * b0 = screen_meteradapters_sim_obj(16, 0), * b1 = screen_meteradapters_sim_obj(17, 0), * b2 = screen_meteradapters_sim_obj(18, 0);
            const char * t0 = screen_meteradapters_sim_text(19), * t1 = screen_meteradapters_sim_text(20), * t2 = screen_meteradapters_sim_text(21);
            fo_check(b0 && b1 && b2 && !lv_obj_has_flag(b0, LV_OBJ_FLAG_HIDDEN) && !lv_obj_has_flag(b1, LV_OBJ_FLAG_HIDDEN) &&
                     !lv_obj_has_flag(b2, LV_OBJ_FLAG_HIDDEN) &&
                     !strcmp(t0, tr("Toevoegen", "Add")) && !strcmp(t1, tr("Overnemen", "Take over")) && !strcmp(t2, tr("Terug", "Back")),
                     "meters: add and take over are one popup with Toevoegen, Overnemen and Terug", "meters");
        }
        screen_meteradapters_sim_back(); pump(10);
        screen_settings_close_modals(); pump(20);
        adapters2_checks();
        settings_meters_sim_data(0);
        only_meter_checks();
        settings = keep;
    }

    /* ---- Agenda: the iCal links in settings (calendar.c), the list, Agenda toevoegen, Agenda aanpassen ---- */
    settings.calendar_enabled = 1; settings.calendar_colors = 0; settings.calendar_notify_enabled = 0;
    settings.calendar_ha_entity[0] = 0; settings.calendar_ics_url[0] = 0; settings.calendar_feed_style[0] = 0;
    settings.ha_host[0] = 0;
    fo_check(calendar_ics_add("webcal://example.org/a.ics") == 1, "a webcal:// link is added as feed 1", "calendar");
    fo_check(strstr(settings.calendar_ics_url, "https://example.org/a.ics") != NULL, "webcal:// is stored as https://", "calendar");
    fo_check(calendar_ics_add("https://example.org/a.ics") == CAL_ICS_DUP, "the same link twice is refused", "calendar");
    fo_check(calendar_ics_add("nonsense") == CAL_ICS_BAD, "text that is no link is refused", "calendar");
    fo_check(calendar_ics_add("  ") == CAL_ICS_EMPTY, "an empty link is refused", "calendar");
    fo_check(calendar_ics_add("example.org/b.ics") == 2, "a bare address gets https:// and is feed 2", "calendar");
    fo_check(calendar_ics_add("https://example.org/c.ics") == 3, "feed 3", "calendar");
    calendar_set_feed_name(2, "Werk"); calendar_set_feed_color(2, 4);
    calendar_set_feed_name(3, "Club"); calendar_set_feed_color(3, CAL_COLOR_NONE);
    fo_check(calendar_feed_none(3) && calendar_feed_color(3) == 0 && !calendar_feed_none(2) && calendar_feed_color(2) != 0,
             "Geen is colour 0 and only for that calendar", "calendar");
    fo_check(calendar_ics_remove(1) == 0 && calendar_ics_count() == 2, "removing feed 1 leaves two links", "calendar");
    {
        char nm[32]; calendar_feed_name(1, nm, sizeof nm);
        fo_check(!strcmp(nm, "Werk") && calendar_feed_color_index(1) == 4, "the name and colour move up with their link", "calendar");
        calendar_feed_name(2, nm, sizeof nm);
        fo_check(!strcmp(nm, "Club") && calendar_feed_none(2) && !calendar_feed_exists(3), "Geen moves up too, feed 3 is gone", "calendar");
    }
    for (int i = 0; i < 6; i++) { char u[60]; snprintf(u, sizeof u, "https://example.org/x%d.ics", i); calendar_ics_add(u); }
    fo_check(calendar_ics_count() == 8 && calendar_ics_add("https://example.org/full.ics") == CAL_ICS_FULL, "at most 8 links", "calendar");
    settings.calendar_ics_url[0] = 0; settings.calendar_feed_style[0] = 0;

    /* ---- Nieuwslezer: the feed list with a switch per row, the add window with its test, the article page ---- */
    {
        extern lv_obj_t * settings_news_sim_obj(int which);
        extern void settings_news_sim_tab(int t);
        extern void open_news_add_modal(lv_event_t * e);
        snprintf(settings.news_rss_url, sizeof settings.news_rss_url,
                 "https://feeds.nos.nl/nosnieuwsalgemeen\nhttps://www.nu.nl/rss/Algemeen\n#https://feeds.feedburner.com/tweakers/nieuws");
        settings.news_enabled = 1;
        fo_open(open_news_modal);
        fo_layout("news, tab Feeds, three feeds");
        fo_check(lv_obj_get_child_cnt(settings_news_sim_obj(0)) == 3, "news: a row per feed", "news");
        lv_obj_t * row = lv_obj_get_child(settings_news_sim_obj(0), 2), * sw = NULL;
        for (uint32_t i = 0; row && i < lv_obj_get_child_cnt(row); i++) {
            lv_obj_t * c = lv_obj_get_child(row, i);
            if (lv_obj_check_type(c, &lv_switch_class)) sw = c;
        }
        fo_check(sw && !lv_obj_has_state(sw, LV_STATE_CHECKED), "news: a hidden feed has its switch off", "news");
        if (sw) { lv_obj_add_state(sw, LV_STATE_CHECKED); lv_event_send(sw, LV_EVENT_VALUE_CHANGED, NULL); pump(10); }
        fo_check(!strchr(settings.news_rss_url, '#') && settings.news_enabled == 1, "news: the switch shows the feed, and news is on", "news");
        fo_check(lv_obj_get_child_cnt(settings_news_sim_obj(0)) == 3, "news: the list is built again with three rows", "news");
        /* a Toon where the old "Nieuws" switch was off: no feed shows as on; the one switched on is on alone */
        settings.news_enabled = 0;
        fo_open(open_news_modal);
        int on_n = 0; sw = NULL;
        for (int r = 0; r < 3; r++) {
            row = lv_obj_get_child(settings_news_sim_obj(0), r);
            for (uint32_t i = 0; row && i < lv_obj_get_child_cnt(row); i++) {
                lv_obj_t * c = lv_obj_get_child(row, i);
                if (!lv_obj_check_type(c, &lv_switch_class)) continue;
                on_n += lv_obj_has_state(c, LV_STATE_CHECKED) ? 1 : 0;
                if (r == 1) sw = c;
            }
        }
        fo_check(on_n == 0, "news was off: every feed shows as off", "news");
        if (sw) { lv_obj_add_state(sw, LV_STATE_CHECKED); lv_event_send(sw, LV_EVENT_VALUE_CHANGED, NULL); pump(10); }
        fo_check(settings.news_enabled == 1 && !strncmp(settings.news_rss_url, "#https://feeds.nos.nl/nosnieuwsalgemeen\nhttps://www.nu.nl/rss/Algemeen\n#https", 77),
                 "news was off: the feed switched on is on alone", "news");
        {   /* the name goes with the address, not with the place in the list */
            extern void news_set_feed_name(int f, const char * name);
            extern void news_set_feed_url(int f, const char * url);
            news_set_feed_name(0, "NU.nl"); news_set_feed_url(0, "https://www.nu.nl/rss/Algemeen");
            fo_open(open_news_modal);
            const char * ab[2] = { "", "" };
            for (int r = 0; r < 2; r++) {
                row = lv_obj_get_child(settings_news_sim_obj(0), r);
                for (uint32_t i = 0; row && i < lv_obj_get_child_cnt(row) && !ab[r][0]; i++)
                    if (lv_obj_check_type(lv_obj_get_child(row, i), &lv_label_class)) ab[r] = lv_label_get_text(lv_obj_get_child(row, i));
            }
            const char * a = ab[0], * b = ab[1];
            fo_check(!strcmp(a, "feeds.nos.nl") && !strcmp(b, "NU.nl"), "news: a feed not fetched shows its site, the other its own name", b);
            news_set_feed_name(0, ""); news_set_feed_url(0, "");
        }
        settings_news_sim_tab(1); pump(5);
        fo_layout("news, tab Snelheid ticker");
        settings.news_rss_url[0] = 0;
        for (int i = 0; i < 12; i++) {
            size_t used = strlen(settings.news_rss_url);
            snprintf(settings.news_rss_url + used, sizeof settings.news_rss_url - used, "%shttps://example.org/f%d.xml", i ? "\n" : "", i);
        }
        settings.news_enabled = 1;
        fo_open(open_news_modal);
        fo_layout("news, tab Feeds, twelve feeds (the add row says why it has no button)");
        lv_obj_scroll_to_y(settings_news_sim_obj(0), 4000, LV_ANIM_OFF);
        lv_coord_t sy = lv_obj_get_scroll_y(settings_news_sim_obj(0));
        row = lv_obj_get_child(settings_news_sim_obj(0), 11);
        for (uint32_t i = 0; row && i < lv_obj_get_child_cnt(row); i++)
            if (lv_obj_check_type(lv_obj_get_child(row, i), &lv_switch_class)) sw = lv_obj_get_child(row, i);
        lv_obj_clear_state(sw, LV_STATE_CHECKED); lv_event_send(sw, LV_EVENT_VALUE_CHANGED, NULL); pump(10);
        fo_check(sy > 0 && lv_obj_get_scroll_y(settings_news_sim_obj(0)) == sy, "news: the list stays where it was after a switch", "news");
        fo_check(lv_obj_get_child_cnt(settings_news_sim_obj(0)) == 12, "news: twelve feeds, twelve rows", "news");
        extern void open_news_known_modal(lv_event_t * e);
        fo_open(open_news_known_modal);
        fo_check(settings_news_sim_obj(14) && lv_obj_has_state(settings_news_sim_obj(14), LV_STATE_DISABLED),
                 "known feeds: with twelve feeds the Toevoegen buttons are greyed", "news");
        fo_layout("news known feeds, list full");
        screen_settings_close_modals(); pump(10);
        /* eleven feeds: adding the twelfth from the list of known feeds closes the windows for adding, the Feeds tab says "full" */
        settings.news_rss_url[0] = 0;
        for (int i = 0; i < 11; i++) {
            size_t used = strlen(settings.news_rss_url);
            snprintf(settings.news_rss_url + used, sizeof settings.news_rss_url - used, "%shttps://example.org/g%d.xml", i ? "\n" : "", i);
        }
        fo_open(open_news_modal);
        open_news_add_modal(NULL); pump(10);
        lv_event_send(settings_news_sim_obj(3), LV_EVENT_CLICKED, NULL); pump(10);
        lv_event_send(settings_news_sim_obj(14), LV_EVENT_CLICKED, NULL); pump(30);        /* NOS Nieuws: the twelfth */
        fo_check(settings_news_sim_obj(1) == NULL && settings_news_sim_obj(13) == NULL && settings_news_sim_obj(0) != NULL,
                 "news: the twelfth feed closes Bekende feeds and Feed toevoegen", "news");
        fo_check(lv_obj_get_child_cnt(settings_news_sim_obj(0)) == 12, "news: the Feeds tab shows twelve feeds", "news");
        fo_layout("news, tab Feeds, list full");
        snprintf(settings.news_rss_url, sizeof settings.news_rss_url, "https://feeds.nos.nl/nosnieuwsalgemeen");
        fo_open(open_news_add_modal);
        fo_layout("news add");
        lv_textarea_set_text(settings_news_sim_obj(1), "ftp://x");
        lv_event_send(settings_news_sim_obj(4), LV_EVENT_CLICKED, NULL); pump(10);
        fo_check(ui_form_check_get(settings_news_sim_obj(2), 0) == UI_CHECK_BAD && !settings_news_sim_obj(5), "news add: a wrong address is said so, no test starts", "news");
        lv_event_send(settings_news_sim_obj(3), LV_EVENT_CLICKED, NULL); pump(10);
        fo_check(settings_news_sim_obj(13) != NULL, "news add: Kies een bekende feed opens the list of known feeds", "news");
        fo_layout("news known feeds");
        lv_event_send(settings_news_sim_obj(13), LV_EVENT_CLICKED, NULL); pump(5);       /* NU.nl */
        fo_check(strstr(settings.news_rss_url, "https://www.nu.nl/rss/Algemeen") != NULL && settings.news_enabled == 1,
                 "known feeds: Toevoegen adds the feed", "news");
        fo_check(lv_obj_has_flag(settings_news_sim_obj(13), LV_OBJ_FLAG_HIDDEN) && !lv_obj_has_flag(settings_news_sim_obj(15), LV_OBJ_FLAG_HIDDEN),
                 "known feeds: the row says Toegevoegd and the button is gone", "news");
        modal_close(NULL); pump(10);
        fo_check(settings_news_sim_obj(1) != NULL, "known feeds: the X goes back to the add window", "news");
        lv_event_send(settings_news_sim_obj(4), LV_EVENT_CLICKED, NULL); pump(10);
        fo_check(ui_form_check_get(settings_news_sim_obj(2), 0) == UI_CHECK_BAD, "news add: a feed that is in the list already is said so", "news");
        lv_textarea_set_text(settings_news_sim_obj(1), "https://example.invalid/feed.xml");
        lv_event_send(settings_news_sim_obj(4), LV_EVENT_CLICKED, NULL); pump(10);
        fo_check(settings_news_sim_obj(5) != NULL, "news add: Toevoegen on an address not tested opens the test popup", "news");
        fo_layout("news add, test popup");
        /* Stoppen, another address (with a & in it) and Toevoegen at once: the first test still runs, the second waits for it */
        extern void settings_news_sim_stop(void);
        settings_news_sim_stop(); pump(5);
        lv_textarea_set_text(settings_news_sim_obj(1), "http://127.0.0.1:9/feed.xml?a=1&b=2");
        lv_event_send(settings_news_sim_obj(4), LV_EVENT_CLICKED, NULL); pump(10);
        fo_check(settings_news_sim_obj(5) != NULL, "news add: an address with a & is accepted", "news");
        const char * st = "";
        for (int i = 0; i < 900 && settings_news_sim_obj(16); i++) {
            st = lv_label_get_text(settings_news_sim_obj(16));
            if (strncmp(st, "Test", 4)) break;
            usleep(20000); pump(2);
        }
        fo_check(!strcmp(st, tr("Niet gelukt", "Failed")), "news add: a test after Stoppen gives an answer", st);
        screen_settings_close_modals(); pump(20);
        /* Test in the add window, close it, then edit a feed: the answer of that test is not for the edit popup */
        fo_open(open_news_add_modal);
        lv_textarea_set_text(settings_news_sim_obj(1), "http://127.0.0.1:9/other.xml");
        lv_event_send(settings_news_sim_obj(6), LV_EVENT_CLICKED, NULL); pump(1);
        screen_settings_close_modals(); pump(5);
        {
            extern void open_news_edit_modal(int idx);
            extern int settings_news_sim_testing(void);
            fo_open(open_news_modal);
            open_news_edit_modal(0); pump(5);
            for (int i = 0; i < 900 && settings_news_sim_testing(); i++) { usleep(20000); pump(2); }
            pump(10);
            fo_check(settings_news_sim_obj(8) && !lv_label_get_text(settings_news_sim_obj(12))[0], "news edit: the answer of another test does not come here", "news");
            screen_settings_close_modals(); pump(20);
        }
        snprintf(settings.news_rss_url, sizeof settings.news_rss_url, "https://feeds.nos.nl/nosnieuwsalgemeen\nhttps://www.nu.nl/rss/Algemeen");
        fo_open(open_news_modal);
        extern void open_news_edit_modal(int idx);
        open_news_edit_modal(0); pump(10);
        fo_check(settings_news_sim_obj(8) != NULL && lv_obj_has_state(settings_news_sim_obj(10), LV_STATE_DISABLED),
                 "news edit: the popup opens with Toepassen greyed (nothing changed)", "news");
        fo_layout("news edit popup");
        lv_event_send(settings_news_sim_obj(9), LV_EVENT_VALUE_CHANGED, NULL); pump(2);
        fo_check(lv_obj_has_state(settings_news_sim_obj(10), LV_STATE_DISABLED), "news edit: the same address keeps Toepassen greyed", "news");
        lv_textarea_set_text(settings_news_sim_obj(9), "ftp://x"); lv_event_send(settings_news_sim_obj(9), LV_EVENT_VALUE_CHANGED, NULL); pump(2);
        fo_check(!lv_obj_has_state(settings_news_sim_obj(10), LV_STATE_DISABLED), "news edit: a changed address enables Toepassen", "news");
        lv_event_send(settings_news_sim_obj(10), LV_EVENT_CLICKED, NULL); pump(5);
        fo_check(settings_news_sim_obj(8) != NULL && lv_label_get_text(settings_news_sim_obj(12))[0] &&
                 !strncmp(settings.news_rss_url, "https://feeds.nos.nl/nosnieuwsalgemeen", 38),
                 "news edit: a wrong address is said so, the popup stays and the old address stays", "news");
        lv_event_send(settings_news_sim_obj(11), LV_EVENT_CLICKED, NULL); pump(5);
        fo_check(settings_news_sim_obj(8) == NULL, "news edit: Behoud oude URL closes the popup", "news");
        /* the news screen: a list per feed, an article page with Vorige / Volgende and the QR popup */
        extern void news_set_count(int n);
        extern void news_set_item_data(int i, const char * title, const char * link, const char * body, int feed);
        extern void news_set_feed_name(int f, const char * name);
        news_set_feed_name(0, "NOS Nieuws");
        news_set_item_data(0, "Eerste kop", "https://example.org/1", "Tekst een.", 0);
        news_set_item_data(1, "Tweede kop", "https://example.org/2", "Tekst twee.", 0);
        news_set_item_data(2, "Derde kop zonder link", "", "Tekst drie.", 0);
        news_set_count(3);
        nw_sim_article(0, 0); pump(10);
        fo_check(lv_obj_has_state(nw_sim_obj(0), LV_STATE_DISABLED) && !lv_obj_has_state(nw_sim_obj(1), LV_STATE_DISABLED),
                 "article: Vorige is greyed on the first article", "news");
        lv_event_send(nw_sim_obj(1), LV_EVENT_CLICKED, NULL); pump(5);
        fo_check(!strcmp(lv_label_get_text(nw_sim_obj(4)), "Tweede kop") && !lv_obj_has_state(nw_sim_obj(0), LV_STATE_DISABLED),
                 "article: Volgende shows the next article", "news");
        lv_event_send(nw_sim_obj(2), LV_EVENT_CLICKED, NULL); pump(10);
        fo_check(nw_sim_obj(3) != NULL, "article: Lees op je telefoon opens the QR popup", "news");
        lv_event_send(nw_sim_obj(1), LV_EVENT_CLICKED, NULL); pump(5);
        fo_check(lv_obj_has_state(nw_sim_obj(2), LV_STATE_DISABLED), "article: no link, no QR button", "news");
        fo_check(lv_obj_has_flag(nw_sim_obj(9), LV_OBJ_FLAG_HIDDEN), "article: one source, no button to the next", "news");
        nw_modal_dismiss(); pump(20);
        /* the button to the next source: NOS Nieuws > NOS Sport > Tweakers > NOS Nieuws (user request) */
        nw_tap(NULL); pump(10);
        fo_check(lv_obj_has_flag(nw_sim_obj(5), LV_OBJ_FLAG_HIDDEN) && !strcmp(lv_label_get_text(nw_sim_obj(7)), "NOS Nieuws"),
                 "news: one source, its name and no button", "news");
        nw_modal_dismiss(); pump(20);
        sim_news_sources(0);
        nw_tap(NULL); pump(10);
        {
            const char * want[] = { "NOS Nieuws", "NOS Sport", "Tweakers", "NOS Nieuws" };
            const int rows[] = { 12, 3, 5, 12 };          /* source 2 of the 4 has no articles: skipped */
            lv_coord_t x = lv_obj_get_x(nw_sim_obj(5)), w = lv_obj_get_width(nw_sim_obj(5));
            lv_obj_update_layout(nw_sim_obj(5));
            fo_check(lv_obj_get_y(nw_sim_obj(5)) + lv_obj_get_height(nw_sim_obj(5)) <= SY(70), "news: the button is above the list", "news");
            for (int k = 0; k < 4; k++) {
                const char * nx = want[k < 3 ? k + 1 : 1];
                fo_check(!strcmp(lv_label_get_text(nw_sim_obj(7)), want[k]) && !strncmp(lv_label_get_text(nw_sim_obj(6)), nx, strlen(nx)),
                         "news: the source's name, and the next one on the button", want[k]);
                fo_check((int)lv_obj_get_child_cnt(nw_sim_obj(8)) == rows[k] && lv_obj_get_scroll_y(nw_sim_obj(8)) == 0,
                         "news: only this source's articles, from the top", want[k]);
                fo_check(lv_obj_get_x(nw_sim_obj(5)) == x && lv_obj_get_width(nw_sim_obj(5)) == w, "news: the button stays in its place", want[k]);
                lv_obj_scroll_to_y(nw_sim_obj(8), 100, LV_ANIM_OFF);
                if (k < 3) { lv_event_send(nw_sim_obj(5), LV_EVENT_CLICKED, NULL); pump(5); }
            }
            /* an article of NOS Nieuws, then the next source on the article page; the list behind it follows */
            lv_event_send(lv_obj_get_child(nw_sim_obj(8), 1), LV_EVENT_CLICKED, NULL); pump(5);
            fo_check(!strcmp(lv_label_get_text(nw_sim_obj(4)), "NOS Nieuws kop 2"), "article: opened from the list", lv_label_get_text(nw_sim_obj(4)));
            lv_event_send(nw_sim_obj(9), LV_EVENT_CLICKED, NULL); pump(5);
            fo_check(!strcmp(lv_label_get_text(nw_sim_obj(4)), "NOS Sport kop 1") && !strcmp(lv_label_get_text(nw_sim_obj(10)), "NOS Sport")
                     && !strcmp(lv_label_get_text(nw_sim_obj(7)), "NOS Sport"), "article: next source, and the list with it", lv_label_get_text(nw_sim_obj(4)));
        }
        nw_modal_dismiss(); pump(20);
        news_set_count(0);
    }
    fo_open(open_calendar_modal);
    fo_layout("calendar, tab Agenda, nothing yet");
    fo_check(lv_obj_get_child_cnt(settings_calendar_sim_obj(0)) == 1, "no calendars: the list shows only its empty text", "calendar");
    settings_calendar_sim_tab(1); pump(5);
    fo_layout("calendar, tab Meldingen, off");
    fo_check(fo_off(settings_calendar_sim_obj(1)), "notification off: the time choice is dimmed", "calendar");
    {
        lv_obj_t * sw = settings_calendar_sim_obj(2);
        lv_obj_add_state(sw, LV_STATE_CHECKED); lv_event_send(sw, LV_EVENT_VALUE_CHANGED, NULL); pump(5);
        fo_check(settings.calendar_notify_enabled == 1 && !fo_off(settings_calendar_sim_obj(1)), "notification on: the time choice is usable", "calendar");
        settings.calendar_notify_lead_min = 20;           /* not one of the buttons */
    }
    fo_open(open_calendar_modal);
    settings_calendar_sim_tab(1); pump(5);
    fo_check(ui_form_modes_get(settings_calendar_sim_obj(1)) == -1 && settings.calendar_notify_lead_min == 20,
             "a stored time that is not a button is kept until a button is tapped", "calendar");
    ui_form_modes_set(settings_calendar_sim_obj(1), 3);
    lv_event_send(settings_calendar_sim_obj(1), LV_EVENT_VALUE_CHANGED, NULL); pump(5);
    fo_check(settings.calendar_notify_lead_min == 30, "tapping 30 min stores 30", "calendar");
    fo_layout("calendar, tab Meldingen, on");

    snprintf(settings.calendar_ha_entity, sizeof settings.calendar_ha_entity, "calendar.gezin");
    calendar_ics_add("https://example.org/work.ics"); calendar_set_feed_name(1, "Werk"); calendar_set_feed_color(1, 0);
    fo_open(open_calendar_modal);
    fo_check(lv_obj_get_child_cnt(settings_calendar_sim_obj(0)) == 2, "Home Assistant and one link: two rows", "calendar");
    fo_layout("calendar, tab Agenda, two calendars");
    open_cal_add_modal(NULL); pump(30);
    fo_layout("calendar add, Home Assistant not linked");
    lv_textarea_set_text(settings_calendar_sim_obj(4), "not a link");
    settings_calendar_sim_add_ok(); pump(5);
    fo_check(lv_label_get_text(settings_calendar_sim_obj(6))[0] && calendar_ics_count() == 1, "a wrong link: a message and nothing added", "calendar");
    {
        char lng[340] = "https://example.org/";
        while (strlen(lng) < 320) strcat(lng, "abcdefghij");
        fo_check(calendar_ics_add(lng) == CAL_ICS_BAD && calendar_ics_count() == 1, "a link too long to store whole is refused, not cut off", "calendar");
    }
    lv_textarea_set_text(settings_calendar_sim_obj(3), "Club");
    lv_textarea_set_text(settings_calendar_sim_obj(4), "webcal://example.org/club.ics");
    ui_form_colors_set(settings_calendar_sim_obj(5), CAL_COLOR_NONE);
    settings_calendar_sim_add_ok(); pump(30);
    {
        char nm[32]; calendar_feed_name(2, nm, sizeof nm);
        fo_check(calendar_ics_count() == 2 && !strcmp(nm, "Club") && calendar_feed_none(2), "added with a name and Geen", "calendar");
        fo_check(settings.calendar_colors == 0, "choosing Geen does not switch the bars on", "calendar");
        fo_check(lv_obj_get_child_cnt(settings_calendar_sim_obj(0)) == 3, "the window below shows three rows", "calendar");
    }
    open_cal_add_modal(NULL); pump(30);
    lv_textarea_set_text(settings_calendar_sim_obj(4), "https://example.org/blue.ics");
    ui_form_colors_set(settings_calendar_sim_obj(5), 0);
    settings_calendar_sim_add_ok(); pump(30);
    fo_check(settings.calendar_colors == 1 && calendar_feed_color_index(3) == 0, "a chosen colour switches the bars on", "calendar");
    settings.ha_host[0] = 0;
    snprintf(settings.ha_host, sizeof settings.ha_host, "192.168.1.5:8123");
    open_cal_add_modal(NULL); pump(30);
    fo_layout("calendar add, Home Assistant linked");
    fo_check(fo_off(settings_calendar_sim_obj(11)), "a Home Assistant calendar is set: its button is dimmed (one fits)", "calendar");
    fo_open(open_calendar_modal);
    settings.calendar_ha_entity[0] = 0;
    open_cal_add_modal(NULL); pump(30);
    fo_check(!fo_off(settings_calendar_sim_obj(11)), "no Home Assistant calendar: its button is usable", "calendar");
    fo_open(open_calendar_modal);
    open_cal_edit_modal(1); pump(30);
    fo_layout("calendar edit, iCal link");
    fo_check(!strcmp(fo_text(settings_calendar_sim_obj(8)), "https://example.org/work.ics"), "the edit window shows the link", "calendar");
    lv_textarea_set_text(settings_calendar_sim_obj(8), "x y");
    settings_calendar_sim_edit_apply(); pump(5);
    fo_check(lv_label_get_text(settings_calendar_sim_obj(10))[0], "a bad link: a message, the window stays", "calendar");
    lv_textarea_set_text(settings_calendar_sim_obj(7), "Kantoor");
    lv_textarea_set_text(settings_calendar_sim_obj(8), "https://example.org/office.ics");
    ui_form_colors_set(settings_calendar_sim_obj(9), 5);
    settings_calendar_sim_edit_apply(); pump(30);
    {
        char nm[32], u[320]; calendar_feed_name(1, nm, sizeof nm); calendar_ics_get(1, u, sizeof u);
        fo_check(!strcmp(nm, "Kantoor") && !strcmp(u, "https://example.org/office.ics") && calendar_feed_color_index(1) == 5,
                 "Toepassen stores name, link and colour", "calendar");
    }
    settings.calendar_colors = 0;
    open_cal_edit_modal(1); pump(30);
    ui_form_colors_set(settings_calendar_sim_obj(9), -1);
    settings_calendar_sim_edit_apply(); pump(30);
    fo_check(settings.calendar_colors == 0, "Automatisch does not switch the bars on", "calendar");
    settings.calendar_colors = 1;
    snprintf(settings.calendar_ha_entity, sizeof settings.calendar_ha_entity, "calendar.gezin");
    calendar_set_feed_color(0, 2);
    calendar_set_feed_name(0, "Gezin");
    open_cal_edit_modal(0); pump(30);
    fo_layout("calendar edit, Home Assistant");
    fo_check(!strcmp(fo_text(settings_calendar_sim_obj(14)), "calendar.gezin"), "the Home Assistant edit window shows the calendar name", "calendar");
    fo_open(open_calendar_modal);
    settings_calendar_sim_confirm_remove(1); pump(20);
    fo_check(calendar_ics_count() == 3, "the confirm dialog removes nothing by itself", "calendar");
    settings_calendar_sim_remove(1); pump(5);
    fo_check(calendar_ics_count() == 2 && lv_obj_get_child_cnt(settings_calendar_sim_obj(0)) == 3, "removing a link leaves two links and a list of three rows", "calendar");
    settings_calendar_sim_remove(0); pump(5);
    fo_check(!settings.calendar_ha_entity[0] && lv_obj_get_child_cnt(settings_calendar_sim_obj(0)) == 2, "removing Home Assistant empties its entity", "calendar");
    {
        char nm[32]; calendar_feed_name(0, nm, sizeof nm);
        fo_check(calendar_feed_color_index(0) != 2 && !nm[0], "removing Home Assistant drops its colour and name", "calendar");
    }
    {   /* the row's edit button is a pencil, not the word "Aanpassen" */
        lv_obj_t * row = lv_obj_get_child(settings_calendar_sim_obj(0), 0), * pen = NULL;
        for (uint32_t k = 0; row && k < lv_obj_get_child_cnt(row); k++) {
            lv_obj_t * c = lv_obj_get_child(row, k);
            if (lv_obj_check_type(c, &lv_btn_class) && lv_obj_get_child_cnt(c) == 1 &&
                !strcmp(lv_label_get_text(lv_obj_get_child(c, 0)), LV_SYMBOL_EDIT)) pen = c;
        }
        fo_check(pen != NULL, "each row has a pencil button", "calendar");
    }
    {   /* the list grows downwards: 8 links and Home Assistant are 9 rows, the window does not scroll */
        settings.ha_host[0] = 'h'; settings.ha_host[1] = 0;
        snprintf(settings.calendar_ha_entity, sizeof settings.calendar_ha_entity, "calendar.gezin");
        for (int k = 0; calendar_ics_count() < 8 && k < 20; k++) {
            char u[64]; snprintf(u, sizeof u, "https://example.org/grow%d.ics", k);
            calendar_ics_add(u);
        }
        fo_open(open_calendar_modal);
        lv_obj_t * l = settings_calendar_sim_obj(0);
        lv_obj_update_layout(l);
        fo_check(lv_obj_get_child_cnt(l) == 9, "8 links and Home Assistant: 9 rows", "calendar");
        fo_check(lv_obj_get_scroll_bottom(l) <= 0, "the list shows all 9 rows itself (it grew, it does not scroll)", "calendar");
        lv_obj_t * body = lv_obj_get_child(cur_modal, 0);
        lv_obj_update_layout(body);
        fo_check(lv_obj_get_scroll_bottom(body) <= 0, "with 9 rows the window still does not scroll (only its tab does)", "calendar");
        if (dir) { char p[300]; snprintf(p, sizeof p, "%s/formstest_calendar_9.ppm", dir); dump_ppm(p); }
        while (calendar_ics_count() > 0) calendar_ics_remove(1);
        settings.calendar_ha_entity[0] = 0;
    }
    {   /* the X of Agenda toevoegen / aanpassen: asks when something was filled in or changed; a second X closes */
        extern lv_obj_t * ask_dlg;
        int pages;
        fo_open(open_calendar_modal);
        open_cal_add_modal(NULL); pump(30);
        lv_event_send(ct_top_x(&pages), LV_EVENT_CLICKED, NULL); pump(20);
        ct_top_x(&pages);
        fo_check(pages == 1 && !ask_dlg, "Agenda toevoegen, nothing filled in: the X closes at once", "calendar");
        open_cal_add_modal(NULL); pump(30);
        lv_textarea_set_text(settings_calendar_sim_obj(3), "Werk");
        lv_event_send(ct_top_x(&pages), LV_EVENT_CLICKED, NULL); pump(20);
        ct_top_x(&pages);
        fo_check(pages == 2 && ask_dlg != NULL, "a name filled in: the X asks first", "calendar");
        if (dir) { char p[300]; snprintf(p, sizeof p, "%s/formstest_calendar_ask.ppm", dir); dump_ppm(p); }
        lv_area_t xa; lv_obj_get_coords(ct_top_x(NULL), &xa);
        lv_obj_t * hit = lv_indev_search_obj(lv_layer_top(), &(lv_point_t){ (xa.x1 + xa.x2) / 2, (xa.y1 + xa.y2) / 2 });
        fo_check(hit == ct_top_x(NULL) || (hit && lv_obj_get_parent(hit) == ct_top_x(NULL)),
                 "while the question is up, the X is on top and can be tapped", "calendar");
        lv_event_send(ct_top_x(&pages), LV_EVENT_CLICKED, NULL); pump(20);
        ct_top_x(&pages);
        fo_check(pages == 1 && calendar_ics_count() == 0, "the X again closes without adding", "calendar");
        calendar_ics_add("https://example.org/edit.ics");
        fo_open(open_calendar_modal);
        open_cal_edit_modal(1); pump(30);
        lv_event_send(ct_top_x(&pages), LV_EVENT_CLICKED, NULL); pump(20);
        ct_top_x(&pages);
        fo_check(pages == 1, "Agenda aanpassen, nothing changed: the X closes at once", "calendar");
        open_cal_edit_modal(1); pump(30);
        ui_form_colors_set(settings_calendar_sim_obj(9), 3);
        lv_event_send(ct_top_x(&pages), LV_EVENT_CLICKED, NULL); pump(20);
        ct_top_x(&pages);
        fo_check(pages == 2 && ask_dlg != NULL, "a colour changed: the X asks first", "calendar");
        lv_obj_t * stay = lv_obj_get_child(lv_obj_get_child(ask_dlg, 0), 2);   /* the dialog's left button */
        lv_event_send(stay, LV_EVENT_CLICKED, NULL); pump(20);
        ct_top_x(&pages);
        fo_check(pages == 2 && !ask_dlg && ui_form_colors_get(settings_calendar_sim_obj(9)) == 3,
                 "'Verder met aanpassen' keeps the window and the choice", "calendar");
        screen_settings_close_modals(); pump(20);
        while (calendar_ics_count() > 0) calendar_ics_remove(1);
    }
    settings.ha_host[0] = 0; settings.calendar_ics_url[0] = 0; settings.calendar_feed_style[0] = 0;
    settings.calendar_ha_entity[0] = 0; settings.calendar_colors = 0; settings.calendar_notify_enabled = 0;
    settings.calendar_notify_lead_min = 15;

    /* ---- Afval: the list of collectors (waste_providers.c), the window, the chooser, the dim-screen choices ---- */
    {
        static const char * J =
            "{\"plugins\":[\n"
            "{\"friendlyName\":\"Alleen extra datums\", \"provider\":\"0\", \"data\": [], \"info\":\"Alleen extra datums\"},\n"
            "{\"friendlyName\":\"mijnafvalwijzer.nl\", \"provider\":\"1\", \"data\": [\"zipcode\",\"housenr\"], \"info\":\"Plugin voor postcode\"},\n"
            "{\"friendlyName\":\"prezero.nl\", \"provider\":\"3\", \"data\": [\"ICSId\"], \"info\":\"Plugin voor het kalender nummer\"},\n"
            "{\"friendlyName\":\"katwijk.nl\", \"provider\":\"5\", \"data\": [], \"info\":\"Vul de URL achter de tag 'ICSUrl' in het bestand in\"},\n"
            "{\"friendlyName\":\"iok.be\", \"provider\":\"9\", \"data\": [], \"info\":\"Kopieer waste_calendar.ics naar de Toon\"},\n"
            "{\"friendlyName\":\"limburg.net\", \"provider\":\"10\", \"data\": [\"city\",\"streetName\"], \"info\":\"Plaats en straat\"},\n"
            "{\"friendlyName\":\"overige gemeentes\", \"provider\":\"33\", \"data\": [\"zipcode\",\"housenr\"], \"info\":\"Generiek\"},\n"
            "{\"friendlyName\":\"almere.nl\", \"provider\":\"38\", \"data\": [\"zipcode\",\"housenr\"], \"info\":\"Plugin voor postcode\"}\n"
            "]}\n";
        setenv("WASTE_PROV_NO_NET", "1", 1);                    /* no download thread in the test */
        fo_check(waste_prov_parse(J) == 8, "the plugin list: eight collectors parsed", "waste");
        {
            const lv_font_t * fs[7] = { &lv_font_montserrat_12, &lv_font_montserrat_14, &lv_font_montserrat_16, &lv_font_montserrat_18,
                                        &lv_font_montserrat_20, &lv_font_montserrat_22, &lv_font_montserrat_24 };
            int ok = 1;
            for (int i = 0; i < 7; i++) {
                lv_font_glyph_dsc_t d;
                if (!lv_font_get_glyph_dsc(fs[i], &d, 0xEB, 0) || d.box_w == 0) ok = 0;      /* e with a diaeresis: \"Bestand kopieren\" */
            }
            fo_check(ok, "the letter e with a diaeresis is in the Montserrat fonts of 12 to 24 px (lvgl patch 0006)", "waste");
        }
        fo_check(!strcmp(waste_prov_get(0)->id, "33") && !strcmp(waste_prov_get(7)->id, "0"),
                 "sorted: overige gemeentes first, Alleen extra datums last", "waste");
        fo_check(waste_prov_get(waste_prov_find("3"))->flags == WPF_ICSID && waste_prov_get(waste_prov_find("1"))->flags == WPF_ZIP &&
                 waste_prov_get(waste_prov_find("10"))->flags == WPF_CITY, "the fields each collector asks for", "waste");
        fo_check(waste_prov_get(waste_prov_find("5"))->kind == WPK_LINKFILE && waste_prov_get(waste_prov_find("9"))->kind == WPK_COPYFILE &&
                 waste_prov_get(waste_prov_find("0"))->kind == WPK_EXTRA, "a link in a file, a file to copy, extra dates", "waste");
        fo_check(waste_prov_group(waste_prov_get(waste_prov_find("1"))) == 0 && waste_prov_group(waste_prov_get(waste_prov_find("3"))) == 1 &&
                 waste_prov_group(waste_prov_get(waste_prov_find("10"))) == 2, "the filter groups", "waste");

        settings.waste_plugin[0] = 0; settings.waste_postcode[0] = 0; settings.waste_housenr[0] = 0; settings.waste_icsid[0] = 0;
        settings.waste_street[0] = 0; settings.waste_city[0] = 0; settings.waste_ics_url[0] = 0;
        settings.show_dim_waste = 1; settings.dim_waste_lead_days = 2; settings.dim_waste_hour = 18;
        g_dim_blocks[DB_WASTE].visible = 1;
        fo_open(open_waste_modal);
        fo_layout("waste, tab Afvalkalender, postcode");
        fo_check(!lv_obj_has_flag(lv_obj_get_child(cur_modal, 0), LV_OBJ_FLAG_SCROLLABLE), "the Afval window: the page does not scroll", "waste");
        fo_check(settings_waste_sim_obj(0) && settings_waste_sim_obj(2) && settings_waste_sim_obj(3) && !settings_waste_sim_obj(4) &&
                 !settings_waste_sim_obj(7), "no plugin set: overige gemeentes with postcode and house number only", "waste");
        settings_waste_sim_apply(); pump(5);
        fo_check(lv_label_get_text(settings_waste_sim_obj(1))[0] && !settings.waste_postcode[0], "an empty postcode: a message and nothing saved", "waste");
        lv_textarea_set_text(settings_waste_sim_obj(2), "12 34ab");
        lv_textarea_set_text(settings_waste_sim_obj(3), "7");
        settings_waste_sim_apply(); pump(5);
        fo_check(!strcmp(settings.waste_postcode, "1234AB") && !strcmp(settings.waste_housenr, "7") && !strcmp(settings.waste_plugin, "33"),
                 "Opslaan stores the postcode (upper case, no spaces), the number and the plugin", "waste");
        fo_check(waste_fetch_status.fetching == 1, "Opslaan asks for a fetch: the status shows it is busy", "waste");
        settings_waste_sim_status(); pump(5);
        fo_check(!strcmp(lv_label_get_text(settings_waste_sim_obj(16)), tr("Ophalen...", "Fetching...")), "status: Ophalen...", "waste");
        waste_fetch_status.fetching = 0; waste_fetch_status.last_result = 2; settings_waste_sim_status();
        fo_check(strstr(lv_label_get_text(settings_waste_sim_obj(16)), tr("mislukt", "failed")) != NULL, "status: a failed fetch says so", "waste");
        waste_fetch_status.last_result = 1; waste_fetch_status.last_ok_epoch = (long)time(NULL); settings_waste_sim_status();
        fo_check(strstr(lv_label_get_text(settings_waste_sim_obj(16)), tr("Bijgewerkt", "Updated")) != NULL, "status: Bijgewerkt (when) after a good fetch", "waste");
        waste_fetch_status.last_result = 0;

        settings_waste_sim_picker(); pump(30);
        fo_layout("waste chooser, all");
        fo_check(!lv_obj_has_flag(lv_obj_get_child(cur_modal, 0), LV_OBJ_FLAG_SCROLLABLE) && lv_obj_has_flag(settings_waste_sim_obj(14), LV_OBJ_FLAG_SCROLLABLE),
                 "the chooser: the page does not scroll, only the list does", "waste");
        fo_check(ui_form_picklist_count(settings_waste_sim_obj(14)) == 7, "the chooser lists the 7 collectors (extra dates is the own link)", "waste");
        ui_form_modes_set(settings_waste_sim_obj(13), 1);
        lv_event_send(settings_waste_sim_obj(13), LV_EVENT_VALUE_CHANGED, NULL); pump(5);
        fo_check(ui_form_picklist_count(settings_waste_sim_obj(14)) == 3, "filter Postcode: three collectors", "waste");
        ui_form_modes_set(settings_waste_sim_obj(13), 3);
        lv_event_send(settings_waste_sim_obj(13), LV_EVENT_VALUE_CHANGED, NULL); pump(5);
        fo_check(ui_form_picklist_count(settings_waste_sim_obj(14)) == 3, "filter Andere: place and street, a link in a file, a file to copy", "waste");
        ui_form_modes_set(settings_waste_sim_obj(13), 0);
        lv_event_send(settings_waste_sim_obj(13), LV_EVENT_VALUE_CHANGED, NULL); pump(5);
        lv_textarea_set_text(settings_waste_sim_obj(12), "ALM"); pump(5);
        fo_check(ui_form_picklist_count(settings_waste_sim_obj(14)) == 1, "searching 'ALM' finds almere.nl only (any case)", "waste");
        lv_textarea_set_text(settings_waste_sim_obj(12), "zzz"); pump(5);
        fo_check(ui_form_picklist_count(settings_waste_sim_obj(14)) == 0, "nothing found: an empty list", "waste");
        lv_textarea_set_text(settings_waste_sim_obj(12), ""); pump(5);
        fo_check(settings_waste_sim_letter('m', 'p') == waste_prov_find("1"), "letter M-P jumps to mijnafvalwijzer.nl (not to the pinned overige gemeentes)", "waste");
        fo_check(settings_waste_sim_letter('t', 'z') == waste_prov_find("3"), "letter T-Z: nothing starts there, it goes to the last row", "waste");
        fo_check(settings_waste_sim_letter('b', 'c') == waste_prov_find("9"), "letter B-C: nothing starts there, it goes to the next row (iok.be)", "waste");
        ui_form_modes_set(settings_waste_sim_obj(13), 4);
        lv_event_send(settings_waste_sim_obj(13), LV_EVENT_VALUE_CHANGED, NULL); pump(5);
        fo_check(lv_obj_has_flag(settings_waste_sim_obj(14), LV_OBJ_FLAG_HIDDEN) && !lv_obj_has_flag(settings_waste_sim_obj(17), LV_OBJ_FLAG_HIDDEN),
                 "filter Eigen link: the list is replaced by the explanation and a button", "waste");
        fo_layout("waste chooser, own link");
        lv_textarea_set_text(settings_waste_sim_obj(12), "alm"); pump(5);
        fo_check(!lv_obj_has_flag(settings_waste_sim_obj(14), LV_OBJ_FLAG_HIDDEN) && ui_form_picklist_count(settings_waste_sim_obj(14)) == 1,
                 "typing in the search field brings the list back", "waste");
        lv_textarea_set_text(settings_waste_sim_obj(12), ""); pump(5);
        settings_waste_sim_choose(waste_prov_find("3")); pump(30);
        fo_layout("waste, calendar number");
        fo_check(!strcmp(settings_waste_sim_sel(), "3") && settings_waste_sim_obj(4) && !settings_waste_sim_obj(2) && !settings_waste_sim_obj(7),
                 "prezero.nl: only the calendar number (and the steps)", "waste");
        settings_waste_sim_apply(); pump(5);
        fo_check(lv_label_get_text(settings_waste_sim_obj(1))[0] && strcmp(settings.waste_plugin, "3") != 0, "an empty calendar number: a message, plugin unchanged", "waste");
        lv_textarea_set_text(settings_waste_sim_obj(4), "1234567890123456");
        settings_waste_sim_apply(); pump(5);
        fo_check(!strcmp(settings.waste_plugin, "3") && !strcmp(settings.waste_icsid, "1234567890123456"), "the calendar number and the plugin are stored", "waste");
        settings_waste_sim_picker(); pump(30);
        settings_waste_sim_choose(waste_prov_find("10")); pump(30);
        fo_layout("waste, place and street");
        fo_check(settings_waste_sim_obj(5) && settings_waste_sim_obj(6) && !settings_waste_sim_obj(2), "limburg.net: place and street", "waste");
        settings_waste_sim_picker(); pump(30);
        settings_waste_sim_choose(waste_prov_find("9")); pump(30);
        fo_layout("waste, a file to copy");
        fo_check(!settings_waste_sim_obj(2) && !settings_waste_sim_obj(4) && !settings_waste_sim_obj(5) && !settings_waste_sim_obj(7),
                 "iok.be: no fields, its own explanation", "waste");
        settings_waste_sim_picker(); pump(30);
        settings_waste_sim_choose_own(); pump(30);
        fo_layout("waste, own calendar link");
        fo_check(settings_waste_sim_obj(7) && !settings_waste_sim_obj(2), "the own link: one field for the link", "waste");
        lv_textarea_set_text(settings_waste_sim_obj(7), "not a link");
        settings_waste_sim_apply(); pump(5);
        fo_check(lv_label_get_text(settings_waste_sim_obj(1))[0] && strcmp(settings.waste_plugin, "0") != 0, "a wrong link: a message, nothing changed", "waste");
        lv_textarea_set_text(settings_waste_sim_obj(7), "webcal://example.org/afval.ics");
        settings_waste_sim_apply(); pump(5);
        fo_check(!strcmp(settings.waste_plugin, "0") && !strcmp(settings.waste_ics_url, "https://example.org/afval.ics"),
                 "the own link is stored as https:// and the plugin is 0", "waste");
        fo_open(open_waste_modal);
        fo_check(settings_waste_sim_obj(7) && !strcmp(fo_text(settings_waste_sim_obj(7)), "https://example.org/afval.ics"),
                 "reopened: plugin 0 shows the own link again", "waste");

        settings_waste_sim_tab(2); pump(5);
        fo_layout("waste, tab Meldingen ophaaldag");
        fo_check(ui_form_modes_get(settings_waste_sim_obj(8)) == 2 && ui_form_modes_get(settings_waste_sim_obj(9)) == 1 &&
                 ui_form_stepper_get(settings_waste_sim_obj(10)) == 18, "2 days ahead, 18:00: Dagen vooraf, 2, the hour at 18", "waste");
        fo_check(!fo_off(settings_waste_sim_obj(9)), "Dagen vooraf: the day buttons are usable", "waste");
        lv_obj_t * st = settings_waste_sim_obj(8);
        lv_event_send(lv_obj_get_child(st, 0), LV_EVENT_CLICKED, NULL); pump(5);
        fo_check(settings.show_dim_waste == 0 && fo_off(settings_waste_sim_obj(9)) && fo_off(settings_waste_sim_obj(10)),
                 "Nooit: not shown, the days and the hour are dimmed", "waste");
        lv_event_send(lv_obj_get_child(st, 1), LV_EVENT_CLICKED, NULL); pump(5);
        fo_check(settings.show_dim_waste == 1 && settings.dim_waste_lead_days == 0 && fo_off(settings_waste_sim_obj(9)) &&
                 !fo_off(settings_waste_sim_obj(10)), "Altijd: lead 0, the days dimmed, the hour usable", "waste");
        lv_event_send(lv_obj_get_child(st, 2), LV_EVENT_CLICKED, NULL); pump(5);
        fo_check(settings.show_dim_waste == 1 && settings.dim_waste_lead_days == 2 && !fo_off(settings_waste_sim_obj(9)),
                 "Dagen vooraf: 2 days by default, the days usable", "waste");
        lv_event_send(lv_obj_get_child(settings_waste_sim_obj(9), 4), LV_EVENT_CLICKED, NULL); pump(5);
        fo_check(settings.dim_waste_lead_days == 5, "tapping 5 stores 5 days", "waste");
        settings_waste_sim_hour_step(2); pump(5);
        fo_check(settings.dim_waste_hour == 20, "+ twice: the hour 20 is stored", "waste");
        settings_waste_sim_hour_step(-1); pump(5);
        fo_check(settings.dim_waste_hour == 19, "- once: 19", "waste");
        settings_waste_sim_hour_step(4); pump(5);
        fo_check(settings.dim_waste_hour == 23, "+ four times from 19: 23", "waste");
        settings_waste_sim_hour_step(1); pump(5);
        fo_check(settings.dim_waste_hour == 0, "+ past 23 wraps to 00", "waste");
        settings_waste_sim_hour_step(-1); pump(5);
        fo_check(settings.dim_waste_hour == 23, "- past 00 wraps to 23", "waste");
        settings.dim_waste_hour = 20; ui_form_stepper_set(settings_waste_sim_obj(10), 20);
        g_dim_blocks[DB_WASTE].visible = 0;
        fo_open(open_waste_modal); settings_waste_sim_tab(2); pump(5);
        fo_layout("waste, tab Meldingen ophaaldag, block missing");
        fo_check(fo_off(settings_waste_sim_obj(8)) && fo_off(settings_waste_sim_obj(9)) && fo_off(settings_waste_sim_obj(10)),
                 "the Waste block is not on the dim screen: everything is dimmed, with a note and a button", "waste");
        g_dim_blocks[DB_WASTE].visible = 1;

        /* tab Mijn bakken: the kinds of the calendar; off = gone from waste_state, so from every screen */
        {
            char d[4][16];
            for (int i = 0; i < 4; i++) {
                time_t t = time(NULL) + (i + 1) * 86400L;
                struct tm tm; localtime_r(&t, &tm);
                strftime(d[i], sizeof d[i], "%Y-%m-%d", &tm);
            }
            waste_event_t cal[6]; memset(cal, 0, sizeof cal);
            static const struct { int day; const char * lbl; } c[6] = {
                { 0, "Papier" }, { 0, "GFT" }, { 1, "Restafval" }, { 2, "PMD" }, { 3, "Kerstbomen" }, { 3, "GFT" } };
            for (int i = 0; i < 6; i++) {
                snprintf(cal[i].date, sizeof cal[i].date, "%s", d[c[i].day]);
                snprintf(cal[i].label, sizeof cal[i].label, "%s", c[i].lbl);
            }
            settings.waste_hidden[0] = 0;
            waste_sim_calendar(NULL, 0);
            fo_open(open_waste_modal); settings_waste_sim_tab(1); pump(5);
            fo_layout("waste, tab Mijn bakken, no calendar");
            fo_check(!settings_waste_sim_bin(0), "no calendar: no bins, only a line of text", "waste");
            waste_sim_calendar(cal, 6);
            settings_waste_sim_poll(); pump(5);
            fo_layout("waste, tab Mijn bakken");
            fo_check(settings_waste_sim_bin(4) && !settings_waste_sim_bin(5), "the calendar comes in: five bins", "waste");
            int on = 0;
            for (int i = 0; i < 5; i++) on += lv_obj_has_state(settings_waste_sim_bin(i), LV_STATE_CHECKED) ? 1 : 0;
            fo_check(on == 5, "all bins start on", "waste");
            lv_obj_t * paper = settings_waste_sim_bin(3);              /* by name: GFT, Kerstbomen, PMD, Papier, Restafval */
            lv_obj_clear_state(paper, LV_STATE_CHECKED); lv_event_send(paper, LV_EVENT_VALUE_CHANGED, NULL); pump(5);
            fo_check(!strcmp(settings.waste_hidden, "Papier"), "Papier off: stored by its name", "waste");
            waste_pickup_t pk[WASTE_TYPES];
            fo_check(waste_next_n_windowed(365, pk, WASTE_TYPES) == 4 && !strcmp(pk[0].labels, "GFT"),
                     "tomorrow had Papier and GFT: only GFT is left", "waste");
            fo_check(waste_get_dim_pickup(&pk[0], 0, 18) == 1 && !strcmp(pk[0].labels, "GFT"), "the dim screen: only GFT", "waste");
            fo_check(waste_state.event_count == 5, "the Afval screen: one pickup less", "waste");
            for (int i = 0; i < 5; i++) {
                lv_obj_t * b = settings_waste_sim_bin(i);
                lv_obj_clear_state(b, LV_STATE_CHECKED); lv_event_send(b, LV_EVENT_VALUE_CHANGED, NULL);
            }
            pump(5);
            fo_layout("waste, tab Mijn bakken, all off");
            fo_check(waste_get_dim_pickup(&pk[0], 0, 18) == 0 && waste_state.event_count == 0, "all off: no icon, no pickups", "waste");
            fo_open(open_waste_modal); settings_waste_sim_tab(1); pump(5);
            fo_check(settings_waste_sim_bin(4) && !lv_obj_has_state(settings_waste_sim_bin(4), LV_STATE_CHECKED),
                     "opened again: the bins are still listed, and off", "waste");
            for (int i = 0; i < 5; i++) {
                lv_obj_t * b = settings_waste_sim_bin(i);
                lv_obj_add_state(b, LV_STATE_CHECKED); lv_event_send(b, LV_EVENT_VALUE_CHANGED, NULL);
            }
            fo_check(!settings.waste_hidden[0] && waste_state.event_count == 6, "all on again: everything is back", "waste");
        }

        snprintf(settings.waste_plugin, sizeof settings.waste_plugin, "33");
        waste_prov_parse("");                                      /* the list is not available */
        fo_open(open_waste_modal);
        fo_layout("waste, list not available");
        fo_check(settings_waste_sim_obj(0) != NULL, "no list: the card still shows the stored collector, with a retry button", "waste");
        fo_check(!fo_off(settings_waste_sim_obj(0)), "no list and not loading: not greyed, it is a failure not a wait", "waste");
        waste_prov_test_busy(1);                                   /* a download is running */
        fo_open(open_waste_modal);
        fo_layout("waste, loading the list");
        fo_check(fo_off(settings_waste_sim_obj(0)), "no list yet, loading: the page is greyed", "waste");
        settings_waste_sim_status(); pump(5);
        fo_check(!strcmp(lv_label_get_text(settings_waste_sim_obj(16)), tr("Afvalverwerkers laden...", "Loading collectors...")),
                 "no list yet, loading: the status says so (with a spinner)", "waste");
        waste_prov_test_busy(0);
        waste_prov_test_deliver(J);                                /* the thread is done */
        settings_waste_sim_poll(); pump(10);
        fo_check(waste_prov_count() == 8 && settings_waste_sim_obj(0) && !fo_off(settings_waste_sim_obj(0)),
                 "the list arrives: the page rebuilds and is usable", "waste");
        waste_prov_parse(J);
        settings.waste_plugin[0] = 0; settings.waste_ics_url[0] = 0; settings.waste_icsid[0] = 0; settings.waste_postcode[0] = 0;
        settings.waste_housenr[0] = 0; settings.show_dim_waste = 0; settings.dim_waste_lead_days = 0; settings.dim_waste_hour = 18;
    }

    /* ---- Display (Scherm) ---- */
    settings.auto_dim_enabled = 0; settings.auto_dim_seconds = 30;
    settings.auto_home_enabled = 1; settings.auto_home_seconds = 77;      /* 77 s is not one of the buttons */
    settings.active_brightness = 700; settings.dim_brightness = 200;
    settings.show_dim_bars = 1; settings.dim_elec_max_kwh = 30; settings.auto_brightness = 0;
    fo_open(open_display_modal);
    for (int t = 0; t < 5; t++) {
        char v[40]; snprintf(v, sizeof v, "display, tab %d", t);
        settings_display_sim_tab(t); pump(5);
        fo_layout(v);
    }
    settings_display_sim_tab(1); pump(5);
    fo_check(fo_off(settings_display_sim_obj(1)), "auto-dim off: the idle times are dimmed and disabled", "display");
    fo_check(!fo_off(settings_display_sim_obj(3)), "return home on: its times are usable", "display");
    fo_check(lv_slider_get_value(settings_display_sim_obj(4)) == 6, "active 70 %: the slider stands on stop 6", "display");
    fo_check(lv_slider_get_value(settings_display_sim_obj(5)) == 3, "dim 20 %: the slider stands on stop 3 (5 to 50 %)", "display");
    fo_check(settings.auto_home_seconds == 77, "a stored time that is not a button is kept until a button is tapped", "display");
    settings_display_sim_click(0);                 /* auto-dim on */
    pump(5);
    fo_check(settings.auto_dim_enabled == 1 && !fo_off(settings_display_sim_obj(1)), "auto-dim on: stored, the idle times are usable", "display");
    settings_display_sim_choice(1, 3);             /* 1 min */
    fo_check(settings.auto_dim_seconds == 60, "idle time button 1 min: 60 s stored", "display");
    settings_display_sim_choice(3, 5);             /* 10 min */
    fo_check(settings.auto_home_seconds == 600, "return-home button 10 min: 600 s stored", "display");
    settings_display_sim_stops(4, 2);
    fo_check(settings.active_brightness == 300, "active brightness stop 2: 300 stored", "display");
    settings_display_sim_stops(5, 3);
    fo_check(settings.dim_brightness == 200, "dim brightness stop 3 (20 %): 200 stored", "display");
    settings_display_sim_stops(5, 9);
    fo_check(settings.dim_brightness == 500, "dim brightness last stop (50 %): 500 stored", "display");
    settings_display_sim_stops(5, 0);
    fo_check(settings.dim_brightness == 50, "dim brightness first stop (5 %): 50 stored", "display");
#ifdef TOON1
    fo_check(fo_off(settings_display_sim_obj(6)), "Toon 1: Automatisch is greyed (no light sensor)", "display");
#else
    settings_display_sim_click(6);                 /* Automatisch on */
    pump(5);
    fo_check(settings.auto_brightness == 1 && !fo_off(settings_display_sim_obj(4)), "Automatisch on: the active brightness stays usable (it is the top of the range)", "display");
    settings_display_sim_click(6);
    pump(5);
    fo_check(settings.auto_brightness == 0 && !fo_off(settings_display_sim_obj(4)), "Automatisch off: the active brightness is usable", "display");
    fo_check(settings.auto_brightness == 0, "Automatisch off: stored", "display");
#endif
    settings_display_sim_tab(3); pump(5);
    settings_display_sim_click(7);                 /* usage bars off */
    pump(5);
    fo_check(settings.show_dim_bars == 0 && fo_off(settings_display_sim_obj(8)) && fo_off(settings_display_sim_obj(9)),
             "usage bars off: vertical and the scale are greyed", "display");
    fo_check(fo_off(settings_display_sim_obj(12)), "usage bars off: the gas scale is greyed too", "display");
    fo_check(fo_off(settings_display_sim_obj(15)), "usage bars off: the line for the average is greyed too", "display");
    settings_display_sim_click(7);
    pump(5);
    fo_check(settings.show_dim_bars == 1 && !fo_off(settings_display_sim_obj(9)), "usage bars on: the scale is usable", "display");
    if (dir) { char p[300]; snprintf(p, sizeof p, "%s/formstest_display_usage.ppm", dir); pump(40); dump_ppm(p); }
    {   int was = settings.dim_avg_mark;
        for (int k = 1; k <= 2; k++) {
            settings_display_sim_click(15); pump(5);
            int now = settings.dim_avg_mark;
            fo_check(now == (k == 1 ? !was : was), "the line for the average: a tap switches it", "display");
            settings.dim_avg_mark = !now; settings_load();
            fo_check(settings.dim_avg_mark == now, "the line for the average: kept in the settings file", "display");
        }
    }
    settings_display_sim_tab(4); pump(5);          /* Schalen */
    settings_display_sim_choice(9, 7);             /* 100 kWh */
    fo_check(settings.dim_elec_max_kwh == 100, "scale button 100 kWh: 100 stored", "display");
    {   /* the stored value is lit (5 m³ on a fresh data dir; a second run in the same dir keeps 30) */
        static const int gk[8] = { 3, 5, 8, 10, 15, 20, 25, 30 };
        int want = -1;
        for (int i = 0; i < 8; i++) if (gk[i] == settings.dim_gas_max_m3) want = i;
        fo_check(want >= 0 && ui_form_modes_get(settings_display_sim_obj(12)) == want, "gas scale: the stored value is lit", "display");
    }
    settings_display_sim_choice(12, 7);            /* 30 m³ */
    fo_check(settings.dim_gas_max_m3 == 30, "gas scale button 30 m³: 30 stored", "display");
    /* Elektra aansluiting: nothing lit until chosen, counts as 1x35 A (8050 W) */
    fo_check(settings.elec_max_w == 0 && ui_form_modes_get(settings_display_sim_obj(10)) == -1 && energy_full_w() == 8050.0f,
             "connection not chosen: no button lit, full scale 8050 W (1x35 A)", "display");
    if (dir) { char p[300]; snprintf(p, sizeof p, "%s/formstest_display_elec_none.ppm", dir); dump_ppm(p); }
    fo_check(strstr(lv_label_get_text(settings_display_sim_obj(11)), "8,05 kW") != NULL, "connection not chosen: the line says full bar at 8,05 kW", "display");
    settings_display_sim_choice(10, 0);
    fo_check(strstr(lv_label_get_text(settings_display_sim_obj(11)), "5,75 kW") != NULL, "connection 1x25 A: the line says 5,75 kW", "display");
    fo_check(settings.elec_max_w == 5750 && energy_full_w() == 5750.0f, "connection 1x25 A: 5750 W stored and used", "display");
    fo_check(!fo_off(settings_display_sim_obj(10)), "connection stays usable when the usage bars are on", "display");
    settings_display_sim_choice(10, 6);
    fo_check(settings.elec_max_w == 55200, "connection 3x80 A: 55200 W stored", "display");
    settings_display_sim_choice(10, 5);
    fo_check(settings.elec_max_w == 43470, "connection 3x63 A: 43470 W stored", "display");
    settings_display_sim_choice(10, 2);
    fo_check(settings.elec_max_w == 17250 && ui_form_modes_get(settings_display_sim_obj(10)) == 2, "connection 3x25 A: 17250 W stored and lit", "display");
    fo_check(strstr(lv_label_get_text(settings_display_sim_obj(11)), "17,25 kW") != NULL, "connection 3x25 A: the line says 17,25 kW", "display");
    settings_display_sim_choice(10, 4);
    fo_check(strstr(lv_label_get_text(settings_display_sim_obj(11)), "34,5 kW") != NULL, "connection 3x50 A: the line says 34,5 kW (no trailing zero)", "display");
    settings_display_sim_choice(10, 2);
    pump(5);
    if (dir) { char p[300]; snprintf(p, sizeof p, "%s/formstest_display_elec_3x25.ppm", dir); dump_ppm(p); }
    settings.elec_max_w = 5750;                    /* 1x25 A for the bar maths */
    settings.dim_power_full_w = 0;                 /* "Volle balk stroom nu" = the connection (a run before may have saved another) */
    fo_check(energy_bar_ratio(0) == 0.0f && energy_bar_ratio(-300) == 0.0f, "bar: 0 W and feed-in give an empty bar", "display");
    fo_check(energy_bar_ratio(250) > 0.20f && energy_bar_ratio(250) < 0.22f, "bar: 250 W on 1x25 A is about 21 % (not 4 %)", "display");
    fo_check(energy_bar_ratio(100) > 0.12f && energy_bar_ratio(100) < 0.14f, "bar: 100 W on 1x25 A is about 13 %", "display");
    fo_check(energy_bar_ratio(5750) == 1.0f && energy_bar_ratio(99999) == 1.0f, "bar: full at the maximum and never above", "display");
    fo_check(energy_bar_ratio(1437.5f) > 0.49f && energy_bar_ratio(1437.5f) < 0.51f, "bar: a quarter of the maximum is half the bar (square root)", "display");
    fo_check(energy_bar_zone(3449) == 0 && energy_bar_zone(3451) == 1, "colour: orange from 60 % of the maximum", "display");
    fo_check(energy_bar_zone(4886) == 1 && energy_bar_zone(4888) == 2 && energy_bar_zone(9000) == 2, "colour: red from 85 % of the maximum", "display");
    fo_check(energy_bar_lit(0, 12) == 0 && energy_bar_lit(-50, 12) == 0 && energy_bar_lit(5750, 12) == 12 && energy_bar_lit(99999, 12) == 12,
             "segments: none at 0 W and feed-in, all 12 at the maximum and never more", "display");
    settings.elec_max_w = 55200;
    fo_check(energy_bar_lit(20, 12) == 0 && energy_bar_lit(50, 12) == 1,
             "3x80 A: under 50 W no segment, from 50 W at least one", "display");
    fo_check(energy_bar_lit(60, 12) == 1 && energy_bar_zone(30000) == 0 && energy_bar_zone(35000) == 1 && energy_bar_zone(48000) == 2,
             "3x80 A: a small load still lights a segment, the colour zones follow the big maximum", "display");
    settings.elec_max_w = 0;
    fo_check(energy_full_w() == 8050.0f && energy_bar_zone(5000) == 1 && energy_bar_zone(7000) == 2, "not chosen: the zones use 8050 W", "display");
    /* "Volle balk stroom nu": a lower full bar so ordinary use shows (a 2200 W fryer) */
    fo_check(ui_form_modes_get(settings_display_sim_obj(13)) == 0, "full bar power now: Aansluiting is lit", "display");
    settings_display_sim_choice(13, 2);            /* 3 kW */
    fo_check(settings.dim_power_full_w == 3000 && energy_bar_full_w() == 3000.0f && energy_full_w() == 8050.0f,
             "full bar power now 3 kW: stored and used by the bar, the connection keeps its own value", "display");
    fo_check(energy_bar_zone(2200) == 1 && energy_bar_ratio(2200) > 0.85f, "3 kW: a 2200 W fryer fills most of the bar and is orange", "display");
    fo_check(energy_bar_zone(2600) == 2 && energy_bar_ratio(3000) == 1.0f, "3 kW: red from 2550 W, full at 3 kW", "display");
    fo_check(strstr(lv_label_get_text(settings_display_sim_obj(11)), "3 kW") != NULL, "3 kW: the line says Volle balk bij 3 kW", "display");
    settings_display_sim_choice(13, 0);            /* Aansluiting */
    fo_check(settings.dim_power_full_w == 0 && energy_bar_full_w() == energy_full_w(), "Aansluiting: the bar follows the connection again", "display");

    settings.ui_theme = UI_THEME_DARK; settings.home_theme = 0; settings.ui_theme_before_stock = -1;
    settings_display_sim_style(1);
    fo_check(settings.home_theme == 1 && settings.ui_theme == UI_THEME_LIGHT && settings.home_light_mode == 1 &&
             settings.ui_theme_before_stock == UI_THEME_DARK, "old Toon style: Light theme, the own theme is remembered", "display");
    settings_display_sim_style(0);
    fo_check(settings.home_theme == 0 && settings.ui_theme == UI_THEME_DARK && settings.home_light_mode == 0 &&
             settings.ui_theme_before_stock == -1, "tile style: the own theme is back", "display");
    settings.home_theme = 0;

    /* ---- PIN ---- */
    settings.pin_enabled = 1;
    snprintf(settings.pin_code, sizeof settings.pin_code, "%s", "1234");
    fo_open(open_pin_settings_modal);
    fo_layout("pin");
    fo_check(!strcmp(fo_text(settings_access_sim_obj(7)), "1234"), "the stored code is in the field", "pin");

    /* ---- Homey ---- */
    static const char * hosts[] = { "", "192.168.1.50", "192.168.1.50:8080", "http://homey.local", "https://homey.local:4443", "fe80::1" };
    for (size_t k = 0; k < sizeof hosts / sizeof *hosts; k++) {
        snprintf(settings.homey_host, sizeof settings.homey_host, "%s", hosts[k]);
        fo_open(open_homey);
        char joined[160];
        settings_devices_sim_homey_host(joined, sizeof joined);
        snprintf(m, sizeof m, "stored '%s' is split and joined back the same (got '%s')", hosts[k], joined);
        fo_check(!strcmp(joined, hosts[k]), m, "homey");
        if (k == 2) {
            fo_check(!strcmp(fo_text(settings_devices_sim_obj(0)), "192.168.1.50") && !strcmp(fo_text(settings_devices_sim_obj(1)), "8080"),
                     "'192.168.1.50:8080' shows IP and port in two fields", "homey");
            fo_layout("homey");
            if (dir) { char p[300]; snprintf(p, sizeof p, "%s/formstest_homey.ppm", dir); dump_ppm(p); }
        }
    }
    settings.homey_host[0] = 0;

    /* ---- Philips Hue ---- */
    settings.hue_user[0] = 0;
    snprintf(settings.hue_host, sizeof settings.hue_host, "%s", "192.168.1.60:8080");
    fo_open(open_hue);
    fo_layout("hue, not paired");
    fo_check(fo_off(settings_devices_sim_hue_obj(2)), "not paired: Test verbinding is dimmed and disabled", "hue");
    fo_check(!strcmp(fo_text(settings_devices_sim_hue_obj(0)), "192.168.1.60") && !strcmp(fo_text(settings_devices_sim_hue_obj(1)), "8080"),
             "the address is split into IP and port", "hue");
    lv_textarea_set_text(settings_devices_sim_hue_obj(1), "");
    settings_devices_sim_hue_save();
    fo_check(!strcmp(settings.hue_host, "192.168.1.60"), "an empty port: just the IP is stored", "hue");
    lv_textarea_set_text(settings_devices_sim_hue_obj(1), "81");
    settings_devices_sim_hue_save();
    fo_check(!strcmp(settings.hue_host, "192.168.1.60:81"), "IP and port are stored as ip:port", "hue");
    snprintf(settings.hue_user, sizeof settings.hue_user, "%s", "abcdefghijklmnop");
    fo_open(open_hue);
    fo_layout("hue, paired");
    fo_check(!fo_off(settings_devices_sim_hue_obj(2)), "paired: Test verbinding is usable", "hue");
    fo_check(strstr(lv_label_get_text(settings_devices_sim_hue_obj(4)), "abcdefghijkl") != NULL, "paired: the token is shown", "hue");
    settings.hue_user[0] = 0;
    settings.hue_host[0] = 0;

    /* ---- Client mode ---- */
    snprintf(settings.master_host, sizeof settings.master_host, "%s", "192.168.1.20:10081");
    settings.client_mode = 0;
    fo_open(open_client_modal);
    fo_layout("client");
    if (dir) { char p[300]; snprintf(p, sizeof p, "%s/formstest_client.ppm", dir); dump_ppm(p); }
    fo_check(!strcmp(fo_text(settings_clients_sim_obj(0)), "192.168.1.20") && !strcmp(fo_text(settings_clients_sim_obj(1)), "10081"),
             "the other Toon's address is split into IP and port", "client");
    fo_check(settings_clients_sim_obj(4) != NULL, "the apply button exists", "client");
    snprintf(settings.master_host, sizeof settings.master_host, "%s", "192.168.1.20");
    fo_open(open_client_modal);
    fo_check(!strcmp(fo_text(settings_clients_sim_obj(0)), "192.168.1.20") && fo_text(settings_clients_sim_obj(1))[0] == 0,
             "an address without a port leaves the port field empty", "client");
    settings.master_host[0] = 0;

    /* ---- Home Assistant ---- */
    static const struct { const char * stored; int https; const char * host, * port, * saved; } ha[] = {
        { "192.168.1.10:8123", 0, "192.168.1.10", "8123", "192.168.1.10:8123" },
        { "https://ha.thuis.nl", 1, "ha.thuis.nl", "", "https://ha.thuis.nl" },
        { "https://ha.thuis.nl:8123", 1, "ha.thuis.nl", "8123", "https://ha.thuis.nl:8123" },
        { "http://10.0.0.5:8123", 0, "10.0.0.5", "8123", "10.0.0.5:8123" },
        { "", 0, "", "", "" },
    };
    settings.enable_ha = 0;       /* a save must not start the HA client in the test */
    for (size_t k = 0; k < sizeof ha / sizeof *ha; k++) {
        snprintf(settings.ha_host, sizeof settings.ha_host, "%s", ha[k].stored);
        fo_open(open_ha_entities_modal);
        if (k == 0) {
            fo_layout("ha, tab Verbinding");
            if (dir) { char p[300]; snprintf(p, sizeof p, "%s/formstest_ha.ppm", dir); dump_ppm(p); }
        }
        snprintf(m, sizeof m, "stored '%s': protocol %d, IP '%s', port '%s'", ha[k].stored, ha[k].https, ha[k].host, ha[k].port);
        fo_check(ui_form_modes_get(settings_integrations_sim_ha_obj(2)) == ha[k].https &&
                 !strcmp(fo_text(settings_integrations_sim_ha_obj(0)), ha[k].host) &&
                 !strcmp(fo_text(settings_integrations_sim_ha_obj(1)), ha[k].port), m, "ha");
        lv_event_send(settings_integrations_sim_ha_obj(4), LV_EVENT_CLICKED, NULL);     /* Opslaan & sluiten */
        pump(10);
        snprintf(m, sizeof m, "saving '%s' unchanged stores '%s' (got '%s')", ha[k].stored, ha[k].saved, settings.ha_host);
        fo_check(!strcmp(settings.ha_host, ha[k].saved), m, "ha");
    }
    /* the user changes protocol and port */
    snprintf(settings.ha_host, sizeof settings.ha_host, "%s", "192.168.1.10:8123");
    fo_open(open_ha_entities_modal);
    ui_form_modes_set(settings_integrations_sim_ha_obj(2), 1);
    lv_textarea_set_text(settings_integrations_sim_ha_obj(1), "8443");
    lv_event_send(settings_integrations_sim_ha_obj(4), LV_EVENT_CLICKED, NULL);
    pump(10);
    fo_check(!strcmp(settings.ha_host, "https://192.168.1.10:8443"), "protocol https + port 8443: stored as https://ip:port", "ha");
    /* every tab: it fits and nothing sticks out */
    snprintf(settings.ha_host, sizeof settings.ha_host, "%s", "192.168.1.10:8123");
    for (int t = 0; t < 6; t++) {
        fo_open(open_ha_entities_modal);
        ui_tabs_t * tt = NULL; (void)tt;
        for (int i = 0; i < 6; i++) {
            lv_obj_t * pg = settings_integrations_sim_ha_obj(10 + i);
            if (pg) { if (i == t) lv_obj_clear_flag(pg, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(pg, LV_OBJ_FLAG_HIDDEN); }
        }
        pump(10);
        snprintf(m, sizeof m, "ha, tab %d", t);
        fo_layout(m);
        if (dir) { char p[300]; snprintf(p, sizeof p, "%s/formstest_ha_tab%d.ppm", dir, t); dump_ppm(p); }
    }
    screen_settings_close_modals();
    pump(20);
    settings.ha_host[0] = 0;

    /* ---- the other ui_form windows: layout only ---- */
    fo_open(open_domoticz);            fo_layout("domoticz");
    fo_open(open_mqtt_modal);          fo_layout("mqtt");
#ifdef TOON1
    const int cam_tabs = 5;            /* the camera button switch (tab Hoofdscherm) is there on a Toon 1 only */
#else
    const int cam_tabs = 4;
#endif
    for (int k = 0; k < cam_tabs; k++) {      /* Camera's: every tab */
        screen_settings_close_modals(); pump(10);
        open_cameras_tab(k); pump(20);
        snprintf(m, sizeof m, "cameras, tab %d", k + 1);
        fo_layout(m);
        if (dir) { char p[300]; snprintf(p, sizeof p, "%s/formstest_cameras%d.ppm", dir, k + 1); dump_ppm(p); }
        fo_check(lv_obj_get_scroll_bottom(lv_obj_get_child(cur_modal, 0)) <= 0, "no scrolling needed", m);
    }
    telegram_checks(dir);
    ketel_checks(dir);                 /* the window Ketel (3 tabs) */
    screen_settings_close_modals(); pump(10);
    fo_open(open_boiler_remote_modal); fo_layout("boiler");
    if (dir) { char p[300]; snprintf(p, sizeof p, "%s/formstest_boiler_room.ppm", dir); dump_ppm(p); }
    fo_check(lv_obj_get_scroll_bottom(lv_obj_get_child(cur_modal, 0)) <= 0, "boiler: room Toon, no scrolling needed (also on a Toon 1)", "boiler");
    { extern lv_obj_t * settings_boiler_sim_obj(int which); lv_obj_t * md = settings_boiler_sim_obj(4);
      ui_form_modes_set(md, 1); lv_event_send(md, LV_EVENT_VALUE_CHANGED, NULL); pump(10); lv_obj_update_layout(lv_scr_act()); }
    fo_layout("boiler, boiler Toon");
    fo_check(lv_obj_get_scroll_bottom(lv_obj_get_child(cur_modal, 0)) <= 0, "boiler: boiler Toon, no scrolling needed", "boiler");
    if (dir) { char p[300]; snprintf(p, sizeof p, "%s/formstest_boiler.ppm", dir); dump_ppm(p); }
    screen_settings_close_modals();
    pump(20);

    /* ---- Ketel via andere Toon: the Inschakelen switch, the checks of Opslaan, the X that asks ---- */
    {
        extern lv_obj_t * settings_boiler_sim_obj(int which);
        extern void settings_boiler_sim_save(void);
        extern int settings_boiler_sim_ask_close(void);
        extern int boiler_remote_heartbeat(const char * peer_ip, const char * body);
        settings.boiler_remote_host[0] = 0; settings.boiler_remote_sender[0] = 0;
        settings.boiler_remote_enabled = -1; settings.boiler_remote_role = -1;
        fo_open(open_boiler_remote_modal);
        lv_obj_t * sw = settings_boiler_sim_obj(5);
        fo_check(sw && !lv_obj_has_state(sw, LV_STATE_CHECKED), "boiler: off on a Toon that never saved it", "boiler");
        fo_check(!settings_boiler_sim_ask_close(), "boiler: the X closes at once when nothing changed", "boiler");
        lv_obj_add_state(sw, LV_STATE_CHECKED); lv_event_send(sw, LV_EVENT_VALUE_CHANGED, NULL);
        settings_boiler_sim_save();                    /* on, but no IP of the boiler Toon */
        fo_check(settings.boiler_remote_enabled == -1 && settings_boiler_sim_obj(7) &&
                 lv_label_get_text(settings_boiler_sim_obj(7))[0], "boiler: on with an empty IP is refused, with a message", "boiler");
        pump(10);
        if (dir) { char p[300]; snprintf(p, sizeof p, "%s/formstest_boiler_error.ppm", dir); dump_ppm(p); }
        fo_check(settings_boiler_sim_ask_close() == 1 && settings_boiler_sim_obj(9), "boiler: the X asks when the switch changed", "boiler");
        fo_check(settings_boiler_sim_ask_close() == 0, "boiler: a second X closes", "boiler");
        pump(10);
        if (dir) { char p[300]; snprintf(p, sizeof p, "%s/formstest_boiler_ask.ppm", dir); dump_ppm(p); }
        screen_settings_close_modals();
        pump(20);
        { extern int boiler_remote_enabled(void);
        fo_check(settings.boiler_remote_enabled == -1 && !boiler_remote_enabled(), "boiler: closing without saving stores nothing, the tile stays Uit", "boiler"); }

        fo_open(open_boiler_remote_modal);
        sw = settings_boiler_sim_obj(5);
        lv_obj_add_state(sw, LV_STATE_CHECKED); lv_event_send(sw, LV_EVENT_VALUE_CHANGED, NULL);
        lv_textarea_set_text(settings_boiler_sim_obj(0), "192.168.1.30");
        lv_textarea_set_text(settings_boiler_sim_obj(1), "5");           /* below 6 °C */
        settings_boiler_sim_save();
        fo_check(settings.boiler_remote_enabled == -1, "boiler: wrong setpoints are refused", "boiler");
        lv_textarea_set_text(settings_boiler_sim_obj(1), "30");
        settings_boiler_sim_save();
        fo_check(settings.boiler_remote_enabled == 1 && settings.boiler_remote_role == 0 &&
                 !strcmp(settings.boiler_remote_host, "192.168.1.30"), "boiler: a good setup is stored, switch on", "boiler");
        pump(10);
        if (dir) { char p[300]; snprintf(p, sizeof p, "%s/formstest_boiler_on.ppm", dir); dump_ppm(p); }
        fo_check(settings_boiler_sim_ask_close() == 0, "boiler: the X closes at once after Opslaan", "boiler");
        lv_obj_clear_state(sw, LV_STATE_CHECKED); lv_event_send(sw, LV_EVENT_VALUE_CHANGED, NULL);
        settings_boiler_sim_save();
        fo_check(settings.boiler_remote_enabled == 0 && !strcmp(settings.boiler_remote_host, "192.168.1.30"),
                 "boiler: switched off keeps the IP", "boiler");
        fo_check(boiler_remote_heartbeat("192.168.1.20", "{\"on\":1}") == -2, "boiler: switched off refuses heartbeats", "boiler");
        pump(10);
        if (dir) { char p[300]; snprintf(p, sizeof p, "%s/formstest_boiler_off.ppm", dir); dump_ppm(p); }
        screen_settings_close_modals();
        pump(20);
        fo_open(open_boiler_remote_modal);
        fo_check(!lv_obj_has_state(settings_boiler_sim_obj(5), LV_STATE_CHECKED) &&
                 !strcmp(fo_text(settings_boiler_sim_obj(0)), "192.168.1.30"), "boiler: reopened off, the IP is still there", "boiler");
        ui_form_modes_set(settings_boiler_sim_obj(4), 1);               /* boiler Toon: an empty room Toon IP is fine on FreeToon */
        lv_obj_add_state(settings_boiler_sim_obj(5), LV_STATE_CHECKED); lv_event_send(settings_boiler_sim_obj(5), LV_EVENT_VALUE_CHANGED, NULL);
        lv_textarea_set_text(settings_boiler_sim_obj(3), "");
        settings_boiler_sim_save();
        fo_check(settings.boiler_remote_enabled == 1 && settings.boiler_remote_role == 1 && !settings.boiler_remote_host[0],
                 "boiler: boiler Toon on, no room Toon IP (FreeToon), the other IP is cleared", "boiler");
        screen_settings_close_modals();
        pump(20);
        settings.boiler_remote_host[0] = 0; settings.boiler_remote_sender[0] = 0;
        settings.boiler_remote_enabled = -1; settings.boiler_remote_role = -1;
    }
    /* ---- the small screens: Geluid, Meldingen, Weer, Stijl en systeem, Ventilatie via Homey ---- */
    fo_open(open_sound_modal);         fo_layout("sound");
    if (dir) { char p[300]; snprintf(p, sizeof p, "%s/formstest_sound.ppm", dir); dump_ppm(p); }
    fo_check(settings_notify_sim_obj(3) && settings_notify_sim_obj(4), "sound: the quiet hours have a from and a to", "sound");
    if (settings_notify_sim_obj(3)) {
        ui_form_stepper_set(settings_notify_sim_obj(3), 23);
        ui_form_stepper_step(settings_notify_sim_obj(3), 1);
        fo_check(ui_form_stepper_get(settings_notify_sim_obj(3)) == 0 && settings.sound_quiet_from == 0,
                 "sound: 23:00 and + wraps to 00:00 and is stored", "sound");
    }
    fo_open(open_notify_modal);        fo_layout("notify");
    if (dir) { char p[300]; snprintf(p, sizeof p, "%s/formstest_notify.ppm", dir); dump_ppm(p); }
    settings.notify_quiet_from = 0; settings.notify_quiet_to = 23; settings.notify_quiet_on = 0;
    fo_check(notify_ext_quiet_now() == 0, "notify: with the quiet hours switched off nothing is quiet, whatever the times", "notify");
    settings.notify_quiet_on = -1; settings.notify_quiet_from = settings.notify_quiet_to = 5;
    fo_check(notify_ext_quiet_now() == 0, "notify: not set and two equal times (the old 'off') stays off", "notify");
    settings.notify_quiet_on = -1; settings.notify_quiet_from = 23; settings.notify_quiet_to = 7;
    fo_open(open_weather_modal);       fo_layout("weather, tab Tonen");
    if (dir) { char p[300]; snprintf(p, sizeof p, "%s/formstest_weather0.ppm", dir); dump_ppm(p); }
    settings_weather_sim_tab(1); pump(5);
    fo_layout("weather, tab Plaats");
    if (dir) { char p[300]; snprintf(p, sizeof p, "%s/formstest_weather1.ppm", dir); dump_ppm(p); }
    snprintf(settings.weather_location, sizeof settings.weather_location, "Utrecht");
    open_weather_picker(NULL); pump(10);
    fo_layout("weather, the place picker");
    if (dir) { char p[300]; snprintf(p, sizeof p, "%s/formstest_weather2.ppm", dir); dump_ppm(p); }
    snprintf(settings.weather_location, sizeof settings.weather_location, "De Bilt");
    setenv("SIM_RETOON_APP", "1", 1);
    fo_open(open_uimode_modal);        fo_layout("uimode, Eneco with ReToon possible");
    if (dir) { char p[300]; snprintf(p, sizeof p, "%s/formstest_uimode.ppm", dir); dump_ppm(p); }
    if (settings_uimode_sim_obj(0) && settings_uimode_sim_obj(1)) {
        lv_obj_t * sw = settings_uimode_sim_obj(0);
        fo_check(strstr(lv_label_get_text(settings_uimode_sim_obj(1)), "10") != NULL, "uimode: switch on, the text says the choice screen shows for 10 seconds", "uimode");
        lv_obj_clear_state(sw, LV_STATE_CHECKED); lv_event_send(sw, LV_EVENT_VALUE_CHANGED, NULL);
        fo_check(!settings.boot_picker_enabled && strstr(lv_label_get_text(settings_uimode_sim_obj(1)), "10") == NULL,
                 "uimode: switched off, the text says the Toon starts straight away", "uimode");
        pump(10);
        if (dir) { char p[300]; snprintf(p, sizeof p, "%s/formstest_uimode_off.ppm", dir); dump_ppm(p); }
        lv_obj_add_state(sw, LV_STATE_CHECKED); lv_event_send(sw, LV_EVENT_VALUE_CHANGED, NULL);
        fo_check(settings.boot_picker_enabled && strstr(lv_label_get_text(settings_uimode_sim_obj(1)), "10") != NULL,
                 "uimode: switched on again, the text is back", "uimode");
    } else fo_check(0, "uimode: the boot picker switch exists", "uimode");
    {   /* "Start ReToon": the explanation and the install when it is not on the Toon, else one question (#179) */
        extern void settings_uimode_sim_os(void);
        settings_uimode_sim_os(); pump(10);
        fo_check(settings_uimode_sim_obj(7) && !settings_uimode_sim_obj(2), "uimode: no ReToon here yet: the explanation first", "uimode");
        setenv("SIM_RETOON_PRESENT", "1", 1);
        fo_open(open_uimode_modal);
        settings_uimode_sim_os(); pump(10);
        lv_obj_t * mid = settings_uimode_sim_obj(5), * yes = settings_uimode_sim_obj(6), * no = settings_uimode_sim_obj(4);
        fo_check(mid && yes && no, "uimode: ReToon is here: Annuleren, Bijwerken en starten, Starten", "uimode");
        if (mid && yes && no) {
            char ov[160]; int bad = sim_overlaps(lv_obj_get_parent(mid), ov, sizeof ov);
            fo_check(!bad, bad ? ov : "uimode: no button over the text of the question", "uimode");
            lv_area_t a, b, c; lv_obj_update_layout(mid);
            lv_obj_get_coords(no, &a); lv_obj_get_coords(mid, &b); lv_obj_get_coords(yes, &c);
            fo_check(a.x2 < b.x1 && b.x2 < c.x1, "uimode: the three buttons stand next to each other", "uimode");
            fo_cut_check("uimode, start ReToon");
            if (dir) { char p[300]; snprintf(p, sizeof p, "%s/formstest_uimode_start.ppm", dir); dump_ppm(p); }
            lv_event_send(yes, LV_EVENT_CLICKED, NULL); pump(10);
            fo_check(lv_obj_has_flag(yes, LV_OBJ_FLAG_HIDDEN) && lv_obj_has_flag(mid, LV_OBJ_FLAG_HIDDEN), "uimode: Starten takes the buttons away", "uimode");
            fo_check(!strstr(lv_label_get_text(settings_uimode_sim_obj(2)), tr("installeren", "Installing")), "uimode: ... and does not say it installs", "uimode");
            if (dir) { char p[300]; snprintf(p, sizeof p, "%s/formstest_uimode_start2.ppm", dir); dump_ppm(p); }
        }
        unsetenv("SIM_RETOON_PRESENT");
    }
    unsetenv("SIM_RETOON_APP");
    setenv("SIM_RETOON", "1", 1);
    fo_open(open_uimode_modal);        fo_layout("uimode, on ReToon");
    unsetenv("SIM_RETOON");
    fo_open(open_vent_homey_modal);    fo_layout("vent homey, Homey not linked");
    screen_settings_close_modals();
    pump(20);

    /* ---- the other settings windows: no text cut off with dots ---- */
    static void (* const sweep[])(lv_event_t *) = { open_pin_settings_modal, open_anim_modal, open_calendar_modal, open_waste_modal,
        open_ketel_modal, open_stekkers_modal, open_ventilatie_modal, open_water_modal, open_zon_modal, open_news_modal, open_telegram_modal, open_vnc_modal,
        open_display_modal, open_homey, open_client_modal, open_restart_confirm, open_restart_after_change };
    static const char * const sweep_name[] = { "pin", "anim", "calendar", "waste", "ketel", "stekkers", "ventilatie", "water", "zon", "news", "telegram",
        "vnc", "display", "homey", "client", "restart", "restart, after a change" };
    for (size_t k = 0; k < sizeof sweep / sizeof *sweep; k++) { fo_open(sweep[k]); fo_cut_check(sweep_name[k]); }
    screen_settings_close_modals();
    pump(20);

    fprintf(stderr, "[formstest] %d checks, %d failed\n", fo_n, fo_fail);
    return fo_fail ? 1 : 0;
}

/* `clientlink` with SIM_CLIENT_API=1: one call per second against the
 * master, each printed with its outcome (#121 step 9). */
#include "thermostat.h"
#include "plugs.h"
static void sim_client_api_step(int s) {
    char line[400] = "";
    switch (s) {
    case 9: {
        int c[4] = { -9, -9, -9, -9 };
        int rc = client_link_presets_get(c);
        snprintf(line, sizeof line, "presets_get rc=%d [%d %d %d %d] known_freetoon=%d retoon=%d",
                 rc, c[0], c[1], c[2], c[3], client_link_master_known_freetoon(), platform_is_retoon());
        break; }
    case 10: {
        int rc = thermostat_set_state_value(2, 1450);   /* Sleep 14.5 via thermostat.h */
        snprintf(line, sizeof line, "thermostat_set_state_value(2, 1450) rc=%d; read back %d",
                 rc, boxtalk_get_state_value(2));
        break; }
    case 11: {
        int rc = schedule_load();
        snprintf(line, sizeof line, "schedule_load rc=%d count=%d first=%d@%d %02d:%02d",
                 rc, schedule_count, schedule_count ? schedule_entries[0].target_state : -1,
                 schedule_count ? schedule_entries[0].start_day : -1,
                 schedule_count ? schedule_entries[0].start_hour : -1,
                 schedule_count ? schedule_entries[0].start_min : -1);
        break; }
    case 12: {
        if (schedule_count > 0) schedule_entries[0].start_min = (schedule_entries[0].start_min + 15) % 60;
        int want = schedule_count ? schedule_entries[0].start_min : -1;
        int rc = schedule_save();
        int got = client_link_schedule_load() > 0 ? schedule_entries[0].start_min : -2;
        snprintf(line, sizeof line, "schedule_save rc=%d first start_min want %d, master now %d", rc, want, got);
        break; }
    case 13: {
        int rc = thermostat_set_program(3);              /* Away, via thermostat.h */
        snprintf(line, sizeof line, "thermostat_set_program(3) rc=%d", rc);
        break; }
    case 14:
        snprintf(line, sizeof line, "after set_program: active_state=%d program_state=%d setpoint=%.2f",
                 toon_state.active_state, toon_state.program_state, (double)toon_state.setpoint);
        break;
    case 16:
        if (inbox_count > 0) {
            char u[INBOX_UUID_LEN];
            snprintf(u, sizeof u, "%s", inbox_msgs[0].uuid);
            int n0 = inbox_count;
            inbox_delete(u);
            snprintf(line, sizeof line, "inbox_delete(%s): local %d -> %d (master's answer in the log)",
                     u, n0, inbox_count);
        } else snprintf(line, sizeof line, "inbox: master sent no messages");
        break;
    case 18:
        snprintf(line, sizeof line, "thermostat_setpoint_user(19.5) rc=%d", thermostat_setpoint_user(19.5f));
        break;
    case 20: {
        plug_t pl[PLUG_MAX];
        int n = plugs_scan(pl, PLUG_MAX);
        int o = snprintf(line, sizeof line, "plugs_scan %d:", n);
        for (int i = 0; i < n && o < (int)sizeof line; i++)
            o += snprintf(line + o, sizeof line - o, " [%s '%s' hw=%d %.0f W]", pl[i].logger, pl[i].name,
                          pl[i].hw_slot, pl[i].have_power ? (double)pl[i].power_w : -1.0);
        break; }
    }
    if (line[0]) printf("api t=%2ds %s\n", s, line);
}

/* ---- #125: the open schedule screen follows a program changed elsewhere ----
 * `toonui-sim schedrefresh <master|retoon|client> [outdir]`, off-screen.
 *   master: the program changes through a real POST /api/schedule on this
 *           process's :10081 (as from a client Toon or the web page);
 *   retoon: (SIM_RETOON=1, RETOON_THERMOSTAT_JSON=<file>) another tool
 *           renames a new thermostat.json over the file;
 *   client: the master's state frame (client_link_apply_state) from another
 *           thread, as the reader thread.
 * Each: the rows follow within ~1 s; with the edit dialog open they do not
 * change under it (and the dialog stays), after Annuleren they do; a Save
 * in a dialog opened before a change edits the same switch point (by its
 * time) in the new program. Exit code 0 = all passed. */
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

static int sr_fail = 0;
static void sr_check(int ok, const char * what, const char * got) {
    printf("%s  %s%s%s\n", ok ? "PASS" : "FAIL", what, got ? "  got: " : "", got ? got : "");
    if (!ok) sr_fail = 1;
}
/* the switch-point rows of the open screen ("HH:MM   Name"), joined by | */
static void sr_rows_walk(lv_obj_t * o, char * out, size_t n) {
    if (lv_obj_check_type(o, &lv_label_class)) {
        const char * t = lv_label_get_text(o);
        int h, m; char rest[4];
        if (t && sscanf(t, "%2d:%2d%3c", &h, &m, rest) == 3 && !memcmp(rest, "   ", 3)) {
            size_t L = strlen(out);
            snprintf(out + L, n - L, "%s%02d:%02d %s", L ? "|" : "", h, m, t + 8);
        }
    }
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); i++) sr_rows_walk(lv_obj_get_child(o, i), out, n);
}
static const char * sr_rows(void) {
    static char buf[1024];
    buf[0] = 0;
    sr_rows_walk(lv_scr_act(), buf, sizeof buf);
    return buf;
}
/* the button (or clickable parent) of the first label with this text / prefix */
static lv_obj_t * sr_find_label(lv_obj_t * o, const char * txt, int prefix) {
    if (lv_obj_check_type(o, &lv_label_class)) {
        const char * t = lv_label_get_text(o);
        if (t && (prefix ? !strncmp(t, txt, strlen(txt)) : !strcmp(t, txt))) return o;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); i++) {
        lv_obj_t * f = sr_find_label(lv_obj_get_child(o, i), txt, prefix);
        if (f) return f;
    }
    return NULL;
}
static int sr_click(const char * label) {
    lv_obj_t * l = sr_find_label(lv_scr_act(), label, 0);
    if (!l) { printf("      (no button '%s')\n", label); return 0; }
    lv_event_send(lv_obj_get_parent(l), LV_EVENT_CLICKED, NULL);
    pump(3);
    return 1;
}
/* the Wijzig button of the row that starts with "HH:MM" */
static int sr_edit_row(const char * hhmm) {
    lv_obj_t * l = sr_find_label(lv_scr_act(), hhmm, 1);
    if (!l) { printf("      (no row %s)\n", hhmm); return 0; }
    lv_obj_t * row = lv_obj_get_parent(l);
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(row); i++) {
        lv_obj_t * c = lv_obj_get_child(row, i);
        if (lv_obj_check_type(c, &lv_btn_class)) { lv_event_send(c, LV_EVENT_CLICKED, NULL); pump(3); return 1; }
    }
    return 0;
}
static void sr_wait(void) { pump(75); }      /* ~1.2 s of LVGL time: one refresh tick */

/* one program for every day: "HH:MM=s,HH:MM=s,..." (s 0..3) */
static int sr_program(const char * spec, schedule_entry_t * e) {
    int n = 0;
    for (int d = 0; d < 7; d++) {
        const char * p = spec;
        int h, m, s, k;
        while (sscanf(p, "%d:%d=%d%n", &h, &m, &s, &k) == 3 && n < SCHEDULE_MAX) {
            memset(&e[n], 0, sizeof e[n]);
            e[n].start_day = d; e[n].start_hour = h; e[n].start_min = m; e[n].target_state = s;
            n++;
            p += k;
            if (*p == ',') p++;
        }
    }
    for (int i = 0; i < n; i++) {          /* ends = next start (as schedule_save) */
        int nx = (i + 1) % n;
        e[i].end_day = e[nx].start_day; e[i].end_hour = e[nx].start_hour; e[i].end_min = e[nx].start_min;
    }
    return n;
}

static const char * sr_mode;
static const char * sr_json_path;

/* master: POST /api/schedule to our own :10081 */
static int sr_post(const schedule_entry_t * e, int n) {
    static char body[SCHEDULE_MAX * 120 + 32], req[sizeof body + 256], resp[512];
    size_t o = (size_t)snprintf(body, sizeof body, "{\"entries\":[");
    for (int i = 0; i < n; i++)
        o += (size_t)snprintf(body + o, sizeof body - o,
            "%s{\"state\":%d,\"start_day\":%d,\"start_hour\":%d,\"start_min\":%d,\"end_day\":%d,\"end_hour\":%d,\"end_min\":%d}",
            i ? "," : "", e[i].target_state, e[i].start_day, e[i].start_hour, e[i].start_min,
            e[i].end_day, e[i].end_hour, e[i].end_min);
    snprintf(body + o, sizeof body - o, "]}");
    int rl = snprintf(req, sizeof req, "POST /api/schedule HTTP/1.0\r\nHost: 127.0.0.1:10081\r\n"
                      "Content-Type: application/json\r\nContent-Length: %zu\r\n\r\n%s", strlen(body), body);
    int s = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(10081) };
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (s < 0 || connect(s, (struct sockaddr *)&a, sizeof a) != 0) { if (s >= 0) close(s); return -1; }
    send(s, req, (size_t)rl, 0);
    ssize_t k = recv(s, resp, sizeof resp - 1, MSG_WAITALL);
    close(s);
    resp[k > 0 ? k : 0] = 0;
    return strstr(resp, " 200 ") ? 0 : -1;
}

/* retoon: another tool writes thermostat.json (new file renamed over it) */
static int sr_write_json(const schedule_entry_t * e, int n) {
    static const char * P[4] = { "comfort", "home", "sleep", "away" };
    char tmp[300], txt[8192];
    size_t o = (size_t)snprintf(txt, sizeof txt,
        "{\n  \"presets\": {\"comfort\": 20.5, \"home\": 19.5, \"sleep\": 16.0, \"away\": 15.0},\n"
        "  \"program_enabled\": true,\n  \"program\": [");
    for (int d = 0; d < 7; d++) {
        o += (size_t)snprintf(txt + o, sizeof txt - o, "%s[", d ? ", " : "");
        int first = 1;
        for (int i = 0; i < n; i++) if (e[i].start_day == d) {
            o += (size_t)snprintf(txt + o, sizeof txt - o, "%s[\"%02d:%02d\", \"%s\"]", first ? "" : ", ",
                                  e[i].start_hour, e[i].start_min, P[e[i].target_state]);
            first = 0;
        }
        o += (size_t)snprintf(txt + o, sizeof txt - o, "]");
    }
    snprintf(txt + o, sizeof txt - o, "]\n}\n");
    snprintf(tmp, sizeof tmp, "%s.othertool", sr_json_path);
    FILE * f = fopen(tmp, "w");
    if (!f) return -1;
    fputs(txt, f);
    fclose(f);
    return rename(tmp, sr_json_path);
}

/* client: the master's state frame, from a thread of its own */
static char sr_frame[SCHEDULE_MAX * 80 + 64];
static void * sr_frame_thread(void * arg) { (void)arg; client_link_apply_state(sr_frame); return NULL; }
static int sr_frame_send(const schedule_entry_t * e, int n) {
    size_t o = (size_t)snprintf(sr_frame, sizeof sr_frame, "{\"schedule\":[");
    for (int i = 0; i < n; i++)
        o += (size_t)snprintf(sr_frame + o, sizeof sr_frame - o, "%s{\"s\":%d,\"sd\":%d,\"sh\":%d,\"sm\":%d,\"ed\":%d,\"eh\":%d,\"em\":%d}",
            i ? "," : "", e[i].target_state, e[i].start_day, e[i].start_hour, e[i].start_min,
            e[i].end_day, e[i].end_hour, e[i].end_min);
    snprintf(sr_frame + o, sizeof sr_frame - o, "]}");
    pthread_t t;
    if (pthread_create(&t, NULL, sr_frame_thread, NULL) != 0) return -1;
    pthread_join(t, NULL);
    return 0;
}

/* the program changes elsewhere, by the mode's route */
static int sr_change(const char * spec) {
    static schedule_entry_t e[SCHEDULE_MAX];
    int n = sr_program(spec, e);
    if (!strcmp(sr_mode, "master")) return sr_post(e, n);
    if (!strcmp(sr_mode, "retoon")) return sr_write_json(e, n);
    return sr_frame_send(e, n);
}

static int sim_schedrefresh(const char * mode, const char * outdir) {
    char path[512];
    sr_mode = mode;
    settings.language = 0;                    /* NL: "Wijzig", "Annuleren", ... */
    settings.auto_home_enabled = settings.auto_dim_enabled = 0;
    if (!strcmp(mode, "master")) {
        settings.client_mode = 0;
        settings.pwa_login_enabled = 0;
        signal(SIGPIPE, SIG_IGN);
        extern int pwa_start(void);
        if (pwa_start() != 0) { printf("FAIL  :10081 not available\n"); return 1; }
        usleep(300 * 1000);
        static schedule_entry_t e[SCHEDULE_MAX];
        schedule_set_all(e, sr_program("07:00=1,23:00=2", e));   /* what schedule_load would have found */
    } else if (!strcmp(mode, "retoon")) {
        sr_json_path = getenv("RETOON_THERMOSTAT_JSON");
        if (!platform_is_retoon() || !sr_json_path) { printf("FAIL  needs SIM_RETOON=1 and RETOON_THERMOSTAT_JSON\n"); return 1; }
        settings.client_mode = 0;
        if (sr_change("07:00=1,23:00=2") != 0) { printf("FAIL  cannot write %s\n", sr_json_path); return 1; }
    } else if (!strcmp(mode, "client")) {
        settings.client_mode = 1;
        snprintf(settings.master_host, sizeof settings.master_host, "127.0.0.1:9");   /* nothing there */
        sr_change("07:00=1,23:00=2");          /* the first frame */
    } else { printf("modes: master | retoon | client\n"); return 2; }

    lv_obj_t * scr = screen_schedule_create();
    lv_scr_load(scr);
    pump(20);
    const char * r = sr_rows();
    sr_check(!strcmp(r, "07:00 Thuis|23:00 Slapen"), "screen opens with the program", r);
    snprintf(path, sizeof path, "%s/schedrefresh-%s-1-open.ppm", outdir, mode); dump_ppm(path);

    /* 1. changed elsewhere -> the open screen follows */
    sr_check(sr_change("06:30=0,08:15=3,17:00=1,22:30=2") == 0, "program changed elsewhere", NULL);
    sr_wait();
    r = sr_rows();
    sr_check(!strcmp(r, "06:30 Comfort|08:15 Weg|17:00 Thuis|22:30 Slapen"), "rows follow within a refresh tick", r);
    snprintf(path, sizeof path, "%s/schedrefresh-%s-2-followed.ppm", outdir, mode); dump_ppm(path);

    /* 2. edit dialog open: nothing changes under it; after Annuleren it does */
    sr_check(sr_edit_row("08:15"), "edit dialog for 08:15 opened", NULL);
    sr_check(sr_change("06:30=0,08:15=3,12:00=0,17:00=1,22:30=2") == 0, "program changed elsewhere (dialog open)", NULL);
    sr_wait();
    r = sr_rows();
    sr_check(!strcmp(r, "06:30 Comfort|08:15 Weg|17:00 Thuis|22:30 Slapen"), "rows unchanged while the dialog is open", r);
    sr_check(sr_find_label(lv_scr_act(), "Opslaan", 0) != NULL, "the dialog is still open", NULL);
    snprintf(path, sizeof path, "%s/schedrefresh-%s-3-dialog.ppm", outdir, mode); dump_ppm(path);
    sr_click("Annuleren");
    sr_wait();
    r = sr_rows();
    sr_check(!strcmp(r, "06:30 Comfort|08:15 Weg|12:00 Comfort|17:00 Thuis|22:30 Slapen"), "rows follow after Annuleren", r);

    /* 3. Save in a dialog opened before a change: the same switch point
     *    (17:00) is edited, now at another index, the rest of the new
     *    program stays (master + retoon: the save goes to this Toon's own
     *    program; a client with no master cannot save, skipped) */
    if (strcmp(mode, "client")) {
        sr_check(sr_edit_row("17:00"), "edit dialog for 17:00 opened", NULL);
        sr_click("Weg");                        /* 17:00 Thuis -> Weg, not saved yet */
        sr_check(sr_change("05:45=1,06:30=0,08:15=3,12:00=0,17:00=1,22:30=2") == 0, "program changed elsewhere (dialog open)", NULL);
        if (!strcmp(mode, "master")) usleep(300 * 1000);
        sr_wait();
        sr_click("Opslaan");
        sr_wait();
        r = sr_rows();
        sr_check(!strcmp(r, "05:45 Thuis|06:30 Comfort|08:15 Weg|12:00 Comfort|17:00 Weg|22:30 Slapen"),
                 "Save edits 17:00 in the new program", r);
        snprintf(path, sizeof path, "%s/schedrefresh-%s-4-saved.ppm", outdir, mode); dump_ppm(path);
    }

    /* 4. nothing changed: no redraw (the rows' objects stay the same) */
    lv_obj_t * before = sr_find_label(lv_scr_act(), "06:30", 1);
    sr_wait(); sr_wait();
    sr_check(before && sr_find_label(lv_scr_act(), "06:30", 1) == before, "no redraw without a change", NULL);

    printf("%s: %s\n", mode, sr_fail ? "FAILED" : "all passed");
    return sr_fail;
}

#include "sim_seasonal_test.inc"

/* radar-test: the first `frames` frames of a GIF as a GIF of their own (what Buienradar sends
 * for a still picture). */
static void rt_gif_head(const char * src, const char * dst, int frames_wanted) {
    FILE * in = fopen(src, "rb"), * out = fopen(dst, "wb");
    if (!in || !out) { if (in) fclose(in); if (out) fclose(out); return; }
    static unsigned char b[4 << 20];
    size_t n = fread(b, 1, sizeof b, in), i = 13, end = 0;
    int frames = 0;
    if (b[10] & 0x80) i += 3u * (1u << ((b[10] & 7) + 1));
    while (i < n && frames < frames_wanted) {
        unsigned char c = b[i++];
        if (c == 0x2C) { unsigned char fl = b[i + 8]; i += 9; if (fl & 0x80) i += 3u * (1u << ((fl & 7) + 1)); i++; }
        else if (c == 0x21) i++;
        else break;
        while (i < n && b[i]) i += b[i] + 1u;
        i++;
        if (c == 0x2C) { frames++; end = i; }
    }
    fwrite(b, 1, end, out); fputc(0x3B, out);
    fclose(in); fclose(out);
}

/* `closetest [window]`: the X always closes. Every SCR_WINDOW window (Settings windows, the Agenda add / edit
 * windows) and the full-screen overlays (Afval, Agenda) is opened, tapped and dragged at random places (a fixed
 * seed, so a failure repeats; a tap may open a window, a popup or the full agenda on top), then the X of the
 * topmost page is tapped where it is on the screen. After at most 8 such taps no page may be left: an X that
 * does nothing (hidden under a popup, or a window that lost track of the one under it) fails. Exit 1 on a failure. */
static int ct_n, ct_fail;
static lv_obj_t * ct_find_x(lv_obj_t * o) {           /* the ui_page close button: a button with only the X icon */
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return NULL;
    if (lv_obj_check_type(o, &lv_btn_class) && lv_obj_get_child_cnt(o) == 1) {
        lv_obj_t * l = lv_obj_get_child(o, 0);
        if (lv_obj_check_type(l, &lv_label_class) && !strcmp(lv_label_get_text(l), LV_SYMBOL_CLOSE)) return o;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); i++) {
        lv_obj_t * r = ct_find_x(lv_obj_get_child(o, i));
        if (r) return r;
    }
    return NULL;
}
static lv_obj_t * ct_top_x(int * pages) {              /* the X of the topmost page on the top layer */
    lv_obj_t * top = NULL;
    int n = 0;
    lv_obj_t * L = lv_layer_top();
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(L); i++) {
        lv_obj_t * p = lv_obj_get_child(L, i), * x = ct_find_x(p), * c = lv_obj_get_child(p, -1), * cx;
        /* a popup inside the page (Dim layout > Add tile) covers it: then its X is the one to tap */
        if (x && c && lv_obj_get_width(c) >= DISP_HOR && lv_obj_get_height(c) >= DISP_VER && (cx = ct_find_x(c)) != NULL) x = cx;
        if (x) { n++; top = x; }
    }
    if (pages) *pages = n;
    return top;
}
/* A short tap (3 + 6 frames, about 150 ms): the random taps are many, the normal sim_tap is 50 frames. */
static void ct_tap(int x, int y) { tap_x = x; tap_y = y; tap_pressed = 1; pump(3); tap_pressed = 0; pump(6); }
static int sim_closetest(const char * only) {
    extern int sim_no_restart, sim_restarts;
    unsigned rng = 12345;
    sim_no_restart = 1;
    int restarts0 = 0;
    ui_init(); pump(60);
    for (int i = 0; i < N_SCREENS; i++) {
        int overlay = !strcmp(SCREENS[i].name, "waste") || !strcmp(SCREENS[i].name, "calendar");
        if (!(SCREENS[i].flags & SCR_WINDOW) && !overlay) continue;
        if (only && strcmp(only, SCREENS[i].name)) continue;
        if (overlay && SCREENS[i].fn == sim_calendar_create) continue;   /* the same agenda twice in the table */
        for (int run = 0; run < 6; run++) {
            sim_close_overlays();
            ui_go_home();                                    /* every run from home, as on the Toon: home > Settings > window */
            pump(20);
            if (SCREENS[i].prep) SCREENS[i].prep();
            lv_obj_t * s = SCREENS[i].fn();                  /* a new Settings screen may delete the old one: not active now */
            if (s && s != lv_scr_act()) ui_push(s);
            pump(40);
            int taps = 6 + run * 8;
            for (int t = 0; t < taps; t++) {
                rng = rng * 1103515245u + 12345u;
                int x = (int)((rng >> 8) % DISP_HOR);
                rng = rng * 1103515245u + 12345u;
                int y = (int)((rng >> 8) % DISP_VER);
                lv_obj_t * X = ct_top_x(NULL);
                if (X) {                                       /* not the X itself: closing is the step after */
                    lv_area_t a; lv_obj_get_coords(X, &a);
                    if (x >= a.x1 - 30 && x <= a.x2 + 30 && y <= a.y2 + 30) continue;
                }
                rng = rng * 1103515245u + 12345u;
                if (((rng >> 8) & 3) == 0) {                   /* a drag: a slider, or a swipe that scrolls */
                    rng = rng * 1103515245u + 12345u;
                    int dx = (int)((rng >> 8) % 201) - 100;
                    rng = rng * 1103515245u + 12345u;
                    int dy = (int)((rng >> 8) % 201) - 100;
                    tap_x = x; tap_y = y; tap_pressed = 1; pump(3);
                    for (int k = 1; k <= 5; k++) {
                        int nx = x + dx * k / 5, ny = y + dy * k / 5;
                        tap_x = nx < 0 ? 0 : nx >= DISP_HOR ? DISP_HOR - 1 : nx;
                        tap_y = ny < 0 ? 0 : ny >= DISP_VER ? DISP_VER - 1 : ny;
                        pump(2);
                    }
                    tap_pressed = 0; pump(6);
                } else ct_tap(x, y);
            }
            /* Random taps can open a layout editor from the Settings grid. It is not
             * a closetest target; discard it before checking the page stack. */
            screen_layout_editor_close();
            screen_dim_layout_editor_close();
            if (sim_restarts != restarts0) {                 /* a tap restarted the UI (a new process on the Toon): no X to test */
                restarts0 = sim_restarts;
                ct_n++;
                if (getenv("SIM_TEST_VERBOSE")) fprintf(stderr, "[closetest] ok   %s run %d (the UI restarts)\n", SCREENS[i].name, run);
                screen_settings_close_modals(); pump(10);
                for (int k = (int)lv_obj_get_child_cnt(lv_layer_top()) - 1; k >= 0; k--) {   /* the "wordt herstart" note */
                    lv_obj_t * c = lv_obj_get_child(lv_layer_top(), k);                     /* stays: the process did not end */
                    if (!lv_obj_check_type(c, &lv_keyboard_class) && !ct_find_x(c)) lv_obj_del(c);
                }
                pump(10);
                continue;
            }
            {   /* a random tap on "Test" in Meldingen shows a notification over everything until its OK: not a page.
                 * Two taps on Test queue two: the next one shows on the notifications' next tick (300 ms, about
                 * 19 frames) after the first is closed, so wait past a tick before looking again. */
                extern int notify_ext_sim_close(void);
                for (int k = 0; k < 8; k++) { pump(25); if (!notify_ext_sim_close()) break; }
            }
            int pages = 0, before, xtaps = 0;
            ct_top_x(&before);
            lv_obj_t * X;
            while ((X = ct_top_x(&pages)) != NULL && xtaps < 8) {
                lv_area_t a; lv_obj_get_coords(X, &a);
                ct_tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2);
                pump(10);
                xtaps++;
            }
            ct_top_x(&pages);
            ct_n++;
            if (pages) {
                ct_fail++;
                fprintf(stderr, "[closetest] FAIL %s run %d: %d of %d pages still open after %d taps on the X\n",
                        SCREENS[i].name, run, pages, before, xtaps);
                if (getenv("SIM_CLOSE_SHOT")) {              /* a folder: one picture per failure */
                    char p[300]; snprintf(p, sizeof p, "%s/close_%s_%d.ppm", getenv("SIM_CLOSE_SHOT"), SCREENS[i].name, run);
                    dump_ppm(p);
                }
            } else if (getenv("SIM_TEST_VERBOSE"))
                fprintf(stderr, "[closetest] ok   %s run %d (%d pages, %d taps on the X)\n", SCREENS[i].name, run, before, xtaps);
        }
    }
    if (sim_restarts) fprintf(stderr, "[closetest] (%d restart requests from random taps, ignored)\n", sim_restarts);
    fprintf(stderr, "[closetest] %d checks, %d failed\n", ct_n, ct_fail);
    return ct_fail ? 1 : 0;
}

/* `noscrolltest`: a Settings window fits the screen. Every SCR_WINDOW window is opened and its body may not
 * scroll (content plus bottom padding no higher than the screen). Windows that scroll by design are in
 * k_scroll_ok with the reason. Exit 1 on a failure. */
static const struct { const char * name; const char * why; } k_scroll_ok[] = {
    { "win_formgrid",  "the gallery shows every part, longer than a screen" },
    { "win_web",       "the Toon API block is below the fold" },
    /* not rebuilt on ui_form yet (docs/ui-polish/SETTINGS-PLAN.md steps 4 and 5): off this list when rebuilt */
    { "win_weather",      "not rebuilt yet (step 5)" },
    { "win_mqtt",         "the topic switches run below the fold; to fit in a later step" },
    { "win_sound",        "not rebuilt yet (step 5)" },
};
static int sim_noscrolltest(void) {
    extern lv_obj_t * cur_modal;
    int n = 0, fail = 0;
    ui_init(); pump(60);
    ui_push(screen_settings_create()); pump(60);
    for (int i = 0; i < N_SCREENS; i++) {
        if (!(SCREENS[i].flags & SCR_WINDOW)) continue;
        screen_settings_close_modals(); pump(20);
        if (SCREENS[i].prep) SCREENS[i].prep();
        (void)SCREENS[i].fn(); pump(40);
        if (!cur_modal) continue;
        lv_obj_t * body = lv_obj_get_child(cur_modal, 0);
        lv_obj_update_layout(body);
        lv_coord_t over = lv_obj_get_scroll_bottom(body) + lv_obj_get_scroll_top(body);
        const char * ok = NULL;
        for (size_t k = 0; k < sizeof k_scroll_ok / sizeof k_scroll_ok[0]; k++)
            if (!strcmp(k_scroll_ok[k].name, SCREENS[i].name)) ok = k_scroll_ok[k].why;
        n++;
        if (over > 0 && !ok) {
            fail++;
            fprintf(stderr, "[noscrolltest] FAIL %s: scrolls %d px (content below the screen)\n", SCREENS[i].name, (int)over);
            for (uint32_t c = 0; getenv("SIM_TEST_VERBOSE") && c < lv_obj_get_child_cnt(body); c++) {
                lv_area_t a; lv_obj_get_coords(lv_obj_get_child(body, c), &a);
                if (a.y2 > DISP_VER - 40) fprintf(stderr, "[noscrolltest]   child %u: %d,%d-%d,%d\n", c, a.x1, a.y1, a.x2, a.y2);
            }
        } else if (getenv("SIM_TEST_VERBOSE"))
            fprintf(stderr, "[noscrolltest] ok   %s: %d px%s%s\n", SCREENS[i].name, (int)over, ok ? ", allowed: " : "", ok ? ok : "");
    }
    fprintf(stderr, "[noscrolltest] %d checks, %d failed\n", n, fail);
    return fail ? 1 : 0;
}

/* `ingangtest [dir]` (SIM_MA=1): the window "Ingangen instellen" (screen_meteradapters.c) with the mock adapter of the sim,
 * which remembers what is sent. Choose an input, see "na opslaan", the pulses and the pencil, type a value on the
 * number pad, reject a value out of range, a clash of two inputs, save, see the window stay and the adapter keep
 * the values (open it again). Needs SIM_MA=1; with dir the pictures. */
static int ig_n, ig_fail;
static void ig_check(int ok, const char * what) {
    ig_n++;
    if (!ok) ig_fail++;
    if (!ok || getenv("SIM_TEST_VERBOSE")) fprintf(stderr, "[ingangtest] %s: %s\n", ok ? "ok  " : "FAIL", what);
}
static lv_obj_t * ig(int what, int r) {
    extern lv_obj_t * screen_meteradapters_sim_obj(int what, int r);
    return screen_meteradapters_sim_obj(what, r);
}
static int ig_shown(lv_obj_t * o) { return o && lv_obj_is_valid(o) && !lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN); }
static int ig_live_is(int r, const char * t) { return ig(1, r) && !strcmp(lv_label_get_text(ig(1, r)), t); }
static void ig_choose(int r, int idx) {                 /* a tap on choice button idx of resource r */
    lv_obj_t * bm = ig(0, r);
    if (!bm) return;
    lv_btnmatrix_set_btn_ctrl(bm, idx, LV_BTNMATRIX_CTRL_CHECKED);
    lv_btnmatrix_set_selected_btn(bm, idx);
    lv_event_send(bm, LV_EVENT_VALUE_CHANGED, NULL);
    pump(5);
}
static void ig_key(const char * key) {                  /* a tap on a key of the number pad */
    lv_obj_t * kp = ig(12, 0);
    for (int i = 0; kp && i < 12; i++) {
        const char * t = lv_btnmatrix_get_btn_text(kp, i);
        if (t && !strcmp(t, key)) {
            lv_btnmatrix_set_selected_btn(kp, i);
            lv_event_send(kp, LV_EVENT_VALUE_CHANGED, NULL);
            break;
        }
    }
    pump(3);
}
static void ig_type(const char * digits) {
    for (int i = 0; i < 9; i++) ig_key(LV_SYMBOL_BACKSPACE);
    for (const char * c = digits; *c; c++) { char k[2] = { *c, 0 }; ig_key(k); }
}
static void ig_shot(const char * dir, const char * name) {
    if (!dir) return;
    char p[300]; snprintf(p, sizeof p, "%s/ingangtest_%s.ppm", dir, name); dump_ppm(p);
}
/* A button never covers text (STYLEGUIDE 9.2 rule 8). sim_overlaps(root) looks at every visible label under `root` and
 * every visible button or button matrix there that is not the label's own parent: the text (its real width) may not
 * touch the button. Returns how many pairs touch; `what` gets the first one. Only call it with the objects that
 * are on top (a popup or the number pad hides the rest, but does not hide it). */
static int ov_vis(lv_obj_t * o) {
    for (; o; o = lv_obj_get_parent(o)) if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return 0;
    return 1;
}
static int ov_anc(lv_obj_t * a, lv_obj_t * o) {
    for (; o; o = lv_obj_get_parent(o)) if (o == a) return 1;
    return 0;
}
static void ov_walk(lv_obj_t * o, lv_obj_t ** lab, int * nl, lv_obj_t ** btn, int * nb) {
    if (!o || lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return;
    if (lv_obj_check_type(o, &lv_label_class) && lv_label_get_text(o)[0] && *nl < 200) lab[(*nl)++] = o;
    if ((lv_obj_check_type(o, &lv_btn_class) || lv_obj_check_type(o, &lv_btnmatrix_class)) && *nb < 200) btn[(*nb)++] = o;
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); i++) ov_walk(lv_obj_get_child(o, i), lab, nl, btn, nb);
}
static int sim_overlaps(lv_obj_t * root, char * what, size_t wn) {
    static lv_obj_t * lab[200], * btn[200];
    int nl = 0, nb = 0, bad = 0;
    if (what && wn) what[0] = 0;
    if (!root || !ov_vis(root)) return 0;
    lv_obj_update_layout(root);
    ov_walk(root, lab, &nl, btn, &nb);
    for (int i = 0; i < nl; i++) {
        lv_area_t a; lv_obj_get_coords(lab[i], &a);
        lv_point_t sz;
        const lv_font_t * f = lv_obj_get_style_text_font(lab[i], LV_PART_MAIN);
        lv_txt_get_size(&sz, lv_label_get_text(lab[i]), f, lv_obj_get_style_text_letter_space(lab[i], LV_PART_MAIN),
                        lv_obj_get_style_text_line_space(lab[i], LV_PART_MAIN), lv_obj_get_width(lab[i]) > 0 ? lv_obj_get_width(lab[i]) : LV_COORD_MAX,
                        LV_TEXT_FLAG_NONE);
        int tw = sz.x < (a.x2 - a.x1 + 1) ? sz.x : (a.x2 - a.x1 + 1), th = sz.y < (a.y2 - a.y1 + 1) ? sz.y : (a.y2 - a.y1 + 1);
        for (int j = 0; j < nb; j++) {
            if (ov_anc(btn[j], lab[i])) continue;                 /* the button's own text */
            lv_area_t b; lv_obj_get_coords(btn[j], &b);
            if (a.x1 + tw - 1 >= b.x1 && a.x1 <= b.x2 && a.y1 + th - 1 >= b.y1 && a.y1 <= b.y2) {
                if (!bad && what) snprintf(what, wn, "\"%.30s\" (%d,%d) under a button (%d,%d)-(%d,%d)", lv_label_get_text(lab[i]), a.x1, a.y1, b.x1, b.y1, b.x2, b.y2);
                bad++;
            }
        }
    }
    return bad;
}
static void ig_noover(lv_obj_t * root, const char * where) {
    char w[160];
    int n = sim_overlaps(root, w, sizeof w);
    char m[220]; snprintf(m, sizeof m, "no button over text, %s%s%s", where, n ? ": " : "", n ? w : "");
    ig_check(n == 0, m);
}

static int sim_ingangtest(const char * dir) {
    extern int  screen_meteradapters_sim_flow(void);
    extern void screen_meteradapters_sim_pulse(const char * uuid);
    extern void screen_meteradapters_sim_back(void);
    const char * uuid = "a0835b8f-9b1e-439c-9f59-c96019142247";
    if (!getenv("SIM_MA")) { fprintf(stderr, "[ingangtest] needs SIM_MA=1\n"); return 2; }
    ui_init(); pump(60);
    ui_push(screen_meteradapters_create()); pump(40);
    {   /* the way in from the adapter card: the window is there at once, "Gegevens ophalen..." at the bottom left, no popup */
        extern void screen_meteradapters_flow(int kind, const char * uuid, void (*done)(void));
        screen_meteradapters_flow(MA_FLOW_METERS, uuid, NULL); pump(2);
        ig_check(screen_meteradapters_sim_flow() != 0 && ig_shown(ig(9, 0)), "Ingangen: the window opens at once");
        ig_check(!ig_shown(ig(14, 0)), "Ingangen: no popup in front of it");
        ig_check(ig_shown(ig(15, 0)) && !strcmp(lv_label_get_text(ig(15, 0)), tr("Gegevens ophalen...", "Fetching settings...")),
                 "Ingangen: 'Gegevens ophalen...' shows while the adapter has not answered");
        lv_area_t la, ba;
        lv_obj_update_layout(ig(9, 0));
        if (ig(15, 0) && ig(5, 0)) {
            lv_obj_get_coords(ig(15, 0), &la); lv_obj_get_coords(ig(5, 0), &ba);
            ig_check(la.x1 > ba.x2 && la.y2 <= ba.y2 + 4 && la.y1 >= ba.y1 - 4 && la.x1 < DISP_HOR / 2,
                     "Ingangen: it stands at the bottom left, next to Terug");
        }
        ig_check(ig_shown(ig(5, 0)) && !ig_shown(ig(4, 0)), "Ingangen: Terug is there, Opslaan not yet");
        ig_noover(ig(9, 0), "while fetching");
        ig_shot(dir, "0_ophalen");
        pump(400);                                           /* the mock answers: the rows come */
        ig_check(ig_shown(ig(4, 0)) && ig(0, 0) && !ig_shown(ig(15, 0)), "Ingangen: the answer is in: the rows are there, the text is gone");
        screen_meteradapters_sim_back(); pump(20);
    }
    screen_meteradapters_sim_pulse(uuid); pump(30);          /* the window, as after Ingangen on the adapter card */

    ig_check(ig_shown(ig(9, 0)), "the window is there");
    ig_check(ig(0, 0) && ig(0, 1) && ig(0, 3) && ig(0, 2), "a row for Stroom, Gas, Zon and Warmte");
    ig_check(!ig(0, 4), "no row for Water (only the own driver's v4 has it)");
    ig_check(ig_live_is(3, tr("niet ingesteld", "not set")), "Zon: not set, said at once (no save needed)");
    ig_check(!ig_shown(ig(3, 3)) && !ig_shown(ig(2, 3)), "Zon: no pencil and no pulses while it is not analog");
    ig_check(ui_form_is_off(ig(4, 0)), "Opslaan is off while nothing changed");
    ig_check(!ig_shown(ig(7, 0)), "the number pad is not up");
    ig_noover(ig(9, 0), "the window as it opens");
    ig_shot(dir, "1_open");

    ig_choose(3, 1);                                        /* Zon: Analoog */
    ig_check(ig_live_is(3, tr("na opslaan", "after saving")), "Zon analog: the row says it is saved after Opslaan");
    ig_check(ig_shown(ig(3, 3)) && ig_shown(ig(2, 3)), "Zon analog: the pencil and the pulses are there");
    ig_check(!strcmp(lv_label_get_text(ig(2, 3)), "10000 imp/kWh"), "Zon analog: the stock default 10000 imp/kWh");
    ig_check(!ui_form_is_off(ig(4, 0)), "Opslaan is on after a change");
    ig_noover(ig(9, 0), "Zon analog");
    ig_shot(dir, "2_zon_analoog");

    ig_choose(0, 2);                                        /* Stroom: Analoog too: the same input as Zon */
    ig_check(ui_form_is_off(ig(4, 0)), "Stroom and Zon both analog: they share an input, Opslaan is off");
    ig_check(lv_label_get_text(ig(6, 0))[0] != 0, "... and the line under the rows says why");
    ig_noover(ig(9, 0), "two clashing inputs, the longest texts");
    ig_shot(dir, "3_zelfde_ingang");
    ig_choose(0, 1);                                        /* Stroom: back to Slimme meter */
    ig_check(!ui_form_is_off(ig(4, 0)), "Stroom back to the smart meter: Opslaan is on again");

    {   /* real taps: the pencil, the number, just beside the pencil (a finger that is a bit off), and not the choices */
        lv_area_t p, n, b; lv_obj_update_layout(ig(9, 0));
        lv_obj_get_coords(ig(3, 3), &p); lv_obj_get_coords(ig(2, 3), &n); lv_obj_get_coords(ig(0, 3), &b);
        const struct { int x, y, open; const char * what; } T[] = {
            { (p.x1 + p.x2) / 2, (p.y1 + p.y2) / 2, 1, "a tap on the pencil opens the number pad" },
            { n.x1 + SX(30), (n.y1 + n.y2) / 2, 1, "a tap on the number opens it too" },
            { (p.x1 + p.x2) / 2, p.y1 - SY(4), 1, "... and just above the pencil" },
            { (p.x1 + p.x2) / 2, p.y2 + SY(4), 1, "... and just below it" },
            { p.x2 + SX(4), (p.y1 + p.y2) / 2, 1, "... and right of it" },
            { (n.x1 + b.x2) / 2 - SX(8), (p.y1 + p.y2) / 2, 0, "left of the number nothing opens" },
        };
        for (unsigned i = 0; i < sizeof T / sizeof T[0]; i++) {
            sim_tap(T[i].x, T[i].y);
            ig_check(ig_shown(ig(7, 0)) == T[i].open, T[i].what);
            if (ig_shown(ig(7, 0))) { lv_event_send(ig(13, 0), LV_EVENT_CLICKED, NULL); pump(5); }
        }
    }
    lv_event_send(ig(3, 3), LV_EVENT_CLICKED, NULL); pump(10);   /* the pencil */
    ig_check(ig_shown(ig(7, 0)), "the pencil opens the number pad");
    ig_type("5");
    lv_event_send(ig(13, 0), LV_EVENT_CLICKED, NULL); pump(5);   /* Klaar with a value out of range */
    ig_check(ig_shown(ig(7, 0)) && lv_label_get_text(ig(11, 0))[0], "5 imp/kWh is out of range: the pad stays and says so");
    ig_noover(ig(7, 0), "the number pad with its message");
    ig_shot(dir, "4_pad_fout");
    ig_type("1000");
    ig_check(!strcmp(lv_textarea_get_text(ig(8, 0)), "1000"), "the keys type 1000");
    lv_event_send(ig(13, 0), LV_EVENT_CLICKED, NULL); pump(5);
    ig_check(!ig_shown(ig(7, 0)), "Klaar closes the pad");
    ig_check(!strcmp(lv_label_get_text(ig(2, 3)), "1000 imp/kWh"), "the row shows 1000 imp/kWh");
    ig_noover(ig(9, 0), "1000 imp/kWh");
    ig_shot(dir, "5_pulsen");
    lv_event_send(ig(3, 3), LV_EVENT_CLICKED, NULL); pump(10);       /* the longest value: 5 digits */
    ig_type("10000");
    lv_event_send(ig(13, 0), LV_EVENT_CLICKED, NULL); pump(5);
    ig_check(!strcmp(lv_label_get_text(ig(2, 3)), "10000 imp/kWh"), "the row shows 10000 imp/kWh");
    ig_noover(ig(9, 0), "10000 imp/kWh next to the pencil");
    ig_shot(dir, "5b_vijf_cijfers");
    lv_event_send(ig(3, 3), LV_EVENT_CLICKED, NULL); pump(10);       /* and back to 1000 */
    ig_type("1000");
    lv_event_send(ig(13, 0), LV_EVENT_CLICKED, NULL); pump(5);

    lv_event_send(ig(4, 0), LV_EVENT_CLICKED, NULL); pump(160);   /* Opslaan */
    ig_check(screen_meteradapters_sim_flow() != 0 && ig_shown(ig(9, 0)), "after Opslaan the window stays");
    ig_check(ui_form_is_off(ig(4, 0)), "nothing left to save: Opslaan is off");
    ig_check(!ig_live_is(3, tr("na opslaan", "after saving")), "Zon no longer says 'after saving'");
    ig_check(!strcmp(lv_label_get_text(ig(2, 3)), "1000 imp/kWh"), "the pulses are still there");
    ig_shot(dir, "6_opgeslagen");

    lv_event_send(ig(5, 0), LV_EVENT_CLICKED, NULL); pump(20);   /* Terug */
    ig_check(screen_meteradapters_sim_flow() == 0 && !ig_shown(ig(9, 0)), "Terug ends the flow and closes the window");

    screen_meteradapters_sim_pulse(uuid); pump(40);           /* open it again: the adapter kept it */
    ig_check(ig(0, 3) != NULL && ig_shown(ig(2, 3)) && !strcmp(lv_label_get_text(ig(2, 3)), "1000 imp/kWh"),
             "opened again: Zon is analog with 1000 imp/kWh (the adapter kept it)");
    ig_check(ui_form_is_off(ig(4, 0)), "opened again: nothing changed, Opslaan is off");
    ig_choose(3, 0);                                         /* Zon: Geen */
    ig_check(!ig_shown(ig(2, 3)) && !ig_shown(ig(3, 3)), "Zon none: the pulses and the pencil go");
    lv_event_send(ig(4, 0), LV_EVENT_CLICKED, NULL); pump(160);
    ig_check(ig_live_is(3, tr("niet ingesteld", "not set")), "saved: Zon is not set again");
    ig_shot(dir, "7_zon_uit");
    screen_meteradapters_sim_back(); pump(10);

    fprintf(stderr, "[ingangtest] %d checks, %d failed\n", ig_n, ig_fail);
    return ig_fail ? 1 : 0;
}

/* `markttest [dir]`: the Marktplaats window with all apps of tests/fixtures/marketplace (scripts/test_marketplace.sh sets
 * SIM_CATALOG, TOONUI_INTEG_ROOT and TOONUI_INSTALL_HELPER). Real taps: the choices at the left (Tonen, Categorie), the
 * list, Info... and its popup, Installeren and Verwijderen through the fake helper, the status and "Alles updaten" at
 * the top right, the standard button height, no button over a text. With dir: pictures. */
extern lv_obj_t * screen_marketplace_sim_obj(int what, int i);
extern lv_obj_t * screen_marketplace_sim_row(int n, int part);
extern int screen_marketplace_sim_rows(void), screen_marketplace_sim_entries(void);
extern const char * screen_marketplace_sim_row_id(int n, int * cat);
static int mk_n, mk_fail;
static void mk_check(int ok, const char * what) {
    mk_n++;
    if (!ok) mk_fail++;
    if (!ok || getenv("SIM_TEST_VERBOSE")) fprintf(stderr, "[markttest] %s: %s\n", ok ? "ok  " : "FAIL", what);
}
static void mk_tap(lv_obj_t * o, const char * name) {
    if (!o || !lv_obj_is_valid(o)) { mk_check(0, name); return; }
    lv_obj_update_layout(o);
    lv_area_t a; lv_obj_get_coords(o, &a);
    sim_tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2);
}
static const char * mk_txt(lv_obj_t * o) { return (o && lv_obj_is_valid(o) && lv_obj_check_type(o, &lv_label_class)) ? lv_label_get_text(o) : ""; }
static const char * mk_cnt(lv_obj_t * btn) { return btn ? mk_txt(lv_obj_get_child(btn, 1)) : ""; }   /* the number of apps at its right */
static int mk_ids(const char * want) {          /* the list shows exactly these ids (comma separated, in order) */
    char got[400] = ""; int n = screen_marketplace_sim_rows();
    for (int i = 0; i < n; i++) { strncat(got, i ? "," : "", sizeof got - strlen(got) - 1); strncat(got, screen_marketplace_sim_row_id(i, NULL), sizeof got - strlen(got) - 1); }
    if (strcmp(got, want)) fprintf(stderr, "[markttest]   list is: %s\n", got);
    return !strcmp(got, want);
}
static void mk_shot(const char * dir, const char * name) {
    if (!dir) return;
    char p[300]; snprintf(p, sizeof p, "%s/markttest_%s.ppm", dir, name); dump_ppm(p);
}
static lv_obj_t * mk_find_btn(lv_obj_t * root, const char * text) {   /* a button whose label says `text` */
    if (!root) return NULL;
    if (lv_obj_check_type(root, &lv_btn_class) && lv_obj_get_child_cnt(root) && !strcmp(mk_txt(lv_obj_get_child(root, 0)), text)) return root;
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(root); i++) { lv_obj_t * f = mk_find_btn(lv_obj_get_child(root, i), text); if (f) return f; }
    return NULL;
}
static void mk_noover(const char * where) {
    char w[160];
    lv_obj_t * top = screen_marketplace_sim_obj(8, 0);        /* a popup hides the rest: only it is looked at */
    if (!top) top = screen_marketplace_sim_obj(5, 0);
    int n = sim_overlaps(top ? top : screen_marketplace_sim_obj(6, 0), w, sizeof w);
    char m[220]; snprintf(m, sizeof m, "no button over text, %s%s%s", where, n ? ": " : "", n ? w : "");
    mk_check(n == 0, m);
}
static int sim_markttest(const char * dir) {
    if (!getenv("SIM_CATALOG") || !getenv("TOONUI_INTEG_ROOT") || !getenv("TOONUI_INSTALL_HELPER")) {
        fprintf(stderr, "[markttest] needs SIM_CATALOG, TOONUI_INTEG_ROOT and TOONUI_INSTALL_HELPER (scripts/test_marketplace.sh)\n");
        return 2;
    }
    setenv("FAKE_INSTALL_SECS", "0", 1);
    char cache[80];                      /* the RAM cache of this run (screen_marketplace.c): it starts without one */
    snprintf(cache, sizeof cache, "/tmp/ftcache_marketplace_catalog_fixture%d", (int)getpid());
    unlink(cache);
    ui_init(); pump(60);
    ui_push(screen_marketplace_create()); pump(40);
    mk_check(screen_marketplace_sim_rows() == 0, "no cache yet: the list is empty while the catalog comes in");
    mk_check(!strcmp(mk_txt(screen_marketplace_sim_obj(1, 0)), tr("Ophalen...", "Fetching...")), "while the catalog comes in: 'Ophalen...' at the top right");
    {   /* the status stands at the top right, left of the X, also while there is no 'Alles updaten' */
        lv_obj_t * st = screen_marketplace_sim_obj(1, 0); lv_area_t sa; lv_obj_update_layout(st); lv_obj_get_coords(st, &sa);
        mk_check(sa.x1 > DISP_HOR / 3 && sa.x2 < DISP_HOR, "the status text is at the top right, next to the X (not next to the title)");
    }
    mk_shot(dir, "0_ophalen");
    for (int i = 0; i < 300 && screen_marketplace_sim_rows() == 0; i++) pump(20);
    pump(60);
    mk_check(screen_marketplace_sim_entries() == 24, "24 apps: 23 of the catalog and one that is no longer in it");
    mk_check(strstr(mk_txt(screen_marketplace_sim_obj(1, 0)), tr("Bijgewerkt", "Updated")) != NULL, "after the fetch: 'Bijgewerkt ...' at the top right");
    lv_obj_t * ua = screen_marketplace_sim_obj(4, 0);
    mk_check(ua && !lv_obj_has_flag(ua, LV_OBJ_FLAG_HIDDEN) && !strcmp(mk_txt(lv_obj_get_child(ua, 0)), tr("Alles updaten (2)", "Update all (2)")),
             "'Alles updaten (2)' is in the header (Sonos and AEX)");
    {   /* the status sits left of that button */
        lv_obj_t * st = screen_marketplace_sim_obj(1, 0); lv_area_t sa, ba;
        lv_obj_update_layout(ua); lv_obj_get_coords(st, &sa); lv_obj_get_coords(ua, &ba);
        mk_check(sa.x2 < ba.x1, "the status is left of 'Alles updaten'");
    }
    mk_check(!strcmp(mk_cnt(screen_marketplace_sim_obj(2, 0)), "24") && !strcmp(mk_cnt(screen_marketplace_sim_obj(2, 1)), "8"),
             "Alle apps 24, Geinstalleerd 8");
    {   /* Slim huis 4, Klimaat & energie 5, Nieuws & info 7, Vrije tijd 4, Geld 2, Overige 2 */
        const char * want[6] = { "4", "5", "7", "4", "2", "2" };
        int ok = 1;
        for (int i = 0; i < 6; i++) if (strcmp(mk_cnt(screen_marketplace_sim_obj(3, i)), want[i])) ok = 0;
        mk_check(ok, "Categorie: Slim huis 4 / Klimaat 5 / Nieuws 7 / Vrije tijd 4 / Geld 2 / Overige 2");
    }
    /* the standard button height: in the list and in the column (8 of them fit at 52) */
    lv_obj_t * act = screen_marketplace_sim_row(0, 3), * inf = screen_marketplace_sim_row(0, 4);
    lv_obj_update_layout(act);
    mk_check(act && lv_obj_get_height(act) == SY(UI_FORM_BTN_H) && inf && lv_obj_get_height(inf) == SY(UI_FORM_BTN_H),
             "the buttons in the list have the standard height (UI_FORM_BTN_H)");
    mk_check(lv_obj_get_height(screen_marketplace_sim_obj(3, 5)) == SY(UI_FORM_BTN_H) && lv_obj_get_height(screen_marketplace_sim_obj(2, 0)) == SY(UI_FORM_BTN_H),
             "the choice buttons have the standard height too, also with Overige");
    {   /* the column fits on the screen */
        lv_area_t la; lv_obj_update_layout(screen_marketplace_sim_obj(3, 5)); lv_obj_get_coords(screen_marketplace_sim_obj(3, 5), &la);
        mk_check(la.y2 < DISP_VER, "the last choice (Overige) is on the screen");
    }
    mk_noover("the list as it opens");
    mk_shot(dir, "1_alles");

    mk_check(!strcmp(screen_marketplace_sim_row_id(0, NULL), "stocks") && !strcmp(screen_marketplace_sim_row_id(1, NULL), "sonos"),
             "the apps with an update are on top (AEX, Sonos), then by name");
    mk_check(!strcmp(mk_txt(lv_obj_get_child(screen_marketplace_sim_row(0, 3), 0)), tr("Update nu", "Update now")), "an app with an update: the button says Update nu");

    /* one choice at a time: Geinstalleerd, then a category, then Alle apps again */
    mk_tap(screen_marketplace_sim_obj(2, 1), "Geinstalleerd");
    mk_check(screen_marketplace_sim_rows() == 8, "Geinstalleerd: 8 apps");
    mk_check(!strcmp(mk_txt(lv_obj_get_child(screen_marketplace_sim_row(2, 3), 0)), tr("Verwijderen...", "Uninstall...")), "an installed app: the button says Verwijderen...");
    mk_shot(dir, "2_geinstalleerd");
    mk_tap(screen_marketplace_sim_obj(3, 3), "Vrije tijd");
    mk_check(mk_ids("sonos,bambuddy,boardgames,toonchat"), "Vrije tijd: all four apps of it, installed or not (Geinstalleerd goes off)");
    {   /* Geinstalleerd is not lit any more: its colour is the one of Alle apps */
        lv_color_t a = lv_obj_get_style_bg_color(screen_marketplace_sim_obj(2, 1), 0), b = lv_obj_get_style_bg_color(screen_marketplace_sim_obj(2, 0), 0);
        lv_color_t c = lv_obj_get_style_bg_color(screen_marketplace_sim_obj(3, 3), 0);
        mk_check(a.full == b.full && a.full != c.full, "only one choice is lit: Vrije tijd, not Geinstalleerd");
    }
    mk_shot(dir, "3_vrije_tijd");
    mk_tap(screen_marketplace_sim_obj(2, 0), "Alle apps");
    mk_check(screen_marketplace_sim_rows() == 24, "Alle apps: everything again");
    extern int app_build_compatible(const char *, const char *);
    mk_check(app_build_compatible("1e746a4", "1.0.12") && app_build_compatible("0409362-dirty", "1.0.12") && app_build_compatible("dev", "1.0.12"),
             "a build named after its commit may try every app");
    mk_check(app_build_compatible("1.0.12", "1.0.12") && app_build_compatible("1.0.54-3-gabc1234", "1.0.53") && !app_build_compatible("1.0.11", "1.0.12") &&
             !app_build_compatible("dev", "Toon 2"), "a released build: only the apps it is new enough for");
    for (int i = 0; i < screen_marketplace_sim_rows(); i++) {   /* only_toon in the catalog: matter is for a Toon 2, camera for a Toon 1 */
        const char * id = screen_marketplace_sim_row_id(i, NULL);
        const char * other = !strcmp(id, "matter") ? "2" : !strcmp(id, "camera") ? "1" : NULL;
        if (!other) continue;
        char want[32], msg[96];
#ifdef TOON1
        int mine = other[0] == '1';
#else
        int mine = other[0] == '2';
#endif
        if (mine) snprintf(want, sizeof want, "%s", tr("Installeren", "Install"));
        else snprintf(want, sizeof want, tr("Vereist Toon %s", "Needs Toon %s"), other);
        snprintf(msg, sizeof msg, "%s: the button says '%s'", id, want);
        mk_check(!strcmp(mk_txt(lv_obj_get_child(screen_marketplace_sim_row(i, 3), 0)), want), msg);
        if (!mine) {
            lv_obj_scroll_to_view(screen_marketplace_sim_row(i, 0), LV_ANIM_OFF);
            mk_tap(screen_marketplace_sim_row(i, 4), "Info... of an app for the other Toon"); pump(20);
            mk_check(screen_marketplace_sim_obj(5, 0) != NULL, "Info... opens its popup");
            mk_noover("the popup of an app for the other Toon");
            mk_check(!mk_find_btn(screen_marketplace_sim_obj(5, 0), tr("Installeren", "Install")), "no Installeren in its popup");
            mk_shot(dir, "4b_andere_toon");
            mk_tap(mk_find_btn(screen_marketplace_sim_obj(5, 0), tr("Sluiten", "Close")), "Sluiten"); pump(20);
            lv_obj_scroll_to_view(screen_marketplace_sim_row(0, 0), LV_ANIM_OFF);
        }
    }
    mk_tap(screen_marketplace_sim_obj(3, 5), "Overige");
    mk_check(mk_ids("oudeapp,zonnescherm"), "Overige: the app that left the catalog and the app without a category");
    mk_check(!strcmp(mk_txt(lv_obj_get_child(screen_marketplace_sim_row(0, 3), 0)), tr("Verwijderen...", "Uninstall...")) &&
             strstr(mk_txt(screen_marketplace_sim_row(0, 2)), tr("Niet meer in de catalogus", "No longer in the catalog")) != NULL,
             "an app that left the catalog says so and can only be removed");
    mk_shot(dir, "4_overige");
    {   /* the label of an app that draws its own tile (#187): before the text, left of the buttons; its popup says how to add the tile */
        lv_obj_t * own = screen_marketplace_sim_row(1, 6), * nm = screen_marketplace_sim_row(1, 1);
        mk_check(!strcmp(mk_txt(own), tr("Eigen tegel", "Own tile")) && !screen_marketplace_sim_row(0, 6), "the label 'Eigen tegel' only at the app that has one");
        lv_area_t oa, na, ba; lv_obj_update_layout(lv_scr_act());
        lv_obj_get_coords(own, &oa); lv_obj_get_coords(nm, &na); lv_obj_get_coords(screen_marketplace_sim_row(1, 5), &ba);
        lv_area_t da; lv_obj_get_coords(screen_marketplace_sim_row(1, 2), &da);
        mk_check(oa.y1 >= na.y2 && oa.x2 < da.x1 && da.x2 < ba.x1 && oa.y2 <= screen_marketplace_sim_row(1, 0)->coords.y2, "under the name, before the text");
        mk_check(!strcmp(mk_txt(nm), "Zonnescherm Besturing  v0.1.0"), "the name is whole");
        mk_tap(screen_marketplace_sim_row(1, 4), "Info... of an app with its own tile"); pump(10);
        lv_obj_t * d = screen_marketplace_sim_obj(5, 0);
        mk_check(fo_find_text(d, tr("Eigen tegel", "Own tile")) && fo_find_text(d, tr("Tegelindeling, + Tegel, tab Apps", "Tile layout, + Tile, tab Apps")) &&
                 fo_find_text(d, tr("Voor het dimscherm", "For the dim screen")), "the popup says so and how to add the tile");
        mk_noover("the popup of an app with its own tile");
        mk_shot(dir, "4c_eigen_tegel");
        mk_tap(mk_find_btn(d, tr("Sluiten", "Close")), "Sluiten"); pump(20);
    }

    /* Info...: the popup with the whole text */
    mk_tap(screen_marketplace_sim_obj(3, 1), "Klimaat & energie");
    mk_check(mk_ids("daikin,ventilation,inverters,radiatoren,temperaturelogger"), "Klimaat & energie: 5 apps by name");
    mk_tap(screen_marketplace_sim_row(0, 4), "Info...");
    pump(10);
    lv_obj_t * dlg = screen_marketplace_sim_obj(5, 0);
    mk_check(dlg != NULL, "Info... opens the popup");
    mk_check(mk_find_btn(dlg, tr("Sluiten", "Close")) && mk_find_btn(dlg, tr("Installeren", "Install")), "the popup has Sluiten and Installeren");
    mk_noover("the popup");
    mk_shot(dir, "5_info");
    mk_tap(mk_find_btn(dlg, tr("Sluiten", "Close")), "Sluiten"); pump(20);
    mk_check(screen_marketplace_sim_obj(5, 0) == NULL, "Sluiten closes the popup");

    /* Installeren through the fake helper: the app stays in its category and now offers Verwijderen... */
    setenv("FAKE_INSTALL_SECS", "1", 1);                  /* slow enough to see the spinner */
    mk_tap(screen_marketplace_sim_row(0, 3), "Installeren");
    pump(20);
    {   /* no text in the button (it does not fit on a Toon 1), a spinner instead */
        lv_obj_t * b = screen_marketplace_sim_row(0, 3);
        int sp = 0;
        for (uint32_t i = 0; b && i < lv_obj_get_child_cnt(b); i++) if (lv_obj_check_type(lv_obj_get_child(b, i), &lv_spinner_class)) sp++;
        mk_check(sp == 1 && !strcmp(mk_txt(lv_obj_get_child(b, 0)), ""), "while it installs: a spinner in the button and no text");
        mk_shot(dir, "5b_installeert");
    }
    for (int i = 0; i < 300 && strcmp(mk_cnt(screen_marketplace_sim_obj(2, 1)), "9"); i++) pump(20);
    pump(60);
    setenv("FAKE_INSTALL_SECS", "0", 1);
    mk_check(!strcmp(mk_cnt(screen_marketplace_sim_obj(2, 1)), "9"), "after Installeren: Geinstalleerd counts 9");
    {   /* the spinner is gone again */
        lv_obj_t * b = screen_marketplace_sim_row(0, 3);
        int sp = 0;
        for (uint32_t i = 0; b && i < lv_obj_get_child_cnt(b); i++) if (lv_obj_check_type(lv_obj_get_child(b, i), &lv_spinner_class)) sp++;
        mk_check(sp == 0, "when it is done the spinner is gone");
    }
    mk_check(!strcmp(mk_txt(lv_obj_get_child(screen_marketplace_sim_row(0, 3), 0)), tr("Verwijderen...", "Uninstall...")), "the app now says Verwijderen...");

    /* Verwijderen... asks first: Behoud changes nothing, Verwijder removes it */
    mk_tap(screen_marketplace_sim_row(0, 3), "Verwijderen...");
    pump(10);
    lv_obj_t * q = screen_marketplace_sim_obj(8, 0);
    mk_check(q != NULL, "Verwijderen... opens the question");
    mk_check(mk_find_btn(q, tr("Verwijder", "Uninstall")) != NULL, "the question has a Verwijder button");
    {   /* Behoud <app> at the left, with the name of the app */
        lv_obj_t * keep = NULL;
        char want[96]; snprintf(want, sizeof want, tr("Behoud %s", "Keep %s"), "Daikin Airco");
        keep = mk_find_btn(q, want);
        mk_check(keep != NULL, "the question has 'Behoud Daikin Airco'");
        mk_noover("the question");
        mk_shot(dir, "6_vraag");
        mk_check(screen_marketplace_sim_obj(10, 0) == NULL, "without data of the app: no switch");
        mk_tap(keep, "Behoud"); pump(20);
    }
    const char * dd = getenv("TOONUI_DATA_DIR");
    char cfg[300]; snprintf(cfg, sizeof cfg, "%s/toonui_app_daikin.cfg", dd && *dd ? dd : data_dir_default());       /* settings its own tile kept (tile_app.c) */
    { FILE * f = fopen(cfg, "w"); if (f) { fputs("a=1\n", f); fclose(f); } }
    mk_check(screen_marketplace_sim_obj(8, 0) == NULL && !strcmp(mk_cnt(screen_marketplace_sim_obj(2, 1)), "9"), "Behoud: the question is gone, nothing was removed");
    mk_tap(screen_marketplace_sim_row(0, 3), "Verwijderen...");
    pump(10);
    q = screen_marketplace_sim_obj(8, 0);
    mk_check(screen_marketplace_sim_obj(10, 0) != NULL, "with settings of its own tile: 'Ook mijn gegevens wissen'");
    if (screen_marketplace_sim_obj(10, 0)) lv_obj_add_state(screen_marketplace_sim_obj(10, 0), LV_STATE_CHECKED);
    mk_tap(mk_find_btn(q, tr("Verwijder", "Uninstall")), "Verwijder");
    for (int i = 0; i < 300 && strcmp(mk_cnt(screen_marketplace_sim_obj(2, 1)), "8"); i++) pump(20);
    pump(60);
    mk_check(!strcmp(mk_cnt(screen_marketplace_sim_obj(2, 1)), "8"), "Verwijder: the app is gone, Geinstalleerd counts 8 again");
    mk_check(access(cfg, F_OK) != 0, "and its settings with it");
    unlink(cfg);

    /* Verwijderen... from the Info popup of an installed app */
    mk_tap(screen_marketplace_sim_obj(2, 1), "Geinstalleerd");
    mk_tap(screen_marketplace_sim_row(2, 4), "Info...");
    pump(10);
    dlg = screen_marketplace_sim_obj(5, 0);
    mk_check(dlg && mk_find_btn(dlg, tr("Verwijderen...", "Uninstall...")), "the popup of an installed app has Verwijderen...");
    mk_shot(dir, "7_info_geinstalleerd");
    mk_tap(mk_find_btn(dlg, tr("Verwijderen...", "Uninstall...")), "Verwijderen...");
    pump(10);
    mk_check(screen_marketplace_sim_obj(5, 0) == NULL && screen_marketplace_sim_obj(8, 0) != NULL, "that closes the popup and asks the question");

    /* The cache: the screen opened again shows the last good list at once; when the fetch gets no answer it stays */
    ui_pop(); pump(20);
    setenv("SIM_CATALOG_FAIL", "1", 1);
    ui_push(screen_marketplace_create()); pump(40);
    mk_check(screen_marketplace_sim_rows() == 24, "opened again: the old list (24 apps) is there at once, from the cache");
    mk_check(!strcmp(mk_txt(screen_marketplace_sim_obj(1, 0)), tr("Ophalen...", "Fetching...")), "and the status says it is fetching");
    mk_shot(dir, "8_cache");
    for (int i = 0; i < 300 && strstr(mk_txt(screen_marketplace_sim_obj(1, 0)), tr("mislukt", "failed")) == NULL; i++) pump(20);
    pump(40);
    mk_check(strstr(mk_txt(screen_marketplace_sim_obj(1, 0)), tr("oude lijst", "old list")) != NULL, "no answer: the status says 'Ophalen mislukt, oude lijst'");
    mk_check(screen_marketplace_sim_rows() == 24, "and the old list stays (not the short built-in list)");
    mk_shot(dir, "9_cache_mislukt");
    {   /* a choice builds the list once: a second time half a second later would throw away the button under a finger */
        mk_tap(screen_marketplace_sim_obj(3, 1), "Klimaat & energie");
        lv_obj_t * r0 = screen_marketplace_sim_row(0, 0);
        pump(120);
        mk_check(r0 && r0 == screen_marketplace_sim_row(0, 0), "after a choice the rows are not built a second time");
    }
    /* closed and opened again while the first fetch still runs, and that one gets no answer (Toon without internet) */
    ui_pop(); pump(20);
    setenv("SIM_CATALOG_SLOW", "1", 1);
    ui_push(screen_marketplace_create()); 
    mk_check(screen_marketplace_sim_rows() == 24, "the old list is there straight away, before the first tick");
    pump(40);
    ui_pop(); pump(5);
    ui_push(screen_marketplace_create()); pump(40);
    for (int i = 0; i < 600 && strstr(mk_txt(screen_marketplace_sim_obj(1, 0)), tr("mislukt", "failed")) == NULL; i++) pump(20);
    pump(40);
    mk_check(screen_marketplace_sim_rows() == 24, "opened again during a fetch that fails: the old list is there, not an empty window");
    unsetenv("SIM_CATALOG_SLOW");
    unsetenv("SIM_CATALOG_FAIL");

    ui_pop(); pump(20);
    unlink(cache);
    fprintf(stderr, "[markttest] %d checks, %d failed\n", mk_n, mk_fail);
    return mk_fail ? 1 : 0;
}

/* `dagtest`: the thermostat screen's popups with real taps in the middle of each button: what lies over a button takes
 * the tap, and no picture or layout check shows that (28 Dec 2026: the page header over Vandaag / Morgen). */
extern lv_obj_t * screen_thermostat_sim_obj(int what, int i);
extern int screen_thermostat_sim_tab(void), screen_thermostat_sim_sel(void);
static int dg_n, dg_fail;
static void dg_check(int ok, const char * what) { dg_n++; if (!ok) { dg_fail++; fprintf(stderr, "[dagtest] FAIL %s\n", what); } }
static void dg_tap(int what, int i, const char * name) {
    lv_obj_t * o = screen_thermostat_sim_obj(what, i);
    if (!o) { dg_check(0, name); return; }
    lv_obj_update_layout(o);
    lv_area_t a; lv_obj_get_coords(o, &a);
    sim_tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2);
}
#define DG_POPUP (screen_thermostat_sim_obj(99, 0) != NULL)
static void dg_open(void) { dg_tap(0, 0, "the button Vandaag/morgen als"); dg_check(DG_POPUP, "Vandaag/morgen als opens the popup"); }
static int sim_dagtest(void) {
    ui_init(); pump(60);
    lv_obj_t * th = screen_thermostat_create();
    ui_push(th); pump(60);
    time_t now = time(NULL); struct tm tm; localtime_r(&now, &tm);
    int today = (tm.tm_wday + 6) % 7, tomorrow = (today + 1) % 7, other = (today + 3) % 7;

    dg_open();
    for (int k = 0; k < 6; k++) { int i = (k * 2 + 2) % 3; dg_tap(1, i, "a choice at the top"); dg_check(screen_thermostat_sim_tab() == i, i == 0 ? "Vandaag can be tapped" : i == 1 ? "Morgen can be tapped" : "Vandaag en morgen can be tapped"); }
    dg_tap(1, 2, "Vandaag en morgen");
    for (int d = 0; d < 7; d++) { dg_tap(2, d, "a day"); dg_check(screen_thermostat_sim_sel() == d, "every day can be chosen for both days"); }
    dg_tap(2, other, "a day"); dg_tap(3, 0, "Opslaan"); pump(20);
    dg_check(!DG_POPUP, "Opslaan closes the popup");
    dg_check(thermo_dayas_running() && thermo_dayas_tomorrow() && thermo_dayas_day() == other, "both days follow the chosen day");
    dg_tap(0, 0, "the button"); dg_check(!DG_POPUP, "while it runs the popup stays closed");
    dg_tap(4, 0, "Stop nu"); pump(40);
    dg_check(!thermo_dayas_set(), "Stop nu stops it");

    pump(60); dg_open(); dg_tap(1, 1, "Morgen");
    int was = screen_thermostat_sim_sel();
    dg_tap(2, tomorrow, "tomorrow's own day"); dg_check(screen_thermostat_sim_sel() == was, "the day itself cannot be chosen");
    dg_tap(2, other, "a day"); dg_tap(3, 0, "Opslaan"); pump(60);
    dg_check(thermo_dayas_set() && !thermo_dayas_running() && thermo_dayas_day() == other, "tomorrow follows the chosen day");
    dg_open(); dg_check(screen_thermostat_sim_sel() == other, "opened again: the choice is shown");
    dg_tap(2, tomorrow, "(gewoon)"); dg_tap(3, 0, "Opslaan"); pump(60);
    dg_check(!thermo_dayas_set(), "the day itself (gewoon) switches it off");

    dg_open(); dg_tap(1, 0, "Vandaag"); dg_tap(2, other, "a day"); dg_tap(3, 0, "Opslaan"); pump(60);
    dg_check(thermo_dayas_running() && !thermo_dayas_tomorrow(), "only today");
    dg_tap(4, 0, "Stop nu"); pump(60);

    for (int i = 0; i < 4; i++) {
        dg_tap(6, i, "a pencil"); dg_check(DG_POPUP, "the pencil opens its popup");
        dg_tap(7, 0, "Behoud"); pump(20); dg_check(!DG_POPUP, "Behoud closes it");
    }
    settings.boost_until = (int)(time(NULL) + 1800); settings.boost_target_centi = 2150;
    lv_event_send(lv_obj_get_parent(screen_thermostat_sim_obj(6, 0)), LV_EVENT_CLICKED, NULL); pump(20);
    dg_check(settings.boost_until == 0, "a stand on the thermostat screen ends a boost");
    dg_open(); dg_tap(5, 0, "the X"); pump(60);
    dg_check(lv_scr_act() != th, "the X closes the page with the popup open");
    fprintf(stderr, "[dagtest] %d checks, %d failed\n", dg_n, dg_fail);
    return dg_fail ? 1 : 0;
}

void open_notify_modal(lv_event_t * e);
/* `night-test [dir]`: Statistieken > Elektriciteit > Sluipverbruik and its message (BACKLOG 153) with real taps. */
#include "stats_night.h"
#include "month_note.h"
#include "inbox.h"
extern lv_obj_t * stats_sim_obj(int what, int i);
extern int stats_sim_period(void), stats_sim_bar(int b, int * x, int * y);
static int nn_n, nn_fail;
static const char * nn_dir;
static void nn_check(int ok, const char * what) { nn_n++; if (!ok) { nn_fail++; printf("[night-test] FAIL %s\n", what); } }
static int nn_shown(int what, int i) { lv_obj_t * o = stats_sim_obj(what, i); return o && lv_obj_is_visible(o); }
static const char * nn_text(int what) { lv_obj_t * o = stats_sim_obj(what, 0); return o ? lv_label_get_text(o) : "(none)"; }
static int nn_has(int what, const char * t) { int ok = strstr(nn_text(what), t) != NULL; if (!ok) printf("[night-test]   \"%s\" is not in \"%s\"\n", t, nn_text(what)); return ok; }
static void nn_tap(int what, int i) {
    lv_obj_t * o = stats_sim_obj(what, i);
    if (!o || !lv_obj_is_visible(o)) { printf("[night-test]   nothing to tap: %d %d\n", what, i); nn_check(0, "a button is missing"); return; }
    lv_area_t a; lv_obj_update_layout(o); lv_obj_get_coords(o, &a);
    sim_tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2); pump(20);
}
static void nn_bar(int b) { int x = 0, y = 0; stats_sim_bar(b, &x, &y); sim_tap(x, y); pump(10); }
static void nn_shot(const char * n) { if (nn_dir) { char p[300]; snprintf(p, sizeof p, "%s/%s.ppm", nn_dir, n); dump_ppm(p); } }
static int sim_nighttest(const char * dir) {
    int nl = settings.language != LANG_EN, days = -1, year = -1, x, y;
    nn_dir = dir;
    settings.stats_show_euro = 0; settings.rate_elec_kwh = 0.30f; settings.dyn_elec = 0;
    ui_init(); pump(60);
    lv_obj_t * home = lv_scr_act();

    /* the button is only there at Elektriciteit, and Gas keeps its own */
    prep_stats(); snight_sim("more");
    lv_obj_t * s = screen_stats_create(); ui_push(s); pump(40);
    nn_check(nn_shown(0, 0) && nn_shown(8, 0) && !nn_shown(8, 1), "Elektriciteit: the button, and its own rate");
    nn_tap(2, 2); nn_check(nn_shown(0, 0) && !nn_shown(8, 0) && nn_shown(8, 1), "Gas: Per graaddag, and its own rate");
    nn_tap(2, 1); nn_check(!nn_shown(0, 0) && nn_shown(8, 0) && nn_shown(8, 1), "Zon: no third button, both rates");
    nn_tap(2, 0); nn_tap(0, 0);
    days = stats_sim_period();
    nn_check(nn_has(16, nl ? "Sluipverbruik" : "Standby use") && stats_sim_bar(0, &x, &y) == 30, "the view opens with 30 nights");
    nn_check(!nn_shown(8, 0) && !nn_shown(8, 1) && nn_shown(3, 0), "no rates in the view, a ?");

    /* the texts of a house that uses more since a week */
    nn_check(nn_has(11, nl ? "Afgelopen nacht" : "Last night") && nn_has(12, nl ? "Normaal: 1" : "Normal: 1"), "the last night, and what is normal");
    nn_check(nn_has(12, nl ? "meer, sinds 22 dec" : "more, since 22 Dec"), "more, since the 22nd");
    int w = atoi(nn_text(10)); char eur[32]; snprintf(eur, sizeof eur, "€ %.0f ", w * 8.76 * 0.30);
    nn_check(w > 130 && w < 160 && nn_has(12, eur), "what it costs in a year");
    nn_shot("nights");

    /* the bars: a night, a night without a reading */
    nn_bar(29); nn_check(stats_sim_obj(15, 0) && nn_has(15, nl ? "29 dec" : "29 Dec") && nn_has(15, nn_text(10)), "a tap on the last bar: the same night");
    nn_bar(16); nn_check(stats_sim_obj(15, 0) && nn_has(15, nl ? "geen meting" : "no reading"), "a night without a reading");
    nn_shot("tap");

    /* the periods: only Nachten and Dit jaar */
    for (int i = 0; stats_sim_obj(1, i); i++) {
        int was = stats_sim_period(); nn_tap(1, i);
        if (stats_sim_period() != was) year = i;
        nn_check(stats_sim_period() == i || (i != days && i != year), "a period that can be chosen");
    }
    nn_tap(1, year); nn_check(year >= 0 && stats_sim_period() == year && stats_sim_bar(0, &x, &y) == 12, "Dit jaar: twelve months");
    nn_check(nn_has(13, "2026") && nn_has(13, "2025") && nn_has(12, nl ? "Vorig jaar: 1" : "Last year: 1"), "next to the year before it");
    nn_bar(2); nn_check(stats_sim_obj(15, 0) && nn_has(15, "2026: 1") && nn_has(15, "2025: 1"), "a tap on March: both years");
    nn_shot("year");
    nn_tap(4, 0); nn_check(nn_has(13, "2025") && nn_has(11, "2025") && !strstr(nn_text(13), "2026"), "a year back");
    nn_tap(4, 0); nn_check(nn_has(13, "2024"), "two years back");
    nn_check(!lv_obj_has_flag(stats_sim_obj(4, 0), LV_OBJ_FLAG_CLICKABLE), "there is nothing before 2024");
    nn_tap(4, 1); nn_tap(4, 1); nn_check(nn_has(13, "2026"), "and forward again");
    nn_tap(1, days); nn_tap(4, 0);
    nn_check(nn_has(11, nl ? "Gemiddeld" : "Average") && nn_has(13, nl ? "31 okt t/m 29 nov" : "31 Oct to 29 Nov"), "30 nights back");
    nn_shot("back");
    nn_tap(4, 1);

    /* the explanation; and away and back: the view stays, the other metric is as it was */
    nn_tap(3, 0); nn_check(stats_sim_obj(7, 0) != NULL, "? opens the explanation"); nn_shot("help");
    lv_obj_del(stats_sim_obj(7, 0)); pump(20); nn_check(stats_sim_obj(7, 0) == NULL, "and it closes");
    nn_tap(2, 1); nn_check(!nn_shown(3, 0), "Zon has no ?");
    nn_tap(2, 0); nn_check(nn_has(16, nl ? "Sluipverbruik" : "Standby use") && stats_sim_period() == days, "back at Elektriciteit it is still chosen");
    nn_tap(5, 0); nn_check(!strstr(nn_text(16), nl ? "Sluipverbruik" : "Standby use") && nn_shown(8, 0), "Verbruik goes back to the ordinary chart");
    nn_tap(0, 0); nn_tap(5, 1); nn_check(settings.stats_show_euro == 1 && nn_shown(8, 0), "Euro too"); nn_tap(5, 0);

    /* the reasons why there is nothing to see */
    static const char * const why[4][3] = { { "failed", "niet te lezen", "cannot be read" }, { "loading", "Berekenen", "Working it out" },
        { "battery", "thuisbatterij", "home battery" }, { "new", "", "" } };
    nn_tap(0, 0);
    for (int i = 0; i < 4; i++) {
        snight_sim(why[i][0]); screen_stats_create(); pump(20);
        if (i < 3) nn_check(nn_shown(14, 0) && nn_has(14, why[i][nl ? 1 : 2]) && !strcmp(nn_text(10), "--"), why[i][0]);
        else       nn_check(!nn_shown(14, 0) && nn_has(12, nl ? "na 3 weken" : "after 3 weeks"), "a new house: bars, no line yet");
    }

    /* the message: told once, gone when it is over */
    char msg[200]; nu_state_t st;
    settings.night_told_day = settings.night_told_w = 0;
    snight_sim("same"); nn_check(snight_sim_morning() == 0, "nothing to tell");
    snight_sim("more"); nn_check(snight_sim_morning() == 1 && settings.night_told_w > 90 && settings.night_told_w < 115, "a message");
    nn_check(snight_sim_morning() == 0, "not again");
    static snight_t sn; snight_get(&sn); nu_nights_t t = snight_nights(&sn); nu_judge(&t, sn.last, &st); snight_message(&st, msg, sizeof msg);
    nn_check(strstr(msg, nl ? "sinds 22 december" : "since 22 December") && strstr(msg, " W ") && strlen(msg) < 125, msg);
    settings.night_check = 1; settings_save(); int told = settings.night_told_day; settings.night_told_day = 0; settings.night_check = 0; settings_load();
    nn_check(settings.night_told_day == told && settings.night_check == 1, "the settings file keeps it");
    snight_sim("same"); nn_check(snight_sim_morning() == -1 && !settings.night_told_w && settings.night_told_day == told, "back to normal: the message goes");
    settings.night_told_day = 0;
    snight_sim("lasting"); nn_check(snight_sim_morning() == 1, "a small rise that lasts");
    snight_get(&sn); t = snight_nights(&sn); nu_judge(&t, sn.last, &st); snight_message(&st, msg, sizeof msg);
    nn_check(st.alarm == NU_SLOW && strstr(msg, nl ? "al een paar weken" : "for a few weeks") && strlen(msg) < 125, msg);

    /* its switch in Instellingen > Meldingen works while messages from outside are off (the rest is grey then) */
    settings.notify_enabled = 0; settings.night_check = 1; settings.night_told_w = 100;
    open_notify_modal(NULL); pump(60); nn_shot("settings");
    lv_obj_t * lb = ect_find_label(lv_layer_top(), nl ? "Als het sluipverbruik stijgt" : "When the standby use rises"), * nsw = NULL;
    for (uint32_t i = 0; lb && i < lv_obj_get_child_cnt(lv_obj_get_parent(lb)); i++) {
        lv_obj_t * c = lv_obj_get_child(lv_obj_get_parent(lb), (int32_t)i);
        if (lv_obj_check_type(c, &lv_switch_class)) nsw = c;
    }
    nn_check(nsw != NULL, "the switch in Meldingen");
    if (nsw) {
        lv_area_t a; lv_obj_get_coords(nsw, &a);
        sim_tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2); pump(20);
        nn_check(!settings.night_check && !settings.night_told_w, "off: and the message goes");
        sim_tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2); pump(20);
        nn_check(settings.night_check == 1, "on again");
    }
    lb = ect_find_label(lv_layer_top(), nl ? "Soorten melding" : "Kinds");
    nn_check(lb != NULL, "the button Soorten melding");
    if (lb) lv_event_send(lv_obj_get_parent(lb), LV_EVENT_CLICKED, NULL);
    pump(20); nn_check(ect_find_label(lv_layer_top(), "urgent") != NULL, "it explains the kinds"); nn_shot("kinds");
    screen_settings_close_modals(); pump(20);
    /* a client has no switch: the line says where it is, and the window still fits */
    settings.client_mode = 1; open_notify_modal(NULL); pump(60); nn_shot("settings_client");
    nn_check(!ect_find_label(lv_layer_top(), nl ? "Als het sluipverbruik stijgt" : "When the standby use rises"), "no switch on a client");
    lb = ect_find_label(lv_layer_top(), nl ? "Berichten over sluipverbruik en het maandoverzicht stel je in op de hoofd-Toon. Ze staan ook hier in Berichten."
                                           : "You set the messages about standby use and the monthly report on the main Toon. They are in Messages here too.");
    nn_check(lb != NULL, "a client says where the switch is");
    for (lv_obj_t * o = lb; o; o = lv_obj_get_parent(o)) if (lv_obj_get_scroll_bottom(o) > 0) { nn_check(0, "the window fits on a client"); break; }
    screen_settings_close_modals(); settings.client_mode = 0; settings_save(); pump(20);

    /* a tap on it in Berichten opens the chart; another message only becomes read */
    snight_sim("more"); ui_go_home(); pump(40);
    nn_check(lv_scr_act() == home, "home");
    memset(inbox_msgs, 0, 2 * sizeof inbox_msgs[0]);
    for (int i = 0; i < 2; i++) {
        snprintf(inbox_msgs[i].uuid, sizeof inbox_msgs[i].uuid, "sim-n%d", i);
        snprintf(inbox_msgs[i].type, sizeof inbox_msgs[i].type, "energy");
        snprintf(inbox_msgs[i].sub_type, sizeof inbox_msgs[i].sub_type, "%s", i ? "usage" : "night_use");
        snprintf(inbox_msgs[i].text, sizeof inbox_msgs[i].text, "%s", msg);
    }
    inbox_count = 2;
    extern int screen_inbox_is_open(void);
    screen_inbox_show(); pump(20); nn_shot("message");
    lb = ect_find_label(lv_scr_act(), "energy / usage");
    lv_obj_t * t0 = ect_find_label(lv_scr_act(), msg);
    nn_check(t0 && lv_obj_get_height(t0) <= lv_obj_get_content_height(lv_obj_get_parent(t0)) && lb && lb->coords.y1 > t0->coords.y2, "the whole text fits in its row");
    sim_tap(SX(300), lb ? lb->coords.y2 : 0); pump(20); nn_check(screen_inbox_is_open() && lv_scr_act() == home, "another message stays in the list");
    sim_tap(SX(300), SY(76 + 45)); pump(40);
    nn_check(!screen_inbox_is_open() && lv_scr_act() == s && nn_has(12, nl ? "sinds 22 dec" : "since 22 Dec"), "a tap on the message opens the chart");
    prep_stats();

    /* "Je maandoverzicht staat klaar" (month_note.c): a tap opens the QR code, in January two; the whole text fits */
    for (int jan = 0; jan < 2; jan++) {
        char url[2][80];
        ui_go_home(); pump(40);
        month_note_text(2026, jan ? 12 : 11, "192.168.178.123", msg, sizeof msg);
        nn_check(month_note_urls(msg, url) == 1 + jan, "the addresses in the text");
        inbox_count = 1;
        snprintf(inbox_msgs[0].sub_type, sizeof inbox_msgs[0].sub_type, "month_report");
        snprintf(inbox_msgs[0].text, sizeof inbox_msgs[0].text, "%s", msg);
        screen_inbox_show(); pump(20);
        if (jan) nn_shot("month_message");
        nn_check(ect_find_label(lv_scr_act(), msg) != NULL, "the message");
        sim_tap(SX(300), SY(76 + 45)); pump(40);
        nn_shot(jan ? "month_qr_2" : "month_qr_1");
        nn_check(screen_inbox_is_open() && ect_find_label(lv_scr_act(), url[0] + 7) != NULL, "a tap opens the QR code");
        nn_check(!jan == !ect_find_label(lv_scr_act(), nl ? "Jaaroverzicht" : "Yearly report"), "the year only in January");
        char w[160] = "";
        lb = ect_find_label(lv_scr_act(), url[0] + 7);
        nn_check(lb && sim_overlaps(lv_obj_get_parent(lb), w, sizeof w) == 0, w);
        lb = ect_find_label(lv_scr_act(), nl ? "Sluiten" : "Close");
        if (lb) { lv_area_t a; lv_obj_get_coords(lb, &a); sim_tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2); }
        pump(40);
        nn_check(lb && screen_inbox_is_open() && !ect_find_label(lv_scr_act(), url[0] + 7), "Sluiten: back in Berichten");
    }
    ui_go_home(); pump(40); inbox_count = 0;
    settings.month_told = 202612; settings.month_note = 0; settings_save(); settings.month_told = 0; settings.month_note = 1; settings_load();
    nn_check(settings.month_told == 202612 && !settings.month_note, "the settings file keeps those too");
    settings.month_note = 1; settings.month_told = 0; settings_save();
    s = screen_stats_create(); pump(20);

    /* the chart repair that cannot make its backup says why; the notice at the bottom stays under the window */
    extern void energy_check_sim_found(int on), energy_check_fix_open(lv_obj_t * p), rrd_repair_sim_backup(void);
    extern int rrd_repair_status(char * t, int n, int * have);
    char why2[600];
    energy_check_sim_found(1); s = screen_stats_create(); pump(40);
    energy_check_fix_open(s);
    for (int i = 0; i < 200 && rrd_repair_status(NULL, 0, NULL) == 1; i++) { usleep(10000); pump(1); }
    setenv("SIM_FREE_KB", "230", 1); rrd_repair_sim_backup(); pump(80);
    rrd_repair_status(why2, sizeof why2, NULL);
    nn_check(strstr(why2, nl ? "0,2 MB vrij, 1 MB nodig" : "0.2 MB free, 1 MB needed") != NULL, "a full disk: how much room there is");
    nn_check(ect_find_label(s, why2) && ect_find_label(s, nl ? "Herstellen is niet gelukt" : "The repair did not work"), "it is in the window");
    screen_stats_create(); pump(20);
    lb = ect_find_label(s, why2); t0 = ect_find_label(s, nl ? "De gasgrafiek springt op 22 dec." : "The gas chart jumps on 22 Dec.");
    while (lb && lv_obj_get_parent(lb) != s) lb = lv_obj_get_parent(lb);
    while (t0 && lv_obj_get_parent(t0) != s) t0 = lv_obj_get_parent(t0);
    nn_check(lb && t0 && lv_obj_get_index(t0) < lv_obj_get_index(lb), "the notice is under the window");
    nn_shot("nobackup");
    setenv("SIM_FREE_KB", "9000", 1); rrd_repair_sim_backup(); pump(80);
    rrd_repair_status(why2, sizeof why2, NULL);
    nn_check(strstr(why2, nl ? "Stroom normaal is mislukt (8,7 MB vrij)" : "Electricity normal failed (8.7 MB free)") != NULL, "another reason: where to look");
    nn_shot("nobackup2");
    unsetenv("SIM_FREE_KB"); energy_check_sim_found(0);
    printf("[night-test] %d checks, %d failed\n", nn_n, nn_fail);
    return nn_fail ? 1 : 0;
}

/* `dial-tile-test [dir]`: the round thermostat tile (tile_dial.c, thermo_ring.c; BACKLOG 144) with real taps and drags, in
 * a wide and a tall tile, and together with the ring of the thermostat screen. */
#include "thermo_ring.h"
extern lv_obj_t * thermo_ring_sim_obj(lv_obj_t * ring, int what);
extern void       thermo_ring_sim_knob(lv_obj_t * ring, int tenths, int * x, int * y);
extern lv_obj_t * td_tile_sim_obj(int what, int i);
static int dt_n, dt_fail;
static const char * dt_where = "";
static void dt_check(int ok, const char * what) { dt_n++; if (!ok) { dt_fail++; printf("[dial-tile] FAIL %s: %s\n", dt_where, what); } }
#define DT_RING (td_tile_sim_obj(0, 0))
static void dt_mid(lv_obj_t * o, int * x, int * y) {
    lv_area_t a; lv_obj_update_layout(o); lv_obj_get_coords(o, &a);
    *x = (a.x1 + a.x2) / 2; *y = (a.y1 + a.y2) / 2;
}
static void dt_tap(lv_obj_t * o) { int x, y; if (!o) { dt_check(0, "an object to tap is missing"); return; } dt_mid(o, &x, &y); sim_tap(x, y); }
static void dt_drag(lv_obj_t * ring, int from, int to, int release) {        /* along the ring, as a finger does */
    int x, y;
    thermo_ring_sim_knob(ring, from, &x, &y); tap_x = x; tap_y = y; tap_pressed = 1; pump(5);
    for (int k = 1; k <= 12; k++) { thermo_ring_sim_knob(ring, from + (to - from) * k / 12, &x, &y); tap_x = x; tap_y = y; pump(3); }
    if (release) { tap_pressed = 0; pump(10); }
}
static const char * dt_text(lv_obj_t * ring, int what) { lv_obj_t * o = thermo_ring_sim_obj(ring, what); return o ? lv_label_get_text(o) : "(none)"; }
static int dt_big(lv_obj_t * ring, const char * t) { int ok = !strcmp(dt_text(ring, 4), t); if (!ok) printf("[dial-tile]   big number %s, expected %s\n", dt_text(ring, 4), t); return ok; }
static int dt_sp(int tenths) { return (int)(toon_state.setpoint * 10.0f + 0.5f) == tenths; }
static uint32_t dt_bigcol(void) { return lv_color_to32(lv_obj_get_style_text_color(thermo_ring_sim_obj(DT_RING, 4), 0)) & 0xffffff; }
static void dt_shot(const char * dir, const char * n) { if (dir) { char p[300]; snprintf(p, sizeof p, "%s/%s.ppm", dir, n); dump_ppm(p); } }
static void dt_home(const char * size) {          /* the home screen with only this tile */
    const char * dd = getenv("TOONUI_DATA_DIR");
    char p[300]; snprintf(p, sizeof p, "%s/toonui_layout.cfg", dd && dd[0] ? dd : ".");
    FILE * f = fopen(p, "w");
    if (f) { fprintf(f, "tile=20,0,0,0,%s,1,-1\n", size); fclose(f); }
    layout_load_named("");
    ui_refresh_home(); pump(60);              /* as after a change in the layout editor or of the theme */
}
static void dt_reset(void) { thermo_ring_drop_hold(); toon_state.setpoint = 19.5f; toon_state.indoor_temp = 20.0f; toon_state.program_state = PROG_BASE; toon_state.active_state = 1; pump(60); }
/* 1 when a tap opened the thermostat screen; goes back to the home screen */
static int dt_opened(lv_obj_t * home) {
    pump(30);
    if (lv_scr_act() == home) return 0;
    int ok = screen_thermostat_sim_obj(8, 0) != NULL;
    dt_tap(screen_thermostat_sim_obj(5, 0)); pump(60);
    dt_check(lv_scr_act() == home, "the X goes back to the home screen");
    return ok;
}

/* "dim-price-test [dir]": the block Stroomprijs of the dim screen (#199). 0 = pass. */
#include "dim_prices.h"
#include "energy_prices.h"
static int dpt_n, dpt_fail;
#define DPT(c, ...) do { dpt_n++; if (!(c)) { dpt_fail++; printf("[dim-price] FAIL %s: ", v); printf(__VA_ARGS__); printf("\n"); } } while (0)
static int dpt_hid(lv_obj_t * o) { return lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN); }
/* the colour in the middle of bar i, a little above (below) the line of zero */
static uint32_t dpt_px(const dim_prices_t * d, int i, float lo, float hi) {
    lv_area_t a;
    lv_obj_get_coords(d->bars, &a);
    int W = lv_area_get_width(&a), H = lv_area_get_height(&a) - lv_font_get_line_height(SF(14)) - 2;
    int y0 = a.y1 + (int)((float)H * hi / (hi - lo)), x = a.x1 + i * W / d->slots + W / d->slots / 2 - 1;
    return lv_color_to32(fb[(y0 + (d->v[i] < 0 ? 2 : -3)) * LV_HOR_RES + x]) & 0xffffff;
}
static int sim_dimprice_test(const char * dir) {
    extern void ep_sim_seed(int extreme);
    extern void ep_sim_known(int hours);
    static const struct { const char * name; int w, h, dyn, extreme, known; } T[] = {
        { "4x2", 4, 2, 1, 0, 99 }, { "2x2", 2, 2, 1, 0, 99 }, { "3x3", 3, 3, 1, 0, 99 }, { "12x3", 12, 3, 1, 0, 99 }, { "6x4", 6, 4, 1, 0, 99 },
        { "extreme", 4, 2, 1, 1, 99 }, { "extreme_2x2", 2, 2, 1, 1, 99 }, { "late_morning", 4, 2, 1, 0, 5 }, { "last_hour", 4, 2, 1, 0, 1 },
        { "no_prices", 2, 2, 1, 0, 0 }, { "no_contract", 2, 2, 0, 0, 99 } };
    settings.dyn_elec_surcharge = 0.13f;
    if (getenv("SIM_PRICE_LIVE") && dir) {                  /* only a picture, with the real prices (network) */
        double mk;
        settings.dyn_elec = 1;
        for (int i = 0; i < DB_COUNT; i++) g_dim_blocks[i].visible = 0;
        g_dim_blocks[DB_PRICES] = (dim_block_t){ 2, 2, 8, 3, 1 };
        for (int i = 0; i < 100 && !(ep_market_at(EP_ELEC, time(NULL), &mk) && ep_market_at(EP_ELEC, time(NULL) + 12 * 3600, &mk)); i++) usleep(200000);
        screen_dim_sim_forget();
        lv_scr_load(screen_dim_create()); pump(70);
        char p[300]; snprintf(p, sizeof p, "%s/dimprice_live.ppm", dir); dump_ppm(p);
        return 0;
    }
    while (time(NULL) % 3600 > 3585) usleep(500000);        /* not over the hour in the middle of a check */
    for (int t = 0; t < (int)(sizeof T / sizeof T[0]); t++) {
        const char * v = T[t].name;
        settings.dyn_elec = T[t].dyn;
        ep_sim_seed(T[t].extreme);
        ep_sim_known(T[t].known);
        for (int i = 0; i < DB_COUNT; i++) g_dim_blocks[i].visible = 0;
        g_dim_blocks[DB_PRICES] = (dim_block_t){ 0, 2, T[t].w, T[t].h, 1 };
        screen_dim_sim_forget();
        lv_scr_load(screen_dim_create()); pump(70);
        if (dir) { char p[300]; snprintf(p, sizeof p, "%s/dimprice_%s.ppm", dir, v); dump_ppm(p); }
        const dim_prices_t * d = dim_prices_sim();
        long now = (long)time(NULL) / 3600;
        DPT(d->bars != NULL && d->h0 == now, "the first bar is this hour");
        if (!d->bars) continue;
        if (!T[t].dyn || !T[t].known) {
            DPT(!dpt_hid(d->msg) && dpt_hid(d->bars) && dpt_hid(d->now) && dpt_hid(d->low) && dpt_hid(d->per), "no prices: a line of text only");
            DPT(lv_label_get_text(d->msg)[0] != 0, "it says why");
            lv_area_t m, b; lv_obj_get_coords(d->msg, &m); lv_obj_get_coords(lv_obj_get_parent(d->msg), &b);
            DPT(m.x1 >= b.x1 && m.x2 <= b.x2 && m.y1 >= b.y1 && m.y2 <= b.y2, "the text is inside the block");
            if (T[t].dyn) DPT(lv_area_get_height(&m) < 2 * lv_font_get_line_height(lv_obj_get_style_text_font(d->msg, 0)), "one line");
            continue;
        }
        int known = 72 - 24 - (int)(now % 24), want = known < d->fit ? known : d->fit;
        if (T[t].known < want) want = T[t].known;
        DPT(d->n == want && d->slots == (want < 12 ? 12 : want), "%d hours of %d, %d places", d->n, want, d->slots);
        DPT(dpt_hid(d->msg) && !dpt_hid(d->bars) && !dpt_hid(d->now), "the price and the bars");
        double mk = 0; char e[24];
        ep_market_at(EP_ELEC, time(NULL), &mk);
        snprintf(e, sizeof e, "\u20ac %.2f", ep_allin(EP_ELEC, mk));
        if (settings.language != LANG_EN) for (char * c = e; *c; c++) if (*c == '.') *c = ',';
        DPT(!strcmp(lv_label_get_text(d->now), e), "\"%s\" is not %s", lv_label_get_text(d->now), e);
        /* the labels of the top line: inside the block, not on each other, above the bars */
        lv_obj_t * o[3] = { d->now, d->per, d->low };
        lv_area_t a[3], b; lv_obj_get_coords(lv_obj_get_parent(d->now), &b);
        for (int i = 0, last = b.x1 - 1; i < 3; i++) {
            lv_obj_get_coords(o[i], &a[i]);
            if (dpt_hid(o[i]) || !lv_label_get_text(o[i])[0]) continue;
            DPT(a[i].x1 > last && a[i].x2 <= b.x2 && a[i].y1 >= b.y1, "label %d is in its place", i);
            last = a[i].x2;
        }
        if (T[t].w >= 4 && T[t].known > 1) DPT(!dpt_hid(d->low) && !dpt_hid(d->per), "room for the cheapest time and per kWh");
        lv_area_t ba; lv_obj_get_coords(d->bars, &ba);
        DPT(ba.x1 >= b.x1 && ba.x2 <= b.x2 && ba.y2 <= b.y2 && ba.y1 >= a[0].y2 - 1, "the bars are inside the block, under the price");
        /* the cheapest two hours are green, the dearest hour is orange (with a whole day known), and so on the screen */
        long cs = 0; double ca;
        int hc = ep_cheapest(2, &cs, &ca); cs = cs / 3600 - now;
        DPT(hc == (T[t].known > 1), "a cheapest time needs two hours");
        if (hc && cs + 1 < d->n) DPT(d->c[cs] == DP_CHEAP && d->c[cs + 1] == DP_CHEAP, "the cheapest hours are green");
        float lo = 0, hi = 0.05f; int top = 0, neg = 0;
        for (int i = 0; i < d->n; i++) { if (d->v[i] > hi) hi = d->v[i]; if (d->v[i] < lo) lo = d->v[i]; if (d->v[i] > d->v[top]) top = i; neg |= d->v[i] < 0; }
        if (T[t].known > 24) DPT(d->c[top] == DP_DEAR, "the dearest hour is orange");
        if (T[t].extreme && d->n >= 24) DPT(neg, "a price below zero is in it");
        static const uint32_t C[] = { 0, 0x4aa3ff, 0x3ccf7a, 0xff9a3c };
        int bad = 0;
        for (int i = 0; i < d->n; i++) if (d->v[i] > 0.05f * hi || d->v[i] < -0.05f * hi) {
            uint32_t w = lv_color_to32(lv_color_hex(C[d->c[i]])) & 0xffffff;
            if (dpt_px(d, i, lo, hi) != w) bad++;
        }
        DPT(!bad, "%d bars do not have their colour on the screen", bad);
    }
    /* + Tegel offers the block only with a dynamic contract */
    for (int dyn = 0; dyn < 2; dyn++) {
        const char * v = "editor";
        settings.dyn_elec = dyn;
        for (int i = 0; i < DB_COUNT; i++) g_dim_blocks[i].visible = 0;
        screen_dim_layout_editor_show(); pump(20);
        lt_tap_obj(screen_dim_layout_editor_sim_obj(11)); pump(10);
        lv_obj_t * first = screen_dim_layout_editor_sim_obj(14);
        DPT(first && !!ect_find_label(lv_obj_get_parent(first), dim_block_name(DB_PRICES)) == dyn, "dynamic contract %d: + Tegel", dyn);
        if (dir && dyn) { char p[300]; snprintf(p, sizeof p, "%s/dimprice_editor.ppm", dir); dump_ppm(p); }
        screen_dim_layout_editor_close(); pump(5);
    }
    printf("[dim-price] %d checks, %d failed\n", dpt_n, dpt_fail);
    return dpt_fail ? 1 : 0;
}

/* The step of - and + and of the ring (settings.setpoint_step): 0.1, 0.5 or 1 degree. */
static void dt_steps(void) {
    static const struct { int step, from, up, down; } T[] = {
        { 5, 195, 200, 190 }, { 5, 203, 205, 200 }, { 1, 195, 196, 194 }, { 10, 200, 210, 190 }, { 10, 205, 210, 200 }, { 7, 195, 200, 190 } };
    dt_where = "step";
    dt_home("6,4"); dt_reset();
    lv_obj_t * g = DT_RING;
    int was = settings.setpoint_step;
    for (unsigned i = 0; i < sizeof T / sizeof T[0]; i++) for (int up = 0; up < 2; up++) for (int ring = 0; ring < 2; ring++) {
        settings.setpoint_step = T[i].step;
        dt_reset(); toon_state.setpoint = (float)T[i].from / 10; pump(60);
        int want = up ? T[i].up : T[i].down; char b[16], w[80]; snprintf(b, sizeof b, "%d.%d", want / 10, want % 10);
        snprintf(w, sizeof w, "%s: step %d, %d %c is %d", ring ? "ring" : "tile", T[i].step, T[i].from, up ? '+' : '-', want);
        if (ring) { dt_tap(thermo_ring_sim_obj(g, up ? 2 : 1)); dt_check(dt_big(g, b) && dt_sp(want), w); }
        else { if (up) thermostat_setpoint_increase(); else thermostat_setpoint_decrease(); dt_check(dt_sp(want), w); }
    }
    settings.setpoint_step = 1; dt_reset();
    dt_drag(g, 195, 213, 1); int sp = (int)(toon_state.setpoint * 10 + 0.5f); dt_check(sp >= 211 && sp <= 215, "0.1: the ring stops at a tenth");
    settings.setpoint_step = 10; dt_reset();
    dt_drag(g, 195, 213, 1); dt_check(dt_sp(210), "1: the ring stops at a whole degree");
    dt_drag(g, 210, 55, 1); dt_check(dt_sp(60), "1: to the lowest"); dt_reset(); dt_drag(g, 195, 310, 1); dt_check(dt_sp(300), "1: to the highest");
    settings.setpoint_step = was; dt_reset();
}

static void dt_run(const char * size, int stands, const char * dir) {
    dt_where = size;
    dt_home(size); dt_reset();
    lv_obj_t * home = lv_scr_act(), * g = DT_RING;
    dt_check(g != NULL, "the tile has its ring"); if (!g) return;
    dt_check((td_tile_sim_obj(1, 0) != NULL) == stands, stands ? "the four stands are on it" : "no room for the stands");

    dt_check(dt_big(g, "19.5") && !strcmp(dt_text(g, 5), "20.0"), "the setpoint big, the room temperature small");
    uint32_t calm = dt_bigcol();
    dt_tap(thermo_ring_sim_obj(g, 2)); dt_check(dt_big(g, "20.0") && dt_sp(200), "+ : half a degree more");
    dt_check(dt_bigcol() != calm, "blue while you change it");
    dt_tap(thermo_ring_sim_obj(g, 1)); dt_tap(thermo_ring_sim_obj(g, 1)); dt_check(dt_big(g, "19.0") && dt_sp(190), "- twice: a degree less");
    dt_drag(g, 190, 220, 0); dt_check(dt_big(g, "22.0") && dt_sp(190), "while dragging: the number follows, nothing is sent yet");
    tap_pressed = 0; pump(10); dt_check(dt_big(g, "22.0") && dt_sp(220), "released: the setpoint is sent");
    int x, y;
    thermo_ring_sim_knob(g, 120, &x, &y); sim_tap(x, y); dt_check(dt_big(g, "22.0") && dt_sp(220), "a tap on the ring beside the knob does nothing");
    dt_drag(g, 100, 160, 1); dt_check(dt_big(g, "22.0") && dt_sp(220), "a drag that does not start on the knob does nothing");
    dt_drag(g, 220, 310, 1); dt_check(dt_big(g, "30.0") && dt_sp(300), "to the end: 30");
    dt_tap(thermo_ring_sim_obj(g, 2)); dt_check(dt_big(g, "30.0") && dt_sp(300), "+ at the end stays 30");
    static int waited;                             /* the real clock: once is enough */
    if (!waited++) { time_t t0 = time(NULL); while (time(NULL) - t0 < 5) { usleep(100000); pump(5); } pump(40);
    dt_check(dt_bigcol() == calm, "a few seconds later: white again"); }

    if (stands) {
        static const int want[4] = { 205, 195, 150, 170 };
        static const char * const txt[4] = { "20.5", "19.5", "15.0", "17.0" };
        dt_reset();
        for (int i = 3; i >= 0; i--) {
            dt_tap(thermo_ring_sim_obj(g, 2));                 /* a + just before: the stand must win at once */
            dt_tap(td_tile_sim_obj(1, i)); pump(60);
            dt_check(toon_state.active_state == i && dt_sp(want[i]) && dt_big(g, txt[i]), "a stand sets its temperature, shown at once");
            dt_check(toon_state.program_state != PROG_MANUAL, "with the program on it stays on");
        }
        toon_state.program_state = PROG_MANUAL; pump(60);
        dt_tap(td_tile_sim_obj(1, 2)); pump(60);
        dt_check(toon_state.active_state == 2 && toon_state.program_state == PROG_MANUAL, "in Handmatig a stand is held, the program stays off");
    }

    /* the ring of the thermostat screen at the same time */
    dt_reset();
    static time_t plus_at;          /* the screen stays in memory: for 3 s after a + there it opens with the setpoint big */
    while (time(NULL) - plus_at < 4) { usleep(50000); pump(2); }
    dt_tap(thermo_ring_sim_obj(g, 3)); pump(60);
    lv_obj_t * s = lv_scr_act() != home ? screen_thermostat_sim_obj(8, 0) : NULL;
    dt_check(s != NULL, "a tap in the middle opens the thermostat screen");
    if (s) {
        dt_check(dt_big(s, "20.0") && !strcmp(dt_text(s, 5), "19.5"), "there the room temperature is the big one");
        dt_tap(thermo_ring_sim_obj(s, 2)); plus_at = time(NULL); pump(60); dt_check(dt_big(s, "20.0") && dt_sp(200), "+ on the screen");
        dt_tap(screen_thermostat_sim_obj(5, 0)); pump(60);
        dt_check(lv_scr_act() == home && dt_big(g, "20.0"), "back: the tile shows the setpoint set on the screen");
        dt_tap(thermo_ring_sim_obj(g, 1)); dt_check(dt_big(g, "19.5") && dt_sp(195), "and goes on from it");
    }

    /* "vandaag als" locks the ring and the stands, a holiday only the stands (as on the screen): a tap opens the screen */
    dt_reset();
    time_t now = time(NULL); struct tm tm; localtime_r(&now, &tm);
    dt_check(thermo_dayas_start((tm.tm_wday + 9) % 7, DAYAS_TODAY) == 0 && thermo_dayas_running(), "vandaag als starts");
    pump(80); dt_shot(dir, "als");
    int sp = (int)(toon_state.setpoint * 10.0f + 0.5f);
    for (int k = 1; k <= 2; k++) { dt_tap(thermo_ring_sim_obj(g, k)); dt_check(dt_opened(home) && dt_sp(sp), "vandaag als: - and + change nothing and open the screen"); }
    thermo_ring_sim_knob(g, sp, &x, &y); sim_tap(x, y); dt_check(dt_opened(home) && dt_sp(sp), "vandaag als: so does the knob");
    if (stands) { int a = toon_state.active_state; dt_tap(td_tile_sim_obj(1, 3)); dt_check(dt_opened(home) && toon_state.active_state == a, "vandaag als: so does a stand"); }
    thermo_dayas_stop(); pump(80);
    dt_reset();
    dt_tap(thermo_ring_sim_obj(g, 2)); dt_check(lv_scr_act() == home && dt_sp(200), "stopped: + works again");
    if (stands) {
        thermo_holiday_start(time(NULL) + 3 * 86400); pump(80); dt_shot(dir, "vakantie");
        int a = toon_state.active_state;
        dt_tap(td_tile_sim_obj(1, 0)); dt_check(dt_opened(home) && toon_state.active_state == a, "a holiday: a stand opens the screen");
        thermo_holiday_stop(); pump(80);
        dt_reset(); dt_tap(td_tile_sim_obj(1, 0)); pump(60); dt_check(lv_scr_act() == home && toon_state.active_state == 0, "after the holiday the stands work again");

        /* a boost: shown while its temperature is the one that is set; a stand ends it */
        extern int thermo_boost_start(void), thermo_boost_active(void), thermo_boost_holds(void);
        dt_reset(); settings.boost_until = 0;
        dt_check(thermo_boost_start() == 0 && thermo_boost_holds() && dt_sp(205), "a boost starts and holds"); pump(80);
        if (!strcmp(size, "6,4")) dt_check(kt_find(home, "Boost ") != NULL, "the tile names the boost");   /* a small ring has no words */ dt_shot(dir, "boost");
        thermostat_set_program(2); pump(80);                       /* the program's next switch, or the app */
        dt_check(thermo_boost_active() && !thermo_boost_holds(), "another temperature: the boost no longer holds");
        dt_check(kt_find(home, "Boost ") == NULL, "and the tile does not name it"); dt_shot(dir, "boost_voorbij");
        dt_tap(td_tile_sim_obj(1, 0)); pump(60); dt_check(!settings.boost_until && toon_state.active_state == 0, "a stand ends the boost");
    }

    /* the home screen is made again (theme, layout) with a finger on the knob */
    dt_reset();
    dt_drag(g, 195, 280, 0);
    dt_home(size);
    tap_pressed = 0; pump(40);
    dt_check(DT_RING != NULL && dt_sp(195) && dt_big(DT_RING, "19.5"), "made again during a drag: nothing sent, the new tile works");
    dt_tap(thermo_ring_sim_obj(DT_RING, 2)); dt_check(dt_big(DT_RING, "20.0") && dt_sp(200), "and takes a tap");
}

/* ---- app tiles (#187): scripts/app_tile_test.sh gives a folder with apps (TOONUI_INTEG_ROOT) ----
 * The test app (tests/apptile/testapp_tile.c) counts its calls in a struct that it exports through its cfg. */
#include "tile_app.h"
static int at_n, at_fail;
static void at_check(int ok, const char * what) { at_n++; if (!ok) at_fail++; printf("[apptile-test] %s %s\n", ok ? "ok  " : "FAIL", what); }
static int at_count(const char * key) {          /* what the test app counted, from its own file */
    const char * dd = getenv("TOONUI_DATA_DIR");
    char p[300], l[120];
    int v = -1; size_t k = strlen(key);
    snprintf(p, sizeof p, "%s/toonui_app_testapp.cfg", dd && dd[0] ? dd : ".");
    FILE * f = fopen(p, "r");
    if (!f) return 0;
    while (fgets(l, sizeof l, f)) if (!strncmp(l, key, k) && l[k] == '=') v = atoi(l + k + 1);
    fclose(f);
    return v < 0 ? 0 : v;
}
static void at_home(const char * size, int page, const char * app) {
    const char * dd = getenv("TOONUI_DATA_DIR");
    char p[300]; snprintf(p, sizeof p, "%s/toonui_layout.cfg", dd && dd[0] ? dd : ".");
    FILE * f = fopen(p, "w");
    if (f) {
        if (page) fprintf(f, "tile=%d,0,0,0,6,4,1,-1\n", LT_CLOCK);
        fprintf(f, "tile=%d,%d,0,0,%s,1,-1\n", LT_SLOT, page, size);
        fclose(f);
    }
    layout_load_named("");
    for (int s = 0; s < TILE_SLOT_COUNT; s++) tile_slots_set(s, "");        /* page 2 without tiles shows four slots of its own */
    for (int i = 0; i < g_layout.count; i++) { int s = layout_tile_slot(&g_layout, i); if (s >= 0) tile_slots_set(s, app); }
    ui_refresh_home(); pump(60);
}
static void at_wait(int ms) { for (uint32_t t = lv_tick_get(); lv_tick_elaps(t) < (uint32_t)ms; ) { pump(1); usleep(2000); } }
static void at_shot(const char * dir, const char * name) {
    if (!dir) return;
    char p[400]; snprintf(p, sizeof p, "%s/%s.ppm", dir, name);
    lv_obj_invalidate(lv_scr_act()); pump(5); dump_ppm(p);
}
/* The dim screen with one Integratie block that shows `app`, built new and loaded. */
static lv_obj_t * at_dim(int w, int h, const char * app) {
    extern void screen_dim_sim_forget(void);
    for (int i = 0; i < DB_COUNT; i++) g_dim_blocks[i].visible = 0;
    g_dim_blocks[DB_CLOCK] = (dim_block_t){ 0, 0, 4, 2, 1 };
    g_dim_blocks[DB_INTEG2] = (dim_block_t){ 4, 0, w, h, 1 };
    for (int k = 0; k < TILE_SLOT_DIM_N; k++) tile_slots_set(tile_slot_dim_k(k), k == 1 ? app : "");
    screen_dim_sim_forget();
    lv_obj_t * d = screen_dim_create();
    ui_push(d); pump(60);
    return d;
}
static void at_dim_part(const char * dir) {
    lv_obj_t * home = lv_scr_act();
    settings.dim_theme = 0;
    lv_obj_t * d = at_dim(6, 4, "testapp");
    at_check(tile_app_sim_count() == 1 && at_count("dim_created") == 1 && at_count("dim_cells") == 604, "the dim screen: the app draws its block");
    at_check((unsigned)at_count("dim_bits") == 0x7fffffffu && at_count("dim_shown") == 1, "with everything in the first update, and it is told that it is on");
    at_check(at_count("dim_text") == 1 && at_count("dim_back") == 0, "light on black, whatever the theme of the home screen");
    int a = at_count("dim_ticks"); at_wait(2000); int b = at_count("dim_ticks") - a;
    at_check(b >= 4 && b <= 11, "at most 5 steps a second");
    lv_obj_t * hit = NULL;
    { lv_point_t p = { DISP_HOR / 2, DISP_VER / 4 }; hit = lv_indev_search_obj(d, &p); }
    at_check(hit == d, "a tap on the block is a tap on the screen: it wakes");
    at_check(!ect_find_label(d, "--") || !lv_obj_is_visible(ect_find_label(d, "--")), "the texts of an ordinary app are not there");
    ui_pop(); pump(40);
    a = at_count("dim_ticks"); at_wait(600);
    at_check(lv_scr_act() == home && at_count("dim_ticks") == a && at_count("dim_shown") == 0, "the home screen again: no steps");
    settings.dim_theme = 1; settings.home_light_mode = 0; settings.ui_theme = UI_THEME_BLUE; ui_push(d); pump(60);
    at_check(at_count("dim_created") == 2 && at_count("dim_destroyed") == 1 && at_count("dim_back") != 0, "another look of the dim screen: made again, with that colour");
    tile_slots_set(TILE_SLOT_DIM2, ""); at_wait(1300);
    at_check(tile_app_sim_count() == 0 && at_count("dim_destroyed") == 2, "another choice for the block: the app's own is gone");
    at_check(ect_find_label(d, tr("kies een app in de dim-indeling", "choose an app in the dim layout")) != NULL, "and the ordinary texts are back");
    tile_slots_set(TILE_SLOT_DIM2, "weggehaald"); at_wait(1300);
    at_check(ect_find_label(d, tr("app ontbreekt", "app is missing")) != NULL, "an app that is not installed: says so"); at_shot(dir, "dim_missing");
    ui_pop(); pump(40);
    settings.dim_theme = 0;
    static const struct { int w, h; const char * name, * icon; float mm; int burn, theme; } EX[] = {
        { 8, 8, "dim_rain", "f", 2, 1, 0 }, { 4, 4, "dim_sun", "a", 0, 0, 0 }, { 3, 3, "dim_snow_theme", "i", 1, 1, 1 } };
    for (int i = 0; i < 3; i++) {
        settings.dim_theme = EX[i].theme;
        sim_rain_set(EX[i].mm > 0 ? "heavy3h" : "dry");
        snprintf(weather_state.current_icon, sizeof weather_state.current_icon, "%s", EX[i].icon);
        weather_state.connected = 1; weather_state.current_temp = EX[i].icon[0] == 'i' ? -1.5f : 12.4f; toon_state.burner_on = EX[i].burn;
        at_dim(EX[i].w, EX[i].h, "voorbeeldweer");
        at_check(tile_app_sim_count() == 1, EX[i].name);
        at_wait(900);
        at_check(tile_app_sim_unpaired() == 0, "every drawing has its start");
        at_shot(dir, EX[i].name);
        tile_slots_set(TILE_SLOT_DIM2, ""); at_wait(1100);
        ui_pop(); pump(40);
    }
    settings.dim_theme = 0;
    /* "+ Tegel" of Tegelindeling, tab Dimscherm: the apps with a block of their own are in the list */
    dim_layout_reset_default();
    for (int k = 0; k < TILE_SLOT_DIM_N; k++) { g_dim_blocks[dim_integ_block(k)].visible = 0; tile_slots_set(tile_slot_dim_k(k), ""); }
    g_dim_blocks[DB_AGENDA].visible = 0;
    g_dim_blocks[DB_WASTE].visible = 0;              /* the standard dim screen has no room of 3 by 3: the top left corner is free now, 4 by 3 */
    screen_dim_layout_editor_show(); pump(60);
    lv_obj_t * l = ect_find_label(lv_layer_top(), tr("+ Tegel", "+ Tile"));
    if (!l) l = ect_find_label(lv_scr_act(), tr("+ Tegel", "+ Tile"));
    at_check(l != NULL, "the dim editor has + Tegel");
    if (l) lv_event_send(lv_obj_get_parent(l), LV_EVENT_CLICKED, NULL);
    pump(40); at_shot(dir, "dim_add");
    l = ect_find_label(lv_layer_top(), "Voorbeeld: huis met weer"); if (!l) l = ect_find_label(lv_scr_act(), "Voorbeeld: huis met weer");
    at_check(l != NULL, "the app is in the list of blocks");
    if (l) lv_event_send(lv_obj_get_parent(l), LV_EVENT_CLICKED, NULL);
    pump(40); at_shot(dir, "dim_added");
    at_check(screen_dim_layout_editor_changed(), "and is added");
    screen_dim_layout_editor_commit();
    at_check(!strcmp(settings.tile_slot_dim, "voorbeeldweer") && g_dim_blocks[DB_INTEG].visible && g_dim_blocks[DB_INTEG].w >= 3, "Opslaan: the block shows that app");
    at_check(g_dim_blocks[DB_INTEG].col == 0 && g_dim_blocks[DB_INTEG].row == 0 && g_dim_blocks[DB_INTEG].w == 4 && g_dim_blocks[DB_INTEG].h == 3, "in the free corner, and not over another block");
    screen_dim_layout_editor_close(); pump(40);
    while (lv_scr_act() != home) { ui_pop(); pump(20); }
}
static int sim_apptiletest(const char * part, const char * dir) {
    extern void logstamp_start(void);
    logstamp_start();
    tile_slots_init(); ui_init(); tile_app_init(); pump(40);
    if (!strcmp(part, "crash") && dir && !strcmp(dir, "dim")) {
        setenv("TESTAPP_CRASH", dir, 1);
        at_dim(6, 4, "testapp");
        printf("[apptile-test] FAIL it did not crash\n");
        return 1;
    }
    if (!strcmp(part, "crash")) {                /* does not come back: the app crashes in its tap (or in what `dir` names) */
        setenv("TESTAPP_CRASH", dir ? dir : "tap", 1);
        at_home("6,4", 0, "testapp");
        sim_tap(DISP_HOR / 4, DISP_VER / 4);
        at_wait(500);
        printf("[apptile-test] FAIL it did not crash\n");
        return 1;
    }
    if (!strcmp(part, "after")) {                /* the start after that crash */
        at_home("6,4", 0, "testapp");
        at_check(tile_app_sim_count() == 0, "after a crash: the tile is off");
        at_shot(dir, "crashed");
        sim_tap(DISP_HOR / 4, DISP_VER / 4); pump(60);
        at_check(tile_app_sim_count() == 1, "a tap tries it again");
        at_home("6,4", 0, "");
        printf("[apptile-test] %d checks, %d failed\n", at_n, at_fail);
        return at_fail ? 1 : 0;
    }
    if (!strcmp(part, "dimoff")) {               /* the start after a crash on the dim screen, and the app installed again */
        lv_obj_t * d = at_dim(6, 4, "testapp");
        at_check(tile_app_sim_count() == 0, "after a crash on the dim screen: the block is off");
        at_check(fo_find_text(d, tr("installeer hem opnieuw", "install it again")), "and says what to do");
        at_shot(dir, "dim_crashed");
        char c[300]; const char * r = getenv("TOONUI_INTEG_ROOT");
        snprintf(c, sizeof c, "mv '%s/testapp' '%s/../away'", r, r);
        at_check(system(c) == 0, "(the app is removed)"); tile_slots_init(); at_wait(1300);
        snprintf(c, sizeof c, "mv '%s/../away' '%s/testapp'", r, r);
        at_check(system(c) == 0, "(and installed again)"); tile_slots_init(); at_wait(1300);
        at_check(tile_app_sim_count() == 1, "the same version installed again: on");
        printf("[apptile-test] %d checks, %d failed\n", at_n, at_fail);
        return at_fail ? 1 : 0;
    }
    if (!strcmp(part, "off")) {                  /* crashed, and not tapped: still off, until the app is updated */
        at_home("6,4", 0, "testapp");
        at_check(tile_app_sim_count() == 0, "the next start: still off");
        char c[500]; snprintf(c, sizeof c, "cp '%s/testapp/testapp_tile.%s.so' '%s/n' && touch -d '2026-01-01' '%s/n' && mv '%s/n' '%s/testapp/testapp_tile.%s.so'",
            getenv("TOONUI_INTEG_ROOT"), DISP_HOR < 1000 ? "sim1" : "sim", getenv("TOONUI_INTEG_ROOT"), getenv("TOONUI_INTEG_ROOT"), getenv("TOONUI_INTEG_ROOT"),
            getenv("TOONUI_INTEG_ROOT"), DISP_HOR < 1000 ? "sim1" : "sim");
        at_check(system(c) == 0, "(the app is updated)");
        tile_slots_init(); pump(200); at_wait(1200);
        at_check(tile_app_sim_count() == 1, "an update of the app switches it on again");
        printf("[apptile-test] %d checks, %d failed\n", at_n, at_fail);
        return at_fail ? 1 : 0;
    }
    /* the normal life of a tile */
    at_home("6,4", 0, "testapp");
    lv_obj_t * home = lv_scr_act();
    at_check(tile_app_sim_count() == 1, "an installed app draws its own tile");
    at_check(at_count("w") > DISP_HOR / 3 && at_count("cells_w") == 6 && at_count("cells_h") == 4, "it gets its size, in pixels and in cells");
    at_check(at_count("corner") == 0, "not under the settings button");
    at_check((unsigned)at_count("bits") == 0x7fffffffu, "the first update has every bit");
    at_check(at_count("short") == 1, "an older app with a smaller struct: nothing is written past its end");
    at_check(at_count("shown") == 1, "it is told that it is on the screen");
    at_wait(700);
    int a = at_count("ticks");
    at_check(a >= 5 && a <= 20, "it gets its steps, at most 20 a second");
    int u = at_count("updates");
    at_wait(1500);
    at_check(at_count("updates") <= u + 1, "nothing changed: no update (but for a new minute)");
    /* look at the update with this bit, not at the last one: a new minute right after it is an update too */
    u = at_count("updates"); toon_state.setpoint += 1;
    for (int i = 0; i < 40 && !(at_count("updates") > u && (at_count("bits") & 4)); i++) at_wait(50);
    at_check(at_count("bits") == 4 || at_count("bits") == 5, "the setpoint changed: the bit of the thermostat only");
    at_check(at_count("setpoint10") == (int)lroundf(toon_state.setpoint * 10), "and it reads the new setpoint");
    sim_tap(DISP_HOR / 4, DISP_VER / 4);
    at_check(at_count("taps") == 1, "a tap goes to the app");
    at_check(lv_scr_act() != home, "which opens the thermostat");
    pump(20); a = at_count("ticks"); at_wait(600);
    at_check(at_count("ticks") == a && at_count("shown") == 0, "another screen over it: no steps");
    while (lv_scr_act() != home) { ui_pop(); pump(40); }
    at_wait(400);
    at_check(at_count("ticks") > a && at_count("shown") == 1, "back on the home screen: it goes on");
    at_home("12,8", 0, "testapp");
    at_check(at_count("cells_w") == 12 && at_count("cells_h") == 8 && tile_app_sim_count() == 1, "a whole page");
    at_check(at_count("corner") > 0, "with the settings button over its corner");
    at_check(at_count("destroyed") == at_count("created") - 1, "the tile that went freed its data");
    at_home("6,4", 1, "testapp");
    a = at_count("ticks"); at_wait(600);
    at_check(at_count("ticks") == a && at_count("shown") == 0, "on page 2, with page 1 on the screen: no steps");
    extern void home_sim_show_page(int n);
    home_sim_show_page(1); at_wait(600);
    at_check(at_count("ticks") > a && at_count("shown") == 1, "page 2 on the screen: it goes on");
    home_sim_show_page(0);
    at_home("6,4", 0, "oldapp");
    at_check(tile_app_sim_count() == 0, "made with another LVGL: refused");
    at_shot(dir, "refused");
    at_home("6,4", 0, "newapp");
    at_check(tile_app_sim_count() == 0, "made for a newer FreeToon: refused");
    at_home("2,2", 0, "voorbeeldweer");
    at_check(tile_app_sim_count() == 0, "smaller than the app can be: says so");
    at_shot(dir, "small");
    static const struct { const char * size, * name; const char * icon; float mm; int burn; } EX[] = {
        { "12,8", "ex_page_rain", "f", 2, 1 }, { "6,4", "ex_6x4_sun", "a", 0, 0 }, { "4,4", "ex_4x4_snow", "i", 1, 1 }, { "3,3", "ex_3x3", "b", 0, 0 } };
    for (int i = 0; i < 4; i++) {
        extern void buienradar_rain_sim_set(const buienradar_rain_snapshot_t * in);
        sim_rain_set(EX[i].mm > 0 ? "heavy3h" : "dry");
        snprintf(weather_state.current_icon, sizeof weather_state.current_icon, "%s", EX[i].icon);
        weather_state.connected = 1; weather_state.current_temp = EX[i].icon[0] == 'i' ? -1.5f : 12.4f;
        toon_state.burner_on = EX[i].burn;
        at_home(EX[i].size, 0, "voorbeeldweer");
        at_check(tile_app_sim_count() == 1, EX[i].name);
        at_wait(900);
        at_check(tile_app_sim_unpaired() == 0, "every drawing has its start: the guard and the time of a step");
        at_shot(dir, EX[i].name);
    }
    settings.home_light_mode = !settings.home_light_mode; ui_refresh_home(); pump(60);
    at_check(tile_app_sim_count() == 1, "another theme: made again");
    at_home("6,4", 0, "");
    at_check(tile_app_sim_count() == 0 && at_count("destroyed") == at_count("created"), "no app on the tile any more: all freed");
    at_home("6,4", 0, "weggehaald");
    at_check(fo_find_text(lv_scr_act(), tr("App ontbreekt", "App is missing")), "a tile of an app that is not installed: says so");
    at_shot(dir, "missing");
    at_home("6,4", 0, "");
    at_dim_part(dir);
    printf("[apptile-test] %d checks, %d failed\n", at_n, at_fail);
    return at_fail ? 1 : 0;
}

static int sim_dialtest(const char * dir) {
    settings.boost_until = 0;
    ui_init(); pump(40);
    dt_steps();
    dt_run("6,4", 1, dir);         /* wide: the stands in a column */
    dt_run("3,5", 1, NULL);        /* tall: under the ring */
    dt_run("2,2", 0, NULL);        /* the ring alone, small */
    dt_run("3,2", 0, NULL);        /* with the state in words */
    for (int i = 0; i < 6; i++) { dt_home(i & 1 ? "4,3" : "2,3"); }
    printf("[dial-tile] %d checks, %d failed\n", dt_n, dt_fail);
    return dt_fail ? 1 : 0;
}

/* `camera-tile-test [dir]`: the Camera tiles (tile_camera.c), the window Camera's (settings_camera.c) and the camera full
 * screen (camera.c, doorbell.c). Run it with scripts/camera_tile_test.sh, which gives it a fake go2rtc and Home Assistant
 * (SIM_CAM_PORT, SIM_CAM_LOG) and drawn pictures (SIM_CAM_PICS). With dir the pictures of the screens. */
static int cm_n, cm_fail;
static void cm_check(int ok, const char * what) {
    cm_n++;
    if (!ok) cm_fail++;
    if (!ok || getenv("SIM_TEST_VERBOSE")) fprintf(stderr, "[camera-tile] %s %s\n", ok ? "ok  " : "FAIL", what);
}
static void cm_shot(const char * dir, const char * n) { if (dir) { char p[300]; snprintf(p, sizeof p, "%s/%s.ppm", dir, n); dump_ppm(p); } }
static void cm_home(const char * tiles) {             /* the home screen with these layout lines */
    char p[300]; snprintf(p, sizeof p, "%s/toonui_layout.cfg", getenv("TOONUI_DATA_DIR") ? getenv("TOONUI_DATA_DIR") : ".");
    FILE * f = fopen(p, "w");
    if (f) { fputs(tiles, f); fclose(f); }
    layout_load_named("");
    ui_refresh_home(); pump(60);
}
static const char * cm_pic(const char * n) { static char p[300]; snprintf(p, sizeof p, "%s/cam_%s.jpg", getenv("SIM_CAM_PICS") ? getenv("SIM_CAM_PICS") : ".", n); return p; }
/* a label on show under o with this text in it */
static lv_obj_t * cm_find(lv_obj_t * o, const char * part) {
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return NULL;
    if (lv_obj_check_type(o, &lv_label_class) && strstr(lv_label_get_text(o), part)) return o;
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); i++) { lv_obj_t * r = cm_find(lv_obj_get_child(o, i), part); if (r) return r; }
    return NULL;
}
static int cm_requests(const char * part) {           /* lines with this text in the mock's log */
    int c = 0; char l[600];
    FILE * f = fopen(getenv("SIM_CAM_LOG") ? getenv("SIM_CAM_LOG") : "", "r");
    while (f && fgets(l, sizeof l, f)) c += strstr(l, part) != NULL;
    if (f) fclose(f);
    return c;
}
static void cm_live(int ms) { for (int t = 0; t < ms; t += 50) { usleep(50000); pump(10); } }       /* the worker runs on the real clock */
static int cm_until_picture(int k, int ms) {
    for (int t = 0; t < ms; t += 50) { if (camtile_sim_state(k) == 1) return 1; usleep(50000); pump(10); }
    return 0;
}
static void cm_tap(int k) {                           /* a tap in the middle of the tile */
    extern lv_obj_t * screen_home_sim_camera(int k);
    lv_area_t a; lv_obj_get_coords(screen_home_sim_camera(k), &a);
    sim_tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2); pump(60);
}
/* ---- the photo behind the dim screen (#165): scripts/dim_photo_test.sh makes the gallery ---- */
#include "wallpaper.h"
#include <sys/socket.h>
extern lv_obj_t * settings_wallpaper_sim_obj(int which);
extern lv_obj_t * settings_display_sim_wall(int which);
extern lv_obj_t * screen_dim_sim_wall(void);
extern int pwa_sim_connect(void);
extern const char * wallpaper_sim_have(void);
extern const char * settings_wallpaper_name(int slot);
extern void settings_display_sim_tab(int i);
static int wp_n, wp_fail;
static void wp_check(int ok, const char * what) {
    wp_n++;
    if (!ok) wp_fail++;
    if (!ok || getenv("SIM_TEST_VERBOSE")) fprintf(stderr, "[dim-photo] %s %s\n", ok ? "ok  " : "FAIL", what);
}
static void wp_shot(const char * dir, const char * n) { if (dir) { char p[300]; snprintf(p, sizeof p, "%s/%s.ppm", dir, n); dump_ppm(p); } }
static void wp_live(int ms) { for (int t = 0; t < ms; t += 20) { usleep(20000); wallpaper_poll(); pump(4); } }
static int wp_until(int (*done)(void), int ms) {      /* the jobs run on the real clock */
    for (int t = 0; t < ms; t += 20) { if (done()) { pump(40); return 1; } wp_live(20); }
    return 0;
}
static int wp_gal_done(void)   { return wallpaper_gallery_state() != WALL_BUSY; }
static int wp_photo_done(void) { return wallpaper_state(0) != WALL_BUSY && wallpaper_state(1) != WALL_BUSY; }
static int wp_there(void)      { return wallpaper_img() != NULL; }
static int wp_gone(void)       { return wallpaper_img() == NULL; }
static lv_obj_t * wp_cell(int i) { return settings_wallpaper_sim_obj(10 + i); }
static int wp_thumbs_done(void) { return wallpaper_thumbs_state() != WALL_BUSY; }
static int wp_until(int (*done)(void), int ms);
extern int settings_wallpaper_sim_drawn(int k);
static int wp_has(int k) { return settings_wallpaper_sim_drawn(k); }   /* its preview is on the screen */
static int wp_prev(int k) { return wp_cell(2 + k) && wp_until(wp_thumbs_done, 30000) && wp_has(k); }        /* its tab opens, the preview comes */
static int wp_marked(int i) { return wp_cell(i) && !lv_obj_has_flag(lv_obj_get_child(wp_cell(i), -1), LV_OBJ_FLAG_HIDDEN); }
static int wp_file(const char * n) { char p[300]; snprintf(p, sizeof p, "%s/freetoon_wall/%s", getenv("TOONUI_DATA_DIR"), n); return access(p, R_OK) == 0; }
static long wp_light(void) {                          /* the mean light of the photo on the dim screen, 0..255 */
    const lv_img_dsc_t * d = wallpaper_img();
    if (!d) return -1;
    const lv_color_t * p = (const lv_color_t *)d->data;
    long s = 0, n = (long)d->header.w * d->header.h;
    for (long i = 0; i < n; i++) s += lv_color_brightness(p[i]);
    return s / n;
}
static size_t wp_read(const char * name, char ** out) {
    char p[300]; snprintf(p, sizeof p, "%s/%s", getenv("SIM_WALL_PICS") ? getenv("SIM_WALL_PICS") : ".", name);
    FILE * f = fopen(p, "rb");
    size_t n = 0;
    *out = calloc(1, 3 << 20);
    if (f) { n = fread(*out, 1, 3 << 20, f); fclose(f); }
    return n;
}
/* One request to the web server's code, without its port. The answer in `ans`. */
static void wp_http(const char * head, const char * body, size_t len, long say, char * ans, size_t n) {
    char h[400];
    int fd = pwa_sim_connect();
    size_t got = 0; ssize_t k;
    int hn = snprintf(h, sizeof h, "%s HTTP/1.1\r\nHost: toon:10081\r\nContent-Length: %ld\r\n\r\n", head, say);
    ans[0] = 0;
    if (send(fd, h, (size_t)hn, MSG_NOSIGNAL) != hn) { close(fd); return; }
    for (size_t o = 0; o < len; o += (size_t)k) { k = send(fd, body + o, len - o, MSG_NOSIGNAL); if (k <= 0) break; }
    shutdown(fd, SHUT_WR);
    while (got < n - 1 && (k = recv(fd, ans + got, n - 1 - got, 0)) > 0) got += (size_t)k;
    ans[got] = 0;
    close(fd);
}

static int sim_dimphototest(const char * dir) {
    /* This test changes its gallery (index.json, the previews). Only ever the made-up one of scripts/dim_photo_test.sh:
     * once it overwrote the list of the real photos. */
    {
        const char * gal = getenv("SIM_WALL_GALLERY");
        char p[400];
        snprintf(p, sizeof p, "%s/thumb/kleuren.jpg", gal && !strncmp(gal, "file://", 7) ? gal + 7 : "/none");
        if (access(p, R_OK) != 0) {
            fprintf(stderr, "[dim-photo] SIM_WALL_GALLERY is not the made-up gallery: use scripts/dim_photo_test.sh\n");
            return 2;
        }
    }
    static char ans[70000];
    char * jpg, * big;
    signal(SIGPIPE, SIG_IGN);
    settings.pwa_login_enabled = 0;
    settings.dim_wall[0] = settings.dim_wall_name[0] = 0;
    settings.dim_wall_light = 1;
    ui_init(); pump(40);
    wp_check(!wallpaper_img() && !strcmp(settings_wallpaper_name(0), tr("Geen", "None")), "at first there is no photo");
    wp_check(wallpaper_id_ok("aarde-maan") && !wallpaper_id_ok("../x") && !wallpaper_id_ok("a b") && !wallpaper_id_ok("A") &&
             !wallpaper_id_ok("a.jpg") && !wallpaper_id_ok("a'b") && !wallpaper_id_ok("abcdefghijklmnopqrstuvwxyz-012345"), "names that may go into a path");

    /* ---- Scherm > Dimscherm, and the window without internet ---- */
    fo_open(open_display_modal);
    settings_display_sim_tab(2); pump(20);
    fo_layout("display, dim screen, no photo");
    wp_check(settings_display_sim_wall(0) && fo_off(lv_obj_get_parent(settings_display_sim_wall(1))), "no photo: its brightness is greyed");
    wp_shot(dir, "scherm_geen");
    { extern void settings_wallpaper_sim_shown(void); extern void open_wallpaper_modal(int, void (*)(void)); open_wallpaper_modal(0, settings_wallpaper_sim_shown); }
    wp_check(wallpaper_gallery_state() == WALL_BUSY, "the window fetches the previews");
    wp_check(wp_cell(1) && !wp_cell(2), "meanwhile: Geen and Eigen foto are there");
    wp_check(wp_until(wp_gal_done, 20000) && wallpaper_gallery_state() == WALL_FAILED, "no internet: that is noticed");
    pump(60);
    fo_layout("wallpaper, no internet");
    wp_shot(dir, "venster_geen_internet");
    wp_check(fo_find_text(cur_modal, tr("Opnieuw", "Again")) && wp_marked(0) && !wp_marked(1), "a button Opnieuw; Geen is the choice");

    /* ---- the gallery ---- */
    setenv("TOONUI_WALL_URL", getenv("SIM_WALL_GALLERY") ? getenv("SIM_WALL_GALLERY") : "file:///none", 1);
    lv_obj_t * again = wt_find_label(cur_modal, tr("Opnieuw", "Again"));
    if (again) lv_event_send(lv_obj_get_parent(again), LV_EVENT_CLICKED, NULL);
    pump(10);
    wp_check(wp_until(wp_gal_done, 30000) && wallpaper_gallery_count() == 3, "Opnieuw: three photos, the one with a bad name is left out");
    pump(60);
    fo_layout("wallpaper, gallery");
    wp_shot(dir, "venster");
    {
        extern ui_tabs_t * settings_wallpaper_sim_tabs(void);
        ui_tabs_t * tb = settings_wallpaper_sim_tabs();
        wp_check(tb->n == 4 && tb->sel == 0, "tabs: my choice, the two categories with a photo, and Overig");
        wp_check(fo_find_text(tb->bar, tr("Buiten", "Outside")) && fo_find_text(tb->bar, tr("Kunst", "Art")) && fo_find_text(tb->bar, tr("Overig", "Other")) &&
                 !fo_find_text(tb->bar, tr("Leeg", "Empty")), "their names come from the list; an empty category has no tab");
        wp_check(!wp_has(0) && !wp_has(1) && !wp_has(2), "no photo chosen: no preview is fetched");
        wp_check(wp_prev(0) && tb->sel == 1 && !wp_has(1) && !wp_has(2), "a tab: its preview comes, and only that one");
        pump(20); fo_layout("wallpaper, a category"); wp_shot(dir, "venster_categorie");
        wp_check(wp_prev(1) && tb->sel == 2 && !wp_has(0), "the next tab: the previews of the last one leave the memory");
        wp_check(wp_prev(2) && tb->sel == 3, "a photo without a category is under Overig");
        for (int i = 0; i < 12; i++) { lv_event_send(lv_obj_get_child(tb->bar, i % 4), LV_EVENT_CLICKED, NULL); if (i % 3 == 0) wp_live(20); }
        lv_event_send(lv_obj_get_child(tb->bar, 2), LV_EVENT_CLICKED, NULL);
        wp_check(wp_until(wp_thumbs_done, 30000) && wp_has(1) && !wp_has(0) && !wp_has(2), "tabs tapped quickly: the last one counts");
    }
    lv_event_send(wp_cell(2), LV_EVENT_CLICKED, NULL);
    wp_check(wallpaper_state(0) == WALL_BUSY && !settings.dim_wall[0] && wp_marked(2), "a tap: it is fetched, marked at once, not stored yet");
    wp_check(wp_until(wp_photo_done, 30000) && !strcmp(settings.dim_wall, "tuin") && wp_there(), "there: stored");
    wp_check(wallpaper_img() && wallpaper_img()->header.w == DISP_HOR && wallpaper_img()->header.h == DISP_VER, "as large as the screen");
    wp_check(wp_file("tuin.jpg"), "it is kept on the Toon");
    long normal = wp_light();
    wp_check(normal > 5 && normal < 80, "darkened");

    lv_event_send(wp_cell(4), LV_EVENT_CLICKED, NULL);
    wp_check(wp_until(wp_photo_done, 30000) && wallpaper_state(0) == WALL_FAILED, "a photo that cannot be fetched");
    pump(60);
    wp_check(!strcmp(settings.dim_wall, "tuin") && wp_there() && wp_marked(2) && !wp_marked(4), "the previous one stays");
    lv_event_send(wp_cell(3), LV_EVENT_CLICKED, NULL);
    lv_event_send(wp_cell(2), LV_EVENT_CLICKED, NULL);
    wp_live(1500);
    wp_check(wp_photo_done() && !strcmp(settings.dim_wall, "tuin") && wp_there(), "two taps in a row: the last one counts");
    lv_event_send(wp_cell(3), LV_EVENT_CLICKED, NULL);
    wp_check(wp_until(wp_photo_done, 30000) && !strcmp(settings.dim_wall, "kleuren") && wp_file("kleuren.jpg") && !wp_file("tuin.jpg"), "another one: the first is removed from the Toon");

    /* ---- the own photo, over the web ---- */
    size_t len = wp_read("cam_door.jpg", &jpg);
    lv_event_send(wp_cell(1), LV_EVENT_CLICKED, NULL); pump(20);
    wp_check(settings_wallpaper_sim_obj(1) && !strcmp(settings.dim_wall, "kleuren"), "Eigen foto: the popup with the QR code");
    wp_shot(dir, "eigen_foto");
    fo_layout("wallpaper, own photo popup");
    wp_http("POST /api/dimphoto", "<html>", 6, 6, ans, sizeof ans);
    wp_check(strstr(ans, " 400 ") && strstr(ans, "\"ok\":false") && !wp_file("own.jpg"), "no JPEG: refused");
    wp_http("POST /api/dimphoto", jpg, 2000, (long)len, ans, sizeof ans);
    wp_check(strstr(ans, " 400 ") && !wp_file("own.jpg"), "half a photo: refused");
    big = calloc(1, 16);
    wp_http("POST /api/dimphoto", big, 16, 5000000, ans, sizeof ans);
    wp_check(strstr(ans, " 413 ") != NULL, "5 MB: too large");
    wp_http("POST /api/dimphoto", NULL, 0, 0, ans, sizeof ans);
    wp_check(strstr(ans, " 411 ") != NULL, "nothing: refused");
    wp_http("GET /api/dimphoto", NULL, 0, 0, ans, sizeof ans);
    wp_check(strstr(ans, " 404 ") != NULL, "no own photo yet: 404");
    wp_http("POST /api/dimphoto HTTP/1.1\r\nOrigin: http://evil.example\r\nX:", jpg, len, (long)len, ans, sizeof ans);
    wp_check(strstr(ans, " 403 ") && !wp_file("own.jpg"), "from another web page: refused");
    settings.pwa_login_enabled = 1;
    snprintf(settings.pwa_login_pass, sizeof settings.pwa_login_pass, "x");
    wp_http("POST /api/dimphoto", jpg, len, (long)len, ans, sizeof ans);
    wp_check(strstr(ans, "/login") && !wp_file("own.jpg"), "not logged in: refused");
    settings.pwa_login_enabled = 0; settings.pwa_login_pass[0] = 0;
    wp_http("POST /api/dimphoto", jpg, len, (long)len, ans, sizeof ans);
    wp_check(strstr(ans, "{\"ok\":true}") && wp_file("own.jpg"), "a photo: taken");
    wp_live(1200);
    wp_check(wp_until(wp_photo_done, 30000) && !strcmp(settings.dim_wall, "own") && wp_there(), "it is the choice at once");
    pump(60);
    wp_check(!settings_wallpaper_sim_obj(1) && wp_marked(1) && wallpaper_gallery_own()->px, "the popup closes, its preview is in the window");
    fo_layout("wallpaper, own photo");
    wp_shot(dir, "venster_eigen");
    wp_http("GET /api/dimphoto", NULL, 0, 0, ans, sizeof ans);
    wp_check(strstr(ans, "Content-Type: image/jpeg") != NULL, "the page can show it");
    wp_http("GET /foto", NULL, 0, 0, ans, sizeof ans);
    wp_check(strstr(ans, " 200 ") && strstr(ans, "</html>") && strstr(ans, "Verwijderen"), "/foto, with an own photo");
    if (dir) { char p[300]; snprintf(p, sizeof p, "%s/foto.html", dir); FILE * f = fopen(p, "w"); if (f) { char * b = strstr(ans, "\r\n\r\n"); fputs(b ? b + 4 : ans, f); fclose(f); } }

    /* ---- the window under it, brightness ---- */
    { extern void modal_close(lv_event_t * e); modal_close(NULL); } pump(40);
    wp_check(settings_display_sim_wall(0) && fo_find_text(settings_display_sim_wall(0), tr("Eigen foto", "Your own photo")) &&
             !fo_off(lv_obj_get_parent(settings_display_sim_wall(1))), "Scherm shows the choice, its brightness can be set");
    fo_layout("display, dim screen, own photo");
    wp_shot(dir, "scherm_eigen");
    long a = wp_light();
    lv_obj_t * b = settings_display_sim_wall(1);
    lv_event_send(lv_obj_get_child(b, 0), LV_EVENT_CLICKED, NULL);
    wp_live(1500); long dark = wp_light();
    lv_event_send(lv_obj_get_child(b, 2), LV_EVENT_CLICKED, NULL);
    wp_live(1500); long light = wp_light();
    wp_check(settings.dim_wall_light == 2 && dark > 0 && dark < a && a < light, "Donker, Normaal, Licht: really darker and lighter");
    if (dark >= a || a >= light) fprintf(stderr, "[dim-photo] light %ld %ld %ld\n", dark, a, light);
    lv_event_send(lv_obj_get_child(b, 1), LV_EVENT_CLICKED, NULL);
    wp_live(1000);

    /* ---- again: the previews come from RAM, only what changed is fetched ---- */
    {
        extern void open_wallpaper_modal(int, void (*)(void));
        const char * gal = getenv("SIM_WALL_GALLERY") ? getenv("SIM_WALL_GALLERY") + 7 : ".";
        char p[400], q[400];
        screen_settings_close_modals(); pump(20);
        snprintf(p, sizeof p, "%s/thumb/kleuren.jpg", gal); snprintf(q, sizeof q, "%s/thumb/kleuren.away", gal);
        rename(p, q);                                                /* fetching it again would fail now */
        open_wallpaper_modal(0, NULL);
        wp_check(wp_until(wp_gal_done, 5000) && wallpaper_gallery_count() == 3 && wp_prev(1), "again: the preview comes from RAM");
        wp_live(1000);
        wp_check(!wallpaper_gallery_newer() && wallpaper_gallery_state() == WALL_IDLE && wallpaper_gallery_own()->px, "nothing new: nothing changes");
        setenv("TOONUI_WALL_URL", "file:///nowhere", 1);
        screen_settings_close_modals(); pump(20); open_wallpaper_modal(0, NULL);
        wp_check(wp_until(wp_gal_done, 5000) && wallpaper_gallery_state() == WALL_IDLE && wallpaper_gallery_count() == 3, "no internet: they are still there");
        wp_live(800);
        wp_check(wallpaper_gallery_state() == WALL_IDLE && wp_prev(1) && !fo_find_text(cur_modal, tr("Opnieuw", "Again")), "and no complaint");
        {   /* a tab whose preview is not in RAM, without internet */
            char c[400]; snprintf(c, sizeof c, "%s/wall_cache/weg_0.jpg", getenv("TOONUI_DATA_DIR"));
            remove(c);
            wp_check(!wp_prev(2), "a preview that is not in RAM, no internet");
            pump(40);
            wp_check(fo_find_text(cur_modal, tr("Opnieuw", "Again")) != NULL, "that is said, with a button Opnieuw");
            fo_layout("wallpaper, a tab without internet"); wp_shot(dir, "venster_tab_geen_internet");
            setenv("TOONUI_WALL_URL", getenv("SIM_WALL_GALLERY") ? getenv("SIM_WALL_GALLERY") : "file:///none", 1);
            lv_obj_t * ag = wt_find_label(cur_modal, tr("Opnieuw", "Again"));
            if (ag) lv_event_send(lv_obj_get_parent(ag), LV_EVENT_CLICKED, NULL);
            pump(10); wp_until(wp_gal_done, 5000); wp_live(200);
            extern ui_tabs_t * settings_wallpaper_sim_tabs(void);
            wp_check(settings_wallpaper_sim_tabs()->sel == 3 && wp_until(wp_thumbs_done, 30000) && wp_has(2), "Opnieuw: the same tab, with its preview");
        }
        rename(q, p);
        setenv("TOONUI_WALL_URL", getenv("SIM_WALL_GALLERY") ? getenv("SIM_WALL_GALLERY") : "file:///none", 1);
        /* weg is gone, a new one came, tuin has a new picture (v) */
        snprintf(p, sizeof p, "%s/thumb/tuin.jpg", gal); snprintf(q, sizeof q, "%s/thumb/nieuw.jpg", gal); rename(p, q);
        snprintf(q, sizeof q, "%s/thumb/weg.jpg", gal); rename(q, p);
        snprintf(p, sizeof p, "%s/index.json", gal);
        FILE * f = fopen(p, "w");
        if (f) { fputs("{\"photos\":[{\"id\":\"nieuw\",\"nl\":\"Nieuw\",\"en\":\"New\"},{\"id\":\"tuin\",\"nl\":\"Tuin\",\"en\":\"Garden\",\"v\":2}]}", f); fclose(f); }
        screen_settings_close_modals(); pump(20); open_wallpaper_modal(0, NULL);
        wp_check(wp_until(wp_gal_done, 5000) && wallpaper_gallery_count() >= 2, "the list changed: previews show at once");   /* the old ones; here the new ones follow within a moment */
        for (int t = 0; t < 10000 && wallpaper_gallery_count() == 3; t += 20) wp_live(20);
        pump(60);
        wp_check(wallpaper_gallery_count() == 2 && !strcmp(wallpaper_gallery_get(0)->id, "nieuw") && wp_prev(0) &&
                 wp_prev(1) && wp_cell(3) && !wp_cell(4), "then the new one, without closing the window");
        wp_check(wallpaper_gallery_own()->px && wp_marked(1), "the own photo stays, and stays the choice");
        fo_layout("wallpaper, newer list");
        const char * d = getenv("TOONUI_DATA_DIR");
        snprintf(p, sizeof p, "%s/wall_cache/tuin_2.jpg", d); snprintf(q, sizeof q, "%s/wall_cache/tuin_0.jpg", d);
        wp_check(!access(p, R_OK) && access(q, R_OK) != 0, "the new picture of tuin is fetched, the old one removed");
        snprintf(q, sizeof q, "%s/wall_cache/kleuren_0.jpg", d);
        wp_check(access(q, R_OK) != 0, "a photo that left the list leaves the RAM");
        /* as many categories as the gallery may have: the strip scrolls */
        {
            const int N = WALL_CATS;
            extern ui_tabs_t * settings_wallpaper_sim_tabs(void);
            char keep[400]; snprintf(keep, sizeof keep, "%s/index.keep", gal);
            snprintf(p, sizeof p, "%s/index.json", gal); rename(p, keep);
            f = fopen(p, "w");
            if (f) {
                fputs("{\"cats\":[", f);
                for (int i = 0; i < N; i++) fprintf(f, "%s{\"id\":\"c%d\",\"nl\":\"Onderwerp %d\",\"en\":\"Subject %d\"}", i ? "," : "", i, i + 1, i + 1);
                fprintf(f, "],\"photos\":[{\"id\":\"nieuw\",\"nl\":\"Nieuw\",\"cat\":\"c0\"},{\"id\":\"tuin\",\"nl\":\"Tuin\",\"en\":\"Garden\",\"v\":2,\"cat\":\"c%d\"}", N - 1);
                for (int i = 1; i < N - 1; i++) fprintf(f, ",{\"id\":\"x%d\",\"nl\":\"X\",\"cat\":\"c%d\"}", i, i);
                fputs("]}", f); fclose(f);
            }
            screen_settings_close_modals(); pump(20); open_wallpaper_modal(0, NULL);
            wp_until(wp_gal_done, 5000);
            for (int t = 0; t < 10000 && wallpaper_gallery_count() != N; t += 20) wp_live(20);
            pump(40);
            ui_tabs_t * tb = settings_wallpaper_sim_tabs();
            lv_area_t ba, la;
            wp_check(tb->n == N + 1 && lv_obj_get_scroll_right(tb->bar) > 0 && lv_obj_get_scroll_left(tb->bar) == 0, "24 categories: the strip scrolls");
            fo_layout("wallpaper, 24 categories"); wp_shot(dir, "venster_tien");
            wp_check(wp_prev(1) && tb->sel == N, "the last one opens, with its photo");
            pump(20);
            lv_obj_get_coords(tb->bar, &ba); lv_obj_get_coords(lv_obj_get_child(tb->bar, N), &la);
            wp_check(la.x1 >= ba.x1 && la.x2 <= ba.x2 && lv_obj_get_scroll_right(tb->bar) == 0, "and its tab is completely in sight");
            {   /* to and fro: a new preview often gets the address of the one that was just freed */
                int ok = 1;
                for (int i = 0; i < 12; i++) ok &= wp_prev(i & 1);
                wp_check(ok, "switching tabs: each time the preview is drawn");
                wp_prev(1);
            }
            fo_layout("wallpaper, the last of 24"); wp_shot(dir, "venster_tien_laatste");
            lv_event_send(lv_obj_get_child(tb->bar, N / 2), LV_EVENT_CLICKED, NULL); pump(20);
            wp_check(lv_obj_get_scroll_left(tb->bar) > 0 && lv_obj_get_scroll_right(tb->bar) > 0, "one in the middle: tabs at both sides");
            wp_until(wp_thumbs_done, 30000);
            rename(keep, p);
            screen_settings_close_modals(); pump(20); open_wallpaper_modal(0, NULL);
            wp_until(wp_gal_done, 5000);
            for (int t = 0; t < 10000 && wallpaper_gallery_count() != 2; t += 20) wp_live(20);
            pump(40);
        }
    }

    /* ---- another photo after sunset ---- */
    {
        extern void open_wallpaper_modal(int, void (*)(void));
        extern void settings_wallpaper_sim_shown(void);
        setenv("SIM_EVENING", "0", 1);
        fo_open(open_display_modal); settings_display_sim_tab(2); pump(20);
        lv_obj_t * c = settings_display_sim_wall(2), * sw = NULL;
        wp_check(c && fo_off(c), "off: the photo after sunset is greyed");
        for (uint32_t i = 0; c && i < lv_obj_get_child_cnt(lv_obj_get_parent(c)); i++) {
            lv_obj_t * o = lv_obj_get_child(lv_obj_get_parent(c), i);
            if (lv_obj_check_type(o, &lv_switch_class)) sw = o;
            else if (lv_obj_get_child_cnt(o) == 2 && lv_obj_check_type(lv_obj_get_child(o, 1), &lv_switch_class)) sw = lv_obj_get_child(o, 1);
        }
        wp_check(sw != NULL, "a switch");
        if (sw) { lv_obj_add_state(sw, LV_STATE_CHECKED); lv_event_send(sw, LV_EVENT_VALUE_CHANGED, NULL); }
        pump(10);
        wp_check(settings.dim_wall_eve_on && !fo_off(c), "on: it can be chosen");
        fo_layout("display, dim screen, after sunset");
        open_wallpaper_modal(1, settings_wallpaper_sim_shown);
        wp_check(wp_until(wp_gal_done, 5000) && wp_marked(0), "its window: nothing chosen yet");
        wp_live(600); pump(40);
        long day = wp_light();
        lv_event_send(wp_cell(3), LV_EVENT_CLICKED, NULL);           /* tuin, the four colours look the same as before */
        wp_check(wp_until(wp_photo_done, 30000) && !strcmp(settings.dim_wall_eve, "tuin") && !strcmp(settings.dim_wall, "own") &&
                 wp_file("tuin.jpg"), "chosen by day: fetched beforehand, the photo by day stays");
        wp_check(wp_light() == day && !strcmp(wallpaper_sim_have(), "own"), "it is day: nothing changes on the screen");
        screen_settings_close_modals(); pump(20);
        setenv("TOONUI_WALL_URL", "file:///nowhere", 1);             /* no internet at sunset */
        setenv("SIM_EVENING", "1", 1);
        wp_live(1500);
        wp_check(!strcmp(wallpaper_sim_have(), "tuin"), "after sunset: the other photo, without internet");
        setenv("SIM_EVENING", "0", 1);
        wp_live(1500);
        wp_check(!strcmp(wallpaper_sim_have(), "own"), "after sunrise: the first one");
        fo_open(open_display_modal); settings_display_sim_tab(2); pump(20);
        wp_check(fo_find_text(settings_display_sim_wall(2), tr("Tuin", "Garden")), "Scherm shows both");
        wp_shot(dir, "scherm_zonsondergang");
        fo_layout("display, dim screen, two photos");
        open_wallpaper_modal(1, NULL); wp_until(wp_gal_done, 5000);
        lv_event_send(wp_cell(0), LV_EVENT_CLICKED, NULL); wp_live(200);
        wp_check(!settings.dim_wall_eve[0] && !wp_file("tuin.jpg") && !strcmp(settings.dim_wall, "own"), "Geen after sunset: its photo leaves the Toon");
        setenv("SIM_EVENING", "1", 1); wp_live(300);
        wp_check(wp_gone(), "after sunset: black");
        setenv("SIM_EVENING", "0", 1); wp_live(1500);
        wp_check(wp_there(), "by day: the photo again");
        settings.dim_wall_eve_on = 0;
        unsetenv("SIM_EVENING");
    }

    /* ---- several photos in turn ---- */
    {
        extern void open_wallpaper_modal(int, void (*)(void));
        extern void settings_wallpaper_sim_shown(void);
        setenv("TOONUI_WALL_URL", getenv("SIM_WALL_GALLERY") ? getenv("SIM_WALL_GALLERY") : "file:///none", 1);
        setenv("SIM_WALL_TURN", "0", 1);
        wp_check(wallpaper_list_ok("") && wallpaper_list_ok("a,b-1,own") && !wallpaper_list_ok("a,,b") && !wallpaper_list_ok("a,../b") &&
                 !wallpaper_list_ok("a,") && !wallpaper_list_ok("1,2,3,4,5,6,7,8,9,10,11") && wallpaper_list_ok("1,2,3,4,5,6,7,8,9,10"), "which lists are good");
        fo_open(open_display_modal); settings_display_sim_tab(2); pump(20);
        open_wallpaper_modal(0, settings_wallpaper_sim_shown); wp_until(wp_gal_done, 5000); wp_live(800); pump(40);
        lv_obj_t * ev = settings_wallpaper_sim_obj(2), * sw = NULL;
        wp_check(ev && fo_off(ev), "off: how often is greyed");
        for (uint32_t i = 0; ev && !sw && i < lv_obj_get_child_cnt(lv_obj_get_parent(ev)); i++) {
            lv_obj_t * row = lv_obj_get_child(lv_obj_get_parent(ev), i);
            for (uint32_t k = 0; k < lv_obj_get_child_cnt(row); k++) if (lv_obj_check_type(lv_obj_get_child(row, k), &lv_switch_class)) sw = lv_obj_get_child(row, k);
        }
        wp_check(sw != NULL, "a switch Foto's wisselen");
        if (sw) { lv_obj_add_state(sw, LV_STATE_CHECKED); lv_event_send(sw, LV_EVENT_VALUE_CHANGED, NULL); }
        pump(10);
        wp_check(settings.dim_wall_rot[0] && !fo_off(ev) && !strcmp(settings.dim_wall_list[0], "own") && wp_marked(1), "on: it starts with the present photo");
        lv_event_send(wp_cell(2), LV_EVENT_CLICKED, NULL);
        lv_event_send(wp_cell(3), LV_EVENT_CLICKED, NULL);
        wp_check(!strcmp(settings.dim_wall_list[0], "own,nieuw,tuin") && wp_marked(1) && wp_marked(2) && wp_marked(3) && !wp_marked(0), "two quick taps: three photos, all marked");
        wp_check(wp_until(wp_photo_done, 30000) && wallpaper_state(0) == WALL_FAILED, "nieuw has only a preview here: that is said");
        wp_check(wp_file("tuin.jpg") && !strcmp(wallpaper_sim_have(), "own"), "tuin is stored for its turn");
        pump(200);
        fo_layout("wallpaper, several");
        wp_shot(dir, "venster_wisselen");
        setenv("SIM_WALL_TURN", "2", 1); wp_live(1500);
        wp_check(!strcmp(wallpaper_sim_have(), "tuin"), "the next turn: tuin");
        setenv("SIM_WALL_TURN", "4", 1); wp_live(1500);
        wp_check(!strcmp(wallpaper_sim_have(), "tuin"), "the turn of the one that is not there: the next in line");
        setenv("SIM_WALL_TURN", "3", 1); wp_live(1500);
        wp_check(!strcmp(wallpaper_sim_have(), "own"), "and round again");
        lv_event_send(wp_cell(2), LV_EVENT_CLICKED, NULL); pump(10);
        wp_check(!strcmp(settings.dim_wall_list[0], "own,tuin") && !wp_marked(2), "a second tap takes it out");
        lv_event_send(lv_obj_get_child(lv_obj_get_child(ev, 1), 2), LV_EVENT_CLICKED, NULL);
        wp_check(settings.dim_wall_every == 1440, "every day");
        snprintf(settings.dim_wall_list[0], sizeof settings.dim_wall_list[0], "a,b,c,d,e,f,g,h,i,j");
        wp_check(!wallpaper_rot_tap(0, "tuin") && wallpaper_rot_count(0) == 10, "at most 10");
        /* photos that left the gallery: not in the window any more, so out of the lists too */
        snprintf(settings.dim_wall_list[0], sizeof settings.dim_wall_list[0], "verdwenen,own,tuin,ook-weg");
        snprintf(settings.dim_wall_list[1], sizeof settings.dim_wall_list[1], "verdwenen");
        screen_settings_close_modals(); pump(20);
        fo_open(open_display_modal); settings_display_sim_tab(2); pump(20);
        open_wallpaper_modal(0, settings_wallpaper_sim_shown);
        wp_check(wallpaper_rot_count(0) == 4, "while the gallery loads nothing changes");
        wp_until(wp_gal_done, 5000); wp_live(800); pump(20);
        wp_check(!strcmp(settings.dim_wall_list[0], "own,tuin") && !settings.dim_wall_list[1][0], "gone from the gallery: out of the lists");
        wp_check(wp_marked(1) && wp_marked(3) && !wp_marked(0) && !wp_marked(2), "the others keep their tick");
        { extern void modal_close(lv_event_t * e); modal_close(NULL); } pump(40);
        wp_check(fo_find_text(settings_display_sim_wall(0), "2 "), "Scherm says how many");
        fo_layout("display, dim screen, several photos");
        wp_shot(dir, "scherm_wisselen");
        settings.dim_wall[0] = 0;
        wallpaper_rot_set(0, 0); wp_live(1200);
        wp_check(!settings.dim_wall_rot[0] && !strcmp(settings.dim_wall, "own") && !wp_file("tuin.jpg"), "off: goes on with one of them, the others leave the Toon");
        unsetenv("SIM_WALL_TURN");
    }

    /* ---- the dim screen ---- */
    screen_settings_close_modals(); pump(20);
    ui_dim_now(); pump(80);
    lv_obj_t * w = screen_dim_sim_wall();
    wp_check(w && !lv_obj_has_flag(w, LV_OBJ_FLAG_HIDDEN) && lv_obj_get_index(w) == 0, "the photo is behind the dim screen");
    for (int t = 0; t < 4; t++) {
        char n[30];
        settings.ui_theme = t; settings.dim_theme = 1; settings.home_light_mode = t == 1;
        lv_event_send(lv_scr_act(), LV_EVENT_SCREEN_LOADED, NULL); pump(60);
        snprintf(n, sizeof n, "dim_thema%d", t); wp_shot(dir, n);
    }
    /* removed on the web page while it is on show */
    wp_http("POST /foto", "action=delete", 13, 13, ans, sizeof ans);
    wp_check(strstr(ans, "/foto?gone") && !wp_file("own.jpg"), "removed on the page");
    wp_check(wp_until(wp_gone, 5000) && !settings.dim_wall[0] && lv_obj_has_flag(w, LV_OBJ_FLAG_HIDDEN), "the dim screen is black again");
    pump(80);
    wp_shot(dir, "dim_zonder");
    free(jpg); free(big);
    unsetenv("TOONUI_WALL_URL");
    fprintf(stderr, "[dim-photo] %d checks, %d failed; windows: %d checks, %d failed\n", wp_n, wp_fail, fo_n, fo_fail);
    return wp_fail || fo_fail ? 1 : 0;
}

static int sim_cameratest(const char * dir) {
    extern lv_obj_t * settings_camera_sim_obj(int k, int which);
    extern lv_obj_t * cur_modal;
    char l[600], url[128];
    const char * port = getenv("SIM_CAM_PORT");
    settings.enable_ha = 0;
    settings.home_theme = 0;                          /* the tiles stay where the layout has them */
    ui_init(); doorbell_ui_init(); pump(40);

    /* ---- without a camera ---- */
    snprintf(l, sizeof l, "tile=%d,0,0,0,4,3,1,-1\ntile=%d,0,4,0,4,3,1,-1\ntile=%d,0,0,3,3,2,1,-1\ntile=%d,0,4,3,2,1,1,-1\n",
             LT_CAMERA, LT_CAMERA2, LT_CAMERA3, LT_CAMERA4);
    cm_home(l);
    for (int k = 0; k < 4; k++) cm_check(camtile_sim_state(k) == 0, "no camera set: the icon");
    cm_check(!strcmp(camtile_sim_text(0, 1), "Camera") && !strcmp(camtile_sim_text(2, 1), "Camera 3"), "the names Camera, Camera 3");
    cm_check(camtile_sim_text(0, 2)[0] && camtile_sim_text(2, 2)[0], "Tik om in te stellen");
    cm_check(!camtile_sim_wants(0) && !camtile_sim_wants(3), "nothing is fetched");
    cm_shot(dir, "leeg");
    cm_tap(1);
    lv_obj_t * pg = settings_camera_sim_obj(1, 7);
    cm_check(cur_modal && pg && !lv_obj_has_flag(pg, LV_OBJ_FLAG_HIDDEN) && lv_obj_has_flag(settings_camera_sim_obj(0, 7), LV_OBJ_FLAG_HIDDEN),
             "a tap on camera 2 opens the window Camera's on its tab");
    if (!cur_modal) return 1;

    /* ---- the window ---- */
    lv_textarea_set_text(settings_camera_sim_obj(0, 0), "Voordeur");
    lv_textarea_set_text(settings_camera_sim_obj(1, 0), "Achtertuin bij de schuur");   /* the field takes 20 characters */
    snprintf(url, sizeof url, "http://127.0.0.1:%s/api/stream.mjpeg?src=deur", port ? port : "9");
    lv_textarea_set_text(settings_camera_sim_obj(0, 2), url);
    lv_textarea_set_text(settings_camera_sim_obj(0, 3), "automation.start_deur");
    lv_textarea_set_text(settings_camera_sim_obj(1, 1), "camera.tuin");
    lv_dropdown_set_selected(settings_camera_sim_obj(0, 4), 1);
    lv_dropdown_set_selected(settings_camera_sim_obj(1, 4), 1);
    snprintf(url, sizeof url, "http://127.0.0.1:%s/tuin/stream.mjpeg", port ? port : "9");
    lv_textarea_set_text(settings_camera_sim_obj(2, 2), url);
    pump(10);
    cm_shot(dir, "venster");
    lv_event_send(settings_camera_sim_obj(0, 6), LV_EVENT_CLICKED, NULL); pump(60);
    cm_check(!cur_modal, "Opslaan closes it");
    snprintf(settings.cam_name[3], sizeof settings.cam_name[3], "Schuur en de fiets"); settings_save(); pump(120);
    cm_check(!strcmp(settings.cam_name[0], "Voordeur") && strstr(settings.doorbell_stream_url, "src=deur") && !strcmp(settings.doorbell_start, "automation.start_deur"),
             "camera 1 is the doorbell's");
    cm_check(!strcmp(settings.cam_entity[0], "camera.tuin") && strstr(settings.cam_url[1], "/tuin/") && settings.cam_tile_secs[0] == 5 && settings.cam_tile_secs[2] == 10,
             "cameras 2 and 3 in their own settings");
    cm_check(!strcmp(settings.cam_name[1], "Achtertuin bij de sc"), "a long name is cut off");
    cm_check(!strcmp(camtile_sim_text(1, 1), "Achtertuin bij de sc"), "and fits its tile");
    cm_shot(dir, "lang");
    {   /* through the file and back */
        settings_t was = settings;
        memset(settings.cam_name, 0, sizeof settings.cam_name); memset(settings.cam_url, 0, sizeof settings.cam_url);
        memset(settings.cam_entity, 0, sizeof settings.cam_entity); memset(settings.cam_tile_secs, 0, sizeof settings.cam_tile_secs);
        settings_load();
        cm_check(!memcmp(was.cam_name, settings.cam_name, sizeof was.cam_name) && !memcmp(was.cam_url, settings.cam_url, sizeof was.cam_url) &&
                 !memcmp(was.cam_entity, settings.cam_entity, sizeof was.cam_entity) && !memcmp(was.cam_tile_secs, settings.cam_tile_secs, sizeof was.cam_tile_secs),
                 "all of it is in toonui.cfg");
    }
    snprintf(settings.cam_name[1], sizeof settings.cam_name[1], "Achtertuin");

    /* ---- pictures, no network: a camera that does not answer ---- */
    int secs[4]; memcpy(secs, settings.cam_tile_secs, sizeof secs);
    char keep[256]; snprintf(keep, sizeof keep, "%s", settings.doorbell_stream_url);
    snprintf(settings.doorbell_stream_url, sizeof settings.doorbell_stream_url, "http://127.0.0.1:9/x.jpg");
    for (int k = 1; k < 4; k++) settings.cam_tile_secs[k] = 3600;
    camtile_reset(0); pump(60);
    camtile_sim_put(0, cm_pic("garden"), 0);
    cm_check(camtile_sim_state(0) == 1 && !strcmp(camtile_sim_text(0, 0), "Voordeur"), "a picture with the name on it");
    camtile_sim_put(0, cm_pic("garden"), 125); pump(120);
    cm_check(camtile_sim_state(0) == 1 && !strncmp(camtile_sim_text(0, 0), "Voordeur  ", 10) && strchr(camtile_sim_text(0, 0), ':'), "two minutes old: with its time");
    settings.cam_tile_secs[0] = 60; camtile_sim_put(0, cm_pic("garden"), 100); pump(120);
    cm_check(!strcmp(camtile_sim_text(0, 0), "Voordeur"), "with one every minute 100 seconds is not old");
    settings.cam_tile_secs[0] = secs[0]; camtile_sim_put(0, cm_pic("garden"), 125); pump(120);
    camtile_sim_put(1, cm_pic("door"), 0);
    cm_shot(dir, "beeld");
    cm_home(l);
    cm_check(camtile_sim_state(0) == 1 && camtile_sim_state(1) == 1, "the home screen is made again: the pictures stay");
    camtile_sim_put(0, cm_pic("garden"), 3700); pump(120);
    cm_check(camtile_sim_state(0) == 0, "an hour old: the icon again");
    /* the feed stops: every 5 seconds a picture, so 15 seconds after the last one */
    camtile_sim_put(0, cm_pic("garden"), 13); camtile_sim_fails(0, 2); pump(120);
    cm_check(camtile_sim_state(0) == 1, "two requests failed, 13 seconds: the picture stays");
    camtile_sim_put(0, cm_pic("garden"), 20); pump(120);
    cm_check(camtile_sim_state(0) == 1, "20 seconds, nothing failed (a slow camera): the picture stays");
    camtile_sim_put(0, cm_pic("garden"), 20);
    {
        char want[48]; time_t at = time(NULL) - 20, now = time(NULL); struct tm a, n;
        localtime_r(&at, &a); localtime_r(&now, &n);
        snprintf(want, sizeof want, tr("Geen beeld sinds %02d:%02d", "No picture since %02d:%02d"), a.tm_hour, a.tm_min);
        if (a.tm_yday != n.tm_yday) snprintf(want, sizeof want, "%s", tr("Geen beeld", "No picture"));
        camtile_sim_fails(0, 1); pump(120);
        cm_check(camtile_sim_state(0) == 0 && !strcmp(camtile_sim_text(0, 1), "Voordeur") && !strcmp(camtile_sim_text(0, 2), want),
                 "20 seconds and no answer: Geen beeld sinds, with the time of the last picture");
        cm_check(!camtile_sim_text(0, 0)[0], "and nothing of the old picture");
    }
    cm_shot(dir, "geen");
    camtile_sim_put(0, cm_pic("garden"), 90000); camtile_sim_fails(0, 5); pump(120);
    cm_check(camtile_sim_state(0) == 0 && !strcmp(camtile_sim_text(0, 2), tr("Geen beeld", "No picture")), "yesterday's: without a time");
    settings.cam_tile_start[0] = 1;
    camtile_sim_put(0, cm_pic("garden"), 30); camtile_sim_fails(0, 2); pump(120);
    cm_check(camtile_sim_state(0) == 1, "a camera that is started for the tile gets 30 seconds");
    camtile_sim_put(0, cm_pic("garden"), 40); camtile_sim_fails(0, 2); pump(120);
    cm_check(camtile_sim_state(0) == 0 && camtile_sim_text(0, 2)[0], "after that: Geen beeld");
    settings.cam_tile_start[0] = 0;
    {   /* a tile of one row has no second line: it says so in the place of the name */
        char was[256]; snprintf(was, sizeof was, "%s", settings.cam_url[2]);
        snprintf(settings.cam_url[2], sizeof settings.cam_url[2], "http://127.0.0.1:9/x.jpg");
        camtile_sim_put(3, cm_pic("garden"), 7200); camtile_sim_fails(3, 3); pump(120);
        camtile_sim_put(3, cm_pic("garden"), 20000); camtile_sim_fails(3, 3); pump(120);
        cm_check(camtile_sim_state(3) == 0 && !strcmp(camtile_sim_text(3, 1), tr("Geen beeld", "No picture")), "a small tile says Geen beeld");
        cm_shot(dir, "geen_klein");
        snprintf(settings.cam_url[2], sizeof settings.cam_url[2], "%s", was); camtile_reset(3);
    }
    camtile_sim_put(0, cm_pic("garden"), 0); settings.cam_tile_secs[0] = 0; pump(120);
    cm_check(camtile_sim_state(0) == 0 && !camtile_sim_text(0, 2)[0] && !camtile_sim_wants(0), "Uit: only the icon, nothing is fetched");
    settings.cam_tile_secs[0] = secs[0];

    /* ---- only while it is on show ---- */
    pump(120);
    cm_check(camtile_sim_wants(0) == 1, "on show: it wants pictures");
    lv_obj_t * home = lv_scr_act();
    ui_dim_now(); pump(120);  cm_check(!camtile_sim_wants(0), "dimmed: not");
    ui_wake_now(); ui_idle_tick(); pump(120); cm_check(lv_scr_act() == home && camtile_sim_wants(0), "awake: again");
    ui_push(screen_settings_create()); pump(120); cm_check(!camtile_sim_wants(0), "another screen: not");
    ui_pop(); pump(120); cm_check(camtile_sim_wants(0), "back: again");
    snprintf(l, sizeof l, "tile=%d,0,0,0,4,3,1,-1\ntile=%d,1,0,0,4,3,1,-1\ntile=%d,2,0,0,4,3,1,-1\n", LT_CAMERA, LT_CAMERA2, LT_CAMERA3);
    cm_home(l);
    for (int pgn = 0; pgn < 3; pgn++) {
        screen_home_force_page(pgn); pump(120);
        cm_check(camtile_sim_wants(0) == (pgn == 0) && camtile_sim_wants(1) == (pgn == 1) && camtile_sim_wants(2) == (pgn == 2), "on pages 1, 2 and 3: the camera of the page on show");
        if (pgn == 1) { camtile_sim_put(1, cm_pic("garden"), 0); cm_shot(dir, "pagina2"); }
        if (pgn == 2) cm_check(camtile_sim_state(2) >= 0, "camera 3 is on page 3");
    }
    screen_home_force_page(0); pump(60);

    /* ---- full screen ---- */
    lv_obj_t * sys = lv_layer_sys();
    cm_tap(0); pump(120);
    cm_check(ha_state.doorbell_live && cm_find(sys, "Voordeur - "), "a tap: full screen, with the name");
    cm_check(!camtile_sim_wants(0), "meanwhile the tile fetches nothing");
    cm_shot(dir, "volledig");
    sim_tap(DISP_HOR / 2, DISP_VER / 2); pump(120);
    cm_check(!ha_state.doorbell_live && !cm_find(sys, "Voordeur - "), "a tap closes it");
    camera_ring(); pump(120);
    cm_check(ha_state.doorbell_live && cm_find(sys, settings.language == LANG_EN ? "Doorbell - " : "Deurbel - ") && camera_live() == 0, "a ring: camera 1, as Deurbel");
    sim_tap(DISP_HOR / 2, DISP_VER / 2); pump(60);
    camera_open(1); pump(120);
    cm_check(camera_live() == 1 && cm_find(sys, "Achtertuin - "), "camera 2 full screen");
    sim_tap(DISP_HOR / 2, DISP_VER / 2); pump(60);

    /* ---- the fake go2rtc and Home Assistant ---- */
    if (port) {
        snprintf(l, sizeof l, "tile=%d,0,0,0,4,3,1,-1\ntile=%d,0,4,0,4,3,1,-1\ntile=%d,0,0,3,3,2,1,-1\n", LT_CAMERA, LT_CAMERA2, LT_CAMERA3);
        snprintf(settings.doorbell_stream_url, sizeof settings.doorbell_stream_url, "%s", keep);
        memcpy(settings.cam_tile_secs, secs, sizeof secs);
        settings.enable_ha = 1;
        snprintf(settings.ha_host, sizeof settings.ha_host, "127.0.0.1:%s", port);
        ha_start();
        int runs = cm_requests("start_deur");
        cm_home(l);
        for (int k = 0; k < 3; k++) camtile_reset(k);
        cm_check(cm_until_picture(1, 8000), "camera 2: Home Assistant's picture");
        cm_check(cm_requests("/api/camera_proxy/camera.tuin?width=") > 0, "asked for in the size of the tile");
        cm_check(cm_until_picture(2, 8000), "camera 3: a picture out of an MJPEG stream");
        cm_live(1500);
        cm_check(camtile_sim_state(0) == 0 && cm_requests("frame.jpeg?src=deur&w=") > 0, "camera 1 has not been started: no picture");
        cm_check(cm_requests("start_deur") == runs, "and the tile does not start it by itself");
        settings.cam_tile_start[0] = 1; camtile_reset(0);
        cm_check(cm_until_picture(0, 9000), "Ook starten voor de tegel: a picture");
        cm_check(cm_requests("start_deur") == runs + 1, "after one start");
        int before = cm_requests("camera.tuin");
        cm_live(11000);
        int got = cm_requests("camera.tuin") - before;
        cm_check(got >= 1 && got <= 3, "every 5 seconds a new one");
        cm_check(cm_requests("start_deur") == runs + 1, "still one start");
        cm_shot(dir, "echt");
        {   /* the doorbell stops streaming */
            char c[128]; snprintf(c, sizeof c, "curl -s -o /dev/null http://127.0.0.1:%s/stop", port);
            settings.cam_tile_start[0] = 0; settings.cam_tile_secs[0] = 1;
            cm_live(2500);
            cm_check(camtile_sim_state(0) == 1 && system(c) == 0, "it streams");
            cm_live(4000);
            cm_check(camtile_sim_state(0) == 1, "4 seconds without it: still the picture");
            int gone = 0;
            for (int t = 0; t < 12000 && !gone; t += 200) { cm_live(200); gone = camtile_sim_state(0) == 0; }
            cm_check(gone && !strncmp(camtile_sim_text(0, 2), tr("Geen beeld", "No picture"), 10), "then Geen beeld");
            cm_check(camtile_sim_state(1) == 1, "the other camera goes on");
            cm_shot(dir, "gestopt");
            settings.cam_tile_start[0] = 1; settings.cam_tile_secs[0] = secs[0]; camtile_reset(0);
            int said = 0;
            for (int t = 0; t < 6000 && !said; t += 50) { cm_live(50); said = !strcmp(camtile_sim_text(0, 2), tr("Camera wordt gestart", "Starting the camera")); }
            cm_check(said, "started again: it says so");
            cm_shot(dir, "start");
            cm_check(cm_until_picture(0, 9000), "and there is the picture");
        }
        {   /* what the Toon makes of HA's answer to an action */
            extern int ha_sim_call_result(void);
            static const struct { const char * ent; int want; const char * what; } c[4] = {
                { "automation.start_deur", 1, "HA answers: done" },
                { "automation.traag",      2, "HA answers after 8 seconds: sent, no message" },
                { "automation.fout",       3, "HA answers 400: refused" },
                { "automation.weg",        4, "HA is not there: not reachable" } };
            char host[96]; snprintf(host, sizeof host, "%s", settings.ha_host);
            for (int i = 0; i < 4; i++) {
                int r = 0;
                if (i == 3) snprintf(settings.ha_host, sizeof settings.ha_host, "127.0.0.1:9");
                ha_sim_call_result();
                ha_run_entity(c[i].ent);
                for (int t = 0; t < 9000 && !r; t += 100) { cm_live(100); r = ha_sim_call_result(); }
                cm_check(r == c[i].want, c[i].what);
            }
            snprintf(settings.ha_host, sizeof settings.ha_host, "%s", host);
        }
        ui_dim_now(); pump(120); cm_live(1500);
        before = cm_requests("GET /api/frame") + cm_requests("camera.tuin") + cm_requests("/tuin/");
        cm_live(7000);
        cm_check(cm_requests("GET /api/frame") + cm_requests("camera.tuin") + cm_requests("/tuin/") == before, "dimmed: not one request");
        ui_wake_now(); ui_idle_tick(); pump(60);
        cm_tap(0);
        int frame = ha_state.doorbell_frame;
        cm_live(3000);
        cm_check(ha_state.doorbell_frame > frame, "full screen: frames come in");
        cm_shot(dir, "volledig_echt");
        sim_tap(DISP_HOR / 2, DISP_VER / 2); pump(60);
    }
    fprintf(stderr, "[camera-tile] %d checks, %d failed\n", cm_n, cm_fail);
    return cm_fail ? 1 : 0;
}

/* `update-notice-test [dir]`: how a new version shows on the home screen and in Settings: the green bar, the small icon it
 * folds into, and with "Update melden met: Cijfer bij tandwiel" only a red number on the gear. */
static int un_n, un_fail;
static void un_check(int ok, const char * what) {
    un_n++;
    if (!ok) un_fail++;
    if (!ok || getenv("SIM_TEST_VERBOSE")) fprintf(stderr, "[update-notice] %s %s\n", ok ? "ok  " : "FAIL", what);
}
static int un_open(void) { update_modal_probe_t p; return update_modal_probe(&p) && p.open; }
static const char * un_text(lv_obj_t * o) {           /* the text of a bar or a badge on show, else "" */
    if (!o || !lv_obj_is_visible(o)) return "";
    lv_obj_t * l = lv_obj_get_child(o, 0);
    return l ? lv_label_get_text(l) : "";
}
static void un_release(const char * ver) {
    update_state_lock();
    g_update_state.available = ver[0] != 0;
    snprintf(g_update_state.latest_version, sizeof g_update_state.latest_version, "%s", ver);
    update_state_unlock();
    pump(150);
}
static void un_tap(lv_obj_t * o) { lv_area_t a; lv_obj_get_coords(o, &a); sim_tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2); pump(80); }
static int sim_updnotice(const char * dir) {
    extern lv_obj_t * screen_home_sim_update(int which);
    extern lv_obj_t * screen_settings_sim_badge(int apps);
    extern void screen_settings_sim_select(int g);
    extern int  screen_settings_sim_tile(const char * title);
    static const app_upd_info_t apps[2] = { {"Sonos Player", "1.0.8", "1.0.9"}, {"NOS Teletekst", "1.0.6", "1.0.7"} };
#define BAR   un_text(screen_home_sim_update(0))
#define ICON  lv_obj_is_visible(screen_home_sim_update(1))
#define GEAR  un_text(screen_home_sim_update(2))
    upd_scn_pre("ok");
    settings.enable_ha = 0; settings.home_theme = 0; settings.pin_enabled = 0;
    un_check(settings.update_banner == 1, "the big notice is on when nothing was set");
    ui_init(); pump(150);
    un_check(!BAR[0] && !ICON && !GEAR[0] && !un_open(), "no update: nothing");

    /* ---- the big notice ---- */
    un_release("6.3.0");
    un_check(un_open(), "a new version: the Update screen opens by itself");
    un_check(strstr(BAR, "6.3.0") && !ICON && !GEAR[0], "with the green bar behind it");
    cm_shot(dir, "update");
    un_check(update_modal_test_click("close"), "the X"); pump(150);
    un_check(!un_open() && !BAR[0] && ICON && !GEAR[0], "closed: the bar is the small icon now");
    cm_shot(dir, "icoon");
    pump(400);
    un_check(!un_open(), "it does not open again");
    un_tap(screen_home_sim_update(1));
    un_check(un_open(), "a tap on the icon opens it");
    un_check(update_modal_test_click("close"), "the X"); pump(150);
    un_check(ICON && !BAR[0], "still the icon");
    ui_refresh_home(); pump(150);
    un_check(ICON && !BAR[0], "also when the home screen is made again");
    app_updates_set_mock(apps, 2); un_release("");
    un_check(BAR[0] == '2' && !ICON, "only app updates: the bar says so");
    cm_shot(dir, "balk_apps");
    un_release("6.4.0");
    un_check(un_open() && strstr(BAR, "6.4.0"), "the next version: the Update screen and the bar again");
    cm_shot(dir, "update2");

    /* ---- "Cijfer bij tandwiel" ---- */
    un_check(update_modal_test_click("pick_num") && !settings.update_banner, "Update melden met: Cijfer bij tandwiel");
    { settings.update_banner = 1; settings_load(); un_check(settings.update_banner == 0, "it is in toonui.cfg"); }
    un_check(update_modal_test_click("close"), "the X"); pump(150);
    un_check(!BAR[0] && !ICON && !strcmp(GEAR, "3"), "no bar, no icon: a 3 on the gear (FreeToon and two apps)");
    cm_shot(dir, "tandwiel");
    ui_refresh_home(); pump(150);
    un_check(!strcmp(GEAR, "3"), "also when the home screen is made again");
    lv_obj_t * home = lv_scr_act();
    un_release("6.5.0");
    un_check(!un_open() && !BAR[0] && !strcmp(GEAR, "3"), "a newer version: nothing opens by itself");
    un_tap(screen_home_sim_update(2));
    un_check(lv_scr_act() != home && !un_open(), "a tap on the number opens Settings");
    lv_obj_t * sett = lv_scr_act();
    un_check(!strcmp(un_text(screen_settings_sim_badge(0)), "1") && !strcmp(un_text(screen_settings_sim_badge(1)), "2"), "numbers on Systeem and Apps");
    screen_settings_sim_select(4); pump(60);
    un_check(cm_find(sett, tr("update staat klaar", "an update is ready")) != NULL, "the Info tile says an update waits");
    cm_shot(dir, "inst_systeem");
    screen_settings_sim_select(2); pump(60);
    cm_shot(dir, "inst_apps");
    screen_settings_sim_tile(tr("Marktplaats", "Marketplace")); pump(80);
    un_check(lv_scr_act() != sett, "the Marketplace opens");
    ui_pop(); pump(120);
    un_check(lv_scr_act() == sett && !un_text(screen_settings_sim_badge(1))[0], "seen: no number on Apps any more");
    screen_settings_sim_select(4); pump(60);
    screen_settings_sim_tile(tr("Info en updates", "Info and updates")); pump(80);
    un_check(settings_info_sim_obj(11) && strstr(lv_label_get_text(settings_info_sim_obj(11)), "6.5.0"), "the Info window: its Updates tile names the version");
    settings_info_sim_click(100); pump(80);
    un_check(un_open(), "the Updates tile opens the Update screen");
    cm_shot(dir, "schakelaar_uit");
    update_modal_set_skipped_version("6.5.0");          /* what the crash guard does after a rollback (there is no Skip button) */
    un_check(update_modal_test_click("close"), "the X"); pump(120);
    screen_settings_close_modals(); pump(60);
    un_check(!un_text(screen_settings_sim_badge(0))[0], "skipped: no number on Systeem");
    ui_pop(); pump(150);
    un_check(lv_scr_act() == home && !GEAR[0] && !BAR[0] && !ICON, "nor on the gear");
    app_updates_set_mock(NULL, 0);
    un_release("6.6.0");
    un_check(!strcmp(GEAR, "1") && !un_open(), "the version after it: a 1 on the gear");
    cm_shot(dir, "tandwiel1");
    screen_home_force_page(1); pump(120); cm_shot(dir, "tandwiel_p2"); screen_home_force_page(0); pump(120);

    /* ---- and on again ---- */
    settings.update_banner = 1; pump(150);
    un_check(strstr(BAR, "6.6.0") && !GEAR[0] && !un_open(), "on again: the bar, and no window for a version that was already there");
    un_release(BUILD_VERSION);
    un_check(!BAR[0] && !ICON && !GEAR[0], "installed: nothing");
#undef BAR
#undef ICON
#undef GEAR
    fprintf(stderr, "[update-notice] %d checks, %d failed\n", un_n, un_fail);
    return un_fail ? 1 : 0;
}

/* `navtest [group]`: every way in still works after a screen changed. For every Settings tile of every group:
 *   1. the tile opens something (a window, a page) and the X brings you back to Settings;
 *   2. in what it opened, every button whose text ends in "..." (the STYLEGUIDE sign for "opens something") opens
 *      something: a popup, a window or a page appears (the screen has more to show than before the tap);
 *   3. the named ways into a flow of another screen: Stroom en gas > Ingangen...
 *      open "Ingangen instellen" of the meter adapter (screen_meteradapters_flow).
 * A button that does nothing in the sim by design goes in nv_known[] with the reason. Exit 1 on a failure. */
extern int          screen_settings_sim_ntiles(void);
extern const char * screen_settings_sim_tile_title(int i);
extern void         screen_settings_sim_select(int g);
extern int          screen_settings_sim_tile(const char * title);
extern void         kb_hide(void);
static const struct { const char * tile, * button, * why; } nv_known[] = {
    { NULL, NULL, NULL },
};
static int nv_n, nv_fail;
static void nv_check(int ok, const char * what, const char * where) {
    nv_n++;
    if (!ok) nv_fail++;
    if (!ok || getenv("SIM_TEST_VERBOSE")) fprintf(stderr, "[navtest] %s %s: %s\n", ok ? "ok  " : "FAIL", where, what);
}
static int nv_count(lv_obj_t * o) {                    /* objects on show */
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return 0;
    int n = 1;
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); i++) n += nv_count(lv_obj_get_child(o, i));
    return n;
}
static unsigned long nv_sig(void) {                    /* the system layer too: Schoonmaken's lock screen */
    return (unsigned long)nv_count(lv_layer_top()) * 100003ul + (unsigned long)nv_count(lv_layer_sys()) * 1009ul +
           (unsigned long)nv_count(lv_scr_act()) * 7ul + (unsigned long)(uintptr_t)lv_scr_act();
}
static lv_obj_t * nv_root(void) {                      /* the topmost page: a window on the top layer, else the screen */
    lv_obj_t * L = lv_layer_top(), * top = NULL;
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(L); i++)
        if (ct_find_x(lv_obj_get_child(L, i))) top = lv_obj_get_child(L, i);
    return top ? top : lv_scr_act();
}
static const char * nv_btn_text(lv_obj_t * b) {
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(b); i++) {
        lv_obj_t * l = lv_obj_get_child(b, i);
        if (lv_obj_check_type(l, &lv_label_class)) return lv_label_get_text(l);
    }
    return NULL;
}
static int nv_buttons(lv_obj_t * o, lv_obj_t ** out, int n, int max) {   /* the "..." buttons under o */
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN) || n >= max) return n;
    if (lv_obj_check_type(o, &lv_btn_class) && !lv_obj_has_state(o, LV_STATE_DISABLED) && !ui_form_is_off(o)) {
        const char * t = nv_btn_text(o);
        size_t l = t ? strlen(t) : 0;
        if (l > 3 && !strcmp(t + l - 3, "...")) { out[n++] = o; return n; }
    }
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(o) && n < max; i++) n = nv_buttons(lv_obj_get_child(o, i), out, n, max);
    return n;
}
static lv_obj_t * nv_find_btn(lv_obj_t * o, const char * text) {
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return NULL;
    if (lv_obj_check_type(o, &lv_btn_class)) { const char * t = nv_btn_text(o); if (t && !strcmp(t, text)) return o; }
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); i++) { lv_obj_t * r = nv_find_btn(lv_obj_get_child(o, i), text); if (r) return r; }
    return NULL;
}
/* "clocktheme-test": Klok Studio, a theme button applies the whole theme. Colours chosen one by one used to win
 * over it, so on the dim screen (no background) the five buttons did nothing visible. For the home tile and the dim
 * block: own colours, tap every theme, all colours are the theme's again; the background "Tegel" (-2) stays; the
 * other configuration is not touched; and it is all in the file after "Opslaan". */
static int sim_clocktheme_test(void) {
    static const char * const NAMES[CS_THEME_COUNT] = { "Blauw", "Paars", "Wit", "Rood", "Groen" };
    char dir[] = "/tmp/sim_clockthemeXXXXXX";
    if (!mkdtemp(dir)) return 1;
    setenv("TOONUI_DATA_DIR", dir, 1);
    settings.language = 0;
    lv_scr_load(lv_obj_create(NULL)); pump(5);
    int fail = 0, n = 0;
#define CT_OK(c, ...) do { n++; if (!(c)) { fail++; fprintf(stderr, "[clocktheme-test] FAIL "); fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); } } while (0)
    cs_load();
    for (int w = 0; w < CS_NCFG; w++) {
        for (int t = 0; t < CS_THEME_COUNT; t++) {
            cs_cfg_t * c = &g_cs_cfg[w], other = g_cs_cfg[!w];
            int tile = w == CS_HOME && (t & 1);
            c->face = CS_FACE_SQUARE; c->seconds = 1; c->theme = (t + 1) % CS_THEME_COUNT;
            for (int i = 0; i < CS_COL_COUNT; i++) c->col[i] = 0x3ccf7a;
            if (tile) c->col[CS_COL_BG] = -2;
            cs_open_settings(w); pump(10);
            lv_obj_t * b = nv_find_btn(lv_layer_top(), NAMES[t]);
            CT_OK(b, "cfg %d: no button %s", w, NAMES[t]);
            if (b) lv_event_send(b, LV_EVENT_CLICKED, NULL);
            pump(10);
            b = nv_find_btn(lv_layer_top(), "Opslaan");
            CT_OK(b, "cfg %d: no button Opslaan", w);
            if (b) lv_event_send(b, LV_EVENT_CLICKED, NULL);
            pump(10);
            CT_OK(!memcmp(&other, &g_cs_cfg[!w], sizeof other), "cfg %d %s: the other clock changed", w, NAMES[t]);
            cs_load();                                  /* from the file */
            CT_OK(c->theme == t, "cfg %d %s: theme %d", w, NAMES[t], c->theme);
            for (int i = 0; i < CS_COL_COUNT; i++) {
                int want = (tile && i == CS_COL_BG) ? -2 : -1;
                CT_OK(c->col[i] == want, "cfg %d %s: colour %d is %d, not %d", w, NAMES[t], i, c->col[i], want);
            }
        }
    }
#undef CT_OK
    char p[80]; snprintf(p, sizeof p, "%s/toonui_clockstudio.cfg", dir); unlink(p); rmdir(dir);
    fprintf(stderr, "[clocktheme-test] %d checks, %d failed\n", n, fail);
    return fail ? 1 : 0;
}

/* "clockstudio-test": the Klok Studio window. The tabs, Terug asking when something changed ("Oude klok behouden" goes back,
 * "Verder bewerken" stays, "Nieuwe klok opslaan" stores), Opslaan only usable with a change and storing, the title
 * window with its header switch, Eigen kleuren and Meer groottes tonen. */
static lv_obj_t * cs_find(lv_obj_t * o, const lv_obj_class_t * cls) {
    if (lv_obj_check_type(o, cls)) return o;
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); i++) { lv_obj_t * r = cs_find(lv_obj_get_child(o, i), cls); if (r) return r; }
    return NULL;
}
static int sim_clockstudio_test(void) {
    extern lv_obj_t * cur_modal;
    extern void modal_close(lv_event_t * e);
    char dir[] = "/tmp/sim_clockstudioXXXXXX";
    if (!mkdtemp(dir)) return 1;
    setenv("TOONUI_DATA_DIR", dir, 1);
    settings.language = 0;
    lv_scr_load(lv_obj_create(NULL)); pump(5);
    int fail = 0, n = 0;
#define CS_OK(c, ...) do { n++; if (!(c)) { fail++; fprintf(stderr, "[clockstudio-test] FAIL "); fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); } } while (0)
#define CS_BTN(t) nv_find_btn(lv_layer_top(), (t))
#define CS_X() do { lv_obj_t * x_ = nv_find_btn(cur_modal, LV_SYMBOL_CLOSE); CS_OK(x_, "no X"); if (x_) lv_event_send(x_, LV_EVENT_CLICKED, NULL); pump(10); } while (0)
#define CS_TAP(t) do { lv_obj_t * b_ = CS_BTN(t); CS_OK(b_, "no button %s", (t)); if (b_) lv_event_send(b_, LV_EVENT_CLICKED, NULL); pump(10); } while (0)
    cs_load();
    cs_cfg_t was[CS_NCFG]; memcpy(was, g_cs_cfg, sizeof was);

    cs_open_settings(CS_HOME); pump(10);
    const char * const need[] = { "Thuistegel", "Dimscherm", "Opslaan", "Eigen kleuren...", "Meer groottes tonen..." };
    for (unsigned i = 0; i < sizeof need / sizeof need[0]; i++) CS_OK(CS_BTN(need[i]), "window has no button %s", need[i]);
    lv_obj_t * sv = CS_BTN("Opslaan");
    CS_OK(sv && lv_obj_has_state(sv, LV_STATE_DISABLED), "Opslaan usable with no change");
    CS_TAP("Digitaal");
    CS_OK(g_cs_cfg[CS_HOME].face == CS_FACE_DIGITAL, "face of the tile is %d", g_cs_cfg[CS_HOME].face);
    sv = CS_BTN("Opslaan");
    CS_OK(sv && !lv_obj_has_state(sv, LV_STATE_DISABLED), "Opslaan not usable after a change");
    CS_TAP("Dimscherm"); CS_TAP("LED");
    CS_OK(g_cs_cfg[CS_DIM].face == CS_FACE_LED, "face of the dim screen is %d", g_cs_cfg[CS_DIM].face);
    CS_OK(g_cs_cfg[CS_HOME].face == CS_FACE_DIGITAL, "the tile changed with the dim screen");
    CS_OK(!CS_BTN("Terug"), "the window still has a Terug");
    CS_X();
    CS_OK(CS_BTN("Oude klok behouden") && CS_BTN("Verder bewerken") && CS_BTN("Nieuwe klok opslaan"), "the X does not ask");
    CS_TAP("Verder bewerken");
    CS_OK(!CS_BTN("Oude klok behouden") && CS_BTN("Opslaan"), "Verder bewerken does not stay in the window");
    CS_X(); CS_TAP("Oude klok behouden");
    CS_OK(!CS_BTN("Opslaan"), "the window is open after Oude klok behouden");
    CS_OK(!memcmp(was[CS_HOME].col, g_cs_cfg[CS_HOME].col, sizeof was[CS_HOME].col) && g_cs_cfg[CS_HOME].face == was[CS_HOME].face &&
          g_cs_cfg[CS_DIM].face == was[CS_DIM].face, "Oude klok behouden did not go back");

    cs_open_settings(CS_HOME); pump(10);
    CS_TAP("Vierkant"); CS_TAP("Opslaan");
    sv = CS_BTN("Opslaan");
    CS_OK(sv && lv_obj_has_state(sv, LV_STATE_DISABLED), "Opslaan usable right after saving");
    cs_load();
    CS_OK(g_cs_cfg[CS_HOME].face == CS_FACE_SQUARE, "Opslaan did not store (face %d)", g_cs_cfg[CS_HOME].face);
    CS_X();
    CS_OK(!CS_BTN("Oude klok behouden") && !CS_BTN("Opslaan"), "the X asks or stays after saving");

    /* the title: the row in OPTIES, a switch and a field */
    g_cs_cfg[CS_HOME].title[0] = 0;
    cs_open_settings(CS_HOME); pump(10);
    CS_OK(!CS_BTN("Titel: uit...") && !CS_BTN("Titel..."), "there is still a title button");
    lv_obj_t * ta = cs_find(cur_modal, &lv_textarea_class);
    CS_OK(ta && ui_form_is_off(ta), "the title field is not dimmed with no title");
    lv_obj_t * sw = ta ? lv_obj_get_child(lv_obj_get_parent(ta), 1) : NULL;
    CS_OK(sw && lv_obj_check_type(sw, &lv_switch_class) && !lv_obj_has_state(sw, LV_STATE_CHECKED), "the title switch is not off");
    if (sw) { lv_obj_add_state(sw, LV_STATE_CHECKED); lv_event_send(sw, LV_EVENT_VALUE_CHANGED, NULL); pump(10); }
    CS_OK(!strcmp(g_cs_cfg[CS_HOME].title, "Woonkamer"), "title after the switch is '%s'", g_cs_cfg[CS_HOME].title);
    CS_OK(ta && !ui_form_is_off(ta), "the title field is dimmed while the switch is on");
    if (ta) { lv_textarea_set_text(ta, "Keuken"); pump(10); }
    CS_OK(!strcmp(g_cs_cfg[CS_HOME].title, "Keuken"), "typed title is '%s'", g_cs_cfg[CS_HOME].title);
    if (sw) { lv_obj_clear_state(sw, LV_STATE_CHECKED); lv_event_send(sw, LV_EVENT_VALUE_CHANGED, NULL); pump(10); }
    CS_OK(!g_cs_cfg[CS_HOME].title[0], "title is '%s' after the switch went off", g_cs_cfg[CS_HOME].title);
    if (sw) { lv_obj_add_state(sw, LV_STATE_CHECKED); lv_event_send(sw, LV_EVENT_VALUE_CHANGED, NULL); pump(10); }
    CS_OK(!strcmp(g_cs_cfg[CS_HOME].title, "Keuken"), "switching on again gives '%s', not the old text", g_cs_cfg[CS_HOME].title);

    /* own colours and the sizes */
    lv_obj_t * kb0 = CS_BTN("Klassiek"); int kw0 = kb0 ? lv_obj_get_width(kb0) : 0;
    CS_TAP("Eigen kleuren...");
    CS_OK(CS_BTN("Alles op thema") && CS_BTN("Tegel"), "Eigen kleuren has no 'Alles op thema' or 'Tegel'");
    lv_obj_t * tb = nv_find_btn(cur_modal, "Terug");
    if (tb) lv_event_send(tb, LV_EVENT_CLICKED, NULL); pump(10);
    CS_OK(CS_BTN("Meer groottes tonen..."), "back in the window no Meer groottes tonen");
    /* Eigen kleuren and the sizes must not change the width of the form: the tile of Eigen kleuren once made it wider */
    CS_TAP("Dimscherm"); CS_TAP("Thuistegel");
    kb0 = CS_BTN("Klassiek");
    CS_OK(kw0 > 0 && kb0 && lv_obj_get_width(kb0) == kw0, "the form is %d wide after Eigen kleuren, was %d", kb0 ? (int)lv_obj_get_width(kb0) : -1, kw0);
    CS_TAP("Meer groottes tonen...");
    CS_OK(!CS_BTN("Meer groottes tonen...") || nv_find_btn(cur_modal, "Terug"), "Meer groottes tonen opens no window");
    tb = nv_find_btn(cur_modal, "Terug");
    CS_OK(tb && !nv_find_btn(cur_modal, "Sluiten"), "the sizes window has no Terug or still a Sluiten");
    if (tb) lv_event_send(tb, LV_EVENT_CLICKED, NULL); pump(10);
    CS_OK(CS_BTN("Opslaan") && CS_BTN("Thuistegel") && CS_BTN("Dimscherm"), "the main window is gone after Terug of the sizes");

    screen_settings_close_modals(); pump(10);
    memcpy(g_cs_cfg, was, sizeof was);
#undef CS_TAP
#undef CS_X
#undef CS_BTN
#undef CS_OK
    char p[80]; snprintf(p, sizeof p, "%s/toonui_clockstudio.cfg", dir); unlink(p); rmdir(dir);
    fprintf(stderr, "[clockstudio-test] %d checks, %d failed\n", n, fail);
    return fail ? 1 : 0;
}

static lv_obj_t * nv_settings;                          /* the Settings screen */
static void nv_reset(void) {
    extern void energy_popup_close_all(void);
    extern void screen_settings_sim_clean_stop(void);
    energy_popup_close_all();
    screen_settings_sim_clean_stop();
    screen_settings_close_modals();
    screen_waste_close(); screen_calendar_close();
    kb_hide();
    pump(10);
    for (int k = (int)lv_obj_get_child_cnt(lv_layer_top()) - 1; k >= 0; k--) {   /* "UI herstarten": its note stays */
        lv_obj_t * c = lv_obj_get_child(lv_layer_top(), k);                     /* (the sim does not restart) */
        if (!lv_obj_check_type(c, &lv_keyboard_class) && !ct_find_x(c)) lv_obj_del(c);
    }
    pump(5);
}
static int nv_back(void) {                              /* tap the X of the topmost page until Settings shows; 0 = there */
    for (int k = 0; k < 10; k++) {
        lv_obj_t * X = ct_top_x(NULL);
        if (!X && lv_scr_act() != nv_settings) X = ct_find_x(lv_scr_act());
        if (!X) break;
        lv_area_t a; lv_obj_get_coords(X, &a);
        ct_tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2);
        pump(15);
    }
    int pages = 0;
    ct_top_x(&pages);
    if ((pages || lv_scr_act() != nv_settings) && getenv("SIM_TEST_VERBOSE"))
        fprintf(stderr, "[navtest]   left: %d pages on top, screen %s Settings (X there: %d)\n", pages,
                lv_scr_act() == nv_settings ? "is" : "is not", ct_find_x(lv_scr_act()) != NULL);
    return pages || lv_scr_act() != nv_settings;
}
static void nv_open_settings(int g) {
    nv_reset();
    ui_go_home(); pump(20);
    nv_settings = screen_settings_create();
    if (nv_settings != lv_scr_act()) ui_push(nv_settings);
    pump(30);
    screen_settings_sim_select(g); pump(10);
}
static int nv_open_tile(int g, const char * title) {   /* 1 = something opened */
    nv_open_settings(g);
    unsigned long s0 = nv_sig();
    if (screen_settings_sim_tile(title) != 0) return 0;
    pump(40);
    return nv_sig() != s0;
}
static int sim_navtest(const char * only) {
    extern int sim_no_restart;
    extern int screen_meteradapters_sim_flow(void);
    extern void settings_meters_sim_adapter(void);
    sim_no_restart = 1;
    ui_init(); pump(60);
    settings_meters_sim_adapter();                     /* a meter adapter: its flows can be reached */
    int ng = screen_settings_sim_ngroups();
    for (int g = 0; g < ng; g++) {
        nv_open_settings(g);
        char titles[64][40]; int nt = screen_settings_sim_ntiles();
        if (nt > 64) nt = 64;
        for (int i = 0; i < nt; i++) snprintf(titles[i], sizeof titles[i], "%s", screen_settings_sim_tile_title(i));
        for (int i = 0; i < nt; i++) {
            if (only && strcasecmp(only, titles[i])) continue;
            nv_check(nv_open_tile(g, titles[i]), "the tile opens a window or a page", titles[i]);
            lv_obj_t * btns[16];
            int nb = nv_buttons(nv_root(), btns, 0, 16);
            nv_check(nv_back() == 0, "the X brings you back to Settings", titles[i]);
            for (int k = 0; k < nb; k++) {
                if (!nv_open_tile(g, titles[i])) break;
                int n2 = nv_buttons(nv_root(), btns, 0, 16);
                if (k >= n2) break;
                char label[64], where[120];
                snprintf(label, sizeof label, "%s", nv_btn_text(btns[k]));
                snprintf(where, sizeof where, "%s > %s", titles[i], label);
                int known = 0;
                for (size_t q = 0; q < sizeof nv_known / sizeof nv_known[0]; q++)
                    if (nv_known[q].tile && !strcmp(nv_known[q].tile, titles[i]) && !strcmp(nv_known[q].button, label)) known = 1;
                unsigned long s0 = nv_sig();
                lv_event_send(btns[k], LV_EVENT_CLICKED, NULL);
                pump(40);
                if (!known) nv_check(nv_sig() != s0, "the button opens something", where);
                nv_reset();
                nv_check(nv_back() == 0, "the X brings you back to Settings", where);
            }
        }
    }
    {   /* the ways into "Ingangen instellen" of the meter adapter */
        const struct { const char * tile, * button; } ways[] = {
            { tr("Stroom en gas", "Power and gas"), tr("Ingangen...", "Inputs...") },
        };
        for (size_t w = 0; w < sizeof ways / sizeof ways[0]; w++) {
            char where[80]; snprintf(where, sizeof where, "%s > %s", ways[w].tile, ways[w].button);
            if (only && strcasecmp(only, ways[w].tile)) continue;
            int opened = 0;
            for (int g = 0; g < ng && !opened; g++) {
                nv_open_settings(g);
                for (int i = 0; i < screen_settings_sim_ntiles(); i++)
                    if (!strcmp(screen_settings_sim_tile_title(i), ways[w].tile)) opened = nv_open_tile(g, ways[w].tile);
            }
            lv_obj_t * b = opened ? nv_find_btn(nv_root(), ways[w].button) : NULL;
            nv_check(b != NULL, "the button is there", where);
            if (b) {
                lv_event_send(b, LV_EVENT_CLICKED, NULL); pump(40);
                nv_check(screen_meteradapters_sim_flow() != 0, "it opens Ingangen instellen", where);
            }
            nv_reset();
            nv_check(nv_back() == 0, "the X brings you back to Settings", where);
        }
    }
    fprintf(stderr, "[navtest] %d checks, %d failed\n", nv_n, nv_fail);
    return nv_fail ? 1 : 0;
}

/* ===== taptest, keytest, logtest: the UI as a finger and the log see it =====
 * They share these helpers and the closetest ones above (ct_tap, ct_top_x). Every test opens each Settings
 * window and full-screen page, as closetest does, and exits 1 on a failure. */
extern void kb_hide(void);

/* LVGL prints its warnings and errors with printf (LV_LOG_PRINTF). While a test runs, stdout goes to a temporary
 * file; lg_check() reads what was printed since the last call and counts the "[Warn]" and "[Error]" lines. A
 * warning that is known and harmless goes in lg_known[] with the reason, so the list may only shrink. */
static const struct { const char * part; const char * why; } lg_known[] = {
    { "", NULL },
};
static FILE * lg_f;
static int lg_real = -1, lg_bad, lg_quiet;
static off_t lg_off;
static void lg_begin(void) {
    fflush(stdout);
    lg_real = dup(1);
    lg_f = tmpfile();
    if (lg_f && lg_real >= 0) dup2(fileno(lg_f), 1);
    lg_off = 0; lg_bad = 0;
}
static void lg_check(const char * what) {
    struct stat st;
    if (!lg_f) return;
    fflush(stdout);
    if (fstat(fileno(lg_f), &st) || st.st_size <= lg_off) return;
    size_t len = (size_t)(st.st_size - lg_off);
    char * buf = malloc(len + 1);
    if (!buf) return;
    ssize_t got = pread(fileno(lg_f), buf, len, lg_off);
    buf[got > 0 ? got : 0] = 0;
    lg_off = st.st_size;
    for (char * p = buf, * e; *p; p = e) {
        e = strchr(p, '\n');
        if (e) *e++ = 0; else e = p + strlen(p);
        if (strncmp(p, "[Warn]", 6) && strncmp(p, "[Error]", 7)) continue;
        int known = 0;
        for (size_t k = 0; k < sizeof lg_known / sizeof lg_known[0]; k++)
            if (lg_known[k].why && strstr(p, lg_known[k].part)) known = 1;
        if (known) continue;
        lg_bad++;
        if (!lg_quiet) fprintf(stderr, "[log] FAIL %s: %s\n", what, p);
    }
    free(buf);
}
static int lg_end(void) {                              /* back to the real stdout; the number of bad lines */
    if (!lg_f) return 0;
    fflush(stdout);
    if (getenv("SIM_TEST_VERBOSE")) {                  /* everything the test printed, for a look at it */
        char b[4096]; size_t n; rewind(lg_f);
        while ((n = fread(b, 1, sizeof b, lg_f)) > 0) if (write(lg_real, b, n) < 0) break;
    }
    dup2(lg_real, 1); close(lg_real);
    fclose(lg_f); lg_f = NULL; lg_real = -1;
    return lg_bad;
}

static int tt_wanted(int i, const char * only) {       /* the same screens as closetest */
    int overlay = !strcmp(SCREENS[i].name, "waste") || !strcmp(SCREENS[i].name, "calendar");
    if (!(SCREENS[i].flags & SCR_WINDOW) && !overlay) return 0;
    if (only && strcmp(only, SCREENS[i].name)) return 0;
    if (overlay && SCREENS[i].fn == sim_calendar_create) return 0;   /* the same agenda twice in the table */
    return 1;
}
static void tt_open(int i) {                           /* from home, as on the Toon: home > Settings > window */
    screen_settings_close_modals();
    screen_waste_close(); screen_calendar_close();
    ui_go_home(); pump(20);
    if (SCREENS[i].prep) SCREENS[i].prep();
    lv_obj_t * s = SCREENS[i].fn();
    if (s && s != lv_scr_act()) ui_push(s);
    pump(40);
}
static int tt_close_by_x(void) {                       /* tap the X of the top page; pages left after 8 taps */
    int pages = 0, n = 0;
    lv_obj_t * X;
    while ((X = ct_top_x(&pages)) != NULL && n < 8) {
        lv_area_t a; lv_obj_get_coords(X, &a);
        ct_tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2);
        pump(10);
        n++;
    }
    ct_top_x(&pages);
    return pages;
}
/* Is o on the screen, and where would a finger hit it? The centre must lie inside every parent too: a control
 * scrolled out of its window is under the header or the keyboard, and a tap there is not a tap on it. */
static int tt_shown(lv_obj_t * o, int * cx, int * cy) {
    lv_area_t a; lv_obj_get_coords(o, &a);
    int x = (a.x1 + a.x2) / 2, y = (a.y1 + a.y2) / 2;
    if (a.x2 <= a.x1 || a.y2 <= a.y1 || x < 0 || y < 0 || x >= DISP_HOR || y >= DISP_VER) return 0;
    for (lv_obj_t * p = o; p; p = lv_obj_get_parent(p)) {
        lv_area_t pa;
        if (lv_obj_has_flag(p, LV_OBJ_FLAG_HIDDEN)) return 0;
        lv_obj_get_coords(p, &pa);
        if (x < pa.x1 || x > pa.x2 || y < pa.y1 || y > pa.y2) return 0;
    }
    if (cx) *cx = x;
    if (cy) *cy = y;
    return 1;
}
#define TT_MAX 96
typedef struct { lv_obj_t * o[TT_MAX]; int n; } tt_list_t;
enum { TT_OFF, TT_SWITCH, TT_TEXTAREA };
/* An invisible tap catcher over a switched-off block: floating, clickable, empty, at least as wide as its parent.
 * Both ui_form_enable() (a block greyed by its own switch) and the header switch of ui_page make one. */
static int tt_is_blocker(lv_obj_t * o) {
    lv_obj_t * p = lv_obj_get_parent(o);
    return p && lv_obj_has_flag(o, LV_OBJ_FLAG_FLOATING) && lv_obj_has_flag(o, LV_OBJ_FLAG_CLICKABLE) &&
           lv_obj_get_child_cnt(o) == 0 && lv_obj_get_width(o) >= lv_obj_get_width(p);
}
/* Drawn greyed out: the control or a parent is see-through (both gates set 40 %), or LV_STATE_DISABLED. This is
 * what the user sees, so a greyed control that still reacts is a fault whatever made it grey. */
static int tt_greyed(lv_obj_t * o) {
    for (int depth = 0; o && depth < 10; depth++, o = lv_obj_get_parent(o)) {
        if (lv_obj_has_state(o, LV_STATE_DISABLED)) return 1;
        if (lv_obj_get_style_opa(o, LV_PART_MAIN) <= LV_OPA_50) return 1;
    }
    return 0;
}
static void tt_why_grey(lv_obj_t * o, char * buf, size_t n) {   /* for a report: which parent greys it, how */
    for (int depth = 0; o && depth < 10; depth++, o = lv_obj_get_parent(o)) {
        if (lv_obj_has_state(o, LV_STATE_DISABLED)) { snprintf(buf, n, "disabled, %d up", depth); return; }
        if (lv_obj_get_style_opa(o, LV_PART_MAIN) <= LV_OPA_50) {
            snprintf(buf, n, "opa %d, %d up", (int)lv_obj_get_style_opa(o, LV_PART_MAIN), depth); return;
        }
    }
    snprintf(buf, n, "?");
}
/* Is o the top thing at its middle? A tap there reaches o, a child of o, or a blocker over it. Anything else
 * (another window or a popup over it) means o is out of the finger's reach and not this test's business. */
static int tt_on_top(lv_obj_t * o) {
    int x, y;
    if (!tt_shown(o, &x, &y)) return 0;
    lv_point_t pt = { (lv_coord_t)x, (lv_coord_t)y };
    lv_obj_t * h = lv_indev_search_obj(lv_layer_top(), &pt);
    if (!h) h = lv_indev_search_obj(lv_scr_act(), &pt);
    if (!h) return 0;
    if (tt_is_blocker(h)) {                              /* the blocker must lie over o: in o's own window */
        for (lv_obj_t * p = o; p; p = lv_obj_get_parent(p)) if (p == lv_obj_get_parent(h)) return 1;
        return 0;
    }
    for (lv_obj_t * p = h; p; p = lv_obj_get_parent(p)) if (p == o) return 1;
    return 0;
}
static void tt_collect(lv_obj_t * o, int kind, tt_list_t * L) {
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN) || L->n >= TT_MAX) return;
    int off = tt_greyed(o), hit = 0;
    if (kind == TT_OFF)         hit = off && lv_obj_has_flag(o, LV_OBJ_FLAG_CLICKABLE) && !tt_is_blocker(o);
    else if (kind == TT_SWITCH) hit = !off && lv_obj_check_type(o, &lv_switch_class);
    else                        hit = !off && lv_obj_check_type(o, &lv_textarea_class) && lv_obj_has_flag(o, LV_OBJ_FLAG_CLICKABLE);
    if (hit && tt_on_top(o)) L->o[L->n++] = o;
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); i++) tt_collect(lv_obj_get_child(o, i), kind, L);
}
static void tt_collect_all(int kind, tt_list_t * L) {  /* the screen, then what lies over it */
    L->n = 0;
    tt_collect(lv_scr_act(), kind, L);
    tt_collect(lv_layer_top(), kind, L);
}
/* A name for a report: the first text in o, else in the rows around it. */
static const char * tt_label_in(lv_obj_t * o) {
    if (lv_obj_check_type(o, &lv_label_class)) return lv_label_get_text(o);
    if (lv_obj_check_type(o, &lv_textarea_class)) return NULL;   /* its text is what was typed, not its name */
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); i++) {
        const char * t = tt_label_in(lv_obj_get_child(o, i));
        if (t && t[0]) return t;
    }
    return NULL;
}
static const char * tt_name(lv_obj_t * o) {
    for (int up = 0; o && up < 3; up++, o = lv_obj_get_parent(o)) {
        const char * t = tt_label_in(o);
        if (t && t[0]) return t;
    }
    return "?";
}
/* What a tap on a switched-off control may not change: every state, text, slider value and the settings. Labels
 * stay out: a clock or a counter changes without a tap. */
static uint32_t tt_hash(uint32_t h, const void * p, size_t n) {
    const unsigned char * b = (const unsigned char *)p;
    while (n--) { h ^= *b++; h *= 16777619u; }
    return h;
}
static uint32_t tt_sig_obj(lv_obj_t * o, uint32_t h) {
    uint32_t st = (uint32_t)lv_obj_get_state(o) & LV_STATE_CHECKED;
    h = tt_hash(h, &st, sizeof st);
    if (lv_obj_check_type(o, &lv_textarea_class)) { const char * t = lv_textarea_get_text(o); h = tt_hash(h, t, strlen(t)); }
    else if (lv_obj_check_type(o, &lv_slider_class)) { int v = lv_slider_get_value(o); h = tt_hash(h, &v, sizeof v); }
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); i++) h = tt_sig_obj(lv_obj_get_child(o, i), h);
    return h;
}
static uint32_t tt_sig(void) {
    uint32_t h = 2166136261u;
    lv_obj_t * scr = lv_scr_act();
    h = tt_hash(h, &scr, sizeof scr);
    h = tt_sig_obj(scr, h);
    h = tt_sig_obj(lv_layer_top(), h);
    return tt_hash(h, &settings, sizeof settings);
}
/* The parts of tt_sig() one by one, so a failure can say what changed. */
typedef struct { lv_obj_t * scr; uint32_t scr_h, top_h, set_h; uint32_t top_n; } tt_parts_t;
static void tt_parts(tt_parts_t * p) {
    p->scr = lv_scr_act();
    p->scr_h = tt_sig_obj(p->scr, 2166136261u);
    p->top_h = tt_sig_obj(lv_layer_top(), 2166136261u);
    p->set_h = tt_hash(2166136261u, &settings, sizeof settings);
    p->top_n = lv_obj_get_child_cnt(lv_layer_top());
}
static const char * tt_what_changed(const tt_parts_t * a, const tt_parts_t * b) {
    if (a->scr != b->scr) return "another screen opened";
    if (a->top_n != b->top_n) return "a window or popup opened or closed";
    if (a->set_h != b->set_h) return "a setting changed";
    if (a->top_h != b->top_h || a->scr_h != b->scr_h) return "a switch, field or slider changed";
    return "the UI restarted";
}
static const char * tt_hit_name(int x, int y) {         /* what LVGL hands the tap to */
    lv_point_t pt = { (lv_coord_t)x, (lv_coord_t)y };
    lv_obj_t * o = lv_indev_search_obj(lv_layer_top(), &pt);
    if (!o) o = lv_indev_search_obj(lv_scr_act(), &pt);
    if (!o) return "nothing";
    if (tt_is_blocker(o)) return "the blocker";
    return lv_obj_check_type(o, &lv_btn_class) ? "a button" : lv_obj_check_type(o, &lv_label_class) ? "a label" :
           lv_obj_check_type(o, &lv_textarea_class) ? "a text field" : lv_obj_check_type(o, &lv_switch_class) ? "a switch" :
           lv_obj_check_type(o, &lv_slider_class) ? "a slider" : "a container";
}

/* `taptest [window]`: a greyed-out control takes no tap. In every window, each clickable control drawn greyed
 * out (by its block's switch through ui_form_enable(), by the header switch, or disabled) is tapped in its middle;
 * nothing may change: no state, text, slider value or setting, and no restart.
 * Most blocks are off in only one state of the window, so the run is repeated once per switch with that switch
 * flipped by a tap. A new window with a greyed block is covered here without a line of test code. */
static int sim_taptest(const char * only) {
    extern int sim_no_restart, sim_restarts;
    static unsigned char saved[sizeof settings];
    int n = 0, fail = 0, offs = 0;
    sim_no_restart = 1;
    lg_begin();
    ui_init(); pump(60);
    memcpy(saved, &settings, sizeof settings);
    for (int i = 0; i < N_SCREENS; i++) {
        if (!tt_wanted(i, only)) continue;
        for (int k = -1; ; k++) {                          /* k = -1: as it opens; k >= 0: after a tap on switch k */
            char how[80] = "as opened";
            tt_list_t L;
            memcpy(&settings, saved, sizeof settings);
            tt_open(i);
            if (k >= 0) {
                tt_collect_all(TT_SWITCH, &L);
                if (k >= L.n) break;
                int x, y, r0 = sim_restarts;
                snprintf(how, sizeof how, "after switch %d (%.30s)", k, tt_name(L.o[k]));
                tt_shown(L.o[k], &x, &y);
                ct_tap(x, y); pump(20);
                if (sim_restarts != r0) continue;           /* the UI restarts: nothing left to look at */
            }
            tt_collect_all(TT_OFF, &L);
            for (int j = 0; j < L.n; j++) {
                int x, y, r0 = sim_restarts;
                if (!lv_obj_is_valid(L.o[j])) break;        /* an earlier tap rebuilt the window: reported there */
                if (!tt_shown(L.o[j], &x, &y)) continue;
                uint32_t before = tt_sig();
                const char * nm = tt_name(L.o[j]);
                char nmbuf[48]; snprintf(nmbuf, sizeof nmbuf, "%.40s", nm);
                pump(15);                                   /* control: a window that changes by itself (a load that
                                                             * finishes) proves nothing about a tap */
                if (tt_sig() != before) {
                    if (getenv("SIM_TEST_VERBOSE")) fprintf(stderr, "[taptest] skip %s %s: \"%s\" changes without a tap\n", SCREENS[i].name, how, nmbuf);
                    continue;
                }
                tt_parts_t pa, pb;
                tt_parts(&pa);
                const char * hit = tt_hit_name(x, y);
                ct_tap(x, y); pump(15);
                n++; offs++;
                if (sim_restarts == r0 && tt_sig() != before && !strcmp(hit, "the blocker")) {
                    /* the blocker has no event handler and does not bubble: the tap ended there, so the change
                     * is the window itself (Afval finishing its load on Toon 1) */
                    if (getenv("SIM_TEST_VERBOSE")) fprintf(stderr, "[taptest] skip %s %s: \"%s\" changed by itself\n", SCREENS[i].name, how, nmbuf);
                    break;
                }
                if (sim_restarts != r0 || tt_sig() != before) {
                    fail++;
                    tt_parts(&pb);
                    char why[40] = "?";
                    if (lv_obj_is_valid(L.o[j])) tt_why_grey(L.o[j], why, sizeof why);
                    fprintf(stderr, "[taptest] FAIL %s %s: a tap on the greyed \"%s\" (%d,%d, %s, hits %s): %s\n",
                            SCREENS[i].name, how, nmbuf, x, y, why, hit, tt_what_changed(&pa, &pb));
                    break;                                  /* the state is not what the next tap expects */
                } else if (getenv("SIM_TEST_VERBOSE"))
                    fprintf(stderr, "[taptest] ok   %s %s: \"%s\"\n", SCREENS[i].name, how, nmbuf);
            }
            lg_check(SCREENS[i].name);
        }
    }
    memcpy(&settings, saved, sizeof settings);
    int bad = lg_end();
    fprintf(stderr, "[taptest] %d taps on greyed controls, %d failed, %d warnings in the log\n", offs, fail, bad);
    if (!offs) { fprintf(stderr, "[taptest] FAIL no greyed control found: the test looks at nothing\n"); return 1; }
    return fail || bad ? 1 : 0;
}

/* `keytest [window]`: every text field opens the keyboard, stays above it, takes a key, and the keyboard goes
 * away with the window. For each window, twice: as it opens, and with every switch that is off tapped on (a
 * field greyed out by its switch is out of reach until then). Fields that take no keyboard are listed in
 * kt_no_keyboard[] with the reason. */
static const struct { const char * screen; const char * why; } kt_no_keyboard[] = {
    { "", NULL },
};
static lv_obj_t * kt_find_kb(lv_obj_t * o) {            /* a keyboard that is on the screen now */
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return NULL;
    if (lv_obj_check_type(o, &lv_keyboard_class)) return o;
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); i++) {
        lv_obj_t * r = kt_find_kb(lv_obj_get_child(o, i));
        if (r) return r;
    }
    return NULL;
}
static lv_obj_t * kt_any_kb(void) {
    lv_obj_t * k = kt_find_kb(lv_layer_top());
    return k ? k : kt_find_kb(lv_scr_act());
}
/* Where a finger hits a key that types one character the field accepts: found by its text in the keyboard's
 * own map and button areas, so a new key layout (the Toon's number pad, LVGL's letters) needs no change here.
 * *ch is the character. 0 when no key fits. */
static int kt_key_for(lv_obj_t * kb, lv_obj_t * ta, int * x, int * y, char * ch) {
    lv_btnmatrix_t * bm = (lv_btnmatrix_t *)kb;
    const char * acc = lv_textarea_get_accepted_chars(ta);
    lv_area_t ka; lv_obj_get_coords(kb, &ka);
    uint16_t id = 0;
    for (uint16_t m = 0; bm->map_p[m] && bm->map_p[m][0] && id < bm->btn_cnt; m++) {
        const char * t = bm->map_p[m];
        if (!strcmp(t, "\n")) continue;
        if (strlen(t) == 1 && t[0] > ' ' && t[0] < 127 && (!acc || strchr(acc, t[0])) &&
            !(bm->ctrl_bits[id] & (LV_BTNMATRIX_CTRL_HIDDEN | LV_BTNMATRIX_CTRL_DISABLED))) {
            lv_area_t a = bm->button_areas[id];
            *x = ka.x1 + (a.x1 + a.x2) / 2;
            *y = ka.y1 + (a.y1 + a.y2) / 2;
            *ch = t[0];
            return 1;
        }
        id++;
    }
    return 0;
}
static int sim_keytest(const char * only) {
    extern int sim_no_restart, sim_restarts;
    static unsigned char saved[sizeof settings];
    int n = 0, fail = 0, fields = 0;
    sim_no_restart = 1;
    lg_begin();
    ui_init(); pump(60);
    memcpy(saved, &settings, sizeof settings);
    for (int i = 0; i < N_SCREENS; i++) {
        if (!tt_wanted(i, only)) continue;
        const char * skip = NULL;
        for (size_t k = 0; k < sizeof kt_no_keyboard / sizeof kt_no_keyboard[0]; k++)
            if (kt_no_keyboard[k].why && !strcmp(kt_no_keyboard[k].screen, SCREENS[i].name)) skip = kt_no_keyboard[k].why;
        for (int pass = 0; pass < 2; pass++) {
            tt_list_t L;
            memcpy(&settings, saved, sizeof settings);
            kb_hide();
            tt_open(i);
            if (pass == 1) {                                /* every switch that is off, on */
                for (int j = 0; j < 24; j++) {
                    int x, y, r0 = sim_restarts;
                    tt_collect_all(TT_SWITCH, &L);
                    if (j >= L.n) break;
                    if (lv_obj_has_state(L.o[j], LV_STATE_CHECKED)) continue;
                    tt_shown(L.o[j], &x, &y);
                    ct_tap(x, y); pump(20);
                    if (sim_restarts != r0) break;
                }
            }
            tt_collect_all(TT_TEXTAREA, &L);
            for (int j = 0; j < L.n; j++) {
                lv_obj_t * ta = L.o[j];
                int x, y;
                if (!lv_obj_is_valid(ta)) break;
                kb_hide(); pump(5);                         /* the window scrolls back: look where the field is now */
                if (!tt_on_top(ta) || !tt_shown(ta, &x, &y)) continue;
                char nm[48]; snprintf(nm, sizeof nm, "%.40s", tt_name(ta));
                ct_tap(x, y); pump(40);                     /* the keyboard opens and the field scrolls into view */
                lv_obj_t * kb = kt_any_kb();
                n++; fields++;
                if (!kb) {
                    if (skip) continue;
                    fail++;
                    fprintf(stderr, "[keytest] FAIL %s pass %d: no keyboard after a tap on the field \"%s\"\n", SCREENS[i].name, pass, nm);
                    continue;
                }
                lv_area_t ka, ta_a;
                lv_obj_get_coords(kb, &ka); lv_obj_get_coords(ta, &ta_a);
                if (ta_a.y2 > ka.y1 + 2) {
                    fail++;
                    fprintf(stderr, "[keytest] FAIL %s pass %d: the field \"%s\" is under the keyboard (bottom %d, keyboard top %d)\n",
                            SCREENS[i].name, pass, nm, (int)ta_a.y2, (int)ka.y1);
                    if (getenv("SIM_KEY_SHOT")) {             /* a folder: one picture per failure */
                        char p[300]; snprintf(p, sizeof p, "%s/key_%s_%d_%d.ppm", getenv("SIM_KEY_SHOT"), SCREENS[i].name, pass, j);
                        dump_ppm(p);
                    }
                }
                if (lv_keyboard_get_textarea(kb) != ta) {
                    fail++;
                    fprintf(stderr, "[keytest] FAIL %s pass %d: the keyboard types in another field than \"%s\"\n", SCREENS[i].name, pass, nm);
                    continue;
                }
                /* a key the field accepts; the text must grow by it (a full field is left alone) */
                size_t len0 = strlen(lv_textarea_get_text(ta));
                uint32_t max = lv_textarea_get_max_length(ta);
                int numeric = lv_keyboard_get_mode(kb) == LV_KEYBOARD_MODE_NUMBER, kx, ky;
                char ch = 0;
                n++;
                if (!kt_key_for(kb, ta, &kx, &ky, &ch)) {
                    fail++;
                    fprintf(stderr, "[keytest] FAIL %s pass %d: the %s keyboard has no key the field \"%s\" accepts\n",
                            SCREENS[i].name, pass, numeric ? "number" : "letter", nm);
                    continue;
                }
                ct_tap(kx, ky); pump(10);
                if (!(max && len0 >= max) && strlen(lv_textarea_get_text(ta)) <= len0) {
                    fail++;
                    fprintf(stderr, "[keytest] FAIL %s pass %d: the key '%c' on the %s keyboard types nothing in \"%s\"\n",
                            SCREENS[i].name, pass, ch, numeric ? "number" : "letter", nm);
                } else if (getenv("SIM_TEST_VERBOSE"))
                    fprintf(stderr, "[keytest] ok   %s pass %d: \"%s\" ('%c', %s keyboard)\n", SCREENS[i].name, pass, nm, ch, numeric ? "number" : "letter");
            }
            lg_check(SCREENS[i].name);
            int pages = tt_close_by_x();
            kb_hide(); pump(10);
            n++;
            if (pages) {
                fail++;
                fprintf(stderr, "[keytest] FAIL %s pass %d: %d pages still open after the X\n", SCREENS[i].name, pass, pages);
            } else if (kt_find_kb(lv_layer_top()) || kt_find_kb(lv_scr_act())) {
                fail++;
                fprintf(stderr, "[keytest] FAIL %s pass %d: a keyboard is still on the screen after the window closed\n", SCREENS[i].name, pass);
            }
        }
    }
    memcpy(&settings, saved, sizeof settings);
    int bad = lg_end();
    fprintf(stderr, "[keytest] %d fields, %d checks, %d failed, %d warnings in the log\n", fields, n, fail, bad);
    if (!fields) { fprintf(stderr, "[keytest] FAIL no text field found: the test looks at nothing\n"); return 1; }
    return fail || bad ? 1 : 0;
}

/* `logtest [window]`: LVGL's own warnings and errors. Every window and full-screen page is opened and tapped at
 * fixed random places (twice, from the same seed as closetest), then the log is read: a "[Warn]" or "[Error]"
 * line fails the test, with the window it came from. taptest and keytest read the log the same way. */
static int sim_logtest(const char * only) {
    extern int sim_no_restart, sim_restarts;
    static unsigned char saved[sizeof settings];
    unsigned rng = 12345;
    int n = 0;
    sim_no_restart = 1;
    lg_begin();
    /* self-check: a warning of our own must be seen, or a "0 warnings" below would mean nothing */
    lg_quiet = 1;
    LV_LOG_WARN("logtest self-check");
    lg_check("self-check");
    lg_quiet = 0;
    if (lg_bad != 1) {
        lg_end();
        fprintf(stderr, "[logtest] FAIL the log is not read: a test warning was not seen\n");
        return 1;
    }
    lg_bad = 0;
    ui_init(); pump(60);
    lg_check("start");
    memcpy(saved, &settings, sizeof settings);
    for (int i = 0; i < N_SCREENS; i++) {
        if (!tt_wanted(i, only)) continue;
        for (int run = 0; run < 2; run++) {
            memcpy(&settings, saved, sizeof settings);
            tt_open(i);
            lg_check(SCREENS[i].name);                      /* what opening it printed */
            for (int t = 0; t < 10; t++) {
                int x, y;
                rng = rng * 1103515245u + 12345u; x = (int)((rng >> 8) % DISP_HOR);
                rng = rng * 1103515245u + 12345u; y = (int)((rng >> 8) % DISP_VER);
                lv_obj_t * X = ct_top_x(NULL);
                if (X) {                                    /* not the X itself: closing is the step after */
                    lv_area_t a; lv_obj_get_coords(X, &a);
                    if (x >= a.x1 - 30 && x <= a.x2 + 30 && y <= a.y2 + 30) continue;
                }
                ct_tap(x, y);
            }
            pump(30);
            tt_close_by_x();
            lg_check(SCREENS[i].name);
            n++;
        }
    }
    memcpy(&settings, saved, sizeof settings);
    if (sim_restarts) fprintf(stderr, "[logtest] (%d restart requests from random taps, ignored)\n", sim_restarts);
    int bad = lg_end();
    fprintf(stderr, "[logtest] %d windows opened and tapped, %d warnings or errors in the log\n", n, bad);
    return bad ? 1 : 0;
}

/* ===== savetest: what a window shows survives a restart =====
 * `savetest [window]`: per Settings window, from the defaults: every switch is tapped, a key is typed in every text
 * field, every slider is tapped at 70 %, and the last button of every small button group (ui_form_modes, a choice)
 * is tapped. The X closes the window (modal_close saves). Then the window is opened and its controls are read (S1);
 * the settings go back to the defaults and toonui.cfg is loaded again, as after a restart; the window is opened and
 * read again (S2). S1 must equal S2, and the whole settings_t must be the same as before the reload: a value the
 * window changed but the file does not keep fails, with the cfg lines that differ. */
static uint32_t sv_sig_obj(lv_obj_t * o, uint32_t h) {
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN) || lv_obj_check_type(o, &lv_keyboard_class)) return h;
    uint32_t st = (uint32_t)lv_obj_get_state(o) & LV_STATE_CHECKED;
    h = tt_hash(h, &st, sizeof st);
    if (lv_obj_check_type(o, &lv_textarea_class)) { const char * t = lv_textarea_get_text(o); h = tt_hash(h, t, strlen(t)); }
    else if (lv_obj_check_type(o, &lv_slider_class)) { int v = lv_slider_get_value(o); h = tt_hash(h, &v, sizeof v); }
    else if (lv_obj_check_type(o, &lv_dropdown_class)) { int v = lv_dropdown_get_selected(o); h = tt_hash(h, &v, sizeof v); }
    else if (lv_obj_check_type(o, &lv_btn_class)) {    /* a selected mode button is painted, not checked */
        lv_color_t c = lv_obj_get_style_bg_color(o, LV_PART_MAIN);
        h = tt_hash(h, &c, sizeof c);
    }
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); i++) h = sv_sig_obj(lv_obj_get_child(o, i), h);
    return h;
}
/* The same controls as text, one line each, for a report of what differs. */
static void sv_desc_obj(lv_obj_t * o, char * buf, size_t cap, size_t * len) {
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN) || lv_obj_check_type(o, &lv_keyboard_class)) return;
    char line[160] = "";
    const char * nm = tt_name(o);
    if (lv_obj_check_type(o, &lv_switch_class))
        snprintf(line, sizeof line, "switch \"%.40s\" %s\n", nm, lv_obj_has_state(o, LV_STATE_CHECKED) ? "on" : "off");
    else if (lv_obj_check_type(o, &lv_textarea_class))
        snprintf(line, sizeof line, "field \"%.40s\" = \"%.60s\"\n", nm, lv_textarea_get_text(o));
    else if (lv_obj_check_type(o, &lv_slider_class))
        snprintf(line, sizeof line, "slider \"%.40s\" = %d\n", nm, lv_slider_get_value(o));
    else if (lv_obj_check_type(o, &lv_btn_class))
        snprintf(line, sizeof line, "button \"%.40s\" colour %06x%s\n", nm,
                 (unsigned)(lv_color_to32(lv_obj_get_style_bg_color(o, LV_PART_MAIN)) & 0xffffff),
                 lv_obj_has_state(o, LV_STATE_CHECKED) ? " checked" : "");
    size_t n = strlen(line);
    if (n && *len + n < cap) { memcpy(buf + *len, line, n + 1); *len += n; }
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); i++) sv_desc_obj(lv_obj_get_child(o, i), buf, cap, len);
}
static char sv_d1[16384], sv_d2[16384];
/* One line per control, and a "\n" first, so a whole line is found as "\n<line>\n". */
static void sv_desc(char * buf) { size_t len = 1; buf[0] = '\n'; buf[1] = 0; sv_desc_obj(lv_layer_top(), buf, sizeof sv_d1, &len); }
/* The lines of a that b lacks: printed when scr is given; returned as a count. */
static int sv_desc_lacks(const char * scr, const char * a, const char * b, const char * what) {
    int missing = 0;
    for (const char * p = a + 1; *p; ) {
        const char * e = strchr(p, '\n'); if (!e) break;
        char key[200];
        int n = (int)(e - p);
        if (n > (int)sizeof key - 3) n = (int)sizeof key - 3;
        snprintf(key, sizeof key, "\n%.*s\n", n, p);
        if (!strstr(b, key)) {
            if (scr && missing < 6) fprintf(stderr, "[savetest]   %s: %s: %.*s\n", scr, what, n, p);
            missing++;
        }
        p = e + 1;
    }
    return missing;
}
static void sv_desc_diff(const char * scr) {
    sv_desc_lacks(scr, sv_d1, sv_d2, "only before the restart");
    sv_desc_lacks(scr, sv_d2, sv_d1, "only after the restart");
}
/* The window's controls once it is done loading (Afval fills its card from a list a moment after it opens):
 * read until three reads in a row agree, at most about 3 s. */
static uint32_t sv_sig(void) {
    uint32_t last = sv_sig_obj(lv_layer_top(), 2166136261u);
    for (int same = 0, k = 0; same < 2 && k < 30; k++) {
        pump(5);
        uint32_t s = sv_sig_obj(lv_layer_top(), 2166136261u);
        same = s == last ? same + 1 : 0;
        last = s;
    }
    return last;
}
/* A button in a small group of buttons only (ui_form_modes / ui_form_choice): its last one. */
static int sv_group_last(lv_obj_t * b) {
    lv_obj_t * p = lv_obj_get_parent(b);
    uint32_t n = p ? lv_obj_get_child_cnt(p) : 0, btns = 0;
    if (n < 2 || n > 5) return 0;
    for (uint32_t i = 0; i < n; i++) if (lv_obj_check_type(lv_obj_get_child(p, i), &lv_btn_class)) btns++;
    return btns == n && lv_obj_get_child(p, n - 1) == b;
}
static void sv_collect(lv_obj_t * o, int kind, tt_list_t * L) {   /* 0 slider, 1 last button of a group */
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN) || L->n >= TT_MAX) return;
    int hit = kind == 0 ? lv_obj_check_type(o, &lv_slider_class)
                        : lv_obj_check_type(o, &lv_btn_class) && sv_group_last(o);
    if (hit && !tt_greyed(o) && tt_on_top(o)) L->o[L->n++] = o;
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); i++) sv_collect(lv_obj_get_child(o, i), kind, L);
}
static void sv_change_all(void) {
    extern int sim_restarts;
    tt_list_t L;
    int x, y;
    for (int j = 0; j < 24; j++) {                      /* switches: re-read each time, a tap may rebuild the window */
        tt_collect_all(TT_SWITCH, &L);
        if (j >= L.n) break;
        int r0 = sim_restarts;
        if (!tt_shown(L.o[j], &x, &y)) continue;
        ct_tap(x, y); pump(20);
        if (sim_restarts != r0) return;
    }
    for (int j = 0; j < 24; j++) {                      /* groups of buttons: the last choice */
        L.n = 0; sv_collect(lv_layer_top(), 1, &L);
        if (j >= L.n) break;
        if (!tt_shown(L.o[j], &x, &y)) continue;
        ct_tap(x, y); pump(20);
    }
    for (int j = 0; j < 12; j++) {                      /* sliders: at 70 % of their width */
        L.n = 0; sv_collect(lv_layer_top(), 0, &L);
        if (j >= L.n) break;
        lv_area_t a; lv_obj_get_coords(L.o[j], &a);
        ct_tap(a.x1 + (a.x2 - a.x1) * 7 / 10, (a.y1 + a.y2) / 2); pump(20);
    }
    for (int j = 0; j < 24; j++) {                      /* text fields: one key; the next tap (or the X) ends the field */
        tt_collect_all(TT_TEXTAREA, &L);
        if (j >= L.n) break;
        lv_obj_t * ta = L.o[j];
        kb_hide(); pump(5);
        if (!tt_on_top(ta) || !tt_shown(ta, &x, &y)) continue;
        ct_tap(x, y); pump(30);
        lv_obj_t * kb = kt_any_kb();
        int kx, ky; char ch;
        if (kb && lv_keyboard_get_textarea(kb) == ta && kt_key_for(kb, ta, &kx, &ky, &ch)) { ct_tap(kx, ky); pump(10); }
    }
    kb_hide(); pump(5);
}
static char * sv_read_cfg(void) {                      /* toonui.cfg as one string (malloc), or NULL */
    char p[300]; snprintf(p, sizeof p, "%s/toonui.cfg", getenv("TOONUI_DATA_DIR") ? getenv("TOONUI_DATA_DIR") : ".");
    FILE * f = fopen(p, "r");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); long n = ftell(f); rewind(f);
    char * b = malloc((size_t)n + 1);
    if (b) { size_t got = fread(b, 1, (size_t)n, f); b[got] = 0; }
    fclose(f);
    return b;
}
static void sv_report_cfg_diff(const char * scr, const char * a, const char * b) {   /* lines of a that b lacks */
    int shown = 0;
    for (const char * p = a; p && *p && shown < 6; ) {
        const char * e = strchr(p, '\n'); size_t n = e ? (size_t)(e - p) : strlen(p);
        int found = 0;
        for (const char * q = b; q && *q; ) {
            const char * qe = strchr(q, '\n'); size_t qn = qe ? (size_t)(qe - q) : strlen(q);
            if (qn == n && !memcmp(p, q, n)) { found = 1; break; }
            q = qe ? qe + 1 : q + qn;
        }
        if (!found) { fprintf(stderr, "[savetest]   %s: before the restart \"%.*s\"\n", scr, (int)(n > 120 ? 120 : n), p); shown++; }
        p = e ? e + 1 : p + n;
    }
}
/* Bytes k..e differ only behind the end of a string: "wireless" became "off" in memory ("off\0less"), the file
 * has "off" and the reload leaves the defaults' zeros behind it. Nobody reads those bytes. Seen as: the byte before
 * the range is a 0 in both, and both sides are text or 0. An int that changed is not text (1 is 0x01). */
static int sv_string_tail(const unsigned char * a, const unsigned char * b, size_t k, size_t e) {
    if (k == 0 || a[k - 1] != 0 || b[k - 1] != 0) return 0;
    for (size_t j = k; j <= e; j++) {
        if (a[j] && (a[j] < 0x20 || a[j] > 0x7e)) return 0;
        if (b[j] && (b[j] < 0x20 || b[j] > 0x7e)) return 0;
    }
    return 1;
}
/* Fields that come back on purpose as another value with the same meaning, with the reason. The list may only
 * shrink. */
static const struct { size_t off, len; const char * name, * why; } sv_derived[] = {
    { offsetof(settings_t, notify_quiet_on), sizeof settings.notify_quiet_on, "notify_quiet_on",
      "-1 (never chosen) is saved as what it means: on when the two times differ" },
};
static const char * sv_derived_name(size_t k, size_t e) {
    for (size_t i = 0; i < sizeof sv_derived / sizeof sv_derived[0]; i++)
        if (k >= sv_derived[i].off && e < sv_derived[i].off + sv_derived[i].len) return sv_derived[i].name;
    return NULL;
}
static int sv_same(const unsigned char * a, const unsigned char * b, size_t n) {
    for (size_t k = 0; k < n; k++) {
        if (a[k] == b[k]) continue;
        size_t e = k; while (e + 1 < n && a[e + 1] != b[e + 1]) e++;
        if (!sv_string_tail(a, b, k, e) && !sv_derived_name(k, e)) return 0;
        k = e;
    }
    return 1;
}
static int sim_savetest(const char * only) {
    extern int sim_no_restart;
    static unsigned char D[sizeof settings], A[sizeof settings];
    int n = 0, fail = 0, changed = 0;
    sim_no_restart = 1;
    if (!getenv("TOONUI_DATA_DIR")) { fprintf(stderr, "[savetest] needs TOONUI_DATA_DIR (it writes toonui.cfg)\n"); return 1; }
    lg_begin();
    ui_init(); pump(60);
    memcpy(D, &settings, sizeof settings);
    for (int i = 0; i < N_SCREENS; i++) {
        if (!(SCREENS[i].flags & SCR_WINDOW) || (only && strcmp(only, SCREENS[i].name))) continue;
        memcpy(&settings, D, sizeof settings);
        settings_save();
        tt_open(i);
        sv_change_all();
        tt_close_by_x(); pump(20);                      /* modal_close saves */
        /* read back after one more open: a sim window may set a setting while it opens (win_sound_on), and the
         * close saves that too, so this is the state the restart has to bring back */
        tt_open(i); (void)sv_sig(); sv_desc(sv_d1); tt_close_by_x(); pump(20);
        memcpy(A, &settings, sizeof settings);
        char * f1 = sv_read_cfg();
        memcpy(&settings, D, sizeof settings);          /* a restart: the defaults, then the file */
        settings_load();
        int same = sv_same(A, (const unsigned char *)&settings, sizeof settings);
        tt_open(i); (void)sv_sig(); sv_desc(sv_d2); tt_close_by_x(); pump(20);
        /* the same controls with the same values; their order may differ (Afval fills its list as it loads) */
        int shown = sv_desc_lacks(NULL, sv_d1, sv_d2, NULL) == 0 && sv_desc_lacks(NULL, sv_d2, sv_d1, NULL) == 0;
        n++;
        if (memcmp(A, D, sizeof settings)) changed++;
        if (!shown || !same) {
            fail++;
            fprintf(stderr, "[savetest] FAIL %s: %s after a restart\n", SCREENS[i].name,
                    !shown ? "the window shows other values" : "a setting has another value");
            if (!shown) sv_desc_diff(SCREENS[i].name);
            if (!same) {                                /* where, as byte ranges of settings_t, and the cfg lines */
                const unsigned char * b = (const unsigned char *)&settings;
                int r = 0;
                for (size_t k = 0; k < sizeof settings && r < 4; k++) {
                    if (A[k] == b[k]) continue;
                    size_t e = k; while (e + 1 < sizeof settings && A[e + 1] != b[e + 1]) e++;
                    if (sv_string_tail(A, b, k, e) || sv_derived_name(k, e)) { k = e; continue; }
                    fprintf(stderr, "[savetest]   %s: settings_t bytes %zu..%zu differ\n", SCREENS[i].name, k, e);
                    k = e; r++;
                }
                char * f2 = NULL;
                settings_save(); f2 = sv_read_cfg();
                if (f1 && f2) sv_report_cfg_diff(SCREENS[i].name, f1, f2);
                free(f2);
            }
        } else if (getenv("SIM_TEST_VERBOSE"))
            fprintf(stderr, "[savetest] ok   %s%s\n", SCREENS[i].name, memcmp(A, D, sizeof settings) ? "" : " (changed nothing)");
        free(f1);
        lg_check(SCREENS[i].name);
    }
    memcpy(&settings, D, sizeof settings);
    int bad = lg_end();
    fprintf(stderr, "[savetest] %d windows, %d changed a setting, %d failed, %d warnings in the log\n", n, changed, fail, bad);
    if (!changed) { fprintf(stderr, "[savetest] FAIL no window changed a setting: the test looks at nothing\n"); return 1; }
    return fail || bad ? 1 : 0;
}

/* ===== timetest: midnight, summer time, a new year =====
 * `timetest [name]`: run by scripts/time_edges.sh under libfaketime, which starts the clock 10 s before a time edge
 * (midnight, the switch to and from summer time, New Year, a leap day). The home screen runs across the edge; then
 * its clock and date must be the new ones, as must the dim screen's. Then every screen and every Settings window is
 * opened once on the new day. Fails on a wrong clock or date, on an LVGL warning, and (ASan build) on a memory
 * fault. The name only labels the report. */
static int tm_find_text(lv_obj_t * o, const char * t) {          /* a shown label with exactly this text */
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return 0;
    if (lv_obj_check_type(o, &lv_label_class) && !strcmp(lv_label_get_text(o), t)) return 1;
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); i++) if (tm_find_text(lv_obj_get_child(o, i), t)) return 1;
    return 0;
}
static int tm_find_part(lv_obj_t * o, const char * t) {          /* a shown label that contains this text */
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return 0;
    if (lv_obj_check_type(o, &lv_label_class) && strstr(lv_label_get_text(o), t)) return 1;
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); i++) if (tm_find_part(lv_obj_get_child(o, i), t)) return 1;
    return 0;
}
/* All shown label texts, "|" between them, but not around a ":" label: the clock tile has the hours, the colon
 * and the minutes in three labels, so "07" ":" "30" reads as "07:30". */
static void tm_join(lv_obj_t * o, char * buf, size_t cap, size_t * len) {
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return;
    if (lv_obj_check_type(o, &lv_label_class)) {
        const char * t = lv_label_get_text(o);
        int colon = !strcmp(t, ":");
        if (colon && *len && buf[*len - 1] == '|') (*len)--;
        size_t n = strlen(t);
        if (*len + n + 2 < cap) { memcpy(buf + *len, t, n); *len += n; if (!colon) buf[(*len)++] = '|'; buf[*len] = 0; }
    }
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); i++) tm_join(lv_obj_get_child(o, i), buf, cap, len);
}
static int tm_shows(lv_obj_t * scr, const char * t) {
    static char buf[32768];
    size_t len = 1; buf[0] = '|'; buf[1] = 0;
    tm_join(scr, buf, sizeof buf, &len);
    if (tm_find_text(scr, t) || strstr(buf, t)) return 1;
    /* the dim clock draws its ":" as an overlay after both numbers: then the hours and minutes labels and a ":" */
    char hh[3] = { t[0], t[1], 0 }, mm[3] = { t[3], t[4], 0 };
    return strlen(t) == 5 && tm_find_text(scr, hh) && tm_find_text(scr, mm) && tm_find_text(scr, ":");
}
/* Does the screen show the clock and the date of now? The minute may turn while we look: both minutes count. */
static int tm_check_screen(const char * what, const char * edge, int * n, time_t before) {
    int fail = 0;
    char hm[2][16], dt[48], old_dt[48];
    for (int k = 0; k < 2; k++) {
        time_t t = time(NULL) - k * 60; struct tm tm; localtime_r(&t, &tm);
        strftime(hm[k], sizeof hm[k], "%H:%M", &tm);
        if (!k) i18n_date_short(dt, sizeof dt, &tm);
    }
    { struct tm tm; localtime_r(&before, &tm); i18n_date_short(old_dt, sizeof old_dt, &tm); }
    lv_obj_t * scr = lv_scr_act();
    (*n)++;
    if (!tm_shows(scr, hm[0]) && !tm_shows(scr, hm[1])) {
        fail++;
        fprintf(stderr, "[timetest] FAIL %s %s: the clock does not show %s\n", edge, what, hm[0]);
    }
    if (strcmp(dt, old_dt)) {                          /* a new day: the old date may not be left on the screen */
        (*n)++;
        if (tm_find_part(scr, old_dt) && !tm_find_part(scr, dt)) {
            fail++;
            fprintf(stderr, "[timetest] FAIL %s %s: still the date of before (\"%s\", now \"%s\")\n", edge, what, old_dt, dt);
        }
    }
    if (!fail && getenv("SIM_TEST_VERBOSE")) fprintf(stderr, "[timetest] ok   %s %s: %s, %s\n", edge, what, hm[0], dt);
    return fail;
}
static int sim_timetest(const char * edge) {
    extern int sim_no_restart;
    int n = 0, fail = 0, opened = 0;
    if (!edge) edge = "now";
    sim_no_restart = 1;
    lg_begin();
    time_t t0 = time(NULL);
    ui_init(); pump(60);
    /* the home screen across the edge: libfaketime starts 10 s before it; 15 s of time pass here */
    for (int k = 0; k < 200000 && time(NULL) < t0 + 15; k++) pump(1);
    pump(80);                                           /* a 1 s timer is sure to have run on the new time */
    fail += tm_check_screen("home", edge, &n, t0);
    lg_check("home");
    for (int i = 0; i < N_SCREENS; i++) {
        if (!strcmp(SCREENS[i].name, "dim")) {
            ui_go_home(); pump(10);
            lv_obj_t * s = SCREENS[i].fn();
            if (s && s != lv_scr_act()) lv_scr_load(s);
            pump(80);
            fail += tm_check_screen("dim", edge, &n, t0);
            lg_check("dim");
        }
    }
    /* every screen and window once, on the new time (a day list, a "today" that moved, a week that turned) */
    for (int i = 0; i < N_SCREENS; i++) {
        if (SCREENS[i].flags & SCR_SELF_PUSH) continue;
        if (!strcmp(SCREENS[i].name, "dim_grid")) continue;
        if (SCREENS[i].flags & SCR_WINDOW) tt_open(i);
        else {
            ui_go_home(); pump(10);
            if (SCREENS[i].prep) SCREENS[i].prep();
            lv_obj_t * s = SCREENS[i].fn();
            if (s && s != lv_scr_act()) lv_scr_load(s);
            pump(40);
        }
        opened++;
        lg_check(SCREENS[i].name);
        tt_close_by_x();
        screen_settings_close_modals(); screen_waste_close(); screen_calendar_close();
        pump(10);
    }
    int bad = lg_end();
    char now[40]; { time_t t = time(NULL); struct tm tm; localtime_r(&t, &tm); strftime(now, sizeof now, "%Y-%m-%d %H:%M:%S %Z", &tm); }
    fprintf(stderr, "[timetest] %s (now %s): %d checks, %d failed, %d screens opened, %d warnings in the log\n",
            edge, now, n, fail, opened, bad);
    return fail || bad ? 1 : 0;
}

/* ===== nettest: broken answers from the network =====
 * `nettest [mode]`: run by scripts/net_broken.sh, with a fake /usr/bin/curl and a local server (127.0.0.1:NET_PORT)
 * that both give one kind of broken answer (scripts/net_broken.py: empty, garbage, HTML, cut-off JSON, wrong types,
 * long texts, NUL bytes, deep nesting, 3 MB, HTTP 500, no answer in time). Every integration is switched on and
 * pointed at it, its poller is started as main.c does, and the home and dim screens and every Settings window are
 * shown for about 20 s. Fails when the screen stops for more than 1.5 s (a fetch on the UI thread), on an LVGL
 * warning, and (ASan build) on a memory fault. The mode only labels the report. */
static double nt_now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static double nt_worst;
static char nt_worst_where[64];
static void nt_pump(int frames, const char * where) {   /* pump, and remember the longest frame */
    for (int i = 0; i < frames; i++) {
        double t = nt_now_ms();
        pump(1);
        double d = nt_now_ms() - t;
        if (d > nt_worst) { nt_worst = d; snprintf(nt_worst_where, sizeof nt_worst_where, "%s", where); }
    }
}
static void nt_point_at(const char * hp) {             /* every integration on, at the broken server */
    char url[96];
    settings.enable_ha = 1;        snprintf(settings.ha_host, sizeof settings.ha_host, "%s", hp);
    settings.enable_homey = 1;     snprintf(settings.homey_host, sizeof settings.homey_host, "%s", hp);
    settings.enable_domoticz = 1;  snprintf(settings.domoticz_host, sizeof settings.domoticz_host, "%s", hp);
    settings.hue_enabled = 1;      snprintf(settings.hue_host, sizeof settings.hue_host, "%s", hp);
    snprintf(settings.hue_user, sizeof settings.hue_user, "nettestuser");
    settings.enable_p1_elec = 1;   snprintf(settings.p1_elec_host, sizeof settings.p1_elec_host, "%s", hp);
    settings.enable_p1_water = 1;  snprintf(settings.p1_water_host, sizeof settings.p1_water_host, "%s", hp);
    snprintf(settings.toonwater_host, sizeof settings.toonwater_host, "%s", hp);
    snprintf(url, sizeof url, "http://%s/feed.ics", hp);
    settings.calendar_enabled = 1; snprintf(settings.calendar_ics_url, sizeof settings.calendar_ics_url, "%s", url);
    settings.show_dim_waste = 1;   snprintf(settings.waste_ics_url, sizeof settings.waste_ics_url, "%s", url);
    snprintf(url, sizeof url, "http://%s/news.rss", hp);
    settings.news_enabled = 1;     snprintf(settings.news_rss_url, sizeof settings.news_rss_url, "%s", url);
    settings.telegram_enabled = 1; snprintf(settings.telegram_token, sizeof settings.telegram_token, "123456:nettest");
    static char dt[96];                              /* the daily temperatures (daytemp.c); no screen asks for them yet */
    snprintf(dt, sizeof dt, "http://%s/daytemp/", hp);
    daytemp_sim(dt, 52.10, 5.18);
}
static int sim_nettest(const char * mode) {
    extern int sim_no_restart;
    extern int ha_start(void), domoticz_start(void), homey_start(void), hue_start(void), news_start(void),
               buienradar_rain_start(void), calendar_start(void);
    const char * port = getenv("NET_PORT");
    if (!mode) mode = getenv("NET_BAD_MODE") ? getenv("NET_BAD_MODE") : "?";
    if (!port) { fprintf(stderr, "[nettest] needs NET_PORT (run scripts/net_broken.sh)\n"); return 1; }
    char hp[32]; snprintf(hp, sizeof hp, "127.0.0.1:%s", port);
    sim_no_restart = 1;
    lg_begin();
    nt_point_at(hp);
    ui_init(); nt_pump(60, "start");
    /* the pollers, as main.c starts them */
    homewizard_start(); ha_start(); domoticz_start(); homey_start(); hue_start();
    weather_start(); buienradar_rain_start(); waste_ensure_started(); news_start(); calendar_start(); telegram_start();
    lg_check("start");
    int opened = 0, slow_open = 0;
    double t_end = nt_now_ms() + 20000;
    for (int round = 0; nt_now_ms() < t_end || round == 0; round++) {
        daytemp_want();
        ui_go_home(); nt_pump(150, "home");
        for (int i = 0; i < N_SCREENS; i++) {
            if (!strcmp(SCREENS[i].name, "dim") && round == 0) {
                lv_obj_t * s = SCREENS[i].fn();
                if (s && s != lv_scr_act()) lv_scr_load(s);
                nt_pump(150, "dim");
                ui_go_home(); nt_pump(10, "home");
            }
            if (!(SCREENS[i].flags & SCR_WINDOW) || round > 0) continue;
            double t = nt_now_ms();
            screen_settings_close_modals(); ui_go_home(); pump(5);
            if (SCREENS[i].prep) SCREENS[i].prep();
            lv_obj_t * s = SCREENS[i].fn();             /* building the window: a fetch in here stops the screen */
            if (s && s != lv_scr_act()) ui_push(s);
            double built = nt_now_ms() - t;
            if (built > 1500) {
                slow_open++;
                fprintf(stderr, "[nettest] FAIL %s: opening %s took %.1f s (the screen stood still)\n", mode, SCREENS[i].name, built / 1000);
            }
            nt_pump(40, SCREENS[i].name);
            opened++;
            lg_check(SCREENS[i].name);
            tt_close_by_x(); nt_pump(5, SCREENS[i].name);
        }
        lg_check("home");
    }
    int bad = lg_end();
    int hung = nt_worst > 1500;
    if (hung) fprintf(stderr, "[nettest] FAIL %s: the screen stood still for %.1f s (in %s)\n", mode, nt_worst / 1000, nt_worst_where);
    fprintf(stderr, "[nettest] %s: %d windows opened, longest frame %.0f ms (%s), %d slow opens, %d warnings in the log\n",
            mode, opened, nt_worst, nt_worst_where, slow_open, bad);
    return hung || slow_open || bad ? 1 : 0;
}

int main(int argc, char ** argv) {
    signal(SIGINT, sim_signal_handler);
    signal(SIGTERM, sim_signal_handler);
    signal(SIGHUP, sim_signal_handler);

    lv_init();
    static lv_disp_draw_buf_t db;
    static lv_color_t line_buf[DISP_HOR * 60];
    lv_disp_draw_buf_init(&db, line_buf, NULL, DISP_HOR * 60);
    static lv_disp_drv_t dd;
    lv_disp_drv_init(&dd);
    dd.draw_buf = &db;
    dd.flush_cb = sim_flush;
    dd.hor_res  = DISP_HOR;
    dd.ver_res  = DISP_VER;
    lv_disp_drv_register(&dd);
    ui_theme_install();

    static lv_indev_drv_t id;
    lv_indev_drv_init(&id);
    id.type = LV_INDEV_TYPE_POINTER;
    id.read_cb = sim_indev_read;
    lv_indev_drv_register(&id);

    settings_load();   /* defaults when /mnt/data/toonui.cfg is absent */
    /* checker matrix: SIM_LANG=en|nl, SIM_LIGHT=0|1 */
    if (getenv("SIM_LANG"))  settings.language = !strcmp(getenv("SIM_LANG"), "en") ? 1 : 0;
    if (getenv("SIM_LIGHT")) settings.home_light_mode = atoi(getenv("SIM_LIGHT")) ? 1 : 0;
    if (getenv("SIM_BARS_VERT")) settings.dim_bars_vertical = atoi(getenv("SIM_BARS_VERT")) ? 1 : 0;
    if (getenv("SIM_ELEC_MAX")) settings.elec_max_w = atoi(getenv("SIM_ELEC_MAX"));   /* the electricity connection in W */
    /* SIM_HOURBARS=1: a made-up day on the Energy / Water tiles' hour bars (hourbars.c), up to now */
    if (getenv("SIM_HOURBARS")) {
        time_t nt = time(NULL); struct tm ntm; localtime_r(&nt, &ntm);
        float u[24], p[24], w[24];
        for (int h = 0; h < 24; h++) {
            int on = h <= ntm.tm_hour;
            u[h] = on ? (h < 6 ? 0.2f : h < 9 ? 0.7f : h < 17 ? 0.35f : h < 22 ? 1.1f : 0.4f) + (h % 3) * 0.05f : NAN;
            p[h] = on ? (h >= 9 && h <= 16 ? 1.8f * (1.0f - (h - 12.5f) * (h - 12.5f) / 16.0f) : 0.0f) : NAN;
            w[h] = on ? (h == 7 ? 65.0f : h == 8 ? 20.0f : h == 12 ? 8.0f : h == 18 ? 35.0f : h == 21 ? 12.0f : h < 6 ? 0.0f : 2.0f) : NAN;
        }
        hb_sim_set(HB_V_USE, u); hb_sim_set(HB_V_PROD, p); hb_sim_set(HB_V_WATER, w);
    }
    /* SIM_THEME=0..3: the colour theme (theme.h: blauw, licht, donker, kleurrijk) */
    if (getenv("SIM_THEME")) {
        settings.ui_theme = atoi(getenv("SIM_THEME"));
        settings.home_light_mode = (settings.ui_theme == 1);
    }
    if (getenv("SIM_DIM_THEME")) settings.dim_theme = atoi(getenv("SIM_DIM_THEME")) ? 1 : 0;   /* "Thema ook op dimscherm" */
    /* SIM_EXT_COLOR=0|1: two fake Homey devices for the Integratie tiles' colour by state: "gd"
     * Garagedeur (a contact sensor, open when 1) and "lamp" Lamp keuken (on). Bind them in the
     * cfg (tile_slot_ext_N=hy:gd, tile_ext_color=...); Homey is not polled (no homey_host). */
    if (getenv("SIM_EXT_COLOR")) sim_ext_color_devices(atoi(getenv("SIM_EXT_COLOR")) ? 1 : 0);
    mock_state();
    /* ReToon's thermostat (SIM_RETOON=1): SIM_RT_BOILER / SIM_RT_CLIMATE = a
     * retained retoon/boiler / retoon/climate JSON, fed through the bridge's
     * own parser, e.g. SIM_RT_BOILER='{"hvac":"off","season":"heat",...}';
     * or RETOON_MQTT=host:port: the real bridge against that broker. */
    if (platform_is_retoon() && !settings.client_mode) {
        if (getenv("SIM_RT_BOILER"))  retoon_bridge_feed("retoon/boiler",  getenv("SIM_RT_BOILER"));
        if (getenv("SIM_RT_CLIMATE")) retoon_bridge_feed("retoon/climate", getenv("SIM_RT_CLIMATE"));
        if (getenv("RETOON_MQTT")) retoon_bridge_start();
    }
    msgstore_start();   /* SIM_RETOON=1: the Inbox from $TOONUI_DATA_DIR/freetoon_msgs.json */
    { extern void energy_check_start(void); energy_check_start(); }
    { extern void snight_start(void); snight_start(); }
    { extern void month_note_start(void); month_note_start(); }
    if (getenv("SIM_EC_FOUND")) { extern void energy_check_sim_found(int on); energy_check_sim_found(1); }
    if (getenv("SIM_SG_ADAPTER")) { extern void settings_meters_sim_adapter(void); settings_meters_sim_adapter(); }
    /* Bluetooth sensors (SIM_RETOON=1, sim only, not sim1): SIM_BLE=<hcidump
     * --raw capture> and/or SIM_BLE_SYNTH=1 feed advertisements (blesens.c) */
    { extern void blesens_start(void); blesens_start(); }
    { extern void sched_init(void); sched_init(); }
    if (getenv("SIM_BOILER_REMOTE") && strcmp(argc > 1 ? argv[1] : "", "webserve")) {
        extern int boiler_remote_start(void); boiler_remote_start();
    }
    /* SIM_CLIENT_LINK=1 with client_mode=1 + master_host in toonui.cfg: the
     * screen modes run as a client of that master (state mirrored, writes
     * sent to it), e.g. against a `webserve` sim. */
    if (getenv("SIM_CLIENT_LINK") && settings.client_mode) {
        extern int client_link_start(void); client_link_start();
    }
    layout_load_named(settings.active_layout);  /* home-tile layout: active preset */
    dim_layout_load();  /* dim block layout (seeds defaults if no file) */
    /* Sim-only: exercise a custom layout. $TOONUI_SIM_CUSTOM_LAYOUT turns it on
     * and loads $TOONUI_DATA_DIR/toonui_layout.cfg so screens render from it. */
    if (getenv("TOONUI_SIM_CUSTOM_LAYOUT")) {
        layout_load_named("");
    }
    /* Sim-only: $TOONUI_SIM_NEWS seeds two mock headlines (and switches news
     * on) so the ticker / news tiles render without a feed fetch. */
    if (getenv("TOONUI_SIM_NEWS")) {
        extern void news_set_count(int n);
        extern void news_set_item_data(int i, const char * title, const char * link,
                                       const char * body, int feed);
        settings.news_enabled = 1;
        news_set_item_data(0, "Testkop een - de ticker staat hier", "https://example.org/1", "", 0);
        news_set_item_data(1, "Testkop twee", "https://example.org/2", "", 0);
        news_set_count(2);
        /* TOONUI_SIM_NEWS=full: 12 headlines of a real feed's length, so the
         * ticker label is as long as on a Toon (~1000 characters) */
        if (!strcmp(getenv("TOONUI_SIM_NEWS"), "full")) {
            for (int i = 0; i < 12; i++) {
                char t[120];
                snprintf(t, sizeof t, "Kop %d: kabinet wil meer woningen bouwen, maar gemeenten zien weinig ruimte in de regio", i + 1);
                news_set_item_data(i, t, "https://example.org/n", "", 0);
            }
            news_set_count(12);
        }
        /* TOONUI_SIM_NEWS=feeds: 3 feeds with 3 articles each, with a text and a link, for the news screen */
        if (!strcmp(getenv("TOONUI_SIM_NEWS"), "feeds")) {
            extern void news_set_feed_name(int f, const char * name);
            static const char * const fn[3] = { "NOS Nieuws", "NU.nl", "Tweakers" };
            static const char * const tt[9] = {
                "Kabinet bereikt akkoord over nieuwe woningbouwplannen", "Storm trekt over het noorden, code geel voor Friesland",
                "Nederlandse schaatsers pakken goud op de teamsprint", "Winkels verwachten drukke eerste week van de uitverkoop",
                "Spoorwegen testen nieuwe reisplanner in de app", "Steeds meer mensen kopen een elektrische fiets",
                "Nieuwe firmware voor populaire slimme thermostaten", "Review: zes zuinige mini-pcs met elkaar vergeleken",
                "Home Assistant brengt nieuwe release uit" };
            static const char * const body =
                "De coalitiepartijen hebben vanochtend een akkoord gesloten over de bouw van extra woningen. Volgens betrokkenen gaat het om een pakket van maatregelen voor sneller vergunningen verlenen en meer geld voor gemeentes.\n\n"
                "Het kabinet wil de komende jaren duizenden woningen laten bouwen, vooral in en rond de grote steden. De Tweede Kamer bespreekt de plannen volgende week.\n\n"
                "Bouwers en gemeentes reageren voorzichtig positief, maar vragen om duidelijke afspraken over stikstof en netaansluitingen.";
            extern void news_set_feed_url(int f, const char * url);
            static const char * const fu[3] = { "https://feeds.nos.nl/nosnieuwsalgemeen", "https://www.nu.nl/rss/Algemeen", "https://tweakers.net/feeds/mixed.xml" };
            for (int f = 0; f < 3; f++) { news_set_feed_name(f, fn[f]); news_set_feed_url(f, fu[f]); }
            for (int i = 0; i < 9; i++) news_set_item_data(i, tt[i], "https://www.nos.nl/artikel/2540123-kabinet-bereikt-akkoord", body, i / 3);
            news_set_count(9);
        }
    }
    /* Sim-only: $TOONUI_SIM_STOCK_TILES sets the stock-theme tile layout so the
     * stock home and its dim screen can be rendered for an arbitrary layout
     * without a /mnt/data/toonui.cfg. */
    { const char * st = getenv("TOONUI_SIM_STOCK_TILES");
      if (st) snprintf(settings.stock_tiles, sizeof settings.stock_tiles, "%s", st); }

    const char * mode = (argc > 1) ? argv[1] : "home";

    if (!strcmp(mode, "--help") || !strcmp(mode, "-h")) {
        printf("Usage: toonui-sim [OPTIONS] [COMMAND]\n\n"
               "Options:\n"
               "  --gui, --interactive, (no args)  Run interactive graphical simulator (X11/WSLg)\n"
               "  all [dir]                        Dump all screens as PPM images to dir (default /tmp)\n"
               "  nav [file] [x,y ...]             Interactive navigation replay with taps\n"
               "  <screen> [file] [x,y ...]        Render named screen (e.g. home, settings, etc.)\n");
        return 0;
    }

    if (!strcmp(mode, "gui") || !strcmp(mode, "--gui") || !strcmp(mode, "--interactive") ||
        !strcmp(mode, "--freetoon") || (!strcmp(mode, "home") && argc <= 1 && getenv("DISPLAY"))) {
        char title[128];
#ifdef TOON1
        snprintf(title, sizeof(title), "FreeToon Simulator - Toon 1 (%dx%d)", DISP_HOR, DISP_VER);
#else
        snprintf(title, sizeof(title), "FreeToon Simulator - Toon 2 (%dx%d)", DISP_HOR, DISP_VER);
#endif
        if (x11_gui_init(DISP_HOR, DISP_VER, title)) {
            dd.flush_cb = x11_flush;
            id.read_cb  = x11_indev_read;
            ui_init();
            anim_overlay_init(); devoverlay_apply();
            if (getenv("SIM_WIFI")) prep_wifi();      /* the WiFi screen and tile with a made-up link and networks */
            {   /* live bot in the GUI sim when a token is configured */
                signal(SIGPIPE, SIG_IGN);
                extern int telegram_start(void);
                telegram_start();
            }
            lv_refr_now(NULL);
            XFlush(g_x_display);
            fprintf(stderr, "[sim] Interactive GUI active in window (%dx%d)... Click with mouse; press ESC or close window to exit.\n", DISP_HOR, DISP_VER);

            struct timespec last_t, now_t;
            clock_gettime(CLOCK_MONOTONIC, &last_t);
            uint32_t last_idle_check = lv_tick_get();
            uint32_t last_boiler_tick = lv_tick_get();
            while (g_x11_running) {
                x11_handle_events();
                lv_timer_handler();
                clock_gettime(CLOCK_MONOTONIC, &now_t);
                uint32_t elapsed_ms = (now_t.tv_sec - last_t.tv_sec) * 1000 +
                                      (now_t.tv_nsec - last_t.tv_nsec) / 1000000;
                if (elapsed_ms > 0) {
                    lv_tick_inc(elapsed_ms);
                    last_t = now_t;
                }
                uint32_t now = lv_tick_get();
                if (now - last_idle_check > 200) {
                    ui_idle_tick();
                    last_idle_check = now;
                }
                if (now - last_boiler_tick >= 1000) {
                    sim_boiler_tick();
                    last_boiler_tick = now;
                }
                usleep(5000);
            }
            x11_gui_close();
            fprintf(stderr, "[sim] GUI closed cleanly.\n");
            exit(0);
        } else {
            fprintf(stderr, "[sim] ERROR: Failed to open graphical window (DISPLAY=%s).\n"
                            "[sim] On Windows, WSLg or an X-server (VcXsrv/Xming) is required for the desktop window.\n",
                            getenv("DISPLAY") ? getenv("DISPLAY") : "<unset>");
            return 1;
        }
    }

    /* Headless Telegram bot run: `toonui-sim telegram [seconds]`. Point
     * $TOONUI_TELEGRAM_API at a fake Bot API (or use a real test token in
     * $TOONUI_DATA_DIR/toonui.cfg) to exercise the full command loop. */
    if (!strcmp(mode, "telegram")) {
        int secs = (argc > 2) ? atoi(argv[2]) : 60;
        signal(SIGPIPE, SIG_IGN);
        extern int telegram_start(void);
        telegram_start();
        for (int i = 0; i < secs * 10; i++) usleep(100000);
        return 0;
    }

    /* Redraw cost of an idle screen: `toonui-sim redrawstat [seconds] [screen]`
     * (screen: home (default), any SCREENS name; "dim" or its old name "dimgrid" = the dim screen).
     * Nothing changes in the mock state, so ideally almost nothing is redrawn.
     * Runs twice: with the refresh timers and with every timer of >= 500 ms
     * paused, to separate refresh callbacks from animations. */
    /* Cost of one scroll frame: `toonui-sim scrollbench [screen] [step_px] [frames]`.
     * Scrolls the screen's biggest scroller step_px per frame (bouncing at the
     * ends) and times each lv_refr_now(). Host ms are far below a Toon 1's
     * (~65x for full-screen work) -- compare variants, not absolutes.
     * SB_NOSHADOW=1 removes all shadows first. */
    /* Weather location lookup against Buienradar: `toonui-sim geocode <name>...`.
     * Full weather fetch + parse: `toonui-sim wxfetch <name> [lat lon] [id]` (id: the stored one, default De Bilt). */
    if (!strcmp(mode, "wxfetch")) {
        extern int weather_fetch_now(void);
        if (argc > 2) snprintf(settings.weather_location, sizeof settings.weather_location, "%s", argv[2]);
        settings.weather_lat[0] = settings.weather_lon[0] = 0;
        if (argc > 4) {
            snprintf(settings.weather_lat, sizeof settings.weather_lat, "%s", argv[3]);
            snprintf(settings.weather_lon, sizeof settings.weather_lon, "%s", argv[4]);
        }
        if (argc > 5) settings.weather_location_id = atoi(argv[5]);
        return weather_fetch_now() == 0 ? 0 : 1;
    }
    /* Remote page + API on :10081 with the mock state: `toonui-sim webserve [seconds]`.
     * Web login follows toonui.cfg in $TOONUI_DATA_DIR (pwa_login_enabled=0 to skip). */
    if (!strcmp(mode, "webserve")) {
        extern int pwa_start(void);
        signal(SIGPIPE, SIG_IGN);
        if (pwa_start() != 0) return 1;
        if (settings.enable_homey && settings.homey_host[0]) homey_start();   /* as main.c */
        if (getenv("SIM_BOILER_REMOTE")) { extern int boiler_remote_start(void); boiler_remote_start(); }
        if (getenv("SIM_INBOX")) {      /* two messages for a client's Inbox (clientlink) */
            extern void boxtalk_sim_feed(const char * xml);
            boxtalk_sim_feed(
                "<action class=\"invoke\" uuid=\"qb-1:happ_usermsg\" destuuid=\"qb-1:toonui\" "
                "serviceid=\"urn:hcb-hae-com:serviceId:specific1\"><u:UpdateDataSet xmlns:u=\"urn:hcb-hae-com:service:specific1:1\">"
                "<notifications>"
                "<notification><uuid>m1</uuid><type>system</type><subType>a</subType><text>Bericht een</text></notification>"
                "<notification><uuid>m2</uuid><type>system</type><subType>b</subType><text>Bericht twee</text></notification>"
                "</notifications></u:UpdateDataSet></action>");
        }
        int secs = (argc > 2) ? atoi(argv[2]) : 600;
        for (int s = 0; s < secs; s++) sleep(1);
        return 0;
    }
    /* Client mode against a running master: `toonui-sim clientlink <master> [seconds]`.
     * Uses master_web_user/pass from toonui.cfg; prints the mirrored state and
     * sends one setpoint after 15 s. With SIM_CLIENT_API=1 it also runs the
     * calls that need no Eneco software on the master (#121 step 9): the
     * thermostat through thermostat.h, the preset temperatures, the weekly
     * program and deleting a message; with SIM_RETOON=1 as a ReToon client. */
    if (!strcmp(mode, "clientlink")) {
        signal(SIGPIPE, SIG_IGN);
        settings.client_mode = 1;
        if (argc > 2) snprintf(settings.master_host, sizeof settings.master_host, "%s", argv[2]);
        toon_state.connected = 0; toon_state.setpoint = 0;
        client_link_start();
        int secs = (argc > 3) ? atoi(argv[3]) : 30;
        int api = getenv("SIM_CLIENT_API") != NULL;
        for (int s = 1; s <= secs; s++) {
            sleep(1);
            if (api) sim_client_api_step(s);
            if (s % 5 == 0)
                printf("t=%2ds connected=%d setpoint=%.2f indoor=%.2f\n", s,
                       toon_state.connected, toon_state.setpoint, toon_state.indoor_temp);
            if (s % 5 == 0 && water_available())          /* the master's water (energy.h) */
                printf("  water %s: %.1f L/min, meter %.3f m3, today %.0f L\n", water_source_name(),
                       (double)water_now_lpm(), water_meter_m3(), (double)energy_water_today_m3() * 1000.0);
            if (s == 15) printf("setpoint 22.5 -> %s\n", client_link_setpoint(22.5f) == 0 ? "ok" : "FAILED");
            if (s % 5 == 0)
                for (int i = 0; i < HW_SOCKET_MAX; i++)
                    if (homewizard_socket_present(i))
                        printf("  socket %d '%s' conn=%d on=%d %.0f W\n", i, homewizard_socket_name(i),
                               hw_sockets[i].connected, hw_sockets[i].on, (double)hw_sockets[i].power_w);
            if (s == 12 && homewizard_socket_present(0)) {   /* switch via the master (#37) */
                printf("switching socket 0 on via master\n");
                homewizard_socket_set_async(0, 1);
            }
            fflush(stdout);
        }
        return 0;
    }
    /* BoxTalk datasets through the real dispatcher (`toonui-sim bxtfeed`):
     * happ_pwrusage powerUsage/gasUsage (meter readings, #38) and a
     * happ_usermsg notifications set (#40). */
    /* HA entity picker lookup: `toonui-sim hadiscover <host:port> <domains>`
     * (HA_SIM_TOKEN=<token>); domains comma-separated, as the picker passes. */
    if (!strcmp(mode, "schedrefresh"))         /* #125, see sim_schedrefresh */
        return sim_schedrefresh(argc > 2 ? argv[2] : "master", argc > 3 ? argv[3] : ".");
    if (!strcmp(mode, "rrddaily") && argc > 3) {
        extern int stats_sim_daily_check(const char * logger, const char * hourly_rra);
        return stats_sim_daily_check(argv[2], argv[3]);
    }
    if (!strcmp(mode, "hadiscover") && argc > 3) {
        static ha_discovered_t ents[HA_DISCOVERED_MAX];
        int n = 0;
        snprintf(settings.ha_host, sizeof settings.ha_host, "%s", argv[2]);
        int rc = ha_discover_entities(argv[3], ents, &n, HA_DISCOVERED_MAX);
        printf("rc=%d count=%d\n", rc, n);
        for (int i = 0; i < n; i++) printf("  %s (%s)\n", ents[i].entity_id, ents[i].friendly_name);
        return 0;
    }
    if (!strcmp(mode, "bxtfeed")) {
        extern void boxtalk_sim_feed(const char * xml);
        /* ssdp:alive: happ_pwrusage itself -> subscribe (stderr log line);
         * another device mentioning it in the body -> nothing. */
        fprintf(stderr, "-- alive happ_pwrusage (expect a subscribe line):\n");
        boxtalk_sim_feed(
            "<discovery nts=\"ssdp:alive\" uuid=\"qb-000000000000-0000000000:happ_pwrusage\" "
            "type=\"urn:schemas-hcb-hae-com:device:happ_pwrusage\" version=\"v\">"
            "<device uuid=\"7a29cf6e\" type=\"urn:schemas-hcb-hae-com:device:elec\" intAddr=\"ElecUsage\" version=\"1\"></device>"
            "</discovery>");
        fprintf(stderr, "-- alive hcb_rrd mentioning happ_pwrusage (expect nothing):\n");
        boxtalk_sim_feed(
            "<discovery nts=\"ssdp:alive\" uuid=\"qb-000000000000-0000000000:hcb_rrd\" "
            "type=\"urn:schemas-hcb-hae-com:device:hcb_rrd\" version=\"v\">"
            "<device uuid=\"x\" intAddr=\"qb-000000000000-0000000000:happ_pwrusage\"></device></discovery>");
        fprintf(stderr, "-- end alive tests\n");

        boxtalk_sim_feed(
            "<action class=\"invoke\" uuid=\"qb-1:happ_pwrusage\" destuuid=\"qb-1:toonui\" "
            "serviceid=\"urn:hcb-hae-com:serviceId:specific1\"><u:UpdateDataSet xmlns:u=\"urn:hcb-hae-com:service:specific1:1\">"
            "<powerUsage><value>412</value><avgValue>380</avgValue><meterReading>1234567</meterReading>"
            "<meterReadingLow>2345678</meterReadingLow><meterReadingProdu>345678</meterReadingProdu>"
            "<meterReadingLowProdu>NaN</meterReadingLowProdu><isSmart>1</isSmart></powerUsage>"
            "</u:UpdateDataSet></action>");
        boxtalk_sim_feed(
            "<action class=\"invoke\" uuid=\"qb-1:happ_pwrusage\" destuuid=\"qb-1:toonui\" "
            "serviceid=\"urn:hcb-hae-com:serviceId:specific1\"><u:UpdateDataSet xmlns:u=\"urn:hcb-hae-com:service:specific1:1\">"
            "<gasUsage><value>0</value><dayUsage>812</dayUsage><meterReading>98765</meterReading><isSmart>1</isSmart></gasUsage>"
            "</u:UpdateDataSet></action>");
        printf("elec normal %.0f Wh, low %.0f Wh, prod normal %.0f, prod low %.0f, gas %.0f L\n",
               meter_state.reading_elec_normal_wh, meter_state.reading_elec_low_wh,
               meter_state.reading_prod_normal_wh, meter_state.reading_prod_low_wh, meter_state.reading_gas_l);
        boxtalk_sim_feed(
            "<action class=\"invoke\" uuid=\"qb-1:happ_usermsg\" destuuid=\"qb-1:toonui\" "
            "serviceid=\"urn:hcb-hae-com:serviceId:specific1\"><u:UpdateDataSet xmlns:u=\"urn:hcb-hae-com:service:specific1:1\">"
            "<notifications>"
            "<notification><uuid>a</uuid><type>telegram</type><subType>imported</subType><text></text></notification>"
            "<notification><uuid>b</uuid><type>telegram</type><subType>pending</subType><text>Nieuwe chat wacht</text></notification>"
            "<notification><uuid>c</uuid><type>error</type><subType>boiler</subType></notification>"
            "<notification><uuid>d</uuid><type>system</type><subType>x</subType><plainText>Oude tekst</plainText></notification>"
            "<notification><uuid>e</uuid><type>tsc</type><subType>update</subType><text>Er is een TSC resource file update beschikbaar. Update via TSC menu aub</text></notification>"
            "</notifications></u:UpdateDataSet></action>");
        printf("inbox_count=%d\n", inbox_count);
        for (int i = 0; i < inbox_count; i++)
            printf("  %s/%s: '%s'\n", inbox_msgs[i].type, inbox_msgs[i].sub_type, inbox_msgs[i].text);
        return 0;
    }
    /* HomeWizard kWh meter + Energy Sockets against (fake) devices from
     * toonui.cfg: `toonui-sim hwtest [seconds]`. Switches socket 0 at t=8 s. */
    if (!strcmp(mode, "hwtest")) {
        extern int homewizard_start(void);
        memset((void *)&hw_state, 0, sizeof hw_state);
        homewizard_start();
        int secs = (argc > 2) ? atoi(argv[2]) : 24;
        for (int s = 1; s <= secs; s++) {
            sleep(1);
            if (s == 8) {
                printf("t=%2ds switching socket 0 %s\n", s, hw_sockets[0].on ? "off" : "on");
                homewizard_socket_set_async(0, !hw_sockets[0].on);
            }
            if (s % 4 == 0) {
                printf("t=%2ds p1 conn=%d %.0f W gas=%.3f m3 | solar have=%d %.0f W |", s, hw_state.connected_p1,
                       (double)hw_state.power_w, (double)hw_state.gas_m3, energy_have_solar(), energy_solar_w());
                for (int i = 0; i < HW_SOCKET_MAX; i++)
                    if (settings.hw_socket_host[i][0])
                        printf(" sock%d conn=%d on=%d %.0f W", i, hw_sockets[i].connected,
                               hw_sockets[i].on, hw_sockets[i].power_w);
                printf("\n");
            }
            fflush(stdout);
        }
        return 0;
    }
    /* Water meter poller against a (fake) sensor: `toonui-sim watertest [toonwater-host] [seconds]`.
     * Without a host it relies on toonui.cfg / the ToonWater app's settings file. */
    if (!strcmp(mode, "watertest")) {
        extern int homewizard_start(void);
        if (argc > 2 && argv[2][0]) {
            snprintf(settings.toonwater_host, sizeof settings.toonwater_host, "%s", argv[2]);
            /* no enable_p1_water: a ToonWater address alone switches the meter on */
        }
        memset((void *)&hw_state, 0, sizeof hw_state);
        homewizard_start();
        printf("toonwater_host=%s enable_p1_water=%d\n", settings.toonwater_host, settings.enable_p1_water);
        int secs = (argc > 3) ? atoi(argv[3]) : 40;
        for (int s = 1; s <= secs; s++) {
            sleep(1);
            if (s % 3 == 0)
                printf("t=%2ds connected=%d total=%.3f m3 flow=%.1f L/min session=%.1f L active=%d\n", s,
                       hw_state.connected_water, hw_state.water_total_m3, hw_state.water_lpm,
                       hw_state.water_session_l, hw_state.water_session_active);
            fflush(stdout);
        }
        return 0;
    }
    if (!strcmp(mode, "geocode")) {
        extern int weather_geocode(const char * city);
        for (int a = 2; a < argc; a++) weather_geocode(argv[a]);
        return 0;
    }

    if (!strcmp(mode, "scrollbench")) {
        const char * which = (argc > 2) ? argv[2] : "settings";
        int step   = (argc > 3) ? atoi(argv[3]) : 8;
        int frames = (argc > 4) ? atoi(argv[4]) : 300;
        ui_init();
        create_fn sfn = NULL;
        for (int i = 0; i < N_SCREENS; i++)
            if (!strcmp(which, SCREENS[i].name)) sfn = SCREENS[i].fn;
        if (!sfn) { fprintf(stderr, "[scrollbench] unknown screen '%s'\n", which); return 1; }
        ui_push(sfn());
        pump(100);
        for (lv_timer_t * t = lv_timer_get_next(NULL); t; t = lv_timer_get_next(t))
            if (t->period >= 500) lv_timer_pause(t);
        if (getenv("SB_NOSHADOW") || getenv("SB_NORADIUS")) sb_strip_shadow(lv_scr_act());
        lv_coord_t range = 0;
        lv_obj_t * sc = sb_find_scroller(lv_scr_act(), &range);
        if (!sc) { fprintf(stderr, "[scrollbench] nothing scrollable\n"); return 1; }
        static uint64_t px_sum; static uint32_t refr_n, refr_ms;
        dd.monitor_cb = redrawstat_monitor;
        redrawstat_ptr(&px_sum, &refr_n, &refr_ms);
        lv_refr_now(NULL);
        px_sum = 0; refr_n = 0;
        double total = 0, worst = 0;
        int dir = 1;
        for (int i = 0; i < frames; i++) {
            if (dir > 0 && lv_obj_get_scroll_bottom(sc) < step) dir = -1;
            if (dir < 0 && lv_obj_get_scroll_top(sc) < step) dir = 1;
            lv_obj_scroll_by(sc, 0, -dir * step, LV_ANIM_OFF);
            struct timespec a, b;
            clock_gettime(CLOCK_MONOTONIC, &a);
            lv_refr_now(NULL);
            clock_gettime(CLOCK_MONOTONIC, &b);
            double ms = (b.tv_sec - a.tv_sec) * 1000.0 + (b.tv_nsec - a.tv_nsec) / 1e6;
            total += ms; if (ms > worst) worst = ms;
        }
        fprintf(stderr, "[scrollbench] %s step %d px%s: %.3f ms/frame avg, %.3f worst, %.0f px/frame, scroll range %d px\n",
                which, step, getenv("SB_NOSHADOW") ? " (no shadows)" : "",
                total / frames, worst, refr_n ? (double)px_sum / refr_n : 0.0, (int)range);
        return 0;
    }

    /* Inbox on a client: the master's list together with the client's own FreeToon messages
     * (a notification sent to the client itself used to vanish at the next sync).
     * `toonui-sim inbox-client-test`: 0 = pass. */
    if (!strcmp(mode, "inbox-client-test")) {
        int fail = 0;
#define ICT(c, m) do { int ok_ = (c); printf("[inbox-client] %s %s\n", ok_ ? "ok  " : "FAIL", m); if (!ok_) fail++; } while (0)
        static inbox_msg_t ma[2], own[3];
        memset(ma, 0, sizeof ma); memset(own, 0, sizeof own);
        snprintf(ma[0].uuid, sizeof ma[0].uuid, "m-1-%d", (int)getpid()); snprintf(ma[0].type, sizeof ma[0].type, "update");
        snprintf(ma[0].sub_type, sizeof ma[0].sub_type, "freetoon"); snprintf(ma[0].text, sizeof ma[0].text, "FreeToon 9.9 is er");
        ma[0].creation_date = 1000; ma[0].read = 0;
        snprintf(ma[1].uuid, sizeof ma[1].uuid, "m-2-%d", (int)getpid()); snprintf(ma[1].type, sizeof ma[1].type, "extern");
        snprintf(ma[1].text, sizeof ma[1].text, "Oud bericht"); ma[1].creation_date = 500; ma[1].read = 1;
        snprintf(own[0].uuid, sizeof own[0].uuid, "c-1-%d", (int)getpid());   /* unique: the read list may be on disk */ snprintf(own[0].type, sizeof own[0].type, "extern");
        snprintf(own[0].sub_type, sizeof own[0].sub_type, "deur"); snprintf(own[0].text, sizeof own[0].text, "Bel op de client");
        own[0].creation_date = 2000;
        snprintf(own[1].uuid, sizeof own[1].uuid, "c-2-%d", (int)getpid()); snprintf(own[1].type, sizeof own[1].type, "boiler");
        snprintf(own[1].text, sizeof own[1].text, "Geen ketel gevonden"); own[1].creation_date = 1500;   /* stock notice */
        snprintf(own[2].uuid, sizeof own[2].uuid, "c-3-%d", (int)getpid()); snprintf(own[2].type, sizeof own[2].type, "update");
        snprintf(own[2].sub_type, sizeof own[2].sub_type, "freetoon"); snprintf(own[2].text, sizeof own[2].text, "FreeToon 9.9 is er");
        own[2].creation_date = 1100;                                          /* the same notice as the master's */

        settings.client_mode = 1;
        inbox_set_all(own, 3);
        inbox_set_master(ma, 2);
        ICT(inbox_count == 3, "client: master's 2 + its own notification (no stock notice, no double update)");
        ICT(inbox_count >= 1 && !strcmp(inbox_msgs[0].uuid, own[0].uuid), "newest first: the client's own notification on top");
        ICT(inbox_unread == 2, "unread over both lists: the master's update and the own notification");
        inbox_set_master(ma, 2);                                               /* the next sync */
        ICT(inbox_count == 3 && inbox_unread == 2, "the next sync keeps the client's own message");
        inbox_mark_read(own[0].uuid);
        inbox_set_master(ma, 2);
        ICT(inbox_unread == 1, "read on the client stays read after a sync");
        inbox_mark_read(ma[0].uuid);
        inbox_set_master(ma, 2);                                               /* the master still says unread */
        ICT(inbox_unread == 0, "a master's message read on the client stays read too");
        inbox_delete(own[0].uuid);
        ICT(inbox_count == 2, "deleting the own message (in the client's store)");
        inbox_set_master(ma, 2);
        ICT(inbox_count == 2, "... and it does not come back with the next sync");

        /* the setpoint on a client (setpoint_hold.h): the master's older frame does not undo our own change */
        client_link_apply_state("{\"setpoint\":20.0}");
        ICT(toon_state.setpoint == 20.0f, "client: the master's setpoint shows");
        setpoint_own(21.0f);
        client_link_apply_state("{\"setpoint\":20.5}");
        ICT(toon_state.setpoint == 21.0f, "client: an older frame of the master does not undo a tap");
        setpoint_follow();
        client_link_apply_state("{\"setpoint\":18.0}");
        ICT(toon_state.setpoint == 18.0f, "client: after a preset the master's setpoint counts again");

        settings.client_mode = 0;
        inbox_set_all(own, 3);
        ICT(inbox_count == 3, "not a client: the own store as before (all 3, also the stock notice)");
#undef ICT
        printf("[inbox-client] %s\n", fail ? "FAILED" : "all ok");
        return fail ? 1 : 0;
    }

    /* The Apparaten tile (LT_LIGHTS, tile_lights.h): Homey flows as Start places, the + in the Apparaten
     * screen puts a device on the tile and takes it off, a flow on the tile shows START.
     * `toonui-sim devices-tile-test [dir]`: 0 = pass; screenshots in dir. */
    if (!strcmp(mode, "devices-tile-test")) {
        const char * dir = (argc > 2) ? argv[2] : NULL;
        int fail = 0;
#define DTT(c, m) do { int ok_ = (c); printf("[devices-tile] %s %s\n", ok_ ? "ok  " : "FAIL", m); if (!ok_) fail++; } while (0)
        {   /* a layout with the thermostat, an Apparaten tile (4 x 4) and the forecast strip */
            const char * dd = getenv("TOONUI_DATA_DIR");
            char p[300];
            snprintf(p, sizeof p, "%s/toonui_layout.cfg", dd && dd[0] ? dd : ".");
            FILE * f = fopen(p, "w");
            if (f) { fprintf(f, "tile=1,0,0,0,4,6,1,-1\ntile=11,0,4,0,4,6,1,-1\ntile=2,0,0,6,12,2,1,-1\n"); fclose(f); }
        }
        layout_load_named("");                         /* the sim loaded the layout at its start */
        ui_init();
        sim_ext_color_devices(1);                       /* Homey: "gd" Garagedeur (contact), "lamp" Lamp keuken (on) */
        homey_lock();
        homey_state.nflow = 1;
        snprintf(homey_state.flow[0].id, sizeof homey_state.flow[0].id, "f1");
        snprintf(homey_state.flow[0].name, sizeof homey_state.flow[0].name, "Screensaver uit");
        homey_unlock();
        for (int k = 0; k < TL_SLOTS; k++) tl_set(k, "");
        pump(60);
        const layout_tile_t * lt = layout_find(LT_LIGHTS);
        DTT(lt && lt->visible, "the layout has an Apparaten tile");
        tl_src_t fs = tl_parse("hf:f1"), ls = tl_parse("hy:lamp");
        char nm[64]; int on = 0;
        DTT(fs.kind == TL_HYF && tl_is_run(&fs) && tl_status(&fs, nm, sizeof nm, &on) && !strcmp(nm, "Screensaver uit"),
            "a Homey flow: a Start place with the flow's name");
        DTT(ls.kind == TL_HY && !tl_is_run(&ls) && tl_status(&ls, nm, sizeof nm, &on) && on, "the Homey lamp: an on / off place, on");
        char r2[80]; tl_ref(&fs, r2, sizeof r2);
        DTT(!strcmp(r2, "hf:f1"), "the flow's reference round-trips");
        /* the Apparaten screen: a + per device, a tap puts it on the tile */
        lv_obj_t * hub = screen_devices_create();
        lv_scr_load(hub); pump(40);
        lv_obj_t * lamp_name = ect_find_label(hub, "Lamp keuken");
        lv_obj_t * row = lamp_name ? lv_obj_get_parent(lamp_name) : NULL;
        lv_obj_t * plus = NULL;
        for (uint32_t k = 0; row && k < lv_obj_get_child_cnt(row); k++) {
            lv_obj_t * c = lv_obj_get_child(row, (int32_t)k);
            if (lv_obj_check_type(c, &lv_btn_class) && lv_obj_get_child_cnt(c) == 1 &&
                !strcmp(lv_label_get_text(lv_obj_get_child(c, 0)), LV_SYMBOL_PLUS)) plus = c;
        }
        DTT(plus != NULL, "Apparaten screen: the lamp's row has a + button");
        if (plus) { lv_event_send(plus, LV_EVENT_CLICKED, NULL); pump(5); }
        DTT(tl_slot_of("hy:lamp") == 0, "a tap on +: the lamp is on the tile's first place");
        DTT(plus && !strcmp(lv_label_get_text(lv_obj_get_child(plus, 0)), "1"), "the button shows its place number (1)");
        if (dir) { char p[300]; snprintf(p, sizeof p, "%s/devices_hub.ppm", dir); dump_ppm(p); }
        if (plus) { lv_event_send(plus, LV_EVENT_CLICKED, NULL); pump(5); }
        DTT(tl_slot_of("hy:lamp") < 0, "a tap on the number: off the tile again");
        /* on the tile: the lamp ON, the flow START */
        tl_set(0, "hy:lamp");
        tl_set(1, "hf:f1");
        lv_scr_load(screen_home_create()); pump(80);
        DTT(ect_find_label(lv_scr_act(), tr("START", "RUN")) != NULL, "the tile: the flow has a START button");
        DTT(ect_find_label(lv_scr_act(), "Screensaver uit") != NULL && ect_find_label(lv_scr_act(), "Lamp keuken") != NULL,
            "the tile shows the lamp and the flow by name");
        if (dir) { char p[300]; snprintf(p, sizeof p, "%s/devices_tile.ppm", dir); dump_ppm(p); }
#undef DTT
        printf("[devices-tile] %s\n", fail ? "FAILED" : "all ok");
        return fail ? 1 : 0;
    }

    /* Philips Hue rooms (#148): the + in the Hue screen puts rooms and zones on the Apparaten tile (several, with
     * their place number), says so when the tile is full or not there; the separate Hue tile's room is chosen in
     * the layout editor (Inhoud), which a long press on that tile opens. `toonui-sim hue-tile-test [dir]`: 0 = pass. */
    if (!strcmp(mode, "stats-sun-test")) return sim_stats_sun_test(argc > 2 ? argv[2] : NULL);
    if (!strcmp(mode, "dim-bars-test")) return sim_dimbars_test(argc > 2 ? argv[2] : NULL);
    if (!strcmp(mode, "dim-price-test")) return sim_dimprice_test(argc > 2 ? argv[2] : NULL);
    if (!strcmp(mode, "day-totals-test")) return sim_daytot_test(argc > 2 ? argv[2] : NULL);
    if (!strcmp(mode, "hue-tile-test")) {
        const char * dir = (argc > 2) ? argv[2] : NULL;
        int fail = 0;
#define HTT(c, m) do { int ok_ = (c); printf("[hue-tile] %s %s\n", ok_ ? "ok  " : "FAIL", m); if (!ok_) fail++; } while (0)
#define HSHOT(n) do { if (dir) { char p_[300]; snprintf(p_, sizeof p_, "%s/hue_%s.ppm", dir, n); dump_ppm(p_); } } while (0)
        {   /* thermostat, an Apparaten tile of 4 x 4, the Energie tile (slot 0, bound to Hue below), the forecast */
            const char * dd = getenv("TOONUI_DATA_DIR");
            char p[300];
            snprintf(p, sizeof p, "%s/toonui_layout.cfg", dd && dd[0] ? dd : ".");
            FILE * f = fopen(p, "w");
            if (f) { fprintf(f, "tile=1,0,0,0,4,6,1,-1\ntile=%d,0,4,0,4,6,1,-1\ntile=%d,0,8,0,4,3,1,-1\ntile=2,0,0,6,12,2,1,-1\n",
                             LT_LIGHTS, LT_ENERGY); fclose(f); }
        }
        layout_load_named("");
        tile_slots_bind(TILE_SLOT_ENERGY, "local:hue");
        snprintf(settings.hue_tile_group, sizeof settings.hue_tile_group, "7");
        for (int k = 0; k < TL_SLOTS; k++) tl_set(k, "");
        ui_init();
        pump(60);
        layout_tile_t * lt = (layout_tile_t *)layout_find(LT_LIGHTS);
        HTT(lt && lt->visible && tl_capacity() >= 2, "the layout has an Apparaten tile with room for two");

        /* ---- the Hue screen ---- */
        ui_push_owned(screen_hue_create()); pump(40);
        lv_obj_t * hs = lv_scr_act();
        lv_obj_t * n1 = ect_find_label(hs, "Woonkamer"), * n7 = ect_find_label(hs, "Woonkamer zonder leeslamp");
        lv_obj_t * b1 = n1 ? nv_find_btn(lv_obj_get_parent(n1), LV_SYMBOL_PLUS) : NULL;
        lv_obj_t * b7 = n7 ? nv_find_btn(lv_obj_get_parent(n7), LV_SYMBOL_PLUS) : NULL;
        HTT(b1 && b7, "the room and the zone have a + button");
        if (!b1 || !b7) return 1;
        HSHOT("screen_plus");
        lv_event_send(b7, LV_EVENT_CLICKED, NULL); lv_event_send(b1, LV_EVENT_CLICKED, NULL); pump(5);
        HTT(tl_slot_of("hg:7") == 0 && tl_slot_of("hg:1") == 1, "a tap on each +: the zone on place 1, the room on place 2");
        HTT(!strcmp(nv_btn_text(b7), "1") && !strcmp(nv_btn_text(b1), "2"), "the buttons show the place numbers");
        HTT(!strcmp(settings.hue_tile_group, "7"), "the separate Hue tile keeps its room");
        HSHOT("screen_on_tile");
        lv_event_send(b7, LV_EVENT_CLICKED, NULL); pump(5);
        HTT(tl_slot_of("hg:7") < 0 && tl_slot_of("hg:1") == 1 && !strcmp(nv_btn_text(b7), LV_SYMBOL_PLUS),
            "a tap on the number: off the tile, the other room stays");

        /* a full tile, and no tile at all: a message, nothing changes */
        for (int k = 0; k < TL_SLOTS; k++) { char r[16]; snprintf(r, sizeof r, "hu:9%d", k); tl_set(k, r); }
        uint32_t nch = lv_obj_get_child_cnt(hs);
        lv_event_send(b7, LV_EVENT_CLICKED, NULL); pump(5);
        const char * full = tr("De tegel Lampen en scenes is vol: haal er eerst iets af, of maak hem groter in de indeling.",
                               "The Lights and scenes tile is full: take something off first, or make it bigger in the layout.");
        HTT(tl_slot_of("hg:7") < 0 && ect_find_label(hs, full), "a full tile: a message, the room is not put on it");
        HSHOT("screen_full");
        for (int k = 0; k < TL_SLOTS; k++) tl_set(k, "");
        lt->visible = 0;
        lv_event_send(b7, LV_EVENT_CLICKED, NULL); lv_event_send(b7, LV_EVENT_CLICKED, NULL); pump(5);
        const char * none = tr("Er staat nog geen tegel Lampen en scenes op het hoofdscherm. Zet hem erop in Instellingen > Tegelindeling, met + Tegel.",
                               "There is no Lights and scenes tile on the home screen yet. Add it in Settings > Tile layout, with + Tile.");
        HTT(tl_slot_of("hg:7") < 0 && ect_find_label(hs, none), "no Apparaten tile: a message where to add it");
        HTT(!ect_find_label(hs, full) && lv_obj_get_child_cnt(hs) == nch + 1, "one message at a time");
        HSHOT("screen_no_tile");
        pump(240);
        HTT(!ect_find_label(hs, none) && lv_obj_get_child_cnt(hs) == nch, "the message goes away by itself");
        lv_event_send(b7, LV_EVENT_CLICKED, NULL); pump(5);
        lt->visible = 1;
        ui_pop(); pump(60);                    /* closed with a message still up */

        /* ---- the rooms on the tile, and the separate Hue tile's room ---- */
        tl_set(0, "hg:7"); tl_set(1, "hg:1");
        pump(80);
        lv_obj_t * home = lv_scr_act();
        HTT(ect_find_label(home, "Woonkamer") != NULL, "the Apparaten tile shows the room by name");
        HSHOT("home");
        lv_area_t ta = { 0, 0, 0, 0 }; int found = 0;
        for (int i = 0; i < g_layout.count; i++)
            if (g_layout.tiles[i].type == LT_ENERGY) {
                const layout_tile_t * t = &g_layout.tiles[i];
                ta.x1 = DISP_HOR * t->col / LAYOUT_COLS; ta.x2 = DISP_HOR * (t->col + t->w) / LAYOUT_COLS;
                ta.y1 = DISP_VER * t->row / LAYOUT_ROWS; ta.y2 = DISP_VER * (t->row + t->h) / LAYOUT_ROWS;
                found = 1;
            }
        HTT(found, "the Hue tile is in the layout");
        tap_x = (ta.x1 + ta.x2) / 2; tap_y = (ta.y1 + ta.y2) / 2; tap_pressed = 1; pump(50); tap_pressed = 0; pump(30);
        lv_obj_t * dd = htt_find_dd(lv_layer_top(), "Hue: ");
        HTT(dd != NULL, "a long press on the Hue tile: the editor, with the room of the tile");
        HTT(lv_scr_act() == home, "... and not also the Hue screen");
        HSHOT("tegelinhoud");
        if (!dd) return 1;
        char sel[64];
        lv_dropdown_get_selected_str(dd, sel, sizeof sel);
        HTT(!strncmp(sel, "Hue: Woonkamer zonder", 21), "it shows the zone chosen before");
        HTT(lv_txt_get_width(sel, (uint32_t)strlen(sel), SF(16), 0, LV_TEXT_FLAG_NONE) + 50 < lv_obj_get_width(dd), "... that fits left of the arrow");
        HTT(lv_dropdown_get_option_cnt(dd) == 3 && !strncmp(lv_dropdown_get_options(dd), tr("Hue: alle lampen\nHue: Woonkamer\n", "Hue: all lights\nHue: Woonkamer\n"),
                                                            strlen(tr("Hue: alle lampen\nHue: Woonkamer\n", "Hue: all lights\nHue: Woonkamer\n"))), "the choices: all lamps, the room, the zone");
        lv_dropdown_set_selected(dd, 1); lv_event_send(dd, LV_EVENT_VALUE_CHANGED, NULL);
        HTT(!strcmp(settings.hue_tile_group, "7") && screen_layout_editor_changed(), "the room picked: kept after Opslaan only");
        lt_tap_obj(screen_layout_editor_sim_obj(3)); pump(20);
        HTT(!strcmp(settings.hue_tile_group, "1") && lv_scr_act() == home && !screen_layout_editor_sim_obj(8), "Opslaan: the room is on the Hue tile, no restart");
        screen_layout_editor_show_slot(TILE_SLOT_ENERGY); pump(20);
        dd = htt_find_dd(lv_layer_top(), "Hue: ");
        if (!dd) return 1;
        lv_dropdown_set_selected(dd, 0); lv_event_send(dd, LV_EVENT_VALUE_CHANGED, NULL);
        screen_layout_editor_commit();
        HTT(!settings.hue_tile_group[0], "all lamps picked");
        lv_dropdown_open(dd); pump(10); HSHOT("tegelinhoud_open");
        lv_area_t la; lv_obj_get_coords(lv_dropdown_get_list(dd), &la);
        HTT(la.x2 < DISP_HOR && la.y2 < DISP_VER, "the open list is on the screen");
        lv_dropdown_close(dd);

        /* a very long name is cut, a zone called like a room says so; a room the bridge does not list (now) stays chosen */
        snprintf(hue_state.groups[0].name, sizeof hue_state.groups[0].name, "%s", "Slaapkamer achter naast de grote badkamer (oost)");
        snprintf(hue_state.groups[1].name, sizeof hue_state.groups[1].name, "%s", hue_state.groups[0].name);
        snprintf(settings.hue_tile_group, sizeof settings.hue_tile_group, "99");
        screen_layout_editor_close(); screen_layout_editor_show_slot(TILE_SLOT_ENERGY); pump(20);
        lv_obj_t * top = screen_layout_editor_sim_obj(-2);
        if (!top) return 1;
        dd = htt_find_dd(top, "Hue: ");
        if (dd) lv_dropdown_get_selected_str(dd, sel, sizeof sel);
        HTT(dd && !strcmp(sel, tr("Hue: (niet gevonden)", "Hue: (not found)")) && !strcmp(settings.hue_tile_group, "99"), "an unknown room is kept, and says so");
        for (int k = 1; dd && k <= 2; k++) {
            lv_dropdown_set_selected(dd, (uint16_t)k); lv_dropdown_get_selected_str(dd, sel, sizeof sel);
            HTT(strstr(sel, "...") && !strstr(sel, " (zone)") == (k == 1) &&
                lv_txt_get_width(sel, (uint32_t)strlen(sel), SF(16), 0, LV_TEXT_FLAG_NONE) + 50 < lv_obj_get_width(dd),
                k == 1 ? "a long name: cut, left of the arrow" : "a zone called like a room: (zone) after the cut name");
        }

        /* Wisselen: the room row in the place of the hint, only with Hue ticked */
        lv_obj_t * wb = nv_find_btn(top, tr("Wisselen", "Rotate"));
        if (wb) { lv_event_send(wb, LV_EVENT_CLICKED, NULL); pump(20); }
        dd = htt_find_dd(top, "Hue: ");
        lv_obj_t * hint = ect_find_label(top, tr("Vink minstens 2 aan om te wisselen.", "Tick at least 2 to rotate."));
        HTT(wb && dd && hint && lv_obj_has_flag(dd, LV_OBJ_FLAG_HIDDEN) && !lv_obj_has_flag(hint, LV_OBJ_FLAG_HIDDEN),
            "Wisselen with one thing: the hint, no room yet");
        lv_obj_t * cb = NULL, * cbh = NULL, * scr = hint ? lv_obj_get_child(lv_obj_get_parent(hint), 0) : NULL;
        for (uint32_t i = 0; hint && i < lv_obj_get_child_cnt(lv_obj_get_parent(hint)); i++) {
            scr = lv_obj_get_child(lv_obj_get_parent(hint), (int32_t)i);
            for (uint32_t k = 0; k < lv_obj_get_child_cnt(scr); k++) {
                lv_obj_t * c = lv_obj_get_child(scr, (int32_t)k);
                if (!lv_obj_check_type(c, &lv_checkbox_class)) continue;
                if (!strcmp(lv_checkbox_get_text(c), "Philips Hue")) cbh = c;
                if (!strcmp(lv_checkbox_get_text(c), "Water")) cb = c;
            }
        }
        HTT(cb && cbh && lv_obj_has_state(cbh, LV_STATE_CHECKED), "Hue is ticked: it was on the tile");
        if (cb && cbh) {
            lv_obj_add_state(cb, LV_STATE_CHECKED); lv_event_send(cb, LV_EVENT_VALUE_CHANGED, NULL); pump(25);
            HTT(!lv_obj_has_flag(dd, LV_OBJ_FLAG_HIDDEN) && lv_obj_has_flag(hint, LV_OBJ_FLAG_HIDDEN), "Hue and Water ticked: the room row");
            HSHOT("tegelinhoud_wisselen");
        }
#undef HTT
#undef HSHOT
        printf("[hue-tile] %s\n", fail ? "FAILED" : "all ok");
        return fail ? 1 : 0;
    }

    /* The page button bottom right on the home screen: a tap goes to the next page and from the last
     * back to the first; a tap elsewhere in the weather strip does not change the page.
     * `toonui-sim page-btn-test [dir]`: 0 = pass; screenshots in dir. */
    if (!strcmp(mode, "page-btn-test")) {
        const char * dir = (argc > 2) ? argv[2] : NULL;
        int fail = 0;
#define PBT(c, m) do { int ok_ = (c); printf("[page-btn] %s %s\n", ok_ ? "ok  " : "FAIL", m); if (!ok_) fail++; } while (0)
        ui_init();
        pump(60);
        PBT(screen_home_page() == 0, "the start page is on show");
        tap_x = DISP_HOR - SX(20); tap_y = DISP_VER - SY(10); tap_pressed = 1; pump(8); tap_pressed = 0; pump(20);
        PBT(screen_home_page() == 1, "a tap in the corner: page 2");
        if (dir) { char p[300]; snprintf(p, sizeof p, "%s/page_btn_p2.ppm", dir); dump_ppm(p); }
        tap_x = DISP_HOR - SX(80); tap_y = DISP_VER - SY(10); tap_pressed = 1; pump(8); tap_pressed = 0; pump(20);
        PBT(screen_home_page() == 0, "a tap on the number left of the dots, on the last page: back to the start page");
        tap_x = DISP_HOR / 2; tap_y = DISP_VER - SY(10); tap_pressed = 1; pump(8); tap_pressed = 0; pump(20);
        PBT(screen_home_page() == 0, "a tap in the middle of the bottom edge: the page stays");
        if (dir) { char p[300]; snprintf(p, sizeof p, "%s/page_btn_p1.ppm", dir); dump_ppm(p); }
#undef PBT
        printf("[page-btn] %s\n", fail ? "FAILED" : "all ok");
        return fail ? 1 : 0;
    }

    /* Integratie tiles: the colour by on / off state (tile_ext_state_rgb) for Homey, Home Assistant
     * and Domoticz values, the colour choice in settings, and how the home tile and the dim
     * screen's Integratie block draw it (a pill; "alleen bij aan").
     * `toonui-sim ext-color-test [dir]`: 0 = pass; screenshots in dir. */
    if (!strcmp(mode, "ext-color-test")) {
        const char * dir = (argc > 2) ? argv[2] : NULL;
        int fail = 0;
#define ECT(c, m) do { int ok_ = (c); printf("[ext-color] %s %s\n", ok_ ? "ok  " : "FAIL", m); if (!ok_) fail++; } while (0)
        ui_init();
        pump(30);
        sim_ext_color_devices(1);
        tile_ext_t x;
        unsigned int rgb = 0;
        /* Homey: a contact sensor, by the colour choice */
        tile_ext_bind(4, TEXT_HY, "gd", "Garagedeur");
        ECT(tile_ext_get(4, &x) && x.have && x.state == 1, "Homey contact open: state on");
        ECT(!tile_ext_state_rgb(4, &x, &rgb), "no colour chosen: no colour");
        tile_ext_set_color_mode(4, TILE_EXT_COL_ON_RED);
        ECT(!strcmp(settings.tile_ext_color, "00001"), "the choice is kept per slot (\"00001\")");
        ECT(tile_ext_get(4, &x) && tile_ext_state_rgb(4, &x, &rgb) && rgb == 0xff3344, "Aan = rood, open: red");
        homey_state.dev[0].cap[0].num = 0;
        ECT(tile_ext_get(4, &x) && x.state == 0 && tile_ext_state_rgb(4, &x, &rgb) && rgb == 0x4cd26a, "Aan = rood, closed: green");
        tile_ext_set_color_mode(4, TILE_EXT_COL_ON_GREEN);
        ECT(tile_ext_get(4, &x) && tile_ext_state_rgb(4, &x, &rgb) && rgb == 0xff3344, "Aan = groen, closed: red");
        tile_ext_set_color_mode(4, TILE_EXT_COL_NONE);
        ECT(settings.tile_ext_color[0] == 0, "no colour anywhere: the setting is empty again");
        tile_ext_set_color_mode(4, TILE_EXT_COL_ON_RED);
        tile_ext_bind(4, TEXT_HY, "lamp", "Lamp keuken");
        ECT(tile_ext_color_mode(4) == TILE_EXT_COL_NONE, "another device on the tile: its colour is chosen again");
        homey_state.dev[1].available = 0;
        ECT(tile_ext_get(4, &x) && x.state == -1, "Homey device unavailable: no state");
        homey_state.dev[1].available = 1;
        /* Home Assistant (bound directly: no fetch thread in the sim, the values come through
         * the same apply function the HA thread uses) */
        snprintf(settings.tile_slot_ext[5], sizeof settings.tile_slot_ext[5], "ha:binary_sensor.voordeur");
        tile_slots_bind(5, "local:ext");
        tile_ext_apply_ha("binary_sensor.voordeur",
                          "{\"state\":\"on\",\"attributes\":{\"device_class\":\"door\",\"friendly_name\":\"Voordeur\"}}", 1);
        ECT(tile_ext_get(5, &x) && x.state == 1 && !strcmp(x.value, tr("Open", "Open")), "HA door sensor on: Open, state on");
        snprintf(settings.tile_slot_ext[5], sizeof settings.tile_slot_ext[5], "ha:cover.garage");
        tile_ext_apply_ha("cover.garage", "{\"state\":\"closed\"}", 1);
        ECT(tile_ext_get(5, &x) && x.state == 0, "HA cover closed: state off");
        snprintf(settings.tile_slot_ext[5], sizeof settings.tile_slot_ext[5], "ha:sensor.temp");
        tile_ext_apply_ha("sensor.temp", "{\"state\":\"21.5\",\"attributes\":{\"unit_of_measurement\":\"\\u00b0C\"}}", 1);
        ECT(tile_ext_get(5, &x) && x.have && x.state == -1, "HA temperature: no state, no colour");
        /* Domoticz */
        snprintf(settings.tile_slot_ext[6], sizeof settings.tile_slot_ext[6], "dz:12");
        tile_slots_bind(6, "local:ext");
        static const char dz_open[] = "{\"Name\":\"Achterdeur\",\"SwitchType\":\"Contact\",\"Status\":\"Open\",\"Data\":\"Open\"}";
        tile_ext_apply_dz(12, dz_open, dz_open + sizeof dz_open - 1, 1);
        ECT(tile_ext_get(6, &x) && x.state == 1, "Domoticz contact Open: state on");
        static const char dz_off[] = "{\"Name\":\"Lamp\",\"SwitchType\":\"On/Off\",\"Status\":\"Off\",\"Data\":\"Off\"}";
        tile_ext_apply_dz(12, dz_off, dz_off + sizeof dz_off - 1, 1);
        ECT(tile_ext_get(6, &x) && x.state == 0, "Domoticz switch Off: state off");
        static const char dz_temp[] = "{\"Name\":\"Zolder\",\"Data\":\"18.5 C\",\"Status\":\"\"}";
        tile_ext_apply_dz(12, dz_temp, dz_temp + sizeof dz_temp - 1, 1);
        ECT(tile_ext_get(6, &x) && x.have && x.state == -1, "Domoticz temperature: no state");
        /* drawn: page 2's first tile, Garagedeur open, Aan = rood: the value in a red pill */
        homey_state.dev[0].cap[0].num = 1;
        tile_ext_bind(4, TEXT_HY, "gd", "Garagedeur");
        tile_ext_set_color_mode(4, TILE_EXT_COL_ON_RED);
        lv_scr_load(screen_home_create()); pump(20);
        screen_home_force_page(1); pump(40);
        lv_obj_t * l = ect_find_label(lv_scr_act(), tr("Open", "Open"));
        ECT(l && lv_obj_get_style_bg_opa(l, LV_PART_MAIN) == LV_OPA_COVER &&
            lv_color_to32(lv_obj_get_style_bg_color(l, LV_PART_MAIN)) == lv_color_to32(lv_color_hex(0xff3344)),
            "home tile: the value in a red pill");
        if (dir) { char p[300]; snprintf(p, sizeof p, "%s/ext_color_home.ppm", dir); dump_ppm(p); }
        /* the dim screen's Integratie block: the pill, and "alleen bij aan" */
        for (int i = 0; i < DB_COUNT; i++) if (i != DB_CLOCK) g_dim_blocks[i].visible = 0;
        g_dim_blocks[DB_INTEG] = (dim_block_t){ 0, 3, 3, 2, 1 };
        tile_ext_bind(TILE_SLOT_DIM, TEXT_HY, "gd", "Garagedeur");
        /* block 2 (checked below): set up now, the dim screen is built once and then kept */
        g_dim_blocks[DB_INTEG2] = (dim_block_t){ 8, 3, 4, 2, 1 };
        tile_ext_bind(TILE_SLOT_DIM2, TEXT_HY, "lamp", "Lamp keuken");
        tile_ext_set_color_mode(TILE_SLOT_DIM2, TILE_EXT_COL_ON_GREEN);
        tile_ext_set_color_mode(TILE_SLOT_DIM, TILE_EXT_COL_ON_RED);
        settings.dim_integ_only_on = 1;
        lv_scr_load(screen_dim_create()); pump(60);
        l = ect_find_label(lv_scr_act(), tr("Open", "Open"));
        ECT(l && !lv_obj_has_flag(l, LV_OBJ_FLAG_HIDDEN) && lv_obj_get_style_bg_opa(l, LV_PART_MAIN) == LV_OPA_COVER,
            "dim block, open: shown, in a pill");
        if (dir) { char p[300]; snprintf(p, sizeof p, "%s/ext_color_dim_open.ppm", dir); dump_ppm(p); }
        homey_state.dev[0].cap[0].num = 0;
        pump(200);                                      /* the dim screen's refresh */
        l = ect_find_label(lv_scr_act(), "Garagedeur");
        ECT(l && lv_obj_has_flag(l, LV_OBJ_FLAG_HIDDEN), "dim block, closed with 'alleen bij aan': empty");
        settings.dim_integ_only_on = 0;
        pump(200);
        l = ect_find_label(lv_scr_act(), tr("Dicht", "Closed"));
        ECT(l && !lv_obj_has_flag(l, LV_OBJ_FLAG_HIDDEN), "dim block, closed, option off: shown (green)");
        if (dir) { char p[300]; snprintf(p, sizeof p, "%s/ext_color_dim_closed.ppm", dir); dump_ppm(p); }
        /* A second Integratie block on the dim screen: its own device, colour and "alleen bij aan";
         * the settings of blocks 2..4 survive a save and a load. */
        {
            const int s2 = tile_slot_dim_k(1);
            ECT(s2 == TILE_SLOT_DIM2 && tile_slot_dim_index(s2) == 1 && dim_integ_index(DB_INTEG2) == 1,
                "block 2: its slot and block id");
            ECT(tile_ext_color_mode(s2) == TILE_EXT_COL_ON_GREEN && tile_ext_color_mode(TILE_SLOT_DIM) == TILE_EXT_COL_ON_RED,
                "block 2 has its own colour, block 1 keeps its own");
            ECT(!strcmp(settings.tile_ext_color_dim, "2"), "block 2's colour is kept apart (tile_ext_color_dim \"2\")");
            settings.dim_integ_only_on = 1;               /* block 1: only while on (the door is closed: empty) */
            settings.dim_integ_only_on_more[0] = 0;
            pump(200);                                    /* the dim screen's refresh (built above, with block 2) */
            lv_obj_t * l1 = ect_find_label(lv_scr_act(), "Garagedeur");
            lv_obj_t * l2 = ect_find_label(lv_scr_act(), "Lamp keuken");
            lv_obj_t * v2 = ect_find_label(lv_scr_act(), tr("Aan", "On"));
            ECT(l1 && lv_obj_has_flag(l1, LV_OBJ_FLAG_HIDDEN), "block 1 (door closed, only while on): empty");
            ECT(l2 && !lv_obj_has_flag(l2, LV_OBJ_FLAG_HIDDEN), "block 2 shows its own device");
            ECT(v2 && lv_obj_get_style_bg_opa(v2, LV_PART_MAIN) == LV_OPA_COVER &&
                lv_color_to32(lv_obj_get_style_bg_color(v2, LV_PART_MAIN)) == lv_color_to32(lv_color_hex(0x4cd26a)),
                "block 2: the lamp is on, Aan = groen: a green pill");
            if (dir) { char p[300]; snprintf(p, sizeof p, "%s/ext_color_dim_two.ppm", dir); dump_ppm(p); }
            /* save, wipe, load */
            snprintf(settings.tile_slot_dim_more[2], sizeof settings.tile_slot_dim_more[2], "testapp");
            settings.dim_integ_only_on_more[1] = 1;
            settings_save();
            char ext[96], col[4];
            snprintf(ext, sizeof ext, "%s", settings.tile_slot_ext_more[0]);
            snprintf(col, sizeof col, "%s", settings.tile_ext_color_dim);
            memset(settings.tile_slot_ext_more, 0, sizeof settings.tile_slot_ext_more);
            memset(settings.tile_slot_dim_more, 0, sizeof settings.tile_slot_dim_more);
            memset(settings.dim_integ_only_on_more, 0, sizeof settings.dim_integ_only_on_more);
            settings.tile_ext_color_dim[0] = 0;
            settings_load();
            ECT(!strcmp(settings.tile_slot_ext_more[0], "hy:lamp") && !strcmp(ext, "hy:lamp"), "after a load: block 2's device");
            ECT(!strcmp(settings.tile_slot_dim_more[0], "local:ext") && !strcmp(settings.tile_slot_dim_more[2], "testapp"),
                "after a load: blocks 2 and 4 keep what they show");
            ECT(!strcmp(settings.tile_ext_color_dim, col) && settings.dim_integ_only_on_more[1] == 1 &&
                settings.dim_integ_only_on_more[0] == 0, "after a load: the colours and 'alleen bij aan' per block");
            snprintf(settings.tile_slot_dim_more[2], sizeof settings.tile_slot_dim_more[2], "%s", "");
            g_dim_blocks[DB_INTEG2].visible = 0;
        }
#undef ECT
        printf("[ext-color] %s\n", fail ? "FAILED" : "all ok");
        return fail ? 1 : 0;
    }

    /* The dim screen's inbox envelope: shown with unread messages, a tap wakes the Toon and
     * opens the messages page. `toonui-sim dim-inbox-test [dir]`: 0 = pass; screenshots in dir. */
    if (!strcmp(mode, "dim-inbox-test")) {
        extern int screen_inbox_is_open(void);
        const char * dir = (argc > 2) ? argv[2] : NULL;
        int fail = 0;
#define DIT(c, m) do { int ok_ = (c); printf("[dim-inbox] %s %s\n", ok_ ? "ok  " : "FAIL", m); if (!ok_) fail++; } while (0)
        ui_init();
        pump(60);
        memset(inbox_msgs, 0, 2 * sizeof inbox_msgs[0]);
        snprintf(inbox_msgs[0].uuid, sizeof inbox_msgs[0].uuid, "sim-1");
        snprintf(inbox_msgs[0].type, sizeof inbox_msgs[0].type, "notify");
        snprintf(inbox_msgs[0].text, sizeof inbox_msgs[0].text, "Er staat iemand voor de deur.");
        snprintf(inbox_msgs[1].uuid, sizeof inbox_msgs[1].uuid, "sim-2");
        snprintf(inbox_msgs[1].type, sizeof inbox_msgs[1].type, "notify");
        snprintf(inbox_msgs[1].text, sizeof inbox_msgs[1].text, "De wasmachine is klaar.");
        inbox_count = 2; inbox_unread = 2;
        settings.dim_inbox_icon = 1;
        ui_dim_now(); pump(80);
        DIT(ui_is_dimmed(), "the Toon is dimmed");
        lv_obj_t * hit = lv_indev_search_obj(lv_scr_act(), &(lv_point_t){ DISP_HOR - 33, 33 });
        DIT(hit && lv_obj_check_type(hit, &lv_btn_class), "an envelope button sits top right");
        if (dir) { char p[300]; snprintf(p, sizeof p, "%s/dim_inbox_1.ppm", dir); dump_ppm(p); }
        /* dimmed, the touch is read slower (set_dim_timers): hold the tap as a finger does */
        tap_x = DISP_HOR - 33; tap_y = 33; tap_pressed = 1; pump(90);
        tap_pressed = 0; pump(90);
        for (int i = 0; i < 5; i++) { ui_idle_tick(); pump(10); }
        DIT(!ui_is_dimmed(), "a tap on it wakes the Toon");
        DIT(screen_inbox_is_open(), "... and opens the messages page");
        if (dir) { char p[300]; snprintf(p, sizeof p, "%s/dim_inbox_2.ppm", dir); dump_ppm(p); }
        /* a message that comes in while the Toon is dimmed (the usual case): the envelope appears */
        inbox_unread = 0; settings.dim_inbox_icon = 1;
        ui_dim_now(); pump(80);
        inbox_unread = 1; pump(150);
        hit = lv_indev_search_obj(lv_scr_act(), &(lv_point_t){ DISP_HOR - 33, 33 });
        DIT(hit && lv_obj_check_type(hit, &lv_btn_class), "a message while dimmed: the envelope appears");
        if (dir) { char p[300]; snprintf(p, sizeof p, "%s/dim_inbox_3.ppm", dir); dump_ppm(p); }
        /* nothing unread, or the option off: no envelope */
        inbox_unread = 0;
        ui_dim_now(); pump(80);
        hit = lv_indev_search_obj(lv_scr_act(), &(lv_point_t){ DISP_HOR - 33, 33 });
        DIT(!(hit && lv_obj_check_type(hit, &lv_btn_class)), "nothing unread: no envelope");
        inbox_unread = 2; settings.dim_inbox_icon = 0; pump(80);
        hit = lv_indev_search_obj(lv_scr_act(), &(lv_point_t){ DISP_HOR - 33, 33 });
        DIT(!(hit && lv_obj_check_type(hit, &lv_btn_class)), "option off: no envelope");
#undef DIT
        printf("[dim-inbox] %s\n", fail ? "FAILED" : "all ok");
        return fail ? 1 : 0;
    }

    /* Main-loop cost as on a Toon: `toonui-sim loopstat [seconds] [home|dim]`.
     * Runs main.c's loop in real time (the same sleep rule, ui_idle_tick
     * 5x/s) with the overlays main.c adds, and prints loopstat.c's report
     * (as `kill -USR2` does on a Toon). "dim" dims through ui_dim_now(), so
     * the dim timer slow-down applies as on the device. */
    if (!strcmp(mode, "loopstat")) {
        int secs = (argc > 2) ? atoi(argv[2]) : 10;
        const char * which = (argc > 3) ? argv[3] : "home";
        ui_init();
        anim_overlay_init(); devoverlay_apply();
        doorbell_ui_init();
        pump(200);
        if (!strcmp(which, "dim")) { ui_dim_now(); pump(40); }
        /* SIM_ANIM=snow[:seconds]: an overlay animation starts with the measurement */
        if (getenv("SIM_ANIM")) {
            const char * a = getenv("SIM_ANIM"), * c = strchr(a, ':');
            char nm[32];
            snprintf(nm, sizeof nm, "%.*s", c ? (int)(c - a) : 31, a);
            anim_overlay_trigger_by_name(nm, c ? atoi(c + 1) : 5);
        }
        loopstat_request(secs);
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        uint32_t last = (uint32_t)(ts.tv_sec * 1000u + ts.tv_nsec / 1000000u), last_idle = 0;
        for (;;) {
            if (loopstat_pass_start(&dd)) break;
            uint32_t delay = lv_timer_handler();
            loopstat_after_handler();
            if (delay < 1) delay = 1;
            if (delay > MAIN_LOOP_MAX_SLEEP_MS) delay = MAIN_LOOP_MAX_SLEEP_MS;
            usleep(delay * 1000u);
            clock_gettime(CLOCK_MONOTONIC, &ts);
            uint32_t now = (uint32_t)(ts.tv_sec * 1000u + ts.tv_nsec / 1000000u);
            lv_tick_inc(now - last);
            last = now;
            if (lv_tick_get() - last_idle > 200) { ui_idle_tick(); last_idle = lv_tick_get(); }
        }
        return 0;
    }

    if (!strcmp(mode, "redrawstat")) {
        int secs = (argc > 2) ? atoi(argv[2]) : 20;
        const char * which = (argc > 3) ? argv[3] : "home";
        ui_init();
        if (strcmp(which, "home")) {
            create_fn sfn = NULL;
            if (!strcmp(which, "dimgrid") || !strcmp(which, "dim")) sfn = screen_dim_create;
            for (int i = 0; !sfn && i < N_SCREENS; i++)
                if (!strcmp(which, SCREENS[i].name)) sfn = SCREENS[i].fn;
            if (!sfn) { fprintf(stderr, "[redrawstat] unknown screen '%s'\n", which); return 1; }
            ui_push(sfn());
        }
        pump(200);                                     /* settle: first layout + loads */
        static uint64_t px_sum; static uint32_t refr_n, refr_ms;
        dd.monitor_cb = redrawstat_monitor;
        redrawstat_ptr(&px_sum, &refr_n, &refr_ms);
        for (int pass = 0; pass < 2; pass++) {
            if (pass == 1) {                           /* pause the refresh timers (>= 500 ms) */
                for (lv_timer_t * t = lv_timer_get_next(NULL); t; t = lv_timer_get_next(t))
                    if (t->period >= 500) lv_timer_pause(t);
                pump(40);
            }
            px_sum = 0; refr_n = 0; refr_ms = 0;
            rs_trace = getenv("REDRAW_TRACE") ? atoi(getenv("REDRAW_TRACE")) : 0;
            struct timespec a, b;
            clock_gettime(CLOCK_MONOTONIC, &a);
            int frames = secs * 1000 / 16;
            for (int i = 0; i < frames; i++) { lv_timer_handler(); lv_tick_inc(16); }
            clock_gettime(CLOCK_MONOTONIC, &b);
            double cpu_ms = (b.tv_sec - a.tv_sec) * 1000.0 + (b.tv_nsec - a.tv_nsec) / 1e6;
            fprintf(stderr, "[redrawstat] %s %s: %d s, %u redraws, %.0f px/s (%.2f screens/s), host CPU %.1f ms/s\n",
                    which, pass == 0 ? "with refresh  " : "refresh paused",
                    secs, refr_n, (double)px_sum / secs,
                    (double)px_sum / secs / (DISP_HOR * DISP_VER), cpu_ms / secs);
        }
        return 0;
    }

    /* Settings → Telegram render: `toonui-sim tgui out.ppm [scroll_px]`. */
    if (!strcmp(mode, "tgui")) {
        const char * out = (argc > 2) ? argv[2] : "/tmp/sim_tgui.ppm";
        int scroll = (argc > 3) ? atoi(argv[3]) : 0;
        signal(SIGPIPE, SIG_IGN);
        extern int telegram_start(void);
        telegram_start();
        lv_obj_t * scr = screen_settings_create();
        lv_scr_load(scr);
        pump(60);
        extern lv_obj_t * screen_settings_open_telegram(void);
        lv_obj_t * m = screen_settings_open_telegram();
        pump(80);
        if (scroll && m) {
            /* backdrop → panel → body (first child) */
            lv_obj_t * panel = lv_obj_get_child(m, 0);
            lv_obj_t * body = panel ? lv_obj_get_child(panel, 0) : NULL;
            if (body) lv_obj_scroll_to_y(body, scroll, LV_ANIM_OFF);
            pump(40);
        }
        dump_ppm(out);
        fprintf(stderr, "[sim] tgui -> %s\n", out);
        return 0;
    }

    if (!strcmp(mode, "soak")) {
        int rounds = (argc > 2) ? atoi(argv[2]) : 30;
        if (rounds < 2) rounds = 2;
        return sim_soak(rounds);
    }

    if (!strcmp(mode, "wintest")) {
        const char * dir = (argc > 2) ? argv[2] : NULL;
        return sim_wintest(dir);
    }

    if (!strcmp(mode, "settingstest")) {
        const char * dir = (argc > 2) ? argv[2] : NULL;
        return sim_settingstest(dir);
    }
    if (!strcmp(mode, "closetest")) return sim_closetest(argc > 2 ? argv[2] : NULL);
    if (!strcmp(mode, "zwavetest")) { ui_init(); pump(30); return screen_zwave_selftest(pump, sim_tap); }
    if (!strcmp(mode, "noscrolltest")) return sim_noscrolltest();
    if (!strcmp(mode, "navtest")) return sim_navtest(argc > 2 ? argv[2] : NULL);
    if (!strcmp(mode, "dagtest")) return sim_dagtest();
    if (!strcmp(mode, "night-test")) return sim_nighttest(argc > 2 ? argv[2] : NULL);
    if (!strcmp(mode, "apptile-test")) return sim_apptiletest(argc > 2 ? argv[2] : "normal", argc > 3 ? argv[3] : NULL);
    if (!strcmp(mode, "dial-tile-test")) return sim_dialtest(argc > 2 ? argv[2] : NULL);
    if (!strcmp(mode, "dim-photo-test")) return sim_dimphototest(argc > 2 ? argv[2] : NULL);
    if (!strcmp(mode, "camera-tile-test")) return sim_cameratest(argc > 2 ? argv[2] : NULL);
    if (!strcmp(mode, "update-notice-test")) return sim_updnotice(argc > 2 ? argv[2] : NULL);
    if (!strcmp(mode, "clocktheme-test")) return sim_clocktheme_test();
    if (!strcmp(mode, "clockstudio-test")) return sim_clockstudio_test();
    if (!strcmp(mode, "ingangtest")) return sim_ingangtest(argc > 2 ? argv[2] : NULL);
    if (!strcmp(mode, "markttest")) return sim_markttest(argc > 2 ? argv[2] : NULL);
    if (!strcmp(mode, "taptest")) return sim_taptest(argc > 2 ? argv[2] : NULL);
    if (!strcmp(mode, "keytest")) return sim_keytest(argc > 2 ? argv[2] : NULL);
    if (!strcmp(mode, "logtest")) return sim_logtest(argc > 2 ? argv[2] : NULL);
    if (!strcmp(mode, "savetest")) return sim_savetest(argc > 2 ? argv[2] : NULL);
    if (!strcmp(mode, "timetest")) return sim_timetest(argc > 2 ? argv[2] : NULL);
    if (!strcmp(mode, "nettest")) return sim_nettest(argc > 2 ? argv[2] : NULL);
    if (!strcmp(mode, "pages-test")) return sim_pagestest(argc > 2 ? argv[2] : NULL);
    if (!strcmp(mode, "layouttest")) return sim_layouttest(argc > 2 ? argv[2] : NULL);
    if (!strcmp(mode, "tiletest")) return sim_tiletest(argc > 2 ? argv[2] : NULL, argc > 3 ? argv[3] : NULL);
    /* `toonui-sim addlist <dir>`: the "+ Tegel" list of the home and the dim editor, as pictures. */
    if (!strcmp(mode, "addlist")) {
        const char * dir = argc > 2 ? argv[2] : "/tmp";
        char p[300];
        ui_init(); pump(30);
        /* SIM_ADD_LAYOUT=corner / part: a nearly empty page / the page of the mockups, instead of the default layout */
        if (getenv("SIM_ADD_LAYOUT")) {
            static const lt_box corner[] = { { 9, 6, 3, 2 } };
            static const lt_box part[] = { { 0, 0, 4, 3 }, { 4, 0, 4, 3 }, { 8, 0, 4, 4 }, { 0, 3, 3, 2 }, { 4, 3, 4, 2 },
                                           { 8, 4, 4, 2 }, { 0, 6, 5, 2 }, { 5, 6, 3, 2 } };
            if (!strcmp(getenv("SIM_ADD_LAYOUT"), "corner")) lt_home_set(corner, 1); else lt_home_set(part, 8);
        }
        /* SIM_ADD_PAGE=1 / 2: the list of page 2 / 3 */
        if (getenv("SIM_ADD_PAGE")) screen_layout_editor_show_page(atoi(getenv("SIM_ADD_PAGE")));
        else screen_layout_editor_show();
        pump(30);
        screen_layout_editor_sim_add(); pump(30);
        if (getenv("SIM_ADD_TAB")) ui_tile_add_sim_tab(atoi(getenv("SIM_ADD_TAB")));
        for (int k = 0; k < 400 && ui_tile_add_sim_items() >= 0; k++) { pump(5); if (!ui_tile_add_pending_sim()) break; }   /* the pictures are made one by one */
        snprintf(p, sizeof p, "%s/addlist_home.ppm", dir); dump_ppm(p);
        if (getenv("SIM_ADD_STEP2")) {   /* SIM_ADD_STEP2=<type>: tap that tile (a tile with more sizes goes to step 2) */
            for (int t = 0; t < 5; t++) {
                ui_tile_add_sim_tab(t);
                for (int i = 0; i < ui_tile_add_sim_items(); i++)
                    if (ui_tile_add_sim_item_type(i) == atoi(getenv("SIM_ADD_STEP2"))) {
                        lv_event_send(ui_tile_add_sim_item(i), LV_EVENT_CLICKED, NULL);
                        for (int k = 0; k < 400; k++) { pump(5); if (!ui_tile_add_pending_sim()) break; }
                        snprintf(p, sizeof p, "%s/addlist_step2.ppm", dir); dump_ppm(p);
                        t = 99; break;
                    }
            }
        }
        if (getenv("SIM_ADD_PICK")) {          /* SIM_ADD_PICK=<type>: tap it, then the editor */
            screen_layout_editor_sim_pick(atoi(getenv("SIM_ADD_PICK"))); pump(30);
            snprintf(p, sizeof p, "%s/addlist_picked.ppm", dir); dump_ppm(p);
        }
        screen_layout_editor_close(); pump(10);
        screen_dim_layout_editor_show(); pump(30);
        screen_dim_layout_editor_sim_add(); pump(30);
        snprintf(p, sizeof p, "%s/addlist_dim.ppm", dir); dump_ppm(p);
        screen_dim_layout_editor_close(); pump(10);
        return 0;
    }
    if (!strcmp(mode, "formstest")) {
        const char * dir = (argc > 2) ? argv[2] : NULL;
        return sim_formstest(dir);
    }

    if (!strcmp(mode, "all")) {
        const char * dir = (argc > 2) ? argv[2] : "/tmp";
        char path[256];
        for (int i = 0; i < N_SCREENS; i++) {
            if (SCREENS[i].flags & SCR_SELF_PUSH) continue;
            if ((SCREENS[i].flags & SCR_WINDOW) && !getenv("SIM_WINDOWS")) continue;
            if (SCREENS[i].prep) SCREENS[i].prep();
            snprintf(path, sizeof path, "%s/sim_%s.ppm", dir, SCREENS[i].name);
            g_check_name = SCREENS[i].name;
            render_one(SCREENS[i].fn, path);
            fprintf(stderr, "[sim] %-12s -> %s  (%dx%d)\n", SCREENS[i].name, path, DISP_HOR, DISP_VER);
        }
        return 0;
    }

    if (!strcmp(mode, "nav")) {
        const char * out = (argc > 2) ? argv[2] : "/tmp/sim_nav.ppm";
        ui_init();                 /* home + ui stack so ui_push navigation works */
        /* Domoticz against a local mock, as in the single-screen mode */
        if (settings.enable_domoticz && settings.domoticz_host[0]) {
            extern int domoticz_start(void);
            if (domoticz_start() != 0) fprintf(stderr, "[sim] domoticz_start failed\n");
        }
        /* Homey against a local mock (tests/homey_mock.py + HOMEY_SIM_KEY), as main.c */
        if (settings.enable_homey && settings.homey_host[0]) {
            homey_start();
            for (int w = 0; w < 50 && !homey_state.ndev; w++) usleep(100000);
        }
        /* Home Assistant against a local mock (e.g. the Camera tile: service
         * call + doorbell overlay with its live frames) */
        if (settings.enable_ha && settings.ha_host[0]) {
            if (ha_start() != 0) fprintf(stderr, "[sim] ha_start failed\n");
            extern void doorbell_ui_init(void);
            doorbell_ui_init();
        }
        pump(100);
        if (getenv("TOONUI_SIM_PAGE2")) { screen_home_force_page(1); pump(40); }  /* page 2 is gesture-only */
        if (getenv("TOONUI_SIM_PAGE"))  { screen_home_force_page(atoi(getenv("TOONUI_SIM_PAGE"))); pump(40); }  /* 1 = page 2, 2 = page 3 */
        for (int a = 3; a < argc; a++) {
            int x, y, x2, y2;
            if (!strncmp(argv[a], "drag:", 5) && sscanf(argv[a] + 5, "%d,%d,%d,%d", &x, &y, &x2, &y2) == 4) {
                /* swipe (home pages): press, move in 12 steps, release */
                tap_x = x; tap_y = y; tap_pressed = 1; pump(5);
                for (int k = 1; k <= 12; k++) { tap_x = x + (x2 - x) * k / 12; tap_y = y + (y2 - y) * k / 12; pump(3); }
                tap_pressed = 0; pump(10);
            }
            else if (!strncmp(argv[a], "hold:", 5) && sscanf(argv[a] + 5, "%d,%d", &x, &y) == 2) {
                /* long press (~1 s), as in the single-screen mode */
                tap_x = x; tap_y = y; tap_pressed = 1;
                for (int ms = 1100; ms > 0; ms -= 20) { lv_timer_handler(); lv_tick_inc(20); }
                tap_pressed = 0; pump(10);
            }
            else if (!strncmp(argv[a], "stile:", 6)) {     /* click a settings tile by title (settings screen open) */
                extern int screen_settings_sim_tile(const char * title);
                if (screen_settings_sim_tile(argv[a] + 6) != 0) fprintf(stderr, "[sim] stile: no tile '%s'\n", argv[a] + 6);
                pump(30);
            }
            else if (!strncmp(argv[a], "smodal:", 7)) {    /* a settings modal (needs the settings screen open) */
                extern void screen_settings_sim_modal(const char * which);
                screen_settings_sim_modal(argv[a] + 7);
                pump(20);
            }
            else if (!strncmp(argv[a], "notify:", 7)) {
                /* a notification as /api/notify or MQTT would post it */
                extern int notify_ext_post_json(const char *, size_t, const char *);
                int rc = notify_ext_post_json(argv[a] + 7, strlen(argv[a] + 7), "Sim");
                fprintf(stderr, "[sim] notify rc=%d\n", rc);
                pump(5);
            }
            else if (!strncmp(argv[a], "type:", 5)) {
                /* text into the focused textarea + OK (READY), as the keyboard does */
                lv_obj_t * ta = sim_find_focused_ta(lv_layer_top());
                if (!ta) ta = sim_find_focused_ta(lv_scr_act());
                if (ta) {
                    lv_textarea_set_text(ta, argv[a] + 5);
                    lv_event_send(ta, LV_EVENT_READY, NULL);
                } else fprintf(stderr, "[sim] type: no focused textarea\n");
                pump(20);
            }
            else if (sscanf(argv[a], "%d,%d", &x, &y) == 2) sim_tap(x, y);
            else if (!strcmp(argv[a], "doorbell")) {   /* ring: popup with the JPEG at /tmp/toonui_doorbell.jpg */
                static int db_init = 0;
                extern void doorbell_ui_init(void);
                if (!db_init && !(settings.enable_ha && settings.ha_host[0])) { doorbell_ui_init(); db_init = 1; }
                ha_state.doorbell_seq++;
                {   /* as homeassistant.c's ring (SIM_SOUND=1: logged) */
                    char key[16];
                    snprintf(key, sizeof key, "%d", ha_state.doorbell_seq);
                    sound_play(SOUND_DOORBELL, key);
                }
                pump(20);
            }
            else if (!strncmp(argv[a], "wait:", 5))   /* let background fetches land */
                for (int ms = atoi(argv[a] + 5); ms > 0; ms -= 20) {
                    lv_timer_handler(); lv_tick_inc(20); usleep(20000); ep_tick();
                    if (getenv("SIM_IDLE")) ui_idle_tick();   /* auto-dim / auto-home as on the Toon */
                }
        }
        pump(60);
        dump_ppm(out);
        fprintf(stderr, "[sim] nav (%d taps) -> %s  (%dx%d)\n", argc - 3, out, DISP_HOR, DISP_VER);
        return 0;
    }

    /* radar-crc <radar.gif> tiles|screen: a checksum of every converted frame of
     * the radar views. Run before and after a change to the player: the lines
     * must be identical (the frames do not depend on timing). */
    if (!strcmp(mode, "radar-crc")) {
        extern void screen_forecast_test_info(int *, int *, int *, int *, int *, int *, int *, int *);
        extern int screen_forecast_test_frames(const lv_img_dsc_t **, uint32_t *, int);
        extern int radar_view_test_frames(lv_obj_t *, const lv_img_dsc_t **, uint32_t *, int, int *, int *);
        const char * gif = (argc > 2) ? argv[2] : "tests/fixtures/radar_test.gif";
        int tiles = !(argc > 3 && !strcmp(argv[3], "screen"));
        char cmd[512];
        snprintf(cmd, sizeof cmd, "cp '%s' " WEATHER_RADAR_FILE, gif);
        if (system(cmd) != 0) return 2;
        const lv_img_dsc_t * im[32]; uint32_t dl[32];
        ui_init();
        if (tiles) {
            static int m_anim = 1, m_still = 0;
            lv_obj_t * scr = lv_obj_create(NULL);
            lv_scr_load(scr);
            struct { const char * name; int w, h, r; const int * m; int dim; lv_obj_t * o; } t[] = {
                { "tile-anim-150x100",  150, 100,  8, &m_anim,  0, NULL },
                { "tile-still-90x90",    90,  90,  8, &m_still, 0, NULL },
                { "tile-dim-220x140",   220, 140, 10, &m_anim,  1, NULL },
            };
            for (int i = 0; i < 3; i++) {
                t[i].o = radar_view_create(scr, t[i].w, t[i].h, t[i].r, 0x102030, t[i].m, t[i].dim);
                lv_obj_set_pos(t[i].o, 10 + 240 * i, 10);
            }
            for (int n = 0; n < 30000; n++) {
                pump(1);
                int done = 1;
                for (int i = 0; i < 3; i++) {
                    int now_i, b, k = radar_view_test_frames(t[i].o, im, dl, 32, &now_i, &b);
                    if (k <= 0 || b) done = 0;
                }
                if (done) break;
            }
            for (int i = 0; i < 3; i++) {
                int now_i = -9, b = -9, k = radar_view_test_frames(t[i].o, im, dl, 32, &now_i, &b);
                printf("%s frames=%d now=%d building=%d\n", t[i].name, k, now_i, b);
                for (int f = 0; f < k; f++) printf("  [%d] %ux%u delay=%u crc=%08x\n", f, im[f]->header.w, im[f]->header.h,
                                                   (unsigned)dl[f], rt_crc32(im[f]->data, im[f]->data_size));
            }
        } else {
            ui_push(screen_forecast_create());
            int idx, built, playing, fop, a, b2, c, d;
            for (int n = 0; n < 30000; n++) { pump(1); screen_forecast_test_info(&idx, &built, &playing, &fop, &a, &b2, &c, &d); if (built >= RADAR_FRAMES) break; }
            pump(20);
            int k = screen_forecast_test_frames(im, dl, 32);
            printf("screen frames=%d\n", k);
            for (int f = 0; f < k; f++) printf("  [%d] %ux%u delay=%u crc=%08x\n", f, im[f]->header.w, im[f]->header.h,
                                               (unsigned)dl[f], rt_crc32(im[f]->data, im[f]->data_size));
        }
        return 0;
    }

    /* rain-test <outdir>: the rain block (rain_graph.c) for many rain expectations, tile sizes and both
     * languages. Every redraw is checked for touching texts, texts outside the block and texts in the
     * button corner (rg_check), and a screenshot is written for each. Exit 0: no findings.
     * Run it with scripts/rain_graph_test.sh. */
    if (!strcmp(mode, "rain-test")) {
        const char * outdir = (argc > 2) ? argv[2] : "/tmp/rain_test";
        char cmd[400];
        snprintf(cmd, sizeof cmd, "mkdir -p '%s'", outdir);
        if (system(cmd) != 0) return 2;
        static const char * scs[] = { "later", "soon", "heavy3h", "extreme", "huge", "allday", "nowstop", "drizzle",
                                      "edge", "dry", "dry_tonight", "dry_tomorrow", "blobs", "two_close", "midnight", "showers" };
        struct { const char * name; int w, h; int full; } sz[] = {
            { "2x2", 2, 2, 0 }, { "3x2", 3, 2, 0 }, { "4x2", 4, 2, 0 }, { "4x3", 4, 3, 0 },
            { "6x2", 6, 2, 0 }, { "6x3", 6, 3, 0 }, { "12x2", 12, 2, 0 },
            { "full3", 0, 0, 1 }, { "full24", 0, 0, 2 } };
        int fails = 0, total = 0, texts = 0;
        ui_init();
        for (int lang = 0; lang < 2; lang++) {
            settings.language = lang ? LANG_EN : LANG_NL;
            for (unsigned si = 0; si < sizeof scs / sizeof scs[0]; si++) {
                sim_rain_set(scs[si]);
                buienradar_rain_snapshot_t snap;
                buienradar_rain_get_snapshot(&snap);
                for (unsigned k = 0; k < sizeof sz / sizeof sz[0]; k++) {
                    int full = sz[k].full;
                    int w = full ? DISP_HOR * 2 / 5 : DISP_HOR * sz[k].w / 12;
                    int h = full ? DISP_VER / 2 : DISP_VER * sz[k].h / 8;
                    lv_obj_t * scr = lv_obj_create(NULL);
                    lv_obj_set_style_bg_color(scr, lv_color_hex(full ? THEME_CARD_BG : 0x000000), 0);
                    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
                    lv_obj_t * old = lv_scr_act();
                    lv_scr_load(scr);
                    if (old && old != scr) lv_obj_del(old);
                    rg_t * g = rg_create(scr, w, h, full ? (RG_HEADER | RG_SPAN_ONLY) : RG_HEADER);
                    lv_obj_set_pos(rg_obj(g), 0, 0);
                    rg_set_bg(g, full ? THEME_CARD_BG : 0x000000);
                    if (full) rg_reserve_corner(g, (DISP_VER < 600 ? 70 : 80) + 12, 3 * 26 + 2 * 4 + 12);
                    rg_set_snapshot(g, &snap, full == 2 ? RG_SPAN_24H : RG_SPAN_3H);
                    pump(4);
                    char rep[300];
                    int bad = rg_check(g, rep, sizeof rep);
                    char path[400];
                    snprintf(path, sizeof path, "%s/rain_%s_%s_%s.ppm", outdir, lang ? "en" : "nl", scs[si], sz[k].name);
                    dump_ppm(path);
                    total++;
                    texts += rg_last_text_count();
                    if (rg_last_text_count() == 0) { fails++; fprintf(stderr, "[rain-test] FAIL %s %s %s: nothing was drawn\n", lang ? "en" : "nl", scs[si], sz[k].name); }
                    if (bad) { fails++; fprintf(stderr, "[rain-test] FAIL %s %s %s (%dx%d): %s\n", lang ? "en" : "nl", scs[si], sz[k].name, w, h, rep); }
                }
            }
        }
        fprintf(stderr, fails ? "[rain-test] %d of %d FAILED\n" : "[rain-test] all %d passed\n", fails ? fails : total, total);
        fprintf(stderr, "[rain-test] %d texts checked in %d renders\n", texts, total);
        return fails ? 1 : 0;
    }

    /* radar-test <radar.gif>: the rain screen's radar player, driven by taps,
     * checked by numbers (see scripts/radar_test.sh). Exit 0: all pass. */
    if (!strcmp(mode, "radar-test")) {
        extern void screen_forecast_test_info(int *, int *, int *, int *, int *, int *, int *, int *);
        int fails = 0, idx, built, playing, fop, sx = 0, sy = 0, mx = 0, my = 0;
#define RT_INFO() screen_forecast_test_info(&idx, &built, &playing, &fop, &sx, &sy, &mx, &my)
#define RT_CHECK(cond, ...) do { if (cond) fprintf(stderr, "  ok   " __VA_ARGS__); \
        else { fails++; fprintf(stderr, "  FAIL " __VA_ARGS__); } fputc('\n', stderr); } while (0)
        const char * gif = (argc > 2) ? argv[2] : "tests/fixtures/radar_test.gif";
        char cmd[512];
        snprintf(cmd, sizeof cmd, "cp '%s' " WEATHER_RADAR_FILE, gif);
        if (system(cmd) != 0) { fprintf(stderr, "[radar-test] cannot copy %s\n", gif); return 2; }
        ui_init();
        ui_push(screen_forecast_create());
        RT_INFO();

        /* 1) scrub to the far end while only a few frames are built: the knob
         *    stops at the newest built frame */
        for (int n = 0; n < 4000; n++) { pump(1); RT_INFO(); if (built >= 3) break; }
        fprintf(stderr, "[radar-test] 1: scrub to the end with %d of %d frames built\n", built, RADAR_FRAMES);
        RT_CHECK(built >= 3 && built < RADAR_FRAMES - 1, "partly built (%d of %d)", built, RADAR_FRAMES);
        tap_x = sx; tap_y = sy; tap_pressed = 1; pump(2);
        RT_INFO();
        RT_CHECK(idx <= built - 1, "knob at %d, not past the newest built frame (%d built)", idx, built);
        RT_CHECK(idx < RADAR_FRAMES - 1, "knob did not reach the end (%d of %d)", idx, RADAR_FRAMES - 1);
        RT_CHECK(!playing, "scrubbing paused the radar");
        tap_pressed = 0; pump(2);

        /* 2) everything built: the same tap reaches the last frame. The GIF
         *    may have fewer frames than RADAR_FRAMES (Buienradar sent 19 on
         *    9 Dec): then the slider has that many places and the knob must
         *    still reach its end. */
        extern void screen_forecast_test_places(int *, int *, int *);
        int places = 0, smax = -1, loading = 1;
        for (int n = 0; n < 20000; n++) {
            pump(1);
            screen_forecast_test_places(&places, &smax, &loading);
            if (!loading) break;
        }
        RT_INFO();
        fprintf(stderr, "[radar-test] 2: scrub to the end with everything built (%d frames in the GIF)\n", built);
        RT_CHECK(!loading && built > 0 && built <= RADAR_FRAMES, "all frames built (%d, at most %d)", built, RADAR_FRAMES);
        RT_CHECK(places == built && smax == built - 1, "slider has a place per frame (%d places, max %d)", places, smax);
        tap_x = sx; tap_y = sy; tap_pressed = 1; pump(2); tap_pressed = 0; pump(2);
        RT_INFO();
        RT_CHECK(idx == built - 1, "knob at the last frame (%d of 0..%d)", idx, built - 1);

        /* 3) a tap on the map: play (the slider paused it), the flash shows and fades */
        fprintf(stderr, "[radar-test] 3: tap on the map\n");
        RT_INFO();
        RT_CHECK(!playing && fop == 0, "paused, no flash yet (opa %d)", fop);
        tap_x = mx; tap_y = my; tap_pressed = 1; pump(3); tap_pressed = 0; pump(3);   /* (the input device is read every 30 ms) */
        int peak = 0, p = 0;
        for (int n = 0; n < 30; n++) { pump(1); RT_INFO(); p = playing; if (fop > peak) peak = fop; }
        RT_CHECK(p == 1, "the tap started playing");
        RT_CHECK(peak >= 100, "the flash showed (peak opacity %d of 255)", peak);
        for (int n = 0; n < 80; n++) pump(1);                       /* > 1 s */
        RT_INFO();
        RT_CHECK(fop == 0, "the flash faded out again (opa %d)", fop);
        /* and a tap again: pause, flash again */
        tap_x = mx; tap_y = my; tap_pressed = 1; pump(3); tap_pressed = 0; pump(3);   /* (the input device is read every 30 ms) */
        peak = 0;
        for (int n = 0; n < 30; n++) { pump(1); RT_INFO(); p = playing; if (fop > peak) peak = fop; }
        RT_CHECK(p == 0, "a second tap paused");
        RT_CHECK(peak >= 100, "the flash showed again (peak opacity %d)", peak);

        /* 4) a still picture on disk (the home tile left it), then the full GIF: the 3 old
         *    frames must not loop until everything is built. The new frames take over as
         *    soon as the first one is ready and the slider has its full length from then on. */
        fprintf(stderr, "[radar-test] 4: still GIF first, the full GIF follows\n");
        {
            extern void screen_forecast_test_places(int *, int *, int *);
            const char * full = "/tmp/toonui_radar_test_full.gif", * still = "/tmp/toonui_radar_test_still.gif";
            snprintf(cmd, sizeof cmd, "cp '%s' %s", gif, full);
            if (system(cmd) != 0) return 2;
            rt_gif_head(full, still, RADAR_STILL_FRAMES);
            ui_pop(); pump(20);
            snprintf(cmd, sizeof cmd, "cp %s " WEATHER_RADAR_FILE ".tmp && mv " WEATHER_RADAR_FILE ".tmp " WEATHER_RADAR_FILE, still);
            if (system(cmd) != 0) return 2;
            ui_push(screen_forecast_create());
            int pl = 0, mx2 = 0, ld = 1;
            for (int n = 0; n < 20000; n++) { pump(1); screen_forecast_test_places(&pl, &mx2, &ld); if (!ld) break; }
            RT_INFO();
            RT_CHECK(!ld && built == RADAR_STILL_FRAMES && pl == RADAR_STILL_FRAMES, "the still GIF on show (%d frames, %d places)", built, pl);
            snprintf(cmd, sizeof cmd, "cp %s " WEATHER_RADAR_FILE ".tmp && mv " WEATHER_RADAR_FILE ".tmp " WEATHER_RADAR_FILE, full);
            if (system(cmd) != 0) return 2;
            int grew = 0, longest_old = 0, old_run = 0;
            for (int n = 0; n < 30000; n++) {
                pump(1);
                screen_forecast_test_places(&pl, &mx2, &ld);
                RT_INFO();
                if (ld && built >= 1 && built < RADAR_FRAMES - 1 && pl > RADAR_STILL_FRAMES) grew = 1;
                if (ld && pl == RADAR_STILL_FRAMES) { if (++old_run > longest_old) longest_old = old_run; } else old_run = 0;
                if (!ld && built > RADAR_STILL_FRAMES) break;
            }
            RT_CHECK(grew, "while the full GIF is built the set grows: slider has %d places, not %d", pl, RADAR_STILL_FRAMES);
            RT_CHECK(!ld && built > RADAR_STILL_FRAMES, "the full GIF ends up on show (%d frames)", built);
            RT_CHECK(longest_old < 600, "the old 3 frames did not wait for the whole build (%d pumps)", longest_old);
        }

        /* 5) a conversion that stops early (out of memory after 4 frames): a short set, and it is
         *    built again, from the start, until it is complete */
        fprintf(stderr, "[radar-test] 5: a conversion that stops early is built again\n");
        {
            extern void screen_forecast_test_places(int *, int *, int *);
            extern int screen_forecast_test_retries(void);
            ui_pop(); pump(20);
            setenv("TOONUI_RADAR_FAIL_AFTER", "4", 1);
            snprintf(cmd, sizeof cmd, "cp '%s' " WEATHER_RADAR_FILE ".tmp && mv " WEATHER_RADAR_FILE ".tmp " WEATHER_RADAR_FILE, gif);
            if (system(cmd) != 0) return 2;
            ui_push(screen_forecast_create());
            int pl = 0, mx2 = 0, ld = 1, seen4 = 0;
            /* The retry starts in the same step that puts the short set on show, so on a slow
             * runner (ASan in CI) it may reach frame 4 again before this loop sees the short set.
             * The "out of memory" goes away as soon as the first retry has started; a retry that
             * had already passed that point fails once more and the next one completes. */
            for (int n = 0; n < 20000; n++) {
                pump(1); screen_forecast_test_places(&pl, &mx2, &ld); RT_INFO();
                if (!ld && built == 4) seen4 = 1;
                if (screen_forecast_test_retries() >= 1) { unsetenv("TOONUI_RADAR_FAIL_AFTER"); break; }
            }
            unsetenv("TOONUI_RADAR_FAIL_AFTER");
            RT_CHECK(seen4 || screen_forecast_test_retries() >= 1, "the short set of 4 frames made it try again (%d built, %d tries)", built, screen_forecast_test_retries());
            for (int n = 0; n < 30000; n++) { pump(1); screen_forecast_test_places(&pl, &mx2, &ld); RT_INFO(); if (!ld && built > 4) break; }
            RT_CHECK(!ld && built > 4, "built again, complete now (%d frames)", built);
            RT_CHECK(screen_forecast_test_retries() >= 1 && screen_forecast_test_retries() <= 2,
                     "complete within the tries allowed (%d of 2)", screen_forecast_test_retries());
            /* and a conversion that keeps failing is given up after RADAR_RETRY_MAX tries */
            ui_pop(); pump(20);
            setenv("TOONUI_RADAR_FAIL_AFTER", "4", 1);
            snprintf(cmd, sizeof cmd, "cp '%s' " WEATHER_RADAR_FILE ".tmp && mv " WEATHER_RADAR_FILE ".tmp " WEATHER_RADAR_FILE, gif);
            if (system(cmd) != 0) return 2;
            ui_push(screen_forecast_create());
            for (int n = 0; n < 40000; n++) pump(1);
            RT_INFO();
            screen_forecast_test_places(&pl, &mx2, &ld);
            RT_CHECK(!ld && built == 4 && screen_forecast_test_retries() == 2, "gave up after 2 tries (%d frames, %d tries)", built, screen_forecast_test_retries());
            unsetenv("TOONUI_RADAR_FAIL_AFTER");
        }


        /* 6) the first frame while the GIF is still coming in: an empty map shows the
         *    spinner; once frame 0 is complete in WEATHER_RADAR_PART it is on show (the
         *    slider keeps its full length); the whole GIF then takes over */
        fprintf(stderr, "[radar-test] 6: the first frame while the GIF comes in\n");
        {
            extern void screen_forecast_test_places(int *, int *, int *);
            extern int screen_forecast_test_spinner(void);
            extern int screen_forecast_test_head(void);
            ui_pop(); pump(20);
            unlink(WEATHER_RADAR_FILE);
            unlink(WEATHER_RADAR_PART);
            static unsigned char gd[4 << 20];
            FILE * g = fopen(gif, "rb");
            long gn = g ? (long)fread(gd, 1, sizeof gd, g) : 0;
            if (g) fclose(g);
            long l1 = rp_gif_head_len(gd, gn, 1);
            weather_radar_test_fetching(1);
            FILE * part = fopen(WEATHER_RADAR_PART, "wb");
            fwrite(gd, 1, (size_t)(l1 - 1), part); fflush(part);       /* frame 0 not quite in */
            ui_push(screen_forecast_create());
            for (int n = 0; n < 200; n++) pump(1);
            RT_INFO();
            RT_CHECK(built == 0 && screen_forecast_test_spinner(), "frame 0 not complete: nothing shown, the spinner turns (%d built)", built);
            fwrite(gd + l1 - 1, 1, (size_t)(gn / 3 - (l1 - 1)), part); fflush(part);   /* a third of the GIF in */
            int pl = 0, mx2 = 0, ld = 1, head_seen = 0;
            for (int n = 0; n < 2000; n++) { pump(1); if (screen_forecast_test_head()) { head_seen = 1; break; } }
            RT_INFO();
            screen_forecast_test_places(&pl, &mx2, &ld);
            RT_CHECK(head_seen && built == 1 && pl == RADAR_FRAMES, "the first frame on show (%d built, %d places)", built, pl);
            RT_CHECK(!screen_forecast_test_spinner(), "the spinner is gone");
            fwrite(gd + gn / 3, 1, (size_t)(gn - gn / 3), part); fclose(part);
            rename(WEATHER_RADAR_PART, WEATHER_RADAR_FILE);
            weather_radar_test_fetching(0);
            for (int n = 0; n < 30000; n++) { pump(1); screen_forecast_test_places(&pl, &mx2, &ld); RT_INFO(); if (!ld && built > 1) break; }
            RT_CHECK(!ld && built == pl && built > RADAR_STILL_FRAMES && !screen_forecast_test_head(), "the whole GIF on show (%d frames)", built);
            RT_CHECK(!screen_forecast_test_spinner(), "no spinner with frames on show");
        }
        fprintf(stderr, fails ? "[radar-test] %d FAILED\n" : "[radar-test] all passed\n", fails);
        return fails ? 1 : 0;
    }

    /* radar-demand-test <radar.gif>: the radar GIF is only fetched while a
     * view shows it (weather.h). Checked by numbers (scripts/radar_demand_test.sh):
     *  A  which screens ask for it: the home tile only on page 1 with the home
     *     screen shown, the dim block only with the backlight on, the rain
     *     screen (moving), nothing on other screens / the black screen
     *  B  the fetch itself, on real file ages: nothing without a wish, at once
     *     when wanted and old or missing, a still GIF unless a moving one is
     *     wanted, upgrade still -> full, 5-minute back-off after a failure
     *  C  the cadence over simulated hours: every 5 minutes while on show,
     *     none while not, at once when it comes back on show
     * Uses /tmp/toonui_radar.gif and /tmp/toonui_radar_src*.gif. */
    /* home-switch-test: switch between the two homes back and forth (ui_apply_home_theme
     * frees the other one each time): the right home is on screen, nothing crashes (run it
     * under ASan: SIM_ASAN builds), also when a screen is pushed over home. */
    if (!strcmp(mode, "camera-button-test")) return sim_camera_button_test();   /* Toon 1 geometry only */
    if (!strcmp(mode, "home-switch-test")) {
        int fails = 0;
#define HS_CHECK(cond, ...) do { if (cond) fprintf(stderr, "  ok   " __VA_ARGS__); \
        else { fails++; fprintf(stderr, "  FAIL " __VA_ARGS__); } fputc('\n', stderr); } while (0)
        ui_init();
        pump(10);
        /* 2.4 s per round, so the refresh timers (1 s) and the tile updates run on the new
         * home after the other one was freed; every third round switches on the dim screen. */
        for (int round = 0; round < 20; round++) {
            int dim = (round % 3 == 2);
            if (dim) { ui_dim_now(); pump(60); ui_idle_tick(); }
            settings.home_theme = round % 2 ? 0 : 1;
            ui_apply_home_theme();
            pump(150);
            if (dim) { ui_wake_now(); ui_idle_tick(); pump(60); }   /* the main loop applies a wake in ui_idle_tick */
            lv_obj_t * want = settings.home_theme == 1 ? screen_home_stock_create() : screen_home_create();
            HS_CHECK(lv_scr_act() == want, "round %d: home %d is on screen%s", round, settings.home_theme,
                     dim ? " (switched while dimmed)" : "");
        }
        /* the old Toon style shows that the boiler heats, and the arrow points to the target (a forum user, 29 Dec 2026) */
        {
            extern int screen_home_stock_sim_heat(void);
            settings.home_theme = 1; settings.stock_big_indoor = 1; ui_apply_home_theme();
            float in = toon_state.indoor_temp, sp = toon_state.setpoint; int bo = toon_state.burner_on;
            toon_state.indoor_temp = 16.3f; toon_state.setpoint = 17.5f; toon_state.burner_on = 1; pump(250);
            HS_CHECK(screen_home_stock_sim_heat() == 3, "old Toon style, 16.3 to 17.5, burner on: the radiator is lit, the arrow points up");
            toon_state.setpoint = 16.0f; toon_state.burner_on = 0; pump(250);
            HS_CHECK(screen_home_stock_sim_heat() == 0, "16.3 to 16.0, burner off: grey, the arrow points down");
            toon_state.setpoint = 16.3f; toon_state.burner_on = 1; pump(250);
            HS_CHECK(screen_home_stock_sim_heat() == 5, "16.3 to 16.3, burner still on: lit, the arrow points to the right (as the Original Toon)");
            toon_state.indoor_temp = in; toon_state.setpoint = sp; toon_state.burner_on = bo;
        }
        /* a screen over home: the swap must not load the home over it (compared with the
         * pushed screen itself: asking for a home here would build the freed one again) */
        settings.home_theme = 1; ui_apply_home_theme(); pump(150);
        lv_obj_t * over = screen_thermostat_create();
        ui_push(over);
        pump(10);
        settings.home_theme = 0;
        ui_apply_home_theme();
        pump(150);
        HS_CHECK(lv_scr_act() == over, "a pushed screen stays on top of the swapped home");
        ui_pop();
        pump(10);
        HS_CHECK(lv_scr_act() == screen_home_create(), "back on the dark home after the pop");
        {   /* no value from the meter adapter yet: the text stays inside the Energie tile, and the watts are big again after it */
            extern const char * et_sim_big(int * fits);
            meter_state_t keep = meter_state; hw_state_t hk = hw_state; int es = settings.energy_source, f = 0, f2 = 0;
            settings.energy_source = 0; hw_state.connected_p1 = 0;
            meter_state.connected = 0; meter_state.last_flow_s = 0; pump(250);
            char t[64]; snprintf(t, sizeof t, "%s", et_sim_big(&f));
            HS_CHECK(!strcmp(t, tr("Initialiseren...", "Initializing...")) && f, "Energie tile: '%s' fits", t);
            {   /* a minute later and no adapter at all: it says so, and does not wait for ever */
                ma_info_t mk, none; ma_get_info(&mk); memset(&none, 0, sizeof none);
                ma_own_set_info(&none);
                setenv("SIM_UP_S", "61", 1); pump(250);
                snprintf(t, sizeof t, "%s", et_sim_big(&f));
                HS_CHECK(!strcmp(t, tr("Geen meter gekozen", "No meter selected")) && f, "Energie tile without an adapter: '%s' fits", t);
                ma_own_set_info(&mk); unsetenv("SIM_UP_S");
            }
            meter_state.last_flow_s = (long)time(NULL); meter_state.connected = 1; meter_state.power_w = 385; pump(250);
            snprintf(t, sizeof t, "%s", et_sim_big(&f2));
            HS_CHECK(!strcmp(t, "385 W") && f2, "Energie tile: '%s' after it", t);
            meter_state = keep; hw_state = hk; settings.energy_source = es;
        }
        fprintf(stderr, "[home-switch] %s\n", fails ? "FAILED" : "all passed");
        return fails ? 1 : 0;
    }
    if (!strcmp(mode, "updtest")) {      /* the Update screen: see ut_run() */
        ui_init();
        pump(10);
        return ut_run();
    }
    if (!strcmp(mode, "radar-demand-test")) {
        int fails = 0;
#define RD_CHECK(cond, ...) do { if (cond) fprintf(stderr, "  ok   " __VA_ARGS__); \
        else { fails++; fprintf(stderr, "  FAIL " __VA_ARGS__); } fputc('\n', stderr); } while (0)
        const char * gif = (argc > 2) ? argv[2] : "tests/fixtures/radar_test.gif";
        const char * src_full = "/tmp/toonui_radar_src.gif", * src_still = "/tmp/toonui_radar_src_still.gif";
        char cmd[512];
        snprintf(cmd, sizeof cmd, "cp '%s' %s", gif, src_full);
        if (system(cmd) != 0) { fprintf(stderr, "[radar-demand] cannot copy %s\n", gif); return 2; }
        /* the still GIF: the fixture cut after its RADAR_STILL_FRAMES frames, as
         * Buienradar sends it for forecast=1 */
        {
            FILE * in = fopen(src_full, "rb"), * out = fopen(src_still, "wb");
            if (!in || !out) { fprintf(stderr, "[radar-demand] cannot write %s\n", src_still); return 2; }
            static unsigned char b[4 << 20];
            size_t n = fread(b, 1, sizeof b, in), i = 13, end = 0;
            int frames = 0;
            if (b[10] & 0x80) i += 3u * (1u << ((b[10] & 7) + 1));
            while (i < n && frames < RADAR_STILL_FRAMES) {
                unsigned char c = b[i++];
                if (c == 0x2C) { unsigned char fl = b[i + 8]; i += 9; if (fl & 0x80) i += 3u * (1u << ((fl & 7) + 1)); i++; }
                else if (c == 0x21) i++;
                else break;
                while (i < n && b[i]) i += b[i] + 1u;
                i++;
                if (c == 0x2C) { frames++; end = i; }
            }
            fwrite(b, 1, end, out); fputc(0x3B, out);
            fclose(in); fclose(out);
        }
        RD_CHECK(weather_gif_frames(src_full) > RADAR_STILL_FRAMES && weather_gif_frames(src_still) == RADAR_STILL_FRAMES,
                 "fixtures: full GIF %d frames, still GIF %d frames", weather_gif_frames(src_full), weather_gif_frames(src_still));
        setenv("TOONUI_RADAR_SRC", src_full, 1);
        setenv("TOONUI_RADAR_SRC_STILL", src_still, 1);
        unlink(WEATHER_RADAR_FILE);

        /* ---- A: who asks ---- */
        settings.auto_dim_enabled = 0;
        settings.auto_home_enabled = 0;
        settings.dim_home_black = 0;
        settings.dim_sleep_away_black = 0;
        if (settings.dim_brightness <= 0) settings.dim_brightness = 80;
        settings.radar_tile_mode = 0;               /* still */
        settings.radar_dim_mode = 0;
        layout_reset_default();
        if (g_layout.count < LAYOUT_MAX_TILES)
            g_layout.tiles[g_layout.count++] = (layout_tile_t){ .type = LT_RADAR, .page = 0, .col = 0, .row = 0,
                                                                .w = 2, .h = 2, .visible = 1, .slot = -1 };
        dim_layout_load();
        g_dim_blocks[DB_RADAR].visible = 1;         /* (each dim screen is built once, then kept) */
#define RD_WANT(frames) (weather_radar_test_reset(), pump(frames), weather_radar_wanted())
        ui_init();
        int w = RD_WANT(100);
        fprintf(stderr, "[radar-demand] A: who asks for the radar (0 none, 1 still, 2 moving)\n");
        RD_CHECK(w == 1, "home screen with a still radar tile: %d", w);
        settings.radar_tile_mode = 1;
        w = RD_WANT(100);
        RD_CHECK(w == 2, "home screen with a moving radar tile: %d", w);
        settings.radar_tile_mode = 0;
        screen_home_force_page(1);
        w = RD_WANT(100);
        RD_CHECK(w == 0, "home on swipe page 2 (tile hidden): %d", w);
        screen_home_force_page(0);
        w = RD_WANT(100);
        RD_CHECK(w == 1, "back on page 1: %d", w);
        ui_push(screen_thermostat_create());
        w = RD_WANT(100);
        RD_CHECK(w == 0, "another screen over home: %d", w);
        ui_pop();
        w = RD_WANT(100);
        RD_CHECK(w == 1, "home again: %d", w);
        ui_dim_now();                               /* the dim screen with the radar block */
        w = RD_WANT(100);
        RD_CHECK(w == 1, "dim screen with a (still) radar block: %d", w);
        int keep = settings.dim_brightness;
        settings.dim_brightness = 0;
        w = RD_WANT(100);
        RD_CHECK(w == 0, "the same at dim brightness 0 (dark): %d", w);
        settings.dim_brightness = keep;
        ui_wake_now(); ui_idle_tick();
        settings.dim_home_black = 1;
        ui_dim_now();
        w = RD_WANT(100);
        RD_CHECK(w == 0, "black screen: %d", w);
        ui_wake_now(); ui_idle_tick();
        settings.dim_home_black = 0;
        ui_push(screen_forecast_create());
        w = RD_WANT(400);                           /* its refresh runs every 5 s */
        RD_CHECK(w == 2, "rain screen (radar view): %d", w);
        ui_pop();

        /* ---- B: the fetch, on real file ages ---- */
        fprintf(stderr, "[radar-demand] B: the fetch\n");
        int att0, got0, att, got, r;
        struct stat st;
        lv_obj_t * blank = lv_obj_create(NULL);     /* a screen with no radar: no wishes from the UI */
        lv_scr_load(blank);
        pump(5);
        weather_radar_test_reset();
        unlink(WEATHER_RADAR_FILE);
        weather_radar_test_counts(&att0, &got0);
        r = weather_radar_test_poll();
        weather_radar_test_counts(&att, &got);
        RD_CHECK(r == 0 && att == att0 && stat(WEATHER_RADAR_FILE, &st) != 0, "no wish, no GIF: no fetch (%d)", r);
        weather_radar_want(0, WEATHER_RADAR_WANT_UI_S);
        r = weather_radar_test_poll();
        RD_CHECK(r == 1 && weather_gif_frames(WEATHER_RADAR_FILE) == RADAR_STILL_FRAMES, "still view, no GIF: the still GIF at once (%d, %d frames)",
                 r, weather_gif_frames(WEATHER_RADAR_FILE));
        r = weather_radar_test_poll();
        RD_CHECK(r == 0, "fresh: no second fetch (%d)", r);
        weather_radar_want(1, WEATHER_RADAR_WANT_UI_S);
        r = weather_radar_test_poll();
        RD_CHECK(r == 2 && weather_gif_frames(WEATHER_RADAR_FILE) > RADAR_STILL_FRAMES, "a moving view, still GIF on disk: the full GIF at once (%d)", r);
        r = weather_radar_test_poll();
        RD_CHECK(r == 0, "fresh full GIF: no fetch (%d)", r);
        struct utimbuf ub;
        ub.actime = ub.modtime = time(NULL) - WEATHER_RADAR_REFRESH_S - 1;
        utime(WEATHER_RADAR_FILE, &ub);
        r = weather_radar_test_poll();
        RD_CHECK(r == 2, "5 minutes old, still wanted: fetched again (%d)", r);
        utime(WEATHER_RADAR_FILE, &ub);
        weather_radar_test_reset();
        weather_radar_test_counts(&att0, &got0);
        r = weather_radar_test_poll();
        weather_radar_test_counts(&att, &got);
        RD_CHECK(r == 0 && att == att0, "old GIF but nothing shows it: no fetch (%d)", r);
        setenv("TOONUI_RADAR_SRC", "/nonexistent/radar.gif", 1);
        weather_radar_want(1, WEATHER_RADAR_WANT_UI_S);
        r = weather_radar_test_poll();
        RD_CHECK(r == -1, "a failing fetch reports -1 (%d)", r);
        weather_radar_test_counts(&att0, &got0);
        r = weather_radar_test_poll();
        weather_radar_test_counts(&att, &got);
        RD_CHECK(r == 0 && att == att0, "right after a failure: no new try (back-off) (%d)", r);
        setenv("TOONUI_RADAR_SRC", src_full, 1);
        RD_CHECK(weather_gif_frames(WEATHER_RADAR_FILE) > RADAR_STILL_FRAMES, "the failure left the old GIF in place");

        /* ---- C: the cadence over simulated hours (weather_radar_due) ---- */
        fprintf(stderr, "[radar-demand] C: cadence, simulated\n");
        {
            /* on show 08:00-08:20 (still), off until 10:00, on 10:00-10:01
             * (moving: the rain screen), off; a failure at 12:00 while on show
             * until 12:20 */
            long last = -100000, retry = 0, wu = 0, fu = 0;
            int full_on_disk = 0, n_a = 0, n_off = 0, n_b = 0, n_c = 0, first_b = -1;
            for (long t = 7 * 3600; t < 13 * 3600; t++) {
                int on = (t >= 8 * 3600 && t < 8 * 3600 + 20 * 60) || (t >= 10 * 3600 && t < 10 * 3600 + 60) ||
                         (t >= 12 * 3600 && t < 12 * 3600 + 20 * 60);
                int mv = t >= 10 * 3600 && t < 10 * 3600 + 60;
                if (on) { wu = t + WEATHER_RADAR_WANT_UI_S; if (mv) fu = t + WEATHER_RADAR_WANT_UI_S; }
                long age = last < -50000 ? -1 : t - last;
                int what = weather_radar_due(t, wu, fu, retry, age, full_on_disk);
                if (!what) continue;
                if (t == 12 * 3600) { retry = t + WEATHER_RADAR_REFRESH_S; n_c++; continue; }   /* fails */
                retry = 0; last = t; full_on_disk = what == 2;
                if (t < 8 * 3600 + 20 * 60 + 60) n_a++;
                else if (t < 10 * 3600) n_off++;
                else if (t < 12 * 3600) { n_b++; if (first_b < 0) first_b = (int)(t - 10 * 3600); }
                else n_c++;
            }
            RD_CHECK(n_a == 4 || n_a == 5, "20 minutes on show: %d fetches (every 5 min, the first at once)", n_a);
            RD_CHECK(n_off == 0, "off show for 1.5 h: %d fetches", n_off);
            RD_CHECK(n_b == 1 && first_b == 0, "back on show (moving): fetched at once (+%d s), %d fetch", first_b, n_b);
            RD_CHECK(n_c >= 4 && n_c <= 5, "20 minutes on show with a failure at the start: %d tries (retry after 5 min)", n_c);
        }
        fprintf(stderr, fails ? "[radar-demand] %d FAILED\n" : "[radar-demand] all passed\n", fails);
        return fails ? 1 : 0;
    }

    /* `toonui-sim fwbench [frames]`: fireworks with 1..4 bursts in the air at once. */
    if (!strcmp(mode, "fwbench")) {
        int frames = (argc > 2) ? atoi(argv[2]) : 400;
        ui_init();
        anim_overlay_init(); devoverlay_apply();
        pump(100);
        static uint64_t px_sum; static uint32_t refr_n, refr_ms;
        dd.monitor_cb = redrawstat_monitor;
        redrawstat_ptr(&px_sum, &refr_n, &refr_ms);
        for (int n = 1; n <= 4; n++) {
            anim_overlay_trigger_by_name("fireworks", 3600);
            for (int i = 0; i < 12; i++) { lv_tick_inc(ANIM_TICK_MS); lv_timer_handler(); }   /* let the trigger land */
            anim_overlay_fw_load(n);
            for (int i = 0; i < 80; i++) { lv_tick_inc(ANIM_TICK_MS); lv_timer_handler(); }
            px_sum = 0; refr_n = 0; refr_ms = 0;
            double total = 0, worst = 0; long act = 0;
            for (int i = 0; i < frames; i++) {
                lv_tick_inc(ANIM_TICK_MS);
                struct timespec a, b;
                clock_gettime(CLOCK_MONOTONIC, &a);
                lv_timer_handler();
                clock_gettime(CLOCK_MONOTONIC, &b);
                double ms = (b.tv_sec - a.tv_sec) * 1000.0 + (b.tv_nsec - a.tv_nsec) / 1e6;
                total += ms; if (ms > worst) worst = ms;
                act += anim_overlay_fw_active();
            }
            fprintf(stderr, "[fwbench] %d at once (avg in air %.2f): %.3f ms/tick avg, %.3f worst, %.0f px/tick\n",
                    n, (double)act / frames, total / frames, worst, (double)px_sum / frames);
            anim_overlay_stop();
            for (int i = 0; i < 30; i++) { lv_tick_inc(ANIM_TICK_MS); lv_timer_handler(); }
        }
        return 0;
    }

    /* Cost of each overlay effect: `toonui-sim animbench [frames]`.
     * Per effect: one tick (ANIM_TICK_MS of LVGL time, like the real timer) is
     * run through lv_timer_handler(), which steps the particles AND redraws.
     * Prints host ms per tick and the pixels redrawn per tick. Host ms are far
     * below a Toon 1's (~65x for full-screen work): compare effects, not
     * absolutes. The pixel count is device-independent. */
    if (!strcmp(mode, "animbench")) {
        int frames = (argc > 2) ? atoi(argv[2]) : 200;
        ui_init();
        anim_overlay_init(); devoverlay_apply();
        pump(100);
        static uint64_t px_sum; static uint32_t refr_n, refr_ms;
        dd.monitor_cb = redrawstat_monitor;
        redrawstat_ptr(&px_sum, &refr_n, &refr_ms);
        const char * names[] = { "none", "balloons", "confetti", "snow", "fireworks", "leaves", "hearts", "sint", "christmas", "easter", "kingsday", "balls", "blocks" };
        for (unsigned n = 0; n < sizeof names / sizeof names[0]; n++) {
            if (n) anim_overlay_trigger_by_name(names[n], (n == 1 || n == 8) ? 0 : 3600);   /* balloons and christmas as their day plays them: all day */
            for (int i = 0; i < 40; i++) { lv_tick_inc(ANIM_TICK_MS); lv_timer_handler(); }   /* warm up (frame caches) */
            px_sum = 0; refr_n = 0; refr_ms = 0;
            double total = 0, worst = 0;
            for (int i = 0; i < frames; i++) {
                lv_tick_inc(ANIM_TICK_MS);
                struct timespec a, b;
                clock_gettime(CLOCK_MONOTONIC, &a);
                lv_timer_handler();
                clock_gettime(CLOCK_MONOTONIC, &b);
                double ms = (b.tv_sec - a.tv_sec) * 1000.0 + (b.tv_nsec - a.tv_nsec) / 1e6;
                total += ms; if (ms > worst) worst = ms;
            }
            fprintf(stderr, "[animbench] %-10s %.3f ms/tick avg, %.3f worst, %.0f px/tick\n",
                    names[n], total / frames, worst, (double)px_sum / frames);
            if (n) { anim_overlay_stop(); for (int i = 0; i < 30; i++) { lv_tick_inc(ANIM_TICK_MS); lv_timer_handler(); } }
        }
        return 0;
    }


    /* `toonui-sim seasonal-test [out_dir]`: the seasonal effects with a fake calendar. */
    if (!strcmp(mode, "seasonal-test")) return seasonal_test((argc > 2) ? argv[2] : "/tmp/seasonal_test");

    /* `toonui-sim daycurve <out.ppm>`: mock-up of a day of power as a filled
     * curve (backlog #136). SIM_CURVE_USE / SIM_CURVE_PROD: getRrdData JSON of
     * elec_flow / elec_produ_flow 5min; SIM_CURVE_DAY: 0 the last 24 hours
     * (default), 1 the 24 before; SIM_CURVE_WIDE=1: full width instead of the
     * chart's size. */
    if (!strcmp(mode, "daycurve")) {
        const char * out = (argc > 2) ? argv[2] : "/tmp/sim_daycurve.ppm";
        ui_init();
        static hist_pt_t pts[800];
        static float use[SC_MAX_POINTS], prod[SC_MAX_POINTS];
        for (int i = 0; i < SC_MAX_POINTS; i++) use[i] = prod[i] = NAN;
        int back = getenv("SIM_CURVE_DAY") ? atoi(getenv("SIM_CURVE_DAY")) : 0;
        time_t nowt = time(NULL);
        long d0 = ((long)nowt - back * 86400L + 299) / 300 * 300 - 86400L;   /* the Uren window */
        const char * files[2] = { getenv("SIM_CURVE_USE"), getenv("SIM_CURVE_PROD") };
        float * dst[2] = { use, prod };
        for (int f = 0; f < 2; f++) {
            if (!files[f]) continue;
            FILE * fp = fopen(files[f], "rb");
            if (!fp) continue;
            static char body[65536];
            size_t got = fread(body, 1, sizeof body - 1, fp);
            fclose(fp);
            body[got] = 0;
            int n = hist_parse(body, pts, 800);
            for (int k = 0; k < n; k++) {
                long slot = (pts[k].ts - 300 - d0) / 300;          /* the bin's start */
                if (slot >= 0 && slot < SC_MAX_POINTS) dst[f][slot] = (float)pts[k].v;
            }
        }
        lv_obj_t * scr = lv_obj_create(NULL);
        lv_obj_set_style_bg_color(scr, lv_color_hex(THEME_BG), 0);
        lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_t * t = lv_label_create(scr);
        lv_label_set_text(t, back ? tr("Elektriciteit - gisteren", "Electricity - yesterday")
                                  : tr("Elektriciteit - vandaag", "Electricity - today"));
        lv_obj_set_style_text_font(t, SF(28), 0);
        lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_HI), 0);
        lv_obj_set_pos(t, SX(30), SY(30));
        int wide = getenv("SIM_CURVE_WIDE") && atoi(getenv("SIM_CURVE_WIDE"));
        lv_obj_t * c = sc_create(scr, wide ? SX(964) : SX(660), wide ? SY(420) : SY(280));
        if (wide) lv_obj_align(c, LV_ALIGN_TOP_LEFT, SX(30), SY(110));
        else lv_obj_align(c, LV_ALIGN_TOP_RIGHT, SX(-30), SY(250));
        sc_set(c, use, prod, SC_MAX_POINTS, 300, d0, back ? 0 : (long)nowt);
        lv_scr_load(scr);
        pump(30);
        dump_ppm(out);
        return 0;
    }

    if (!strcmp(mode, "anim")) {
        const char * effect_name = (argc > 2) ? argv[2] : "leaves";
        const char * out = (argc > 3) ? argv[3] : "/tmp/sim_anim.ppm";
        ui_init();
        anim_overlay_init(); devoverlay_apply();
        if (getenv("SIM_ANIM_SCREEN")) {                 /* SIM_ANIM_SCREEN=dim: play it over another screen */
            const char * sn = getenv("SIM_ANIM_SCREEN");
            for (int i = 0; i < N_SCREENS; i++)
                if (!strcmp(sn, SCREENS[i].name)) { if (SCREENS[i].prep) SCREENS[i].prep(); lv_obj_t * sc = SCREENS[i].fn(); if (sc) lv_scr_load(sc); pump(30); break; }
        }
        anim_overlay_trigger_by_name(effect_name, getenv("SIM_ANIM_SECS") ? atoi(getenv("SIM_ANIM_SECS")) : 25);   /* SIM_ANIM_SECS=0: all day, as the birthday plays it */
        /* SIM_ANIM_EVERY=k: a PPM every k frames (<out>-NNNN.ppm), for a GIF; SIM_ANIM_DIM_AT=n: dim at frame n */
        if (getenv("SIM_ANIM_EVERY")) {
            int every = atoi(getenv("SIM_ANIM_EVERY")), total = getenv("SIM_ANIM_FRAMES") ? atoi(getenv("SIM_ANIM_FRAMES")) : 40;
            int dim_at = getenv("SIM_ANIM_DIM_AT") ? atoi(getenv("SIM_ANIM_DIM_AT")) : -1;
            char fn[600];
            if (every < 1) every = 1;
            if (dim_at >= 0) settings.anim_dim_enabled = 1;     /* else nothing plays on the dim screen */
            if (getenv("SIM_SNOW_STICK")) anim_overlay_snow_stick(atoi(getenv("SIM_SNOW_STICK")));   /* 1: every landing dot stays (to see piles slide off) */
            for (int f = 0; f < total; f++) {
                if (f == dim_at) ui_dim_now();
                lv_tick_inc(ANIM_TICK_MS);
                lv_timer_handler();
                if (f % every == 0) { snprintf(fn, sizeof fn, "%s-%04d.ppm", out, f / every); dump_ppm(fn); }
            }
            fprintf(stderr, "[sim] anim %s -> %s-NNNN.ppm (%d)\n", effect_name, out, total / every);
            return 0;
        }
        pump(getenv("SIM_ANIM_FRAMES") ? atoi(getenv("SIM_ANIM_FRAMES")) : 40);   /* SIM_ANIM_FRAMES=n: let it run longer */
        dump_ppm(out);
        fprintf(stderr, "[sim] anim %s -> %s\n", effect_name, out);
        return 0;
    }

    /* single named screen, optionally followed by "x,y" taps to drive it */
    const char * out = (argc > 2) ? argv[2] : "/tmp/sim.ppm";
    create_fn fn = screen_home_create;
    for (int i = 0; i < N_SCREENS; i++)
        if (!strcmp(mode, SCREENS[i].name)) { fn = SCREENS[i].fn; if (SCREENS[i].prep) SCREENS[i].prep(); break; }
    if (!strcmp(mode, "dimgrid") || !strcmp(mode, "dim")) fn = sim_dim_create;   /* "dimgrid" = old name of "dim" */
    /* Homey as on the Toon (main.c): with enable_homey + homey_host in the
     * cfg (TOONUI_DATA_DIR) and HOMEY_SIM_KEY, e.g. against a local mock. */
    if (settings.enable_homey && settings.homey_host[0]) {
        homey_start();
        for (int w = 0; w < 50 && !homey_state.ndev; w++) usleep(100000);
        for (int w = 0; w < 20 && !homey_state.nflow; w++) usleep(100000);
    }
    /* Home Assistant the same way: enable_ha + ha_host in the cfg and
     * HA_SIM_TOKEN, against a local mock (devices from /mnt/data/ha_devices.conf). */
    if (settings.enable_ha && settings.ha_host[0] && getenv("HA_SIM_TOKEN")) {
        if (ha_start() != 0) fprintf(stderr, "[sim] ha_start failed\n");
        usleep(1500000);
    }
    /* Domoticz the same way: enable_domoticz + domoticz_host, a local mock. */
    if (settings.enable_domoticz && settings.domoticz_host[0]) {
        extern int domoticz_start(void);
        if (domoticz_start() != 0) fprintf(stderr, "[sim] domoticz_start failed\n");
        usleep(1500000);
    }
    /* Marketplace apps as on the Toon (/mnt/data/integrations/<id>/manifest.json);
     * SIM_INTEG_VALUE="<id>|<value>|<subtitle>" stands in for the app's tile post. */
    {
        extern int tile_slots_init(void);
        extern void tile_slots_set_value(const char *, const char *, const char *, const char *);
        tile_slots_init();
        const char * iv = getenv("SIM_INTEG_VALUE");
        if (iv) {
            char b[256], * v, * sub;
            snprintf(b, sizeof b, "%s", iv);
            v = strchr(b, '|');
            if (v) {
                *v++ = 0;
                sub = strchr(v, '|');
                if (sub) *sub++ = 0;
                tile_slots_set_value(b, v, sub ? sub : "", NULL);
            }
        }
    }
    lv_obj_t * scr = fn();
    if (scr) lv_scr_load(scr);
    else scr = lv_scr_act();       /* SCR_SELF_PUSH (ha_picker): fn pushed itself */
    pump(150);
    /* SIM_CHANGELOG=<file>: the update modal with that text as the release
     * notes of an available update (a beta Toon gets many releases' notes). */
    if (getenv("SIM_CHANGELOG")) {
        extern void update_modal_open(lv_obj_t * parent);
        FILE * cf = fopen(getenv("SIM_CHANGELOG"), "rb");
        if (cf) {
            size_t got = fread(g_update_state.changelog, 1, sizeof g_update_state.changelog - 1, cf);
            g_update_state.changelog[got] = 0;
            fclose(cf);
        }
        snprintf(g_update_state.latest_version, sizeof g_update_state.latest_version, "9.9.9");
        g_update_state.available = 1;
        update_modal_test_hooks(1, -1, 1);       /* no network check from the simulator */
        update_modal_open(scr);
        pump(150);
    }
    /* Steps: "x,y" tap; "scroll:<dy>" scrolls the biggest scroller (+ = down);
     * "kbtype:<text>" / "kbclear" type into / empty the textarea the on-screen
     * keyboard is bound to (what tapping its keys does); "shot:<file>" dumps
     * the screen mid-sequence. */
    int taps = 0;
    for (int a = 3; a < argc; a++) {
        int x, y;
        if (sscanf(argv[a], "%d,%d", &x, &y) == 2) { sim_tap(x, y); taps++; continue; }
        if (!strcmp(argv[a], "mapulse")) {     /* meteradapters: open the pulse step (SIM_MA mock) */
            extern void screen_meteradapters_sim_pulse(const char * uuid);
            screen_meteradapters_sim_pulse("a0835b8f-9b1e-439c-9f59-c96019142247");
            pump(20);
            continue;
        }
        if (!strcmp(argv[a], "csfull") || !strncmp(argv[a], "csset:", 6)) {   /* Klok Studio views */
            extern void cs_open_fullscreen(void);
            extern void cs_open_settings(int which);
            if (argv[a][2] == 'f') cs_open_fullscreen(); else cs_open_settings(atoi(argv[a] + 6));
            pump(30);
            continue;
        }
        if (!strncmp(argv[a], "wificonn:", 9)) {   /* wifi: open the password modal for <ssid> */
            extern void screen_wifi_sim_connect(const char * ssid);
            screen_wifi_sim_connect(argv[a] + 9);
            pump(20);
            continue;
        }
        if (!strncmp(argv[a], "scroll:", 7)) {
            lv_coord_t best = 0;
            lv_obj_t * sc = sb_find_scroller(lv_layer_top(), &best);   /* open modal first */
            if (!sc) { best = 0; sc = sb_find_scroller(lv_scr_act(), &best); }
            if (sc) lv_obj_scroll_by_bounded(sc, 0, -atoi(argv[a] + 7), LV_ANIM_OFF);
            pump(20);
            continue;
        }
        if (!strncmp(argv[a], "kbtype:", 7) || !strcmp(argv[a], "kbclear")) {
            lv_obj_t * kb = NULL;
            for (uint32_t i = 0; !kb && i < lv_obj_get_child_cnt(lv_layer_top()); i++) {
                lv_obj_t * c = lv_obj_get_child(lv_layer_top(), i);
                if (lv_obj_check_type(c, &lv_keyboard_class)) kb = c;
            }
            lv_obj_t * ta = kb ? lv_keyboard_get_textarea(kb) : NULL;
            if (!ta) { fprintf(stderr, "[sim] %s: no keyboard textarea\n", argv[a]); continue; }
            if (argv[a][2] == 'c') { while (lv_textarea_get_text(ta)[0]) { lv_textarea_set_cursor_pos(ta, LV_TEXTAREA_CURSOR_LAST); lv_textarea_del_char(ta); } }
            else lv_textarea_add_text(ta, argv[a] + 7);
            fprintf(stderr, "[sim] keyboard textarea now '%s'\n", lv_textarea_get_text(ta));
            pump(10);
            continue;
        }
        if (!strncmp(argv[a], "shot:", 5)) { pump(30); dump_ppm(argv[a] + 5); continue; }
        if (!strncmp(argv[a], "ble:", 4)) {      /* "ble:rename" / "ble:buttons" on the ble screen */
            extern void screen_ble_sim(const char * what);
            screen_ble_sim(argv[a] + 4);
            pump(20);
            continue;
        }
        /* "smodal:<name>": open a settings modal (venthomey, integrations) */
        if (!strncmp(argv[a], "smodal:", 7)) {
            extern void screen_settings_sim_modal(const char * which);
            screen_settings_sim_modal(argv[a] + 7);
            pump(20);
            continue;
        }
        /* "netstatus": a synthetic hcb_netcon status answer (WiFi screen status line) */
        if (!strcmp(argv[a], "netstatus")) {
            snprintf(netcon_response_buf, sizeof netcon_response_buf,
                "<action class=\"response\" uuid=\"x\"><GetWirelessNetworkInformationResponse>"
                "<SSID>Familie-de-Vries-Thuisnetwerk-2.4GHz</SSID><Link_Quality>82/100</Link_Quality>"
                "<ipAddress>192.168.178.123</ipAddress></GetWirelessNetworkInformationResponse></action>");
            netcon_response_ready = 1;
            pump(80);
            continue;
        }
        /* "netstatusg": connected to the second "Gasten" router of "netscan"
         * (two routers, one name), in hcb_netcon's own odd form of the address */
        if (!strcmp(argv[a], "netstatusg")) {
            snprintf(netcon_response_buf, sizeof netcon_response_buf,
                "<action class=\"response\" uuid=\"x\"><GetWirelessNetworkInformationResponse>"
                "<SSID>Gasten</SSID><Link_Quality>40/100</Link_Quality><ipAddress>192.168.178.124</ipAddress>"
                "<Connected_to_aa>bb:cc:00:00:02 (on wlan0)</Connected_to_aa>"
                "</GetWirelessNetworkInformationResponse></action>");
            netcon_response_ready = 1;
            pump(80);
            continue;
        }
        /* "netscan": a synthetic hcb_netcon scan answer (WiFi QR network picker) */
        if (!strcmp(argv[a], "netscan")) {
            snprintf(netcon_scan_buf, sizeof netcon_scan_buf,
                "<action class=\"response\" uuid=\"x\"><GetWirelessNetworksResponse>"
                "<WirelessNetwork><ESSID>Thuisnet</ESSID><Quality>82/100</Quality><Auth>WPA2</Auth></WirelessNetwork>"
                "<WirelessNetwork><Address>AA:BB:CC:00:00:01</Address><ESSID>Gasten</ESSID><Quality>78/100</Quality><Auth>WPA2</Auth></WirelessNetwork>"
                "<WirelessNetwork><ESSID>Buren-5G</ESSID><Quality>35/100</Quality><Auth>WPA2</Auth></WirelessNetwork>"
                "<WirelessNetwork><Address>AA:BB:CC:00:00:02</Address><ESSID>Gasten</ESSID><Quality>40/100</Quality><Auth>WPA2</Auth></WirelessNetwork>"
                "<WirelessNetwork><ESSID>Open Cafe</ESSID><Quality>20/100</Quality><Auth>OPEN</Auth></WirelessNetwork>"
                "</GetWirelessNetworksResponse></action>");
            netcon_scan_ready = 1;
            pump(80);
            continue;
        }
        /* "drag:x1,y1,x2,y2": press, move in 12 steps, release (dials, sliders) */
        if (!strncmp(argv[a], "drag:", 5)) {
            int x1, y1, x2, y2;
            if (sscanf(argv[a] + 5, "%d,%d,%d,%d", &x1, &y1, &x2, &y2) == 4) {
                tap_x = x1; tap_y = y1; tap_pressed = 1; pump(5);
                for (int k = 1; k <= 12; k++) {
                    tap_x = x1 + (x2 - x1) * k / 12;
                    tap_y = y1 + (y2 - y1) * k / 12;
                    pump(3);
                }
                tap_pressed = 0; pump(10);
                taps++;
            }
            continue;
        }
        /* "hold:x,y": long press (~1 s) */
        if (!strncmp(argv[a], "hold:", 5)) {
            int hx, hy;
            if (sscanf(argv[a] + 5, "%d,%d", &hx, &hy) == 2) {
                tap_x = hx; tap_y = hy; tap_pressed = 1; pump(70);
                tap_pressed = 0; pump(25);
                taps++;
            }
            continue;
        }
        /* "film:<prefix>:<n>": n pictures, 30 ms apart in real time (the Toon's frame period), prefixNNN.ppm:
         * to look at an animation frame by frame (thermo_ring.c's swap) */
        if (!strncmp(argv[a], "film:", 5)) {
            char pre[200]; int n = 0;
            if (sscanf(argv[a] + 5, "%199[^:]:%d", pre, &n) == 2) {
                for (int i = 0; i < n; i++) {
                    char p[256]; snprintf(p, sizeof p, "%s%03d.ppm", pre, i);
                    lv_tick_inc(30); lv_timer_handler(); usleep(30000);
                    dump_ppm(p);
                }
            }
            continue;
        }
        /* "filmtap:<prefix>:<n>:<x>,<y>": press and release there, then film n pictures at once */
        if (!strncmp(argv[a], "filmtap:", 8)) {
            char pre[200]; int n = 0, fx = 0, fy = 0;
            if (sscanf(argv[a] + 8, "%199[^:]:%d:%d,%d", pre, &n, &fx, &fy) == 4) {
                tap_x = fx; tap_y = fy; tap_pressed = 1; pump(3); tap_pressed = 0; lv_timer_handler(); lv_tick_inc(2);
                for (int i = 0; i < n; i++) {
                    char p[256]; snprintf(p, sizeof p, "%s%03d.ppm", pre, i);
                    lv_tick_inc(30); lv_timer_handler(); usleep(30000);
                    dump_ppm(p);
                }
                taps++;
            }
            continue;
        }
        /* "wait:<ms>": keep the UI running that long (background fetches) */
        if (!strncmp(argv[a], "wait:", 5)) {
            for (int ms = atoi(argv[a] + 5); ms > 0; ms -= 20) { lv_timer_handler(); lv_tick_inc(20); usleep(20000); ep_tick(); }
            continue;
        }
    }
    pump(60);
    /* SIM_PREHEAT_LATE=1: pre-heating starts AFTER the screen was built, as on
     * a device — exercises the screen's refresh path, not just its create path. */
    if (getenv("SIM_PREHEAT_LATE")) {
        toon_state.preheating_enabled = 1;
        toon_state.preheating_active  = 1;
        toon_state.burner_on          = 1;
        toon_state.next_setpoint      = 20.5f;
        toon_state.next_time          = (int)time(NULL) + 95 * 60;
        for (int ms = 1500; ms > 0; ms -= 20) { lv_timer_handler(); lv_tick_inc(20); }
    }
    dump_ppm(out);
    if (getenv("SIM_CHECK")) {                 /* layout check of what is on screen now */
        const char * nm = getenv("SIM_CHECK_NAME") ? getenv("SIM_CHECK_NAME") : mode;
        sim_check(lv_scr_act(), nm);
    }
    fprintf(stderr, "[sim] %s (%d taps) -> %s  (%dx%d)\n", mode, taps, out, DISP_HOR, DISP_VER);
    { unsigned st, tk; wxicon_stats(&st, &tk); fprintf(stderr, "[wxicon] %u animations started in %u s\n", st, tk); }
    return 0;
}
