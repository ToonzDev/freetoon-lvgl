/*
 * Large notifications sent to the Toon from outside (#102).
 *
 * Sources: POST http://<toon>:10081/api/notify (token, LAN only) and the
 * MQTT topic freetoon/toon/notify (the broker in /mnt/data/mqtt.cfg). Both
 * take the same JSON:
 *   {"title":"Voordeur","text":"Er staat iemand voor de deur",
 *    "priority":"info|normal|urgent","icon":"bell","timeout":60,
 *    "sender":"Home Assistant","id":"door1"}
 *   {"id":"door1","clear":true}            removes it again
 *
 * Shown as a full-screen card on the top layer:
 *   info    blue,   only while the screen is on (else inbox only)
 *   normal  orange, wakes the screen, closes after `timeout` s (default 60);
 *           in the quiet hours a dimmed / dark screen stays as it is
 *   urgent  red,    always wakes, stays until OK is tapped
 * Every notification also goes to the Toon's inbox. Same `id` replaces the
 * queued / shown one. At most NOTIFY_QUEUE waiting, 10 per minute.
 */
#ifndef NOTIFY_EXT_H
#define NOTIFY_EXT_H

#include <stddef.h>

#define NOTIFY_QUEUE 5

/* Results of notify_ext_post_json() */
#define NOTIFY_OK        0
#define NOTIFY_ERR_OFF  -1   /* notifications switched off in Instellingen */
#define NOTIFY_ERR_BAD  -2   /* no title / text, or bad JSON */
#define NOTIFY_ERR_RATE -3   /* more than 10 in the last minute */

/* Thread-safe: parse the JSON and queue it (or clear an id). `via` is the
 * default sender ("HTTP", "MQTT", "Test"). */
int  notify_ext_post_json(const char * body, size_t len, const char * via);

/* The same without JSON (Telegram): priority "info" / "normal" / "urgent",
 * NULL = defaults. Timeout 60 s. Returns NOTIFY_OK / NOTIFY_ERR_*. */
int  notify_ext_post(const char * title, const char * text, const char * priority,
                     const char * icon, const char * sender, const char * id);

/* Create the LVGL drain timer. Call once on the LVGL thread (ui_init). */
void notify_ext_init(void);

/* New random token in settings.notify_token (does not save). */
void notify_ext_new_token(void);

/* 1 while the quiet hours (settings.notify_quiet_from/to) are on now. */
int  notify_ext_quiet_now(void);

#endif
