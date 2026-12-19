/* The radar's plain arithmetic and file helpers - see radar_math.h. */
#include "radar_math.h"
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

int rp_now_index(int history, int nf) {
    if (nf <= 0) return -1;
    int k = history;                            /* the frame after the history frames */
    if (k < 0) k = 0;
    return k < nf ? k : nf - 1;
}

void rp_window(int history, int nf, int full, int back, int fwd, int max_frames,
               int * first, int * last, int * now_i) {
    int now = rp_now_index(history, nf);
    if (now < 0) { *first = *last = *now_i = 0; return; }
    *first = full ? (now - back > 0 ? now - back : 0) : now;
    *last  = full ? (now + fwd < nf - 1 ? now + fwd : nf - 1) : now;
    if (*last - *first + 1 > max_frames) *last = *first + max_frames - 1;
    *now_i = now - *first;
}

int rp_places(int shown, int expected) {
    return shown > 0 ? shown : expected;
}

int rp_clamp_place(int k, int built, int places) {
    if (k >= places) k = places - 1;
    int last = built > 0 ? built - 1 : 0;
    if (k > last) k = last;
    if (k < 0) k = 0;
    return k;
}

int rp_next_place(int idx, int built, int places) {
    int nx = idx + 1;
    if (nx >= places) nx = 0;
    return nx < built ? nx : -1;
}

int rp_frame_at(int k, int built) {
    if (built <= 0) return -1;
    return k < built ? k : built - 1;
}

int rp_buffer_width(int track_w, int built, int places) {
    int last = places - 1;
    return (last <= 0 || built >= last) ? track_w : track_w * built / last;
}

int rp_gif_frames(const char * path) {
    FILE * f = fopen(path, "rb");
    if (!f) return 0;
    unsigned char h[13];
    int n = 0;
    if (fread(h, 1, 13, f) != 13 || memcmp(h, "GIF", 3)) { fclose(f); return 0; }
    if (h[10] & 0x80) fseek(f, 3L * (1 << ((h[10] & 7) + 1)), SEEK_CUR);   /* global colour table */
    for (;;) {
        int c = fgetc(f);
        if (c == 0x2C) {                                  /* image */
            unsigned char d[9];
            if (fread(d, 1, 9, f) != 9) break;
            if (d[8] & 0x80) fseek(f, 3L * (1 << ((d[8] & 7) + 1)), SEEK_CUR);
            if (fgetc(f) == EOF) break;                   /* LZW minimum code size */
            n++;
        } else if (c == 0x21) {                           /* extension */
            if (fgetc(f) == EOF) break;
        } else {
            break;                                        /* 0x3B trailer, or junk */
        }
        int len;                                          /* the data sub-blocks */
        while ((len = fgetc(f)) > 0) fseek(f, len, SEEK_CUR);
        if (len == EOF) break;
    }
    fclose(f);
    return n;
}

long rp_gif_head_len(const unsigned char * d, long n, int frames) {
    if (frames <= 0 || n < 13 || memcmp(d, "GIF", 3)) return 0;
    long i = 13;
    if (d[10] & 0x80) i += 3L * (1 << ((d[10] & 7) + 1));     /* global colour table */
    int got = 0;
    while (i < n) {
        int c = d[i++];
        if (c == 0x2C) {                                       /* image */
            if (i + 9 > n) return 0;
            int fl = d[i + 8];
            i += 9;
            if (fl & 0x80) i += 3L * (1 << ((fl & 7) + 1));     /* local colour table */
            i++;                                               /* LZW minimum code size */
        } else if (c == 0x21) {                                /* extension: its label */
            i++;
        } else {
            return 0;                                          /* the trailer or junk: no more frames */
        }
        for (;;) {                                             /* the data sub-blocks, up to the 0 */
            if (i >= n) return 0;                              /* not all here yet */
            int len = d[i++];
            if (len == 0) break;
            i += len;
        }
        if (i > n) return 0;
        if (c == 0x2C && ++got == frames) return i;
    }
    return 0;
}

int rp_file_id_get(const char * path, rp_file_id_t * id) {
    struct stat st;
    if (stat(path, &st) != 0) { id->ino = 0; id->mtime = 0; id->size = 0; return 0; }
    id->ino = st.st_ino;
    id->mtime = st.st_mtime;
    id->size = st.st_size;
    return 1;
}

int rp_file_id_same(const rp_file_id_t * a, const rp_file_id_t * b) {
    return a->ino == b->ino && a->mtime == b->mtime && a->size == b->size;
}
