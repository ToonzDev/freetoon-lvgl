#ifndef TOON_SOUND_H
#define TOON_SOUND_H
/*
 * sound.h: notification sounds, ReToon only.
 *
 * The stock kernel has no sound at all; ReToon OS brings /usr/bin/toon-sound
 *   toon-sound [-v 0..100] play FILE.wav | tone HZ MS | beep | test
 * (Toon 1: an ALSA card, if a speaker is fitted; Toon 2: the buzzer of the
 * M4 co-processor, faint). FreeToon only uses "tone HZ MS": short tone
 * sequences need no files and are the clearest a buzzer can do.
 *
 * On stock software sound_available() is 0 and every call here returns at
 * once: no thread, no fork, nothing.
 *
 * Playing happens in one worker thread, one toon-sound process per tone,
 * each with a hard time limit (killed when it hangs), so neither the LVGL
 * thread nor any other FreeToon thread ever waits for it. One sound at a
 * time; while one plays, at most one more waits (the most important wins).
 *
 * Rules before a sound plays (settings.sound_*, Instellingen > Geluid):
 *   - the master switch and the switch for its kind are on, volume > 0;
 *   - the same key (message uuid, notification id, doorbell ring) never
 *     sounds twice;
 *   - the same kind not twice within SOUND_RATE_S seconds;
 *   - not in the quiet hours, except urgent notifications and the doorbell
 *     when settings.sound_quiet_urgent is on.
 * SOUND_TEST (the Test button) skips all of these but needs sound_available().
 *
 * Sim: SIM_SOUND=1 makes sound_available() 1, and sounds are logged
 * ("[sound] would play ...") instead of played.
 * Tests: SOUND_CMD = another program with the same interface.
 */
#include "inbox.h"

typedef enum {
    SOUND_MESSAGE = 0,      /* a new message in the inbox */
    SOUND_NOTIFY_INFO,      /* a notification card (notify_ext.c), by priority */
    SOUND_NOTIFY_NORMAL,
    SOUND_NOTIFY_URGENT,
    SOUND_DOORBELL,         /* the doorbell rang (doorbell.c) */
    SOUND_TEST,             /* Instellingen > Geluid > Test: all sounds in a row */
    SOUND_KINDS
} sound_kind_t;

#define SOUND_RATE_S     10     /* the same kind at most once per this many s */
#define SOUND_MSG_NEW_S  600    /* a message counts as new only this young */

/* 1 on ReToon with an executable toon-sound (sim: SIM_SOUND=1). Cached. */
int  sound_available(void);

/* Play a sound of this kind, unless the rules above say no. `key` (may be
 * NULL) names the event for the "never twice" rule. Returns 1 when the
 * sound was queued (sim: logged), 0 when not. Any thread; never blocks. */
int  sound_play(sound_kind_t kind, const char * key);

/* The Test button: SOUND_TEST, past every rule but sound_available(). */
int  sound_test(void);

/* The inbox list changed (msgs[0..n-1]). source 0 = this Toon's own message
 * store, 1 = a client's copy of its master's list. The first list of each
 * source is the starting point (no sound for what is already there); after
 * that a message whose uuid was not seen before, unread, at most
 * SOUND_MSG_NEW_S old and not a notification card ("extern": those sound
 * as a card) plays SOUND_MESSAGE once. */
void sound_inbox_list(int source, const inbox_msg_t * msgs, int n);

/* Name of a kind ("message", "notify_urgent", ...), for logs. */
const char * sound_kind_name(sound_kind_t kind);

#endif
