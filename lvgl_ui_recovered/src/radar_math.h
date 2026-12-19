#ifndef TOON_RADAR_MATH_H
#define TOON_RADAR_MATH_H
/* The radar's plain arithmetic and file helpers, without LVGL: which GIF frames
 * a view keeps, where "now" is, where the scrubber may go, and when a new GIF
 * has arrived. Kept apart from the player so that they can be unit tested on
 * the host (tests/radar_math_test.c, `make test-radar`). */
#include <sys/types.h>
#include <time.h>

/* The index of "now" in a GIF of `nf` frames: the frame for the current time,
 * which comes right after the `history` frames before it (weather.c asks
 * Buienradar for `history` frames, then the current time and the forecast).
 * Never past the GIF. -1: no frames. */
int rp_now_index(int history, int nf);

/* The GIF frames a view keeps: first..last (inclusive), and where "now" is
 * inside that range. `full`: `back` frames before "now" and `fwd` after, at
 * most `max_frames` (a moving view); else only "now" (a still picture). */
void rp_window(int history, int nf, int full, int back, int fwd, int max_frames,
               int * first, int * last, int * now_i);

/* Places on the slider: the frames of the set on show (`shown` > 0) once one is
 * complete - Buienradar does not always send the full count - else `expected`
 * while the first set is still being built and its length is not known yet. */
int rp_places(int shown, int expected);

/* The scrubber place for a drag to place `k`, of `places` on the slider: not
 * past the newest built frame (`built` frames are ready; none: the first
 * place). Always inside 0..places-1. */
int rp_clamp_place(int k, int built, int places);

/* Play: the place after `idx` (wrapping at the end of the `places`), or -1 to
 * wait because its frame is not built yet. */
int rp_next_place(int idx, int built, int places);

/* The frame shown for place `k`: the frame itself, or the newest built one
 * when it is not built yet. -1: nothing built. */
int rp_frame_at(int k, int built);

/* Width of the lighter "built" part of a slider track `track_w` wide, for `built`
 * frames on a slider of `places`. It is full once the last place is reached. */
int rp_buffer_width(int track_w, int built, int places);

/* Number of frames in a GIF, from its block structure (nothing is decoded).
 * 0: not readable. */
int rp_gif_frames(const char * path);

/* The first `frames` whole frames of a GIF that may still be coming in (curl
 * writing it): the number of bytes from the start up to the end of the last
 * of them, or 0 when the data does not hold that many complete frames yet.
 * Those bytes plus a trailer byte (0x3B) are a GIF of their own. */
long rp_gif_head_len(const unsigned char * d, long n, int frames);

/* Which file we have: a new GIF replaces the old one by `mv` (a new inode). */
typedef struct { ino_t ino; time_t mtime; off_t size; } rp_file_id_t;
int rp_file_id_get(const char * path, rp_file_id_t * id);              /* 1: the file exists */
int rp_file_id_same(const rp_file_id_t * a, const rp_file_id_t * b);   /* 1: the same file */

#endif
