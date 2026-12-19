/* Host test for the radar's arithmetic and file helpers (radar_math.c).
 * make test-radar (in src/); the argument is the tests/fixtures directory. */
#include "../src/radar_math.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

int main(int argc, char ** argv) {
    const char * fixtures = argc > 1 ? argv[1] : "../tests/fixtures";

    /* "now": the frame for the current time, right after the history frames; never past the GIF */
    CHECK(rp_now_index(2, 20) == 2);
    CHECK(rp_now_index(1, 13) == 1);
    CHECK(rp_now_index(36, 20) == 19);          /* a short GIF */
    CHECK(rp_now_index(2, 0) == -1);

    /* the window of a moving view: back .. now .. fwd, at most max_frames */
    int first, last, now_i;
    rp_window(2, 20, 1, 2, 12, 16, &first, &last, &now_i);
    CHECK(first == 0 && last == 14 && now_i == 2);       /* 15 frames: 2 back, now, 12 ahead */
    rp_window(36, 54, 1, 2, 12, 16, &first, &last, &now_i);
    CHECK(first == 34 && last == 48 && now_i == 2);      /* 15 frames, from a longer GIF */
    rp_window(2, 5, 1, 2, 12, 16, &first, &last, &now_i);
    CHECK(first == 0 && last == 4 && now_i == 2);        /* a short GIF: all of it */
    rp_window(2, 40, 1, 20, 20, 16, &first, &last, &now_i);
    CHECK(last - first + 1 == 16);                       /* never more than max_frames */
    /* a still picture: only "now" */
    rp_window(2, 20, 0, 2, 12, 16, &first, &last, &now_i);
    CHECK(first == 2 && last == 2 && now_i == 0);
    rp_window(2, 0, 1, 2, 12, 16, &first, &last, &now_i);
    CHECK(first == 0 && last == 0 && now_i == 0);        /* no frames: nothing asked of the decoder */

    /* places on the slider: the real count of the set on show, else the expected one */
    CHECK(rp_places(19, 20) == 19);                      /* Buienradar sent 19 frames */
    CHECK(rp_places(20, 20) == 20);
    CHECK(rp_places(0, 20) == 20);                       /* the first set is still being built */

    /* the scrubber never goes past the newest built frame */
    CHECK(rp_clamp_place(19, 3, 20) == 2);
    CHECK(rp_clamp_place(1, 3, 20) == 1);
    CHECK(rp_clamp_place(19, 20, 20) == 19);
    CHECK(rp_clamp_place(25, 20, 20) == 19);             /* and not past the slider */
    CHECK(rp_clamp_place(18, 19, 19) == 18);             /* a 19-frame set: its last place is reachable */
    CHECK(rp_clamp_place(-4, 20, 20) == 0);
    CHECK(rp_clamp_place(7, 0, 20) == 0);                /* nothing built yet: hold the knob at 0 */

    /* playing: wraps at the end of the places, waits for a frame that is not built yet */
    CHECK(rp_next_place(4, 20, 20) == 5);
    CHECK(rp_next_place(19, 20, 20) == 0);
    CHECK(rp_next_place(18, 19, 19) == 0);               /* a 19-frame set wraps after its 19th */
    CHECK(rp_next_place(2, 3, 20) == -1);                /* the next frame is not built yet: wait */
    CHECK(rp_next_place(2, 4, 20) == 3);
    CHECK(rp_next_place(19, 20, 20) == 0);               /* a first set that just got complete */

    /* the place of a frame that is not built yet shows the newest built one */
    CHECK(rp_frame_at(10, 3) == 2);
    CHECK(rp_frame_at(1, 3) == 1);
    CHECK(rp_frame_at(0, 0) == -1);

    /* the lighter "built" part of the slider track */
    CHECK(rp_buffer_width(190, 0, 20) == 0);
    CHECK(rp_buffer_width(190, 10, 20) == 100);
    CHECK(rp_buffer_width(190, 19, 20) == 190);
    CHECK(rp_buffer_width(190, 20, 20) == 190);
    CHECK(rp_buffer_width(180, 9, 19) == 90);            /* a 19-frame slider has 18 steps */
    CHECK(rp_buffer_width(180, 18, 19) == 180);
    CHECK(rp_buffer_width(180, 0, 1) == 180);            /* a one-place slider: full, no division by 0 */

    /* frames in a GIF, counted without decoding: the fixture has 20 */
    char path[512];
    snprintf(path, sizeof path, "%s/radar_test.gif", fixtures);
    CHECK(rp_gif_frames(path) == 20);
    CHECK(rp_gif_frames("/nonexistent/radar.gif") == 0);
    snprintf(path, sizeof path, "%s/homey_zones.json", fixtures);
    CHECK(rp_gif_frames(path) == 0);                     /* not a GIF */

    /* rp_gif_head_len: the first frames of a GIF still coming in */
    {
        snprintf(path, sizeof path, "%s/radar_test.gif", fixtures);
        FILE * g = fopen(path, "rb");
        static unsigned char d[4 << 20];
        long n = g ? (long)fread(d, 1, sizeof d, g) : 0;
        if (g) fclose(g);
        long l1 = rp_gif_head_len(d, n, 1), l3 = rp_gif_head_len(d, n, 3);
        CHECK(l1 > 13 && l1 < l3 && l3 < n);
        CHECK(rp_gif_head_len(d, l1, 1) == l1);           /* exactly the first frame is in */
        CHECK(rp_gif_head_len(d, l1 - 1, 1) == 0);        /* one byte short: not yet */
        CHECK(rp_gif_head_len(d, 20, 1) == 0);            /* only the header */
        CHECK(rp_gif_head_len(d, n, 21) == 0);            /* more frames than there are */
        CHECK(rp_gif_head_len(d, n, 20) > 0);
        CHECK(rp_gif_head_len((const unsigned char *)"hello world, no gif", 19, 1) == 0);
        /* the head plus a trailer is a GIF of that many frames */
        char hp[300];
        snprintf(hp, sizeof hp, "/tmp/radar_math_head_%d.gif", (int)getpid());
        FILE * o = fopen(hp, "wb");
        fwrite(d, 1, (size_t)l3, o); fputc(0x3B, o); fclose(o);
        CHECK(rp_gif_frames(hp) == 3);
        unlink(hp);
    }

    /* a new file is a different file: by inode, though not by name */
    char dir[] = "/tmp/radar_math_test_XXXXXX";
    CHECK(mkdtemp(dir) != NULL);
    char f1[600], f2[600];
    snprintf(f1, sizeof f1, "%s/a.gif", dir);
    snprintf(f2, sizeof f2, "%s/a.gif.tmp", dir);
    rp_file_id_t id1, id2, none;
    CHECK(!rp_file_id_get(f1, &none));
    FILE * f = fopen(f1, "w"); fputs("x", f); fclose(f);
    CHECK(rp_file_id_get(f1, &id1));
    CHECK(rp_file_id_same(&id1, &id1));
    f = fopen(f2, "w"); fputs("y", f); fclose(f);        /* as weather.c: write .tmp, then mv over it */
    CHECK(rename(f2, f1) == 0);
    CHECK(rp_file_id_get(f1, &id2));
    CHECK(!rp_file_id_same(&id1, &id2));
    unlink(f1);
    rmdir(dir);

    printf(fails ? "radar_math_test: %d FAILED\n" : "radar_math_test: all passed\n", fails);
    return fails ? 1 : 0;
}
