/* The example of plugin-sdk/: a house with the weather of now. The sky follows the sun and the weather, the chimney
 * smokes while the boiler burns, rain and snow fall, and the bin shows the next collection. On the dim screen it is the same
 * house at night, without the sky and the grass.
 *
 * What to copy from it:
 *   - everything that moves is an object of its own, and small: LVGL then draws only that bit of the screen again;
 *   - not too many of them (here at most 12): LVGL remembers 32 changed bits, with more it draws the whole screen;
 *   - update() changes what the data changes, tick() only moves things. */
#include "ft_tile_api.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DROPS 9
#define PUFFS 3

typedef struct {
    const ft_host_t * host;
    lv_obj_t * sky, * sun, * cloud[2][3], * house, * window[2], * puff[PUFFS], * drop[DROPS], * temp, * say, * bin, * lid, * bin_text;
    int w, h, ground;                        /* ground: y of the grass */
    int hx, hy, hw, hh;                      /* the walls of the house */
    int dim;                                 /* the block of the dim screen */
    int burns, falls;                        /* the chimney smokes; 0 dry, 1 rain, 2 snow */
    float smoke, fall, wind;                 /* how far they are */
    int x[DROPS], y[DROPS];
} scene_t;

static lv_obj_t * box(lv_obj_t * p, int x, int y, int w, int h, uint32_t c, int r) {
    lv_obj_t * o = lv_obj_create(p);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_color(o, lv_color_hex(c), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(o, r, 0);
    return o;
}
static lv_obj_t * text(scene_t * s, lv_obj_t * p, int px) {
    lv_obj_t * l = lv_label_create(p);
    lv_obj_set_style_text_font(l, s->host->font(px), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(0xffffff), 0);
    lv_label_set_text(l, "");
    return l;
}
static void hide(lv_obj_t * o, int yes) { if (yes) lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN); else lv_obj_clear_flag(o, LV_OBJ_FLAG_HIDDEN); }

/* The roof and the chimney: drawn by hand, as an example of that too */
static void on_house_draw(lv_event_t * e) {
    lv_obj_t * o = lv_event_get_target(e);
    const scene_t * s = lv_event_get_user_data(e);
    lv_draw_ctx_t * d = lv_event_get_draw_ctx(e);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    const int w = lv_area_get_width(&a), h = lv_area_get_height(&a), roof = h * 2 / 5;
    lv_draw_rect_dsc_t r;
    lv_draw_rect_dsc_init(&r);
    r.bg_color = lv_color_hex(0x7a4a3a);                         /* chimney */
    lv_area_t c = { a.x1 + w * 68 / 100, a.y1, a.x1 + w * 78 / 100, a.y1 + roof };
    lv_draw_rect(d, &r, &c);
    r.bg_color = lv_color_hex(s->dim ? 0x8c8474 : 0xe8dcc8);     /* walls; on the dim screen no large light areas */
    lv_area_t b = { a.x1 + w / 10, a.y1 + roof, a.x2 - w / 10, a.y2 };
    lv_draw_rect(d, &r, &b);
    r.bg_color = lv_color_hex(0x6a4030);                         /* door */
    lv_area_t k = { a.x1 + w * 44 / 100, a.y2 - h * 30 / 100, a.x1 + w * 57 / 100, a.y2 };
    lv_draw_rect(d, &r, &k);
    r.bg_color = lv_color_hex(s->dim ? 0x7a382e : 0xa8483a);     /* roof */
    lv_point_t p[3] = { { a.x1, a.y1 + roof }, { a.x1 + w / 2, a.y1 + h / 12 }, { a.x2, a.y1 + roof } };
    lv_draw_triangle(d, &r, p);
}

static void * make(const ft_tile_ctx_t * c, int dim) {
    scene_t * s = calloc(1, sizeof *s);
    if (!s) return NULL;
    s->host = c->host;
    s->dim = dim;
    s->w = c->w; s->h = c->h;
    s->ground = c->h * 80 / 100;
    s->sky = box(c->parent, 0, 0, c->w, s->ground, 0x4a90d0, 0);
    lv_obj_set_style_bg_grad_dir(s->sky, LV_GRAD_DIR_VER, 0);
    hide(s->sky, dim);                                          /* dim: the black, the theme or the photo of the user stays */
    int u = c->h < c->w ? c->h : c->w;                          /* everything follows the shortest side */
    s->sun = box(c->parent, c->w * 62 / 100, c->h * 10 / 100, u / 6, u / 6, 0xffdd55, LV_RADIUS_CIRCLE);
    for (int i = 0; i < 2; i++) {
        int x = c->w * (i ? 52 : 74) / 100, y = c->h * (i ? 24 : 16) / 100, k = u / (i ? 9 : 7);
        s->cloud[i][0] = box(c->parent, x, y + k / 3, k * 2, k * 2 / 3, 0xffffff, LV_RADIUS_CIRCLE);
        s->cloud[i][1] = box(c->parent, x + k / 3, y, k * 3 / 4, k * 3 / 4, 0xffffff, LV_RADIUS_CIRCLE);
        s->cloud[i][2] = box(c->parent, x + k * 9 / 10, y + k / 8, k * 2 / 3, k * 2 / 3, 0xffffff, LV_RADIUS_CIRCLE);
    }
    if (!dim) box(c->parent, 0, s->ground, c->w, c->h - s->ground, 0x4c8a4a, 0);
    else      box(c->parent, c->w * 3 / 100, s->ground + c->h * 5 / 100, c->w * 94 / 100, 2, 0x3c6a3a, 0);
    s->hw = u * 46 / 100; s->hh = u * 44 / 100;
    s->hx = c->w * 6 / 100; s->hy = s->ground + c->h * 5 / 100 - s->hh;
    for (int i = 0; i < PUFFS; i++) s->puff[i] = box(c->parent, 0, 0, u / 22 + i * u / 60, u / 22 + i * u / 60, 0xd8d8d8, LV_RADIUS_CIRCLE);
    s->house = lv_obj_create(c->parent);
    lv_obj_remove_style_all(s->house);
    lv_obj_set_pos(s->house, s->hx, s->hy);
    lv_obj_set_size(s->house, s->hw, s->hh);
    lv_obj_add_event_cb(s->house, on_house_draw, LV_EVENT_DRAW_MAIN, s);
    lv_obj_clear_flag(s->house, LV_OBJ_FLAG_CLICKABLE);         /* it has an event, so FreeToon does not do this for it */
    for (int i = 0; i < 2; i++) s->window[i] = box(c->parent, s->hx + s->hw * (i ? 66 : 20) / 100, s->hy + s->hh * 55 / 100, s->hw * 15 / 100, s->hh * 18 / 100, 0x88bbdd, 2);
    int bh = u * 15 / 100;
    s->bin = box(c->parent, c->w * 72 / 100, s->ground + c->h * 6 / 100 - bh, bh * 3 / 4, bh, 0x448844, 3);
    s->lid = box(c->parent, c->w * 72 / 100 - 2, s->ground + c->h * 6 / 100 - bh - 3, bh * 3 / 4 + 4, 5, 0x333333, 2);
    s->bin_text = text(s, c->parent, 14);
    for (int i = 0; i < DROPS; i++) {
        s->drop[i] = box(c->parent, 0, 0, 2, 8, 0xbbddff, 1);
        s->x[i] = (i * 37 + 11) % 100;                          /* spread, always the same way */
        s->y[i] = (i * 61 + 5) % 100;
    }
    s->temp = text(s, c->parent, c->cells_h >= 4 ? 48 : 28);
    lv_obj_align(s->temp, LV_ALIGN_TOP_LEFT, c->w * 4 / 100, c->h * 4 / 100);
    s->say = text(s, c->parent, 16);
    return s;
}
static void * create(const ft_tile_ctx_t * c) { return make(c, 0); }
static void * dim_create(const ft_tile_ctx_t * c) { return make(c, 1); }

static void weather(scene_t * s) {
    ft_weather_t w;
    s->host->weather(&w, sizeof w);
    char k = w.valid && w.icon[0] ? (char)(w.icon[0] | 32) : 'b';
    int clear = k == 'a', grey = strchr("cdfghimnopqstuvw", k) != NULL, snow = strchr("ituvw", k) != NULL;
    int wet = isnan(w.rain_mm_h) ? strchr("fghmqs", k) != NULL : w.rain_mm_h > 0;
    s->falls = snow ? 2 : wet ? 1 : 0;
    s->wind = w.wind_bft > 0 ? (float)w.wind_bft / 4 * (w.wind_deg >= 180 ? 1 : -1) : 0;
    uint32_t top = !w.is_day ? 0x0a1230 : grey ? 0x6c7a88 : 0x3a86d0, low = !w.is_day ? 0x2a3560 : grey ? 0xa8b4be : 0xa8d4f4;
    lv_obj_set_style_bg_color(s->sky, lv_color_hex(top), 0);
    lv_obj_set_style_bg_grad_color(s->sky, lv_color_hex(low), 0);
    lv_obj_set_style_bg_color(s->sun, lv_color_hex(w.is_day ? 0xffdd55 : 0xe8ecf4), 0);
    hide(s->sun, grey);
    if (s->dim) w.is_day = 0;                                    /* the clouds dark, a light behind the windows */
    for (int i = 0; i < 2; i++)
        for (int j = 0; j < 3; j++) {
            hide(s->cloud[i][j], clear);
            lv_obj_set_style_bg_color(s->cloud[i][j], lv_color_hex(!w.is_day ? 0x56607c : grey ? 0xd0d6dc : 0xffffff), 0);
        }
    for (int i = 0; i < 2; i++) lv_obj_set_style_bg_color(s->window[i], lv_color_hex(w.is_day ? 0x88bbdd : 0xffd070), 0);
    for (int i = 0; i < DROPS; i++) {
        hide(s->drop[i], !s->falls);
        lv_obj_set_size(s->drop[i], s->falls == 2 ? 4 : 2, s->falls == 2 ? 4 : 10);
        lv_obj_set_style_bg_color(s->drop[i], lv_color_hex(s->falls == 2 ? 0xffffff : 0xbbddff), 0);
    }
    char b[32];
    if (isnan(w.temp_c)) snprintf(b, sizeof b, "--");
    else snprintf(b, sizeof b, "%.1f°", (double)w.temp_c);
    lv_label_set_text(s->temp, b);
}

static void update(void * self, uint32_t changed) {
    scene_t * s = self;
    char b[120];
    if (changed & (FT_DATA_WEATHER | FT_DATA_CLOCK)) weather(s);
    if (changed & FT_DATA_THERMOSTAT) {
        ft_thermostat_t t;
        s->host->thermostat(&t, sizeof t);
        s->burns = t.burner_on || t.hot_water_on;
        for (int i = 0; i < PUFFS; i++) hide(s->puff[i], !s->burns);
        if (isnan(t.room_c)) b[0] = 0;
        else snprintf(b, sizeof b, s->host->tr("binnen %.1f°", "inside %.1f°"), (double)t.room_c);
        lv_label_set_text(s->say, b);
        lv_obj_align_to(s->say, s->temp, LV_ALIGN_OUT_BOTTOM_LEFT, 2, 2);
    }
    if (changed & (FT_DATA_WASTE | FT_DATA_CLOCK)) {
        ft_waste_t a;
        s->host->waste(&a, sizeof a);
        int none = a.days < 0;
        hide(s->bin, none); hide(s->lid, none); hide(s->bin_text, none);
        if (!none) {
            lv_obj_set_style_bg_color(s->bin, lv_color_hex(a.color), 0);
            if (a.days > 1) snprintf(b, sizeof b, s->host->tr("%s over %d dagen", "%s in %d days"), a.kinds, (int)a.days);
            else snprintf(b, sizeof b, "%s %s", a.kinds, a.days ? s->host->tr("morgen", "tomorrow") : s->host->tr("vandaag", "today"));
            lv_label_set_text(s->bin_text, b);
            lv_obj_align(s->bin_text, LV_ALIGN_BOTTOM_LEFT, s->w * 4 / 100, -s->h * 3 / 100);   /* not at the right: on a whole page the dots of the pages are there */
        }
    }
}

static void tick(void * self, uint32_t ms) {
    scene_t * s = self;
    if (s->burns) {
        s->smoke += (float)ms / 3000;
        if (s->smoke >= 1) s->smoke -= 1;
        for (int i = 0; i < PUFFS; i++) {
            float f = s->smoke + (float)i / PUFFS;               /* 0 in the chimney, 1 high up */
            if (f >= 1) f -= 1;
            int size = lv_obj_get_width(s->puff[i]);
            lv_obj_set_pos(s->puff[i], (int)((float)s->hx + (float)s->hw * 0.73f - (float)size / 2 + f * f * s->wind * (float)s->w / 20),
                           (int)((float)s->hy - f * (float)s->h * 0.22f));
            lv_obj_set_style_bg_opa(s->puff[i], (lv_opa_t)(200 * (1 - f)), 0);
        }
    }
    if (s->falls) {
        s->fall += (float)ms / (s->falls == 2 ? 6000 : 900);      /* one time down */
        if (s->fall >= 100) s->fall -= 100;
        for (int i = 0; i < DROPS; i++) {
            float f = s->fall + (float)s->y[i] / 100;
            f -= (float)(int)f;
            lv_obj_set_pos(s->drop[i], (int)((float)(s->x[i] * s->w) / 100 + f * s->wind * 20), (int)(f * (float)s->ground));
        }
    }
}

static void tap(void * self) { ((scene_t *)self)->host->open("voorbeeldweer", FT_OPEN_WEATHER); }
static void destroy(void * self) { free(self); }

FT_TILE_PLUGIN = {
    FT_TILE_PLUGIN_HEAD,
    .id = "voorbeeldweer",
    .min_w = 3, .min_h = 3,
    .create = create, .update = update, .tick = tick, .tap = tap, .destroy = destroy,
};
FT_DIM_PLUGIN = {
    FT_TILE_PLUGIN_HEAD,
    .id = "voorbeeldweer",
    .min_w = 3, .min_h = 3,
    .create = dim_create, .update = update, .tick = tick, .destroy = destroy,
};
