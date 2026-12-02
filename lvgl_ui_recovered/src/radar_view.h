#ifndef TOON_RADAR_VIEW_H
#define TOON_RADAR_VIEW_H

#include "lvgl/lvgl.h"

/* The Buienradar radar map as a picture in a home tile (LT_RADAR) or a dim
 * block (DB_RADAR). weather.c fetches the GIF every 5 minutes; Buienradar's
 * map has 6 frames 10 minutes apart: 30 minutes back to 20 minutes ahead.
 *
 * The frames are converted to w x h screen images the way the forecast
 * screen does it (screen_forecast.c, #26): the GIF is decoded in a thread,
 * and each frame is scaled in strips on the UI thread, a step at a time, so
 * the screen stays responsive. A view only converts while its own screen is
 * on show; the frames stay between visits (a 4x4 tile: about 2.6 MB on a
 * Toon 2, 0.6 MB on a Toon 1).
 *
 * `mode` points at the setting (settings.radar_tile_mode / radar_dim_mode),
 * read every second. A still picture is converted from the "now" frame
 * alone (the frames after it are not even decoded); the full set is only
 * converted when the map should move.
 *   0  still: the "now" frame (the 4th of 6: two forecast frames follow)
 *   1  animated
 *   2  animated only while rain is expected within 2 hours
 *      (Buienradar's rain forecast, buienradar_rain.c), else still
 * `dim`: subdued colours for the dim screen.
 *
 * Returns the picture (a child of `parent`, w x h, not yet positioned:
 * the caller aligns it), or NULL. Everything goes when it is deleted. */
lv_obj_t * radar_view_create(lv_obj_t * parent, int w, int h, int radius,
                             uint32_t bg, const int * mode, int dim);

#endif
