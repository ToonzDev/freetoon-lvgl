#ifndef TOON_MQTT_CLIENT_H
#define TOON_MQTT_CLIENT_H
/* Minimal MQTT 3.1.1 subscriber (QoS 0, no TLS) for the MQTT integration: a background
 * thread that follows the broker and topics in settings, plus two blocking helpers for the
 * Settings UI (connection test and topic discovery). See mqtt_client.c. */

#include <stddef.h>

/* Called on each PUBLISH received. Payload is NOT null-terminated. */
typedef void (*mqtt_on_message_cb)(const char * topic,
                                   const unsigned char * payload, size_t len,
                                   void * arg);

/* Spawn the long-running subscriber. Reads broker host/port/user/pass
 * AND topic list from `settings` (settings.h). Safe to call once at
 * startup; mqtt_client_restart() reloads from settings without a process
 * restart. The message callback is the SAME one packages.c registers. */
int mqtt_client_start(mqtt_on_message_cb cb, void * arg);

/* Cancel the current connection so it reconnects on the next tick with
 * whatever's currently in `settings.mqtt_*`. Use after the Settings UI
 * has called settings_save(). */
void mqtt_client_restart(void);

/* Synchronous probe: connect + auth-check + clean disconnect. Returns 0
 * on success (err[] then says "OK"), fills err[] with a short reason on
 * failure; 128 bytes is plenty. Doesn't subscribe to anything. Blocks for
 * up to the 5 s connect timeout, so call it from a worker thread, not the
 * LVGL thread. */
int mqtt_test_connection(const char * host, int port,
                         const char * user, const char * pass,
                         char * err, size_t errsz);

/* Synchronous topic discovery: connect, subscribe to `wildcard` (e.g.
 * "#" or "home/#"), collect unique topics for `duration_ms`, return them
 * via `cb` (called once per unique topic). Disconnects. Returns count
 * on success, -1 on error. The internal seen-list holds 64 topics; once
 * it is full, new topics are dropped silently (the first 64 are kept).
 * Blocks for duration_ms, so call it from a worker thread. */
typedef void (*mqtt_topic_cb)(const char * topic, void * arg);
int mqtt_discover_topics(const char * host, int port,
                         const char * user, const char * pass,
                         const char * wildcard, int duration_ms,
                         mqtt_topic_cb cb, void * arg);


#endif
