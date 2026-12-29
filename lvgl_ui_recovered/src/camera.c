/* camera.c - the cameras: their settings, fetching pictures, and the worker of the full-screen view. See camera.h.
 * The Home Assistant side (its address and token) stays in homeassistant.c: ha_camera_picture(), ha_run_entity(). */
#include "camera.h"
#include "homeassistant.h"
#include "settings.h"
#include "shell_util.h"
#include "http.h"           /* CURL_NOVERIFY */
#include "i18n.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

const char * cam_name(int k)   { return k >= 0 && k < CAM_MAX ? settings.cam_name[k] : ""; }
const char * cam_entity(int k) { return k == 0 ? settings.doorbell_camera : k > 0 && k < CAM_MAX ? settings.cam_entity[k - 1] : ""; }
const char * cam_url(int k)    { return k == 0 ? settings.doorbell_stream_url : k > 0 && k < CAM_MAX ? settings.cam_url[k - 1] : ""; }
const char * cam_start(int k)  { return k == 0 ? settings.doorbell_start : k > 0 && k < CAM_MAX ? settings.cam_start[k - 1] : ""; }
int cam_configured(int k)      { return cam_entity(k)[0] || cam_url(k)[0]; }

const char * cam_title(int k, char * out, size_t n) {
    if (cam_name(k)[0]) snprintf(out, n, "%s", cam_name(k));
    else if (k > 0)     snprintf(out, n, "Camera %d", k + 1);
    else                snprintf(out, n, "Camera");
    return out;
}

/* ---- addresses ---- */

int cam_url_still(const char * url, int w, char * out, size_t n) {
    snprintf(out, n, "%s", url);
    if (!sh_is_http_url(out)) return CAM_URL_NONE;   /* the copy: the settings can change meanwhile */
    /* go2rtc: its player page (stream.html) and its MJPEG stream (api/stream.mjpeg, which stays empty when go2rtc
     * cannot transcode the camera's H.264) both have a single-frame form, api/frame.jpeg */
    static const char * const G2R[] = { "/stream.html?src=", "/api/stream.mjpeg?src=" };
    for (size_t i = 0; i < sizeof G2R / sizeof G2R[0]; i++) {
        char * h = strstr(out, G2R[i]);
        if (!h) continue;
        char rest[128];
        snprintf(rest, sizeof rest, "%s", h + strlen(G2R[i]));
        snprintf(h, n - (size_t)(h - out), "/api/frame.jpeg?src=%s", rest);
        break;
    }
    if (strstr(out, "/api/frame.jpeg?")) {           /* go2rtc scales it (w=); an older one ignores that */
        size_t l = strlen(out);
        if (w > 0 && !strstr(out, "&w=") && !strstr(out, "&width=")) snprintf(out + l, n - l, "&w=%d", w);
        return CAM_URL_FRAME;
    }
    if (strstr(out, "frame.jpeg") || strstr(out, ".jpg") || strstr(out, ".jpeg")) return CAM_URL_FRAME;
    return strstr(out, ".mjpeg") ? CAM_URL_STREAM : CAM_URL_PICTURE;
}

/* We don't parse the MIME boundary of an MJPEG stream: looking for the JPEG markers SOI (FFD8FF) and EOI (FFD9) is
 * simpler and works with any boundary. */
int cam_jpeg_find(const unsigned char * buf, size_t len, size_t * from, size_t * to, size_t * seen) {
    size_t i = 0;
    while (i + 2 < len && !(buf[i] == 0xFF && buf[i + 1] == 0xD8 && buf[i + 2] == 0xFF)) i++;
    *from = i;
    if (i + 2 >= len) { *seen = 0; return 0; }
    size_t j = *seen > i + 2 ? *seen : i + 2;
    for (; j + 1 < len; j++)
        if (buf[j] == 0xFF && buf[j + 1] == 0xD9) { *to = j + 2; *seen = 0; return 1; }
    *seen = j;                                       /* the last byte may start FFD9 */
    return 0;
}

/* ---- one picture ---- */

/* curl options for a camera URL. -k: cameras on the LAN with https mostly have a self-signed certificate (as wget
 * --no-check-certificate). --anyauth: user:password@ in the URL works with Basic and Digest login (Dafang Hacks'
 * lighttpd asks for Digest; curl only sends Basic unasked). */
#define CAM_CURL "/usr/bin/curl -s " CURL_NOVERIFY "--anyauth "

static int is_jpeg(const char * path) {
    unsigned char m[2] = { 0, 0 };
    FILE * f = fopen(path, "rb");
    size_t got = f ? fread(m, 1, 2, f) : 0;
    if (f) fclose(f);
    return got == 2 && m[0] == 0xFF && m[1] == 0xD8;
}

/* Read an MJPEG stream; frame() gets every JPEG and says whether to go on. Returns the number of frames. */
#define CAM_STREAM_MAX (2 * 1024 * 1024)
static int read_stream(const char * url, int max_s, int (*frame)(void * ctx, const unsigned char * jpg, size_t len),
                       int (*go_on)(void * ctx), void * ctx) {
    char cmd[1024], q[720];
    if (!sh_is_http_url(url) || !sh_quote(q, sizeof q, url)) return 0;
    snprintf(cmd, sizeof cmd, CAM_CURL "--max-time %d --connect-timeout 2 %s 2>/dev/null", max_s, q);
    size_t cap = 512 * 1024, len = 0, seen = 0;
    unsigned char * buf = malloc(cap);
    FILE * p = buf ? popen(cmd, "r") : NULL;
    if (!p) { free(buf); return 0; }
    /* read() (not fread, which waits until the whole buffer is full) hands over what has arrived; the buffer grows up
     * to CAM_STREAM_MAX: a frame of a 2K camera (go2rtc MJPEG of a Eufy doorbell) is well over 256 KB. */
    int fd = fileno(p), frames = 0, more = 1;
    while (more && go_on(ctx)) {
        if (len == cap) {
            unsigned char * nb = cap < CAM_STREAM_MAX ? realloc(buf, cap * 2) : NULL;
            if (nb) { buf = nb; cap *= 2; }
            else {
                fprintf(stderr, "[camera] MJPEG frame over %d KB dropped\n", CAM_STREAM_MAX / 1024);
                len = seen = 0;
            }
        }
        ssize_t n = read(fd, buf + len, cap - len);
        if (n <= 0) break;                           /* the stream ended or timed out */
        len += (size_t)n;
        size_t from, to;
        while (more && cam_jpeg_find(buf, len, &from, &to, &seen)) {
            if (!frames) fprintf(stderr, "[camera] MJPEG stream: first frame %zu KB\n", (to - from) / 1024);
            frames++;
            more = frame(ctx, buf + from, to - from);
            memmove(buf, buf + to, len - to);
            len -= to;
        }
        if (more && from > 0) {                      /* drop what is before the next SOI */
            memmove(buf, buf + from, len - from);
            len -= from;
            seen = seen > from ? seen - from : 0;
        }
    }
    pclose(p);
    free(buf);
    return frames;
}

static int write_file(const char * path, const unsigned char * d, size_t len) {
    FILE * f = fopen(path, "wb");
    if (!f) return -1;
    size_t w = fwrite(d, 1, len, f);
    return fclose(f) == 0 && w == len ? 0 : -1;
}

/* the first frame only */
static int one_frame(void * ctx, const unsigned char * jpg, size_t len) { write_file(ctx, jpg, len); return 0; }
static int always(void * ctx) { (void)ctx; return 1; }

/* `grab`: also take a picture out of an MJPEG stream (the full-screen view reads that stream itself). */
static int still(int k, int w, int h, const char * path, int grab) {
    char url[400], cmd[1200], tmp[160], q[800];
    int kind = cam_url_still(cam_url(k), w, url, sizeof url);
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    if (kind == CAM_URL_FRAME) {
        if (!sh_quote(q, sizeof q, url)) return -1;
        /* 8 s: go2rtc starts a transcoder per frame request (~2 s seen) */
        snprintf(cmd, sizeof cmd, CAM_CURL "--max-time 8 --connect-timeout 2 -o '%s' %s 2>/dev/null", tmp, q);
        int rc = system(cmd);
        struct stat st;
        if (rc == 0 && stat(tmp, &st) == 0 && st.st_size > 100) return rename(tmp, path);
        unlink(tmp);
        /* No fall-back to Home Assistant's picture here: for a camera that streams on request (Eufy) that is the
         * picture of the last ring, which would pass for a live one. */
        return -1;
    }
    /* Any other address: a camera's still image such as .../current.cgi or .../snapshot.cgi. Only a real JPEG is used;
     * an HTML page or a multipart stream falls back to Home Assistant's picture. */
    if (kind == CAM_URL_PICTURE && sh_quote(q, sizeof q, url)) {
        snprintf(cmd, sizeof cmd, CAM_CURL "--max-time 6 --connect-timeout 2 -o '%s' %s 2>/dev/null", tmp, q);
        int rc = system(cmd);
        if (rc == 0 && is_jpeg(tmp)) return rename(tmp, path);
        unlink(tmp);
        static int warned;
        if (!(warned & (1 << k))) {
            warned |= 1 << k;
            fprintf(stderr, "[camera] %d: the URL gave no JPEG (rc=%d): the Home Assistant camera instead, if set\n", k + 1, rc);
        }
    }
    if (kind == CAM_URL_STREAM && grab) {
        unlink(tmp);
        if (read_stream(url, 6, one_frame, always, tmp) > 0 && is_jpeg(tmp)) return rename(tmp, path);
        unlink(tmp);
    }
    return ha_camera_picture(cam_entity(k), w, h, path);
}

int camera_still(int k, int w, int h, const char * path) { return cam_configured(k) ? still(k, w, h, path, 1) : -1; }

void camera_start_stream(int k) {
    if (!cam_start(k)[0]) return;
    fprintf(stderr, "[camera] %d: start %s\n", k + 1, cam_start(k));
    ha_run_entity(cam_start(k));
}

/* ---- full screen: one camera at a time ---- */

static volatile int g_live;            /* the camera on show */
static volatile int g_rang;            /* it was opened by a ring */
static volatile int g_first;           /* a ring: fetch a first frame, also before the view is up */
static int          g_started;         /* the worker runs */

const char * camera_frame_path(void) {
#ifdef SIM
    static char p[64];                               /* tests run side by side: a file for each */
    if (getenv("SIM_CAM_PORT")) { snprintf(p, sizeof p, "/tmp/toonui_doorbell.%d.jpg", (int)getpid()); return p; }
#endif
    return "/tmp/toonui_doorbell.jpg";
}
int camera_live(void)      { return g_live; }
int camera_live_rang(void) { return g_rang; }

static void show(int k, int rang) {
    unlink(camera_frame_path());                     /* the last frame of an earlier time would pass for a live one */
    g_live = k;
    g_rang = rang;
    ha_state.doorbell_seq++;                         /* the overlay opens (doorbell.c) */
}

void camera_ring(void) {
    show(0, 1);
    g_first = 1;
}

/* A camera that streams on request (a Eufy doorbell) is started first, as the automation of a ring does; the live
 * loop below then fetches the frames while the view is up. */
void camera_open(int k) {
    if (k < 0 || k >= CAM_MAX) return;
    camera_worker_start();
    camera_start_stream(k);
    show(k, 0);
}

/* A new frame of camera k for the view, unless another camera was opened meanwhile. */
static int g_frame_cam;
static void frame_ready(const char * tmp) {
    if (g_frame_cam != g_live) { unlink(tmp); return; }
    if (rename(tmp, camera_frame_path()) == 0) ha_state.doorbell_frame++;
}
static int live_frame(void * ctx, const unsigned char * jpg, size_t len) {
    if (write_file(ctx, jpg, len) == 0) frame_ready(ctx);
    return 1;
}
static int live_go_on(void * ctx) { (void)ctx; return ha_state.doorbell_live && g_frame_cam == g_live; }

static int live_still(void) {
    char tmp[80];
    snprintf(tmp, sizeof tmp, "%s.new", camera_frame_path());
    g_frame_cam = g_live;
    if (still(g_frame_cam, 0, 0, tmp, 0) != 0) return -1;
    frame_ready(tmp);
    return 0;
}

/* Server-transcoded MJPEG (a Frigate or go2rtc resized stream) keeps the Toon's job to a cheap JPEG decode; else one
 * picture after another, which wakes up a camera that needs a few seconds as well. */
static void * worker(void * arg) {
    (void)arg;
    int was_live = 0, stream_dead = 0, cam = -1;
    for (;;) {
        if (ha_state.doorbell_live) {
            g_first = 0;                                       /* the loop below fetches frames */
            if (!was_live || cam != g_live) { was_live = 1; stream_dead = 0; cam = g_live; }   /* just opened */
            if (!stream_dead && strstr(cam_url(cam), ".mjpeg")) {
                g_frame_cam = cam;
                char tmp[80];
                snprintf(tmp, sizeof tmp, "%s.new", camera_frame_path());
                if (read_stream(cam_url(cam), 120, live_frame, live_go_on, tmp) > 0) continue;
                /* no frame at all (go2rtc gives an empty MJPEG stream when it cannot transcode the camera's H.264):
                 * frames one by one for the rest of this view */
                stream_dead = 1;
                fprintf(stderr, "[camera] %d: the MJPEG stream gave no frame - single frames instead\n", cam + 1);
            }
            /* a frame request itself takes ~2 s (go2rtc) */
            usleep(live_still() == 0 ? 200 * 1000 : 800 * 1000);
        } else if (g_first) {
            g_first = was_live = 0;
            live_still();
        } else {
            was_live = 0;
            usleep(100 * 1000);
        }
    }
    return NULL;
}

void camera_worker_start(void) {
    if (g_started) return;
    int any = settings.doorbell_entity[0] != 0;
    for (int k = 0; k < CAM_MAX; k++) any |= cam_configured(k);
    if (!any) return;
    pthread_t t;
    if (pthread_create(&t, NULL, worker, NULL) == 0) { pthread_detach(t); g_started = 1; }
}
