/* toonui_good.c - see toonui_good.h. */
#include "toonui_good.h"
#include "sha2.h"
#include "msgstore.h"
#include "settings.h"
#include "i18n.h"
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#ifndef BUILD_VERSION
#define BUILD_VERSION "dev"
#endif

extern void update_modal_set_skipped_version(const char * ver);

/* The hex SHA-256 of a file into out[65]; 0 = done. */
static int file_sha256_hex(const char * path, char out[65]) {
    FILE * f = fopen(path, "rb");
    if (!f) return -1;
    sha256_ctx_t c;
    sha256_init(&c);
    uint8_t buf[16384];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) {
        sha256_update(&c, buf, n);
        usleep(1000);                      /* a Toon 1 hashes ~4 MB: leave the UI room */
    }
    int err = ferror(f);
    fclose(f);
    if (err) return -1;
    uint8_t h[32];
    sha256_final(&c, h);
    for (int i = 0; i < 32; i++) snprintf(out + 2 * i, 3, "%02x", h[i]);
    return 0;
}

static void * good_thread(void * arg) {
    (void)arg;
    sleep(TOONUI_GOOD_AFTER_S);
    char now[65], was[80] = "";
    /* the binary this process runs, also when an update replaced the file meanwhile */
    if (file_sha256_hex("/proc/self/exe", now) != 0) return NULL;
    FILE * f = fopen(TOONUI_GOOD_FILE, "r");
    if (f) { if (!fgets(was, sizeof was, f)) was[0] = 0; fclose(f); }
    was[strcspn(was, "\r\n")] = 0;
    if (!strcmp(was, now)) return NULL;     /* already marked: no flash write on every start */
    f = fopen(TOONUI_GOOD_FILE ".new", "w");
    if (!f) return NULL;
    fprintf(f, "%s\n", now);
    int ok = fflush(f) == 0 && fsync(fileno(f)) == 0;
    fclose(f);
    if (ok && rename(TOONUI_GOOD_FILE ".new", TOONUI_GOOD_FILE) == 0)
        fprintf(stderr, "[good] %s ran %d s: marked as the last version that works\n", BUILD_VERSION, TOONUI_GOOD_AFTER_S);
    else
        unlink(TOONUI_GOOD_FILE ".new");
    return NULL;
}

/* The guard put the previous version back: tell the user once, and skip the failed version in the
 * update screen (else it is offered, and installed by auto-update, again at once). */
static void report_rollback(void) {
    FILE * f = fopen(TOONUI_ROLLBACK_FILE, "r");
    if (!f) return;
    char failed[48] = "";
    if (!fgets(failed, sizeof failed, f)) failed[0] = 0;
    fclose(f);
    unlink(TOONUI_ROLLBACK_FILE);
    failed[strcspn(failed, "\r\n")] = 0;
    for (char * p = failed; *p; p++)                  /* a version name only: digits, dots, letters, - */
        if (!((*p >= '0' && *p <= '9') || *p == '.' || *p == '-' || (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z'))) { *p = 0; break; }
    char text[320];
    if (failed[0]) {
        snprintf(text, sizeof text,
                 tr("FreeToon %s startte niet goed op en is teruggezet naar de vorige versie (%s). "
                    "Versie %s wordt bij Updates overgeslagen; je kunt hem daar later alsnog installeren.",
                    "FreeToon %s did not start properly and was put back to the previous version (%s). "
                    "Version %s is skipped in Updates; you can still install it there later."),
                 failed, BUILD_VERSION, failed);
        update_modal_set_skipped_version(failed);
    } else {
        snprintf(text, sizeof text,
                 tr("Een nieuwe versie van FreeToon startte niet goed op. De vorige versie (%s) is teruggezet.",
                    "A new version of FreeToon did not start properly. The previous version (%s) was put back."),
                 BUILD_VERSION);
    }
    fprintf(stderr, "[good] rolled back from %s to %s\n", failed[0] ? failed : "a new version", BUILD_VERSION);
    msgstore_create_later("system", "update", text);
}

void toonui_good_start(void) {
    report_rollback();
    pthread_t t;
    if (pthread_create(&t, NULL, good_thread, NULL) == 0) pthread_detach(t);
}
