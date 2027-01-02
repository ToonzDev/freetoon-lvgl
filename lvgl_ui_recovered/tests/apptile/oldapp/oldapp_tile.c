/* made with another LVGL: FreeToon must refuse it. (-Woverride-init: on purpose) */
#include "ft_tile_api.h"
#include <stdlib.h>
static void * create(const ft_tile_ctx_t * c) { (void)c; abort(); }
static void destroy(void * self) { (void)self; }
#pragma GCC diagnostic ignored "-Woverride-init"
FT_TILE_PLUGIN = { FT_TILE_PLUGIN_HEAD, .sz_obj = 12, .id = "oldapp", .create = create, .destroy = destroy };
