#ifndef TOON_RADAR_VIEW_H
#define TOON_RADAR_VIEW_H
/* Radar map picture for a home tile or a dim block (radar_view.c). */

#include "lvgl/lvgl.h"

/* The Buienradar radar map as a picture in a home tile (LT_RADAR) or a dim
 * block (DB_RADAR). weather.c fetches the GIF (RADAR_FRAMES, display.h) only
 * while a view is on show: its screen shown, the tile on the page shown, the
 * backlight on (weather_radar_want, weather.h) — at once when it is older
 * than 5 minutes, then every 5 minutes. A still view only asks for a still
 * GIF (RADAR_STILL_FRAMES: the history frames and "now"). A GIF older than
 * WEATHER_RADAR_SHOW_MAX_S is not shown: blank until the fresh one.
 *
 * The frames are converted to w x h screen images by radar_player.c, which
 * the forecast screen (screen_forecast.c, #26) uses too: the GIF is decoded
 * in a thread, and each frame is scaled in strips on the UI thread, a step at
 * a time, so the screen stays responsive. A view only converts while its own screen is
 * on show; the frames stay between visits (a 4x4 tile: about 2.6 MB on a
 * Toon 2, 0.6 MB on a Toon 1).
 *
 * `mode` points at the setting (settings.radar_tile_mode / radar_dim_mode),
 * read every second. A still picture is converted from the "now" frame
 * alone (the frames after it are not even decoded); the full set is only
 * converted when the map should move.
 *   0  still: the "now" frame (the current time: the frame after the RADAR_HISTORY ones)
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
