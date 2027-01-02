/* made for a newer FreeToon: FreeToon must refuse it. (-Woverride-init: on purpose) */
#include "ft_tile_api.h"
#include <stdlib.h>
static void * create(const ft_tile_ctx_t * c) { (void)c; abort(); }
static void destroy(void * self) { (void)self; }
#pragma GCC diagnostic ignored "-Woverride-init"
FT_TILE_PLUGIN = { FT_TILE_PLUGIN_HEAD, .api_version = 99, .id = "newapp", .create = create, .destroy = destroy };
