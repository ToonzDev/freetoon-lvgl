/*
 * ui_cmd.h — external command channel for toonui.
 *
 * Listens on a UNIX socket (/tmp/toonui.cmd) for one-line commands from
 * out-of-process triggers (currently: the doorbell_daemon translating
 * Home Assistant webhooks into "show"/"hide"). Commands are processed
 * on the LVGL thread via a small periodic poll so we don't have to
 * touch LVGL state from the listener thread.
 *
 * Supported commands (one per accepted connection, '\n' terminated):
 *    show        -> video_open()  (Toon 1 live video, video.h)
 *    hide        -> video_close()
 *    anim <name> -> anim_overlay_trigger_by_name(name, 25 s)
 *    anim_stop   -> anim_overlay_stop()  ("anim stop" works too)
 * The anim commands only set the overlay's pending effect, which its own
 * timer picks up on the UI thread.
 */
#ifndef UI_CMD_H
#define UI_CMD_H

/* Spin up the listener thread + LVGL drain timer. Call once at startup;
 * no-op on non-TOON1 targets (the video pipeline is Toon 1 only). */
void ui_cmd_start(void);

#endif
