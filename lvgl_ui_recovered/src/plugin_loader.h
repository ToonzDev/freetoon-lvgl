#pragma once
#include "lvgl.h"
#include "tile_slots.h"

/* Opens the detail screen for a marketplace integration via dynamic .so plugin
 * (/mnt/data/integrations/<id>/<id>_ui.<toon1|toon2>.so, <id>_ui.so or ui.so;
 * entry screen_create or <id>_screen_create). A plugin built against another
 * settings_t layout is refused (plugin_abi.h). Returns 1 on success (the
 * screen is pushed), 0 on failure. LVGL thread only. */
int plugin_screen_open(const integration_meta_t * meta);
