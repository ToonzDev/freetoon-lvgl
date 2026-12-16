/* wxicon.c: the layered, tinted weather icon and its animation scheduler (see wxicon.h). */
#include "wxicon.h"
#include "icons.h"
#include "settings.h"
#include "screens.h"
#include <stdlib.h>
#include <string.h>

#include "wxl_data.h"

/* What a layer does while it is animated. */
typedef enum { WA_NONE, WA_SUN, WA_SUNPC, WA_RAIN, WA_SNOW, WA_BOLT, WA_FOG } wa_t;

typedef struct { int used; int layer; uint32_t dark, light; int anim; } part_t;
typedef struct { part_t p[3]; } kind_t;             /* p[0] = back, p[1] = main, p[2] = front */

static part_t P(int layer, uint32_t dark, uint32_t light) {
    part_t p = { 1, layer, dark, light, WA_NONE };
    return p;
}
static part_t PA(int layer, uint32_t dark, uint32_t light, int anim) {
    part_t p = P(layer, dark, light);
    p.anim = anim;
    return p;
}

/* ---- animation ----
 * One timer, once a second (the dim screen already wakes once a second for its clock, so it costs
 * nothing extra there). Icons do NOT loop on their own: a small scheduler starts one animation at a time,
 * about one every 3 seconds on the whole screen, on a random icon that has rested long enough. So a strip
 * of rainy hours never falls in step, and a screen with a few icons stays quiet. An animation is a few
 * frames, one a second, and ends on the rest picture. While an icon rests nothing is touched and nothing
 * redraws. The lightning flash is quick, so it runs on its own 50 ms timer, and only while the screen
 * is not dimmed. */

#define TICK_MS  1000
#define FLASH_MS 50
#define BOLT_REST_OPA 200     /* the bolt rests a bit dimmer than a flash */

static wxicon_t * g_icons;           /* every icon that exists */
static lv_timer_t * g_timer, * g_flash_timer;
static uint32_t g_rng = 0x2545F491u;
static unsigned g_starts, g_ticks;     /* animations started, ticks seen (wxicon_stats) */

/* xorshift: the same every run in the simulator (its clock starts at 0) */
static uint32_t rnd(void) {
    g_rng ^= g_rng << 13; g_rng ^= g_rng >> 17; g_rng ^= g_rng << 5;
    return g_rng;
}

void wxicon_stats(unsigned * starts, unsigned * ticks) {
    if (starts) *starts = g_starts;
    if (ticks) *ticks = g_ticks;
}

static lv_obj_t * layer_obj(wxicon_t * w, int i) {
    return (w->kind[i] == WA_RAIN || w->kind[i] == WA_SNOW) ? w->drops : w->l[i];
}

/* every moving part back where it rests (the bolt rests a little dim, always: not only after its first flash) */
static void rest(wxicon_t * w) {
    for (int i = 0; i < 3; i++) {
        lv_obj_t * o = layer_obj(w, i);
        if (!o) continue;
        lv_obj_set_style_translate_x(o, 0, 0);
        lv_obj_set_style_translate_y(o, 0, 0);
        lv_obj_set_style_img_opa(o, w->kind[i] == WA_BOLT ? BOLT_REST_OPA : LV_OPA_COVER, 0);
        lv_img_set_angle(o, 0);
        lv_img_set_zoom(o, (uint16_t)w->zoom);
    }
    for (int j = 0; j < WXL_FOG_N; j++) if (w->fog[j]) lv_obj_set_style_translate_x(w->fog[j], 0, 0);
    w->flash = 0;
    for (int i = 0; i < 3; i++) w->last[i] = 0;     /* all resting */
}

/* the sun behind a cloud turns in place: each step is its own picture (the cut-away round the cloud stays put) */
static const int SUNPC[4] = { WL_SUN_PC, WL_SUN_PC1, WL_SUN_PC2, WL_SUN_PC3 };

/* How many frames a kind plays (one a second); the last one returns to the rest picture:
 * the sun turns 3 x 11.25 degrees (the 4th step, 45, is the rest picture again), rain and snow fall
 * 4 of 5 steps of a row, the mist 2, the bolt flashes once. */
static int steps_of(int kind) {
    switch (kind) {
        case WA_SUN: case WA_SUNPC: return 3;
        case WA_RAIN: case WA_SNOW: return 4;
        case WA_FOG:  return 2;
        case WA_BOLT: return 1;
        default:      return 0;
    }
}

#define START_ONE_IN  3      /* on average one animation starts every 3 seconds on the whole screen */
#define COOL_MIN      6      /* an icon rests at least this many seconds after it moved ... */
#define COOL_SPREAD   11     /* ... plus up to this many more, at random */

#define RAIN_ROW 26          /* rows of drops, in design units: gen_wx_layers.py RAIN_P / SNOW_P */
#define SNOW_ROW 32
#define FALL_STEPS 5

/* design units -> px at the size shown (80 design units = 1.15 x the icon size) */
static int units_px(const wxicon_t * w, int units_x_steps, int steps) { return units_x_steps * 23 * w->sz / (1600 * steps); }

/* Frame s (0 = the rest picture) of one layer. */
static void frame(wxicon_t * w, int i, int s) {
    lv_obj_t * o = layer_obj(w, i);
    int amp = w->sz / 40 > 0 ? w->sz / 40 : 1;       /* 1 px on a 40 px icon, 2 px on 80 */
    if (w->kind[i] == WA_BOLT) {                     /* the flash is on the flash timer, which ends on the rest opacity */
        if (s == 1 && !w->flash && !ui_is_dimmed()) w->flash = 1;
        return;
    }
    if (s == w->last[i]) return;                     /* the same picture as a second ago: leave it */
    w->last[i] = (signed char)s;
    switch (w->kind[i]) {
        case WA_SUN:
            lv_img_set_angle(o, (int16_t)(s * 1125 / 10));
            break;
        case WA_SUNPC:
            lv_img_set_src(o, w->set[SUNPC[s]]);
            break;
        case WA_RAIN:                                /* the rows fall, the lowest are cut off, the next comes out of the cloud */
            lv_obj_set_style_translate_y(o, units_px(w, RAIN_ROW * s, FALL_STEPS), 0);
            break;
        case WA_SNOW: {                              /* the same, and the flakes sway */
            static const int sway[5] = { 0, 1, -1, 1, -1 };
            lv_obj_set_style_translate_y(o, units_px(w, SNOW_ROW * s, FALL_STEPS), 0);
            lv_obj_set_style_translate_x(o, sway[s] * amp, 0);
            break;
        }
        case WA_FOG: {                               /* each line one step apart: they never line up */
            static const int a[4] = { 0, -1, 0, 1 };
            for (int j = 0; j < WXL_FOG_N; j++)
                if (w->fog[j]) lv_obj_set_style_translate_x(w->fog[j], s ? a[(s + j) % 4] * amp : 0, 0);
            break;
        }
        default: return;
    }
}

static void frames(wxicon_t * w, int s) {
    for (int i = 0; i < 3; i++) if (w->kind[i]) frame(w, i, s);
}

/* Visible now: no hidden parent, and on the screen that is showing (the dim screen is one too, and
 * when the screen is black nothing moves). */
static int showing(lv_obj_t * o) {
    lv_obj_t * top = o;
    for (lv_obj_t * p = o; p; p = lv_obj_get_parent(p)) {
        if (lv_obj_has_flag(p, LV_OBJ_FLAG_HIDDEN)) return 0;
        top = p;
    }
    return top == lv_scr_act();
}

/* The flash: bright, dark, bright, dark, bright, rest - six steps of 50 ms. Zoom grows a little
 * on the bright steps, like the bolt jumping. */
static void flash_cb(lv_timer_t * t) {
    static const struct { int opa, zoom; } S[6] = { { 255, 112 }, { 50, 100 }, { 255, 112 }, { 80, 100 }, { 255, 106 }, { BOLT_REST_OPA, 100 } };
    int active = 0;
    for (wxicon_t * w = g_icons; w; w = w->next) {
        if (!w->flash) continue;
        for (int i = 0; i < 3; i++) {
            if (w->kind[i] != WA_BOLT) continue;
            int s = w->flash - 1;
            lv_obj_set_style_img_opa(w->l[i], (lv_opa_t)S[s].opa, 0);
            lv_img_set_zoom(w->l[i], (uint16_t)(w->zoom * S[s].zoom / 100));
        }
        if (++w->flash > 6) w->flash = 0; else active = 1;
    }
    if (!active) lv_timer_pause(t);
}

static void start_flash(void) {
    if (!g_flash_timer) g_flash_timer = lv_timer_create(flash_cb, FLASH_MS, NULL);
    else lv_timer_resume(g_flash_timer);
    lv_timer_reset(g_flash_timer);
}

static void tick(lv_timer_t * t) {
    (void)t;
    g_ticks++;
    int dimmed = ui_is_dimmed();
    /* Off with the weather switch or the master "Animaties aan" switch: then everything is put
     * back to rest once. On the dim screen too, whatever "In dimstand" says (that switch is for
     * the overlay effects; the bolt does not flash while dimmed, see below). */
    int on = settings.weather_anim_enabled && settings.anim_enabled;
    wxicon_t * cand[64]; int n_cand = 0;
    for (wxicon_t * w = g_icons; w; w = w->next) {
        if (!on) {                                   /* switched off: put everything back once */
            if (w->moved) { rest(w); w->moved = 0; w->act = 0; }
            continue;
        }
        if (!w->steps || !showing(lv_obj_get_parent(w->l[0]))) continue;
        if (w->act) {                                /* playing: the next frame; after the last, the rest picture */
            w->act++;
            if (w->act > w->steps) {
                frames(w, 0); w->act = 0; w->moved = 0;
                w->cool = (unsigned char)(COOL_MIN + rnd() % COOL_SPREAD);
            } else frames(w, w->act);
            continue;
        }
        if (w->cool) { w->cool--; continue; }
        if (dimmed && w->has_bolt) continue;         /* no flash on the dim screen: do not spend a start on it */
        if (n_cand < 64) cand[n_cand++] = w;
    }
    if (n_cand && rnd() % START_ONE_IN == 0) {       /* start one, picked at random */
        wxicon_t * w = cand[rnd() % (uint32_t)n_cand];
        int was = w->flash;
        w->act = 1; w->moved = 1; g_starts++;
        frames(w, 1);
        if (!was && w->flash) start_flash();
    }
}

static void on_deleted(lv_event_t * e) {
    wxicon_t * w = lv_event_get_user_data(e);
    if (w->prev) w->prev->next = w->next; else g_icons = w->next;
    if (w->next) w->next->prev = w->prev;
    if (!g_icons) {
        if (g_timer) { lv_timer_del(g_timer); g_timer = NULL; }
        if (g_flash_timer) { lv_timer_del(g_flash_timer); g_flash_timer = NULL; }
    }
    free(w);
}

wxicon_t * wxicon_create(lv_obj_t * parent) {
    wxicon_t * w = calloc(1, sizeof *w);
    if (!w) return NULL;
    for (int i = 0; i < 3; i++) {
        w->l[i] = lv_img_create(parent);
        lv_obj_set_style_img_recolor_opa(w->l[i], 255, 0);
        lv_obj_clear_flag(w->l[i], LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(w->l[i], LV_OBJ_FLAG_HIDDEN);
    }
    lv_obj_add_event_cb(w->l[0], on_deleted, LV_EVENT_DELETE, w);
    w->next = g_icons;
    if (g_icons) g_icons->prev = w;
    g_icons = w;
    if (!g_timer) g_timer = lv_timer_create(tick, TICK_MS, NULL);
    return w;
}

static void hide_extras(wxicon_t * w) {
    if (w->clip) lv_obj_add_flag(w->clip, LV_OBJ_FLAG_HIDDEN);
    for (int j = 0; j < WXL_FOG_N; j++) if (w->fog[j]) lv_obj_add_flag(w->fog[j], LV_OBJ_FLAG_HIDDEN);
}

void wxicon_hide(wxicon_t * w) {
    if (!w) return;
    for (int i = 0; i < 3; i++) { lv_obj_add_flag(w->l[i], LV_OBJ_FLAG_HIDDEN); w->kind[i] = WA_NONE; }
    w->steps = 0; w->act = 0; w->has_bolt = 0;
    w->c_letter[0] = 0;
    hide_extras(w);
}

static uint32_t mix(uint32_t c, int pct) {           /* c moved pct % towards white */
    int r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
    r += (255 - r) * pct / 100; g += (255 - g) * pct / 100; b += (255 - b) * pct / 100;
    return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

/* The layers for a Buienradar icon letter ("a" clear, "b" partly cloudy, ...);
 * the letter doubled ("aa", "bb") is the night version: moon instead of sun. */
static kind_t pick(const char * l, int moon_layer) {
    kind_t k;
    memset(&k, 0, sizeof k);
    int night = l[0] && l[1] == l[0];
    switch (l[0]) {
        case 'a':
            k.p[1] = night ? P(moon_layer, 0xf3e6b0, 0xc9a227) : PA(WL_SUN, 0xffd24a, 0xf59e0b, WA_SUN);
            break;
        case 'b': case 'j': case 'o': case 'r':             /* partly cloudy: the sun / moon peeks out from behind the cloud */
            k.p[0] = night ? P(WL_MOON_PC, 0xf3e6b0, 0xc9a227) : PA(WL_SUN_PC, 0xffd24a, 0xf59e0b, WA_SUNPC);
            k.p[1] = P(WL_CLOUD_PC, 0xf4f7fb, 0x8d9bb3);
            break;
        case 'd': case 'n':                                 /* mist: four lines, drawn by place_fog */
            k.p[1] = PA(-1, 0x9aa6b3, 0x8a96a6, WA_FOG);
            break;
        case 'f': case 'k': case 'm':
            k.p[1] = P(WL_CLOUD_R, 0xc9d4e3, 0x7b8ba3);
            k.p[2] = PA(WL_DROPS_L, 0x6aa8ff, 0x3b82f6, WA_RAIN);
            break;
        case 'h': case 'l': case 'q':
            k.p[1] = P(WL_CLOUD_R, 0x93a5bd, 0x64748b);
            k.p[2] = PA(WL_DROPS_H, 0x3a78d6, 0x2563eb, WA_RAIN);
            break;
        case 'g': case 's':                                 /* thunder: the bolt hangs under the cloud */
            k.p[1] = P(WL_CLOUD_T, 0x8795a8, 0x64748b);
            k.p[2] = PA(WL_BOLT, 0xffc22e, 0xf59e0b, WA_BOLT);
            break;
        case 'i': case 't': case 'u': case 'v': case 'w':   /* snow: white flakes on a grey cloud */
            k.p[1] = P(WL_CLOUD_R, 0xffffff, 0xe6ebf2);
            k.p[2] = PA(WL_FLAKES, 0xffffff, 0xa9bbd0, WA_SNOW);
            break;
        default:                                            /* c, p and anything unknown: two clouds */
            k.p[1] = P(WL_CLOUD, 0xdfe6ef, 0x7b8ba3);
            break;
    }
    return k;
}

/* The rain / snow layer sits UNDER the cloud, in a box that is cut off at the bottom of the icon:
 * the drops come out of the cloud, fall and are gone. */
static void place_drops(wxicon_t * w, const lv_img_dsc_t * src, uint32_t c, int sz, int cx, int cy, int pw, int ph, int nat) {
    lv_obj_t * parent = lv_obj_get_parent(w->l[0]);
    if (!w->clip) {
        w->clip = lv_obj_create(parent);
        lv_obj_remove_style_all(w->clip);
        lv_obj_clear_flag(w->clip, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
        w->drops = lv_img_create(w->clip);
        lv_obj_set_style_img_recolor_opa(w->drops, 255, 0);
        lv_obj_clear_flag(w->drops, LV_OBJ_FLAG_CLICKABLE);
    }
    lv_obj_move_to_index(w->clip, (int32_t)lv_obj_get_index(w->l[0]));      /* behind every layer */
    int box = sz * 6 / 5, up = sz / 10;
    lv_obj_set_size(w->clip, box, box);
    lv_obj_align(w->clip, LV_ALIGN_CENTER, cx - pw / 2, cy - up - ph / 2);   /* the bottom is the bottom of the icon */
    lv_img_set_src(w->drops, src);
    lv_img_set_pivot(w->drops, nat / 2, nat / 2);
    lv_img_set_zoom(w->drops, (uint16_t)w->zoom);
    lv_obj_set_style_img_recolor(w->drops, lv_color_hex(c), 0);
    lv_obj_align(w->drops, LV_ALIGN_CENTER, 0, up);
    lv_obj_clear_flag(w->clip, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(w->drops, LV_OBJ_FLAG_HIDDEN);
}

/* The mist: four lines, each its own picture, so they can move one by one. */
static void place_fog(wxicon_t * w, int use_lg, uint32_t c, int sz, int cx, int cy, int pw, int ph) {
    lv_obj_t * parent = lv_obj_get_parent(w->l[0]);
    const lv_img_dsc_t * const * set = use_lg ? WXL_FOG_L : WXL_FOG_S;
    for (int j = 0; j < WXL_FOG_N; j++) {
        if (!w->fog[j]) {
            w->fog[j] = lv_img_create(parent);
            lv_obj_set_style_img_recolor_opa(w->fog[j], 255, 0);
            lv_obj_clear_flag(w->fog[j], LV_OBJ_FLAG_CLICKABLE);
        }
        lv_obj_t * o = w->fog[j];
        lv_img_set_src(o, set[j]);
        lv_img_set_pivot(o, set[j]->header.w / 2, set[j]->header.h / 2);
        lv_img_set_zoom(o, (uint16_t)w->zoom);
        lv_obj_set_style_img_recolor(o, lv_color_hex(c), 0);
        lv_obj_align(o, LV_ALIGN_CENTER, cx - pw / 2, cy - ph / 2 + (WXL_FOG_Y[j] - 40) * 23 * sz / 1600);
        lv_obj_clear_flag(o, LV_OBJ_FLAG_HIDDEN);
    }
}

void wxicon_set(wxicon_t * w, const char * letter, int sz, int cx, int cy, int pw, int ph, unsigned flags) {
    if (!w) return;
    if (!letter || !letter[0]) { wxicon_hide(w); return; }
    int moon = moon_phase_slot();
    if (w->c_letter[0] && !strcmp(w->c_letter, letter) && w->c_sz == sz && w->c_cx == cx && w->c_cy == cy
        && w->c_pw == pw && w->c_ph == ph && w->c_flags == flags && w->c_moon == moon)
        return;                                        /* unchanged: keep it as it is (and animating) */
    if (strlen(letter) < sizeof w->c_letter) {
        strcpy(w->c_letter, letter);
        w->c_sz = sz; w->c_cx = cx; w->c_cy = cy; w->c_pw = pw; w->c_ph = ph; w->c_flags = flags; w->c_moon = moon;
    } else {
        w->c_letter[0] = 0;
    }
    kind_t k = pick(letter, moon);        /* the moon phases are the first 8 layers, new .. waning crescent */
    int use_lg = sz > 44;
    const lv_img_dsc_t * const * set = use_lg ? WXL_L : WXL_S;
    int nat = use_lg ? 92 : 46;        /* the layers are drawn 15 % larger than the size they are shown at */
    int dsg = use_lg ? 80 : 40;
    w->sz = sz; w->zoom = sz * 256 / dsg; w->set = set;
    hide_extras(w);
    for (int i = 0; i < 3; i++) w->kind[i] = (unsigned char)k.p[i].anim;
    rest(w);
    for (int i = 0; i < 3; i++) {
        lv_obj_t * o = w->l[i];
        if (!k.p[i].used) { lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN); w->kind[i] = WA_NONE; continue; }
        uint32_t c = (flags & WXI_LIGHT) ? k.p[i].light : k.p[i].dark;
        if (flags & WXI_SOFT) c = mix(c, 35);
        if (k.p[i].anim == WA_FOG) { lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN); place_fog(w, use_lg, c, sz, cx, cy, pw, ph); continue; }
        if (k.p[i].anim == WA_RAIN || k.p[i].anim == WA_SNOW) {
            lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
            place_drops(w, set[k.p[i].layer], c, sz, cx, cy, pw, ph, nat);
            continue;
        }
        lv_img_set_src(o, set[k.p[i].layer]);
        lv_img_set_pivot(o, nat / 2, nat / 2);
        lv_obj_set_style_img_recolor(o, lv_color_hex(c), 0);
        lv_obj_align(o, LV_ALIGN_CENTER, cx - pw / 2, cy - ph / 2);
        lv_obj_clear_flag(o, LV_OBJ_FLAG_HIDDEN);
    }
    /* what moves, and when it first may start: not all at once (a screen full of icons rebuilt together) */
    w->steps = 0; w->has_bolt = 0; w->act = 0; w->moved = 0;
    for (int i = 0; i < 3; i++) {
        int n = steps_of(w->kind[i]);
        if (n > w->steps) w->steps = (unsigned char)n;
        if (w->kind[i] == WA_BOLT) w->has_bolt = 1;
    }
    w->cool = (unsigned char)(1 + rnd() % 12);
}

const lv_img_dsc_t * wxicon_flat_sun(void)   { return &wxl_flat_sun; }
const lv_img_dsc_t * wxicon_flat_cloud(void) { return &wxl_flat_cloud; }
