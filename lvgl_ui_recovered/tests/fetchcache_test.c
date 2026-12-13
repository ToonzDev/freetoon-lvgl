/* Host test for fetchcache.c: a saved answer comes back only for the same key,
 * and a damaged or old-format file is ignored.  make test-fetchcache (in src/) */
#include "../src/fetchcache.h"
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

#define PATH "/tmp/ftcache_fctest"   /* SIM build: FC_DIR is /tmp */

int main(void) {
    char out[256];
    const char * body = "{\"city\":\"Utrecht\"}";
    unlink(PATH);

    CHECK(fc_save("fctest", "Utrecht||", body, strlen(body)) == 0);
    CHECK(fc_load("fctest", "Utrecht||", out, sizeof out, 60, NULL) == (long)strlen(body));
    CHECK(strcmp(out, body) == 0);
    /* another place: the old answer must not show */
    CHECK(fc_load("fctest", "Rotterdam||", out, sizeof out, 60, NULL) == -1);
    /* too small a buffer */
    CHECK(fc_load("fctest", "Utrecht||", out, 5, 60, NULL) == -1);

    /* a damaged answer (one byte changed, same length) */
    FILE * f = fopen(PATH, "r+b");
    CHECK(f != NULL);
    if (f) { fseek(f, -3, SEEK_END); fputc('X', f); fclose(f); }
    CHECK(fc_load("fctest", "Utrecht||", out, sizeof out, 60, NULL) == -1);

    /* a key that starts with a space, and an empty key, load as saved */
    CHECK(fc_save("fctest", " Utrecht|52.0|5.1", body, strlen(body)) == 0);
    CHECK(fc_load("fctest", " Utrecht|52.0|5.1", out, sizeof out, 60, NULL) == (long)strlen(body));
    CHECK(fc_load("fctest", "Utrecht|52.0|5.1", out, sizeof out, 60, NULL) == -1);
    CHECK(fc_save("fctest", "", body, strlen(body)) == 0);
    CHECK(fc_load("fctest", "", out, sizeof out, 60, NULL) == (long)strlen(body));

    /* a cut-off answer */
    CHECK(fc_save("fctest", "k", body, strlen(body)) == 0);
    CHECK(truncate(PATH, 40) == 0);
    CHECK(fc_load("fctest", "k", out, sizeof out, 60, NULL) == -1);

    /* a file of an older build (no header line) */
    f = fopen(PATH, "wb");
    if (f) { fputs(body, f); fclose(f); }
    CHECK(fc_load("fctest", "k", out, sizeof out, 60, NULL) == -1);

    /* bad input */
    CHECK(fc_save("fctest", "a\nb", body, strlen(body)) == -1);
    CHECK(fc_save("fctest", "k", body, 0) == -1);

    /* too old */
    CHECK(fc_save("fctest", "k", body, strlen(body)) == 0);
    CHECK(fc_load("fctest", "k", out, sizeof out, -1, NULL) == -1);

    unlink(PATH);
    printf(fails ? "fetchcache: %d FAILED\n" : "fetchcache: ok\n", fails);
    return fails != 0;
}
