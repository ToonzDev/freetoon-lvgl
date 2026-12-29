#ifndef TOON_CAMERA_H
#define TOON_CAMERA_H
/* The cameras (BACKLOG 154): up to four, each a Home Assistant camera or a URL of its own.
 *
 * Camera 1 (k = 0) is the doorbell's: the settings doorbell_camera, doorbell_stream_url and doorbell_start it always
 * had. Cameras 2..4 have their own (settings.cam_*). A camera is on the screen in two ways:
 *   - full screen (doorbell.c): a ring, a tap on its tile, POST /api/doorbell. One at a time; the worker thread here
 *     fetches the frames while it is open.
 *   - small on its home tile (tile_camera.c), which asks camera_still() for a picture now and then. */
#include <stddef.h>
#include "layout.h"

#define CAM_MAX 4

/* Its settings, never NULL. */
const char * cam_name(int k);
const char * cam_entity(int k);
const char * cam_url(int k);
const char * cam_start(int k);
int  cam_configured(int k);                              /* it has a Home Assistant camera or a URL */
const char * cam_title(int k, char * out, size_t n);     /* its name, else "Camera", "Camera 2"... */

/* The home tile of camera k, and back (-1: not a camera tile). */
static inline int cam_tile_type(int k) { return k <= 0 ? LT_CAMERA : LT_CAMERA2 + k - 1; }
static inline int cam_of_tile(int type) {
    if (type == LT_CAMERA) return 0;
    return type >= LT_CAMERA2 && type <= LT_CAMERA4 ? type - LT_CAMERA2 + 1 : -1;
}

/* ---- full screen ---- */
void camera_open(int k);              /* UI thread: start its stream (cam_start) and open it full screen */
void camera_ring(void);               /* the doorbell rings: camera 1 full screen. Any thread */
const char * camera_frame_path(void); /* the file with the newest frame (JPEG) */
int  camera_live(void);               /* the camera that is (or was last) full screen */
int  camera_live_rang(void);          /* 1 = because of a ring, 0 = opened by hand */
void camera_worker_start(void);       /* the frame worker, once and only with a camera set */

/* ---- one picture ---- */
/* Fetch a picture of camera k into the file `path` (JPEG), at least about w x h when the source can scale (Home
 * Assistant, go2rtc). Blocks up to ~8 s: not on the UI thread. 0 = ok. */
int  camera_still(int k, int w, int h, const char * path);
void camera_start_stream(int k);      /* run its start entity, when it has one; returns at once */

/* What kind of address a camera URL is, and the address of one picture of it. w > 0: ask go2rtc for that width. */
enum { CAM_URL_NONE = 0,              /* empty, or not http(s) */
       CAM_URL_FRAME,                 /* one JPEG per request (go2rtc frame.jpeg, *.jpg): nothing else will do */
       CAM_URL_PICTURE,               /* any other address: used when it answers with a JPEG */
       CAM_URL_STREAM };              /* an MJPEG stream without a single-picture form */
int  cam_url_still(const char * url, int w, char * out, size_t n);

/* The first whole JPEG in buf: 1 and its place, or 0. *seen: how far the search for its end got (start with 0). */
int  cam_jpeg_find(const unsigned char * buf, size_t len, size_t * from, size_t * to, size_t * seen);
#endif
