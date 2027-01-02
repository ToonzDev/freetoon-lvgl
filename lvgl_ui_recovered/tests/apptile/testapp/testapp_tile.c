/* The app of scripts/app_tile_test.sh: counts its calls in its own settings file, and crashes where TESTAPP_CRASH says. */
#include "ft_tile_api.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { const ft_host_t * host; lv_obj_t * box; int ticks; } self_t;
static void put(const ft_host_t * h, const char * k, int v) { char b[16]; snprintf(b, sizeof b, "%d", v); h->cfg_set("testapp", k, b); }
static void more(const ft_host_t * h, const char * k) { char b[16]; h->cfg_get("testapp", k, b, sizeof b); put(h, k, atoi(b) + 1); }
static void crash(const char * where) {
    const char * w = getenv("TESTAPP_CRASH");
    if (w && !strcmp(w, where)) *(volatile int *)8 = 1;
}
static void late(lv_timer_t * t) { (void)t; crash("timer"); }        /* against the rules: for the address check of the guard */
static void on_draw(lv_event_t * e) { (void)e; crash("draw"); }

static void * create(const ft_tile_ctx_t * c) {
    self_t * s = calloc(1, sizeof *s);
    s->host = c->host;
    s->box = lv_obj_create(c->parent);
    lv_obj_set_size(s->box, 40, 40);
    lv_obj_center(s->box);
    lv_obj_add_event_cb(s->box, on_draw, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_clear_flag(s->box, LV_OBJ_FLAG_CLICKABLE);
    put(s->host, "w", c->w); put(s->host, "cells_w", c->cells_w); put(s->host, "cells_h", c->cells_h); put(s->host, "corner", c->corner_w);
    more(s->host, "created");
    if (getenv("TESTAPP_CRASH") && !strcmp(getenv("TESTAPP_CRASH"), "timer")) lv_timer_create(late, 100, NULL);
    crash("create");
    return s;
}
static void update(void * self, uint32_t bits) {
    self_t * s = self;
    ft_thermostat_t t;
    memset(&t, 0x5a, sizeof t);                          /* as an app of an older FreeToon, whose struct ended here */
    s->host->thermostat(&t, offsetof(ft_thermostat_t, setpoint_c));
    put(s->host, "short", t.size == offsetof(ft_thermostat_t, setpoint_c) && *(unsigned char *)&t.setpoint_c == 0x5a);
    s->host->thermostat(&t, sizeof t);
    put(s->host, "bits", (int)(bits & 0x7fffffff)); more(s->host, "updates");
    put(s->host, "setpoint10", (int)lroundf(t.setpoint_c * 10));
}
static void tick(void * self, uint32_t ms) { self_t * s = self; (void)ms; lv_obj_set_x(s->box, ++s->ticks % 30); more(s->host, "ticks"); crash("tick"); }
static void show(void * self, int on) { put(((self_t *)self)->host, "shown", on); }
static void tap(void * self) { crash("tap"); more(((self_t *)self)->host, "taps"); ((self_t *)self)->host->open("testapp", FT_OPEN_THERMOSTAT); }
static void destroy(void * self) { more(((self_t *)self)->host, "destroyed"); free(self); }
/* the block for the dim screen: counts as the tile does, with "dim_" before it */
typedef struct { const ft_host_t * host; lv_obj_t * box; int ticks; } dim_t;
static void * dim_create(const ft_tile_ctx_t * c) {
    dim_t * s = calloc(1, sizeof *s);
    s->host = c->host;
    s->box = lv_btn_create(c->parent);                   /* a button: on the dim screen it may not take the tap */
    lv_obj_set_size(s->box, c->w - 4, c->h - 4);
    lv_obj_center(s->box);
    put(s->host, "dim_w", c->w); put(s->host, "dim_cells", c->cells_w * 100 + c->cells_h);
    put(s->host, "dim_text", s->host->color(FT_COLOR_TEXT) == 0xffffff && !s->host->light_mode()); put(s->host, "dim_back", (int)s->host->color(FT_COLOR_SCREEN));
    more(s->host, "dim_created");
    crash("dim");
    return s;
}
static void dim_update(void * self, uint32_t bits) { put(((dim_t *)self)->host, "dim_bits", (int)(bits & 0x7fffffff)); }
static void dim_tick(void * self, uint32_t ms) { dim_t * s = self; (void)ms; lv_obj_set_x(s->box, ++s->ticks % 3); more(s->host, "dim_ticks"); }
static void dim_show(void * self, int on) { put(((dim_t *)self)->host, "dim_shown", on); }
static void dim_destroy(void * self) { more(((dim_t *)self)->host, "dim_destroyed"); free(self); }
FT_DIM_PLUGIN = { FT_TILE_PLUGIN_HEAD, .id = "testapp", .min_w = 2, .min_h = 2,
    .create = dim_create, .update = dim_update, .tick = dim_tick, .show = dim_show, .destroy = dim_destroy };
FT_TILE_PLUGIN = { FT_TILE_PLUGIN_HEAD, .id = "testapp", .min_w = 2, .min_h = 2,
    .create = create, .update = update, .tick = tick, .show = show, .tap = tap, .destroy = destroy };
