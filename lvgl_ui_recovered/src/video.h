/*
 * video.h — Toon 1 live video tile glue.
 *
 * Always-warm pipeline: vpu_stream is forked once at toonui startup with
 * --warm and keeps the TCP socket + VPU decoder hot, decoding silently
 * in the background. Tile tap (or HA trigger) signals SIGUSR1 to start
 * blitting at the next I-frame; closing signals SIGUSR2 to stop. This
 * gets us sub-second show latency from a cold "Camera" tap.
 *
 * The rect is read from settings (video_x/y/w/h, all in panel pixels),
 * with sensible defaults so it works out of the box. If those settings
 * change while the warm child is running, the next video_open() kills
 * and respawns it with the new rect (vpu_stream takes --rect on argv).
 */
#ifndef VIDEO_H
#define VIDEO_H

#include "lvgl/lvgl.h"

/* 1 when the home screen gets a camera button: switched on in the settings
 * (Toon 1) and there is something to show: the vpu_stream helper, or a
 * doorbell stream / camera from Home Assistant. */
int video_button_wanted(void);

/* Add an icon-only camera button to `parent`, the size of `anchor` (the
 * home-screen "+" setpoint button) and `gap` px left of it. Tap opens the
 * video overlay, or the doorbell picture without the vpu_stream helper. */
void video_install_button(lv_obj_t * parent, lv_obj_t * anchor, int gap);

/* Lifecycle.
 *   video_init()     -- called once during toonui startup, spawns the
 *                        warm vpu_stream child. No-op if camera disabled.
 *   video_shutdown() -- called on clean toonui exit, SIGTERMs the child.
 *   video_open()     -- tile tap / HA trigger, show video.
 *   video_close()    -- overlay tap / HA hide, stop blitting (child stays warm).
 */
void video_init(void);
void video_shutdown(void);
void video_set_enabled(int on);   /* Settings switch: start/stop the warm pipeline live */
void video_open(void);
void video_close(void);

#endif
