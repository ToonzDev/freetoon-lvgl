/*
 * sonos_say.h - "Audiobericht" for the web API (POST /api/sonos/say, #127):
 * a Sonos speaker reads a text out loud, over what is playing.
 *
 * FreeToon's own copy of what the Sonos app (Sonos 1.1.0) does on its
 * screen, so the API works without that app's screen ever being opened (the
 * app's code is only loaded then). The rooms come from the speakers
 * themselves (UPnP ZoneGroupTopology on port 1400, asked of the speaker the
 * Sonos app saved); the clip goes to each room's coordinator through its
 * local API (S2 speakers, https port 1443, POST
 * /api/v1/players/<RINCON id>/audioClip). The speech is Google Translate's
 * text-to-speech, which the speaker fetches itself.
 */
#ifndef FREETOON_SONOS_SAY_H
#define FREETOON_SONOS_SAY_H

#include <stddef.h>

#define SONOS_SAY_MAX_ROOMS 16
#define SONOS_SAY_MAX_TEXT  200

typedef struct {
    char room[48];
    char ip[32];
    char uuid[48];      /* RINCON_..., the player id of the local API */
} sonos_say_room_t;

/* The rooms (one per group: its coordinator) in a GetZoneGroupState answer,
 * escaped (as the SOAP body has it) or not. Returns the count. */
int sonos_say_parse_topology(const char * xml, sonos_say_room_t * out, int max);

/* The JSON body of one audioClip request; length, or -1 when it does not fit. */
int sonos_say_clip_json(const char * stream_url, int volume, char * out, size_t n);

/* The text-to-speech URL for a text (cut to SONOS_SAY_MAX_TEXT, whole UTF-8
 * characters, line breaks to spaces); lang "nl" or "en". */
void sonos_say_tts_url(const char * text, const char * lang, char * out, size_t n);

/* Say `text` in `room` ("" = the Sonos app's room, "all" = every room) at
 * `volume` (1..100; 0 = the speaker's own). Blocks: up to a few seconds per
 * room. Returns the number of rooms that took it, -1 when nothing could be
 * tried (no Sonos known, no such room); a line for the caller in msg, and
 * the rooms that took it, comma separated, in done. */
int sonos_say(const char * text, int volume, const char * room, char * msg, size_t msgn,
              char * done, size_t donen);

#endif
