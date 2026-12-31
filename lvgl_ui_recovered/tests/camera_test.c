/* Host-side unit test for the cameras (BACKLOG 154): the address of one picture (cam_url_still), a JPEG in a stream
 * (cam_jpeg_find), and making a picture fit a tile (cam_pic.c) with three made-up pictures. No network. */
#include "../src/camera.c"
#include "../src/cam_pic.h"

settings_t settings;
ha_state_t ha_state;
static int ran;
void ha_run_entity(const char * e) { (void)e; ran++; }
int  ha_camera_picture(const char * e, int w, int h, const char * p) { (void)e; (void)w; (void)h; (void)p; return -1; }

static int n, bad;
#define CHECK(c, ...) do { n++; if (!(c)) { bad++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); putchar('\n'); } } while (0)

static void url(const char * in, int w, int kind, const char * want) {
    char out[400];
    int k = cam_url_still(in, w, out, sizeof out);
    CHECK(k == kind && (!want || !strcmp(out, want)), "%s (w %d): kind %d, %s", in, w, k, out);
}

static void urls(void) {
    url("", 0, CAM_URL_NONE, NULL);
    url("rtsp://10.0.0.5/live", 0, CAM_URL_NONE, NULL);
    url("http://10.0.0.5:1984/stream.html?src=deur", 0, CAM_URL_FRAME, "http://10.0.0.5:1984/api/frame.jpeg?src=deur");
    url("http://10.0.0.5:1984/api/stream.mjpeg?src=deur", 0, CAM_URL_FRAME, "http://10.0.0.5:1984/api/frame.jpeg?src=deur");
    url("http://10.0.0.5:1984/api/stream.mjpeg?src=deur", 480, CAM_URL_FRAME, "http://10.0.0.5:1984/api/frame.jpeg?src=deur&w=480");
    url("http://10.0.0.5:1984/api/frame.jpeg?src=deur&w=200", 480, CAM_URL_FRAME, "http://10.0.0.5:1984/api/frame.jpeg?src=deur&w=200");
    url("http://10.0.0.5/snapshot.jpg", 480, CAM_URL_FRAME, "http://10.0.0.5/snapshot.jpg");
    url("http://10.0.0.5/cgi-bin/current.cgi", 480, CAM_URL_PICTURE, "http://10.0.0.5/cgi-bin/current.cgi");
    url("http://10.0.0.5:8080/video.mjpeg", 480, CAM_URL_STREAM, "http://10.0.0.5:8080/video.mjpeg");
    /* the longest address the settings hold, and an answer that does not fit: no overflow (ASan) */
    char big[256];
    memset(big, 'x', sizeof big);
    memcpy(big, "http://h/api/stream.mjpeg?src=", 30);
    big[255] = 0;
    url(big, 640, CAM_URL_FRAME, NULL);
    char small[40];
    cam_url_still(big, 640, small, sizeof small);
    CHECK(strlen(small) < sizeof small, "a small buffer stays terminated");
}

static void streams(void) {
    static const unsigned char s[] = { '-','-','b','\r','\n', 0xFF,0xD8,0xFF,0xE0, 1,2,3, 0xFF,0xD9, '\r','\n', 0xFF,0xD8,0xFF, 9, 0xFF,0xD9 };
    size_t a = 0, b = 0, seen = 0;
    CHECK(cam_jpeg_find(s, sizeof s, &a, &b, &seen) == 1 && a == 5 && b == 14, "the first picture: %zu-%zu", a, b);
    CHECK(cam_jpeg_find(s + 14, sizeof s - 14, &a, &b, &seen) == 1 && a == 2 && b == 8, "the second: %zu-%zu", a, b);
    /* the same bytes one by one: found as soon as it is whole, not before */
    seen = 0;
    for (size_t l = 0; l < 14; l++) CHECK(cam_jpeg_find(s, l, &a, &b, &seen) == 0, "not whole yet at %zu bytes", l);
    CHECK(cam_jpeg_find(s, 14, &a, &b, &seen) == 1 && a == 5 && b == 14, "whole at 14 bytes");
    seen = 0;
    CHECK(cam_jpeg_find(s, 0, &a, &b, &seen) == 0 && a == 0, "nothing");
}

static void fits(void) {
    int ow, oh, cx, cy, cw, ch;
#define FIT(sw, sh, w, h) cam_pic_fit(sw, sh, w, h, &ow, &oh, &cx, &cy, &cw, &ch)
    FIT(1280, 720, 320, 180);
    CHECK(ow == 320 && oh == 180 && cx == 0 && cy == 0 && cw == 1280 && ch == 720, "the same shape");
    FIT(1280, 720, 300, 200);
    CHECK(ow == 300 && oh == 200 && cy == 0 && ch == 720 && cw == 1080 && cx == 100, "a bit cut off at the sides: %d+%d", cx, cw);
    FIT(640, 480, 320, 180);
    CHECK(ow == 320 && oh == 180 && cx == 0 && cw == 640 && ch == 360 && cy == 60, "a bit cut off above and below: %d+%d", cy, ch);
    FIT(600, 800, 400, 180);
    CHECK(oh == 180 && ow == 135 && cx == 0 && cy == 0 && cw == 600 && ch == 800, "upright in a wide tile: whole, %dx%d", ow, oh);
    FIT(1280, 720, 150, 400);
    CHECK(ow == 150 && oh == 84 && cw == 1280 && ch == 720, "wide in a tall tile: whole, %dx%d", ow, oh);
    for (int sw = 8; sw < 3000; sw = sw * 2 + 5) for (int sh = 8; sh < 3000; sh = sh * 2 + 3)
        for (int w = 8; w < 1100; w = w * 2 + 7) for (int h = 8; h < 700; h = h * 2 + 1) {
            FIT(sw, sh, w, h);
            CHECK(ow >= 1 && oh >= 1 && ow <= w && oh <= h && cx >= 0 && cy >= 0 && cw >= 1 && ch >= 1 && cx + cw <= sw && cy + ch <= sh,
                  "%dx%d in %dx%d", sw, sh, w, h);
        }
}

static int near(lv_color_t c, int r, int g, int b) {
    lv_color32_t x = { .full = lv_color_to32(c) };
    return abs(x.ch.red - r) < 24 && abs(x.ch.green - g) < 24 && abs(x.ch.blue - b) < 24;
}

static void pictures(const char * dir) {
    char p[300];
    cam_pic_t t;
    snprintf(p, sizeof p, "%s/cam_colours.jpg", dir);
    /* smaller, the same, larger: the four colours stay where they are */
    static const int size[][2] = { { 16, 12 }, { 40, 30 }, { 76, 57 }, { 120, 90 }, { 160, 120 }, { 400, 300 }, { 160, 100 }, { 60, 60 } };
    for (size_t i = 0; i < sizeof size / sizeof size[0]; i++) {
        int w = size[i][0], h = size[i][1];
        CHECK(cam_pic_load(p, w, h, &t) == 0 && t.w == w && t.h == h, "%dx%d: %dx%d", w, h, t.w, t.h);
        if (!t.px) continue;
        CHECK(near(t.px[(h / 5) * w + w / 5], 200, 40, 40) && near(t.px[(h / 5) * w + w * 4 / 5], 40, 160, 40) &&
              near(t.px[(h * 4 / 5) * w + w / 5], 40, 60, 200) && near(t.px[(h * 4 / 5) * w + w * 4 / 5], 230, 230, 230), "%dx%d: the four colours", w, h);
        cam_pic_round(&t, 6, 0x102030, 0x102030, 0, h);
        CHECK(near(t.px[0], 0x10, 0x20, 0x30) && near(t.px[w * h - 1], 0x10, 0x20, 0x30) && near(t.px[6 * w + 6 < w * h ? w / 5 + (h / 5) * w : 0], 200, 40, 40),
              "%dx%d: round corners in the tile's colour", w, h);
        free(t.px);
    }
    CHECK(cam_pic_load(p, 4, 100, &t) == -1 && !t.px, "a room of 4 px: refused");
    snprintf(p, sizeof p, "%s/cam_door.jpg", dir);
    CHECK(cam_pic_load(p, 400, 180, &t) == 0 && t.w == 135 && t.h == 180, "the front door in a wide tile: %dx%d", t.w, t.h);
    free(t.px);
    snprintf(p, sizeof p, "%s/cam_garden.jpg", dir);
    CHECK(cam_pic_load(p, 316, 178, &t) == 0 && t.w == 316 && t.h == 178, "the garden: %dx%d", t.w, t.h);
    free(t.px);
    /* a cut-off file, an empty one, no JPEG, no file */
    FILE * f = fopen(p, "rb");
    static char buf[60000];
    size_t l = f ? fread(buf, 1, sizeof buf, f) : 0;
    if (f) fclose(f);
    CHECK(l > 20000, "the garden is there");
    static const size_t cut[] = { 0, 1, 2, 30, 300, 5000, 20000 };
    for (size_t i = 0; i < sizeof cut / sizeof cut[0]; i++) {
        f = fopen("../build-test/cam_cut.jpg", "wb"); if (!f) return;
        fwrite(buf, 1, cut[i], f); fclose(f);
        CHECK(cam_pic_load("../build-test/cam_cut.jpg", 316, 178, &t) == -1 && !t.px, "cut off after %zu bytes: no picture", cut[i]);
        free(t.px);
    }
    f = fopen("../build-test/cam_cut.jpg", "wb"); if (f) { fputs("<html>login</html>", f); fclose(f); }
    CHECK(cam_pic_load("../build-test/cam_cut.jpg", 316, 178, &t) == -1 && !t.px, "a web page: no picture");
    CHECK(cam_pic_load("../build-test/none.jpg", 316, 178, &t) == -1 && !t.px, "no file: no picture");
}

/* The photo behind the dim screen (#165): it fills the screen and is dark enough. */
static void wall(const char * dir) {
    static const char * pic[] = { "garden", "colours", "door" };
    static const int size[][2] = { { 1024, 600 }, { 800, 480 }, { 236, 138 }, { 60, 200 } }, cap[] = { 50, 80, 120 }, pct[] = { 55, 80, 100 };
    char p[300];
    cam_pic_t t;
    for (int k = 0; k < 3; k++) for (int s = 0; s < 4; s++) {
        long before = -1;
        for (int l = 0; l < 3; l++) {
            snprintf(p, sizeof p, "%s/cam_%s.jpg", dir, pic[k]);
            int w = size[s][0], h = size[s][1], over = 0;
            long sum = 0;
            CHECK(cam_pic_load_wall(p, w, h, cap[l], pct[l], &t) == 0 && t.w == w && t.h == h, "%s fills %dx%d", pic[k], w, h);
            if (!t.px) continue;
            for (int i = 0; i < w * h; i++) {
                lv_color32_t c = { .full = lv_color_to32(t.px[i]) };
                int v = (c.ch.red * 77 + c.ch.green * 150 + c.ch.blue * 29) >> 8;
                sum += v;
                over += v > cap[l] + 9;                       /* 9: a step of the 16 bit colours */
            }
            CHECK(over <= w * h * 7 / 100, "%s %dx%d: at most %d light, %d of %d over it", pic[k], w, h, cap[l], over, w * h);
            CHECK(sum > before, "%s %dx%d: lighter with every step", pic[k], w, h);
            before = sum;
            free(t.px);
        }
    }
    snprintf(p, sizeof p, "%s/cam_colours.jpg", dir);
    CHECK(cam_pic_load_wall(p, 160, 120, 255, 100, &t) == 0 && near(t.px[24 * 160 + 32], 200, 40, 40) && near(t.px[96 * 160 + 128], 230, 230, 230), "a preview keeps its colours");
    free(t.px);
    CHECK(cam_pic_load_wall("../build-test/none.jpg", 1024, 600, 80, 80, &t) == -1 && !t.px, "no file: no photo");
}

static void which(void) {
    char t[32];
    for (int k = 0; k < CAM_MAX; k++) CHECK(cam_of_tile(cam_tile_type(k)) == k, "tile of camera %d", k + 1);
    CHECK(cam_of_tile(LT_RADAR) == -1 && cam_of_tile(LT_ENERGYFLOW) == -1, "another tile is no camera");
    CHECK(!cam_configured(0) && !cam_configured(3), "nothing set");
    snprintf(settings.doorbell_stream_url, sizeof settings.doorbell_stream_url, "http://h/x.jpg");
    snprintf(settings.cam_entity[2], sizeof settings.cam_entity[2], "camera.schuur");
    snprintf(settings.cam_name[3], sizeof settings.cam_name[3], "Schuur");
    CHECK(cam_configured(0) && !cam_configured(1) && !cam_configured(2) && cam_configured(3), "camera 1 is the doorbell's, 4 has an entity");
    CHECK(!strcmp(cam_title(0, t, sizeof t), "Camera") && !strcmp(cam_title(1, t, sizeof t), "Camera 2") && !strcmp(cam_title(3, t, sizeof t), "Schuur"), "their names");
    CHECK(cam_url(-1)[0] == 0 && cam_url(4)[0] == 0 && cam_start(9)[0] == 0 && cam_name(-3)[0] == 0 && !cam_configured(4), "out of range");
    camera_start_stream(0); CHECK(ran == 0, "no start entity: nothing is run");
    snprintf(settings.doorbell_start, sizeof settings.doorbell_start, "script.x");
    camera_start_stream(0); CHECK(ran == 1, "it is run");
}

int main(int argc, char ** argv) {
    urls(); streams(); fits(); which();
    pictures(argc > 1 ? argv[1] : "../tests/fixtures");
    wall(argc > 1 ? argv[1] : "../tests/fixtures");
    printf("camera_test: %d checks, %d failed\n", n, bad);
    return bad ? 1 : 0;
}
