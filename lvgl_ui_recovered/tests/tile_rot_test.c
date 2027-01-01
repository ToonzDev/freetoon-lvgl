/* Host test for tile_rot.c, the per-tile auto-rotate configuration.
 * What it guards: the file format can grow without a migration.
 *  - write -> reset -> read gives the same configuration;
 *  - keys this version does not know (a newer version's fields) survive a round trip, also
 *    after the known fields are edited;
 *  - bad, odd or hostile lines are ignored and never crash; gaps and order do not matter;
 *  - lists and slot numbers have no small fixed limit (512 members, slot 4095);
 *  - a tile's setup can be carried with it (export / import) and cleared;
 *  - edits from two threads do not corrupt it.
 * make test-tile-rot (in src/) */
#include "../src/tile_rot.c"
#include <unistd.h>

static int fails = 0;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static char tmpl[] = "/tmp/tile_rot_test_XXXXXX";

/* write everything to a file and read it back as a config load would */
static void roundtrip(void) {
    int fd = mkstemp(tmpl);
    FILE * f = fdopen(fd, "w");
    tile_rot_write(f);
    fclose(f);
    tile_rot_reset();
    f = fopen(tmpl, "r");
    char line[1200];
    while (fgets(line, sizeof line, f)) {
        char k[64], v[1088];
        if (sscanf(line, "%63[^=]=%1087[^\n]", k, v) != 2) continue;
        if (!strncmp(k, "tile_rot_", 9)) tile_rot_kv(k + 9, v);
    }
    fclose(f);
    unlink(tmpl);
    strcpy(tmpl, "/tmp/tile_rot_test_XXXXXX");
}
static int text_has(int slot, const char * want) {      /* export contains this line */
    char * t = tile_rot_export(slot);
    int r = t && strstr(t, want) != NULL;
    free(t);
    return r;
}

static void test_basic(void) {
    tile_rot_reset();
    roundtrip();                                                  /* nothing stored: writing must not touch a NULL table (UBSan) */
    CHECK(g_n == 0);
    CHECK(!tile_rot_on(4) && tile_rot_count(4) == 0 && tile_rot_secs(4) == 10);
    CHECK(tile_rot_set_member(4, "local:energy", 1));
    CHECK(tile_rot_set_member(4, "local:agenda", 1));
    CHECK(tile_rot_set_member(4, "local:energy", 1));            /* twice: still once */
    CHECK(tile_rot_count(4) == 2);
    CHECK(!tile_rot_on(4));                                       /* members alone do not switch it on */
    tile_rot_set_on(4, 1);
    CHECK(tile_rot_on(4) && tile_rot_is_on_flag(4));
    char id[64];
    CHECK(tile_rot_member(4, 0, id, sizeof id) && !strcmp(id, "local:energy"));
    CHECK(tile_rot_member(4, 1, id, sizeof id) && !strcmp(id, "local:agenda"));
    CHECK(!tile_rot_member(4, 2, id, sizeof id));
    CHECK(tile_rot_has(4, "local:agenda") && !tile_rot_has(4, "nope"));
    tile_rot_set_secs(4, 1);   CHECK(tile_rot_secs(4) == 3);       /* clamped */
    tile_rot_set_secs(4, 999); CHECK(tile_rot_secs(4) == 120);
    tile_rot_set_secs(4, 20);  CHECK(tile_rot_secs(4) == 20);
    CHECK(tile_rot_set_member(4, "local:energy", 0) && tile_rot_count(4) == 1);
    CHECK(tile_rot_member(4, 0, id, sizeof id) && !strcmp(id, "local:agenda"));
    CHECK(tile_rot_set_member(4, "never-there", 0));              /* removing a stranger is fine */
    tile_rot_clear(4);
    CHECK(!tile_rot_on(4) && tile_rot_count(4) == 0 && tile_rot_secs(4) == 10);
    CHECK(tile_rot_export(4) == NULL);                            /* an empty tile says nothing */
    tile_rot_set_on(9, 0);                                        /* switching off what is not there: no entry */
    CHECK(g_n == 0);
}

static void test_roundtrip(void) {
    tile_rot_reset();
    tile_rot_set_version(1);
    tile_rot_set_member(4, "a", 1); tile_rot_set_member(4, "b:c", 1); tile_rot_set_on(4, 1); tile_rot_set_secs(4, 7);
    tile_rot_set_member(16, "-", 1); tile_rot_set_member(16, "local:waste", 1);         /* on = 0 but kept */
    roundtrip();
    CHECK(tile_rot_version() == 1);
    CHECK(tile_rot_on(4) && tile_rot_secs(4) == 7 && tile_rot_count(4) == 2);
    CHECK(!tile_rot_is_on_flag(16) && tile_rot_count(16) == 2 && tile_rot_has(16, "-"));
    char id[64];
    CHECK(tile_rot_member(4, 1, id, sizeof id) && !strcmp(id, "b:c"));
}

static void test_unknown_kept(void) {
    tile_rot_reset();
    tile_rot_kv("5_on", "1"); tile_rot_kv("5_m0", "x");
    tile_rot_kv("5_l2_m0", "second-list");          /* a field of some future version */
    tile_rot_kv("5_mode", "fade");
    tile_rot_kv("default_secs", "15");              /* an unknown top-level key */
    tile_rot_kv("version", "7");                    /* a newer format version is kept too */
    roundtrip();
    CHECK(tile_rot_version() == 7);
    CHECK(text_has(5, "l2_m0=second-list") && text_has(5, "mode=fade"));
    /* edit the known fields: the unknown ones stay */
    tile_rot_set_member(5, "y", 1); tile_rot_set_member(5, "x", 0); tile_rot_set_secs(5, 30);
    roundtrip();
    CHECK(text_has(5, "l2_m0=second-list") && text_has(5, "mode=fade") && tile_rot_count(5) == 1 && tile_rot_secs(5) == 30);
    int fd = mkstemp(tmpl); FILE * f = fdopen(fd, "w"); tile_rot_write(f); fclose(f);
    f = fopen(tmpl, "r"); char buf[4096] = ""; size_t n = fread(buf, 1, sizeof buf - 1, f); buf[n] = 0; fclose(f); unlink(tmpl);
    strcpy(tmpl, "/tmp/tile_rot_test_XXXXXX");
    CHECK(strstr(buf, "tile_rot_default_secs=15\n") != NULL);
    /* clearing a tile also clears its unknown fields (it is that tile's setup) */
    tile_rot_clear(5);
    CHECK(!text_has(5, "mode=fade"));
}

static void test_odd_input(void) {
    tile_rot_reset();
    /* order does not matter, a gap closes up, a repeated index or id is dropped */
    tile_rot_kv("3_m2", "c"); tile_rot_kv("3_m0", "a"); tile_rot_kv("3_m5", "e"); tile_rot_kv("3_m2", "dup-index"); tile_rot_kv("3_m7", "a");
    CHECK(tile_rot_count(3) == 3);
    char id[16];
    CHECK(tile_rot_member(3, 0, id, sizeof id) && !strcmp(id, "a"));
    CHECK(tile_rot_member(3, 1, id, sizeof id) && !strcmp(id, "c"));
    CHECK(tile_rot_member(3, 2, id, sizeof id) && !strcmp(id, "e"));
    roundtrip();
    CHECK(tile_rot_count(3) == 3 && text_has(3, "m0=a\nm1=c\nm2=e\n"));       /* renumbered without gaps */
    /* rubbish is ignored, nothing crashes */
    tile_rot_kv("abc_on", "1");                        /* not a tile number: kept as an unknown top-level key */
    tile_rot_kv("-1_on", "1");
    CHECK(!tile_rot_is_on_flag(-1) && !tile_rot_is_on_flag(0));
    CHECK(!tile_rot_kv("99999_on", "1"));                 /* a slot number beyond the limit */
    CHECK(!tile_rot_kv("5", "1"));
    CHECK(!tile_rot_kv("5x_on", "1"));
    CHECK(!tile_rot_kv("", ""));
    CHECK(!tile_rot_kv(NULL, "1"));
    tile_rot_kv("6_m0", "");                           /* an empty id */
    tile_rot_kv("6_m1", "bad\tid");                    /* a control character */
    tile_rot_kv("6_m99999999999", "huge-index");
    tile_rot_kv("6_m", "no-digits");
    tile_rot_kv("6_", "empty-field");
    CHECK(tile_rot_count(6) == 0);
    tile_rot_kv("6_secs", "banana"); CHECK(tile_rot_secs(6) == 3);           /* atoi 0 -> clamped */
    CHECK(!tile_rot_set_member(6, "", 1) && !tile_rot_set_member(6, NULL, 1) && !tile_rot_set_member(6, "tab\there", 1));
    char longid[300]; memset(longid, 'x', sizeof longid - 1); longid[sizeof longid - 1] = 0;
    CHECK(!tile_rot_set_member(6, longid, 1));
    CHECK(!tile_rot_set_member(-1, "a", 1) && !tile_rot_set_member(TILE_ROT_SCRATCH + 1, "a", 1));
    CHECK(tile_rot_count(-1) == 0 && tile_rot_secs(-5) == 10 && !tile_rot_on(100000));
}

static void test_limits(void) {
    tile_rot_reset();
    char id[32];
    int ok = 0;
    for (int i = 0; i < 600; i++) { snprintf(id, sizeof id, "app-%d", i); ok += tile_rot_set_member(2, id, 1); }
    CHECK(ok == TILE_ROT_MEMBERS_MAX && tile_rot_count(2) == TILE_ROT_MEMBERS_MAX);       /* far beyond the old 16 */
    roundtrip();
    CHECK(tile_rot_count(2) == TILE_ROT_MEMBERS_MAX);
    CHECK(tile_rot_member(2, 511, id, sizeof id) && !strcmp(id, "app-511"));
    CHECK(tile_rot_set_member(TILE_ROT_SLOT_MAX, "z", 1) && tile_rot_count(TILE_ROT_SLOT_MAX) == 1);   /* a big slot number */
    CHECK(tile_rot_set_member(TILE_ROT_SCRATCH, "z", 1) && tile_rot_count(TILE_ROT_SCRATCH) == 1);     /* the layout editor's notes: */
    roundtrip();
    CHECK(tile_rot_count(TILE_ROT_SLOT_MAX) == 1);
    CHECK(tile_rot_count(TILE_ROT_SCRATCH) == 0);                                                      /* not in the file */
    /* many tiles */
    tile_rot_reset();
    for (int s = 0; s < 200; s++) tile_rot_set_member(s, "q", 1);
    roundtrip();
    int cnt = 0; for (int s = 0; s < 200; s++) cnt += tile_rot_count(s) == 1;
    CHECK(cnt == 200);
}

static void test_export_import(void) {
    tile_rot_reset();
    tile_rot_set_member(4, "a", 1); tile_rot_set_member(4, "b", 1); tile_rot_set_on(4, 1); tile_rot_set_secs(4, 9);
    tile_rot_kv("4_future", "keep-me");
    char * blob = tile_rot_export(4);
    CHECK(blob != NULL);
    tile_rot_clear(4);
    CHECK(tile_rot_count(4) == 0);
    tile_rot_import(7, blob);                           /* the tile moved to slot 7 */
    CHECK(tile_rot_on(7) && tile_rot_secs(7) == 9 && tile_rot_count(7) == 2 && text_has(7, "future=keep-me"));
    tile_rot_import(7, NULL);                           /* NULL clears */
    CHECK(tile_rot_count(7) == 0 && tile_rot_export(7) == NULL);
    tile_rot_import(8, "");                             /* empty text clears too */
    tile_rot_import(8, "garbage without equals\non=1\nm0=z\n=novalue\n");
    CHECK(tile_rot_on(8) && tile_rot_count(8) == 1);
    free(blob);
}

static void test_csv(void) {
    tile_rot_reset();
    tile_rot_set_members_csv(4, " a , b,,c ,  , a,d ");
    CHECK(tile_rot_count(4) == 4);                      /* trimmed, empties and the repeat dropped */
    char out[64];
    tile_rot_members_csv(4, out, sizeof out);
    CHECK(!strcmp(out, "a,b,c,d"));
    tile_rot_members_csv(4, out, 6);                    /* too small: whole ids only */
    CHECK(!strcmp(out, "a,b,c"));                       /* 5 characters + the end fit in 6 */
    tile_rot_members_csv(4, out, 5);
    CHECK(!strcmp(out, "a,b"));
    tile_rot_set_members_csv(4, "");                    /* an empty text empties the list */
    CHECK(tile_rot_count(4) == 0);
    tile_rot_members_csv(99, out, sizeof out); CHECK(out[0] == 0);
}

/* two threads editing and writing: no crash, no corruption (run under ASan) */
static void * worker(void * arg) {
    int base = (int)(intptr_t)arg;
    char id[16];
    for (int i = 0; i < 2000; i++) {
        snprintf(id, sizeof id, "m%d", i % 40);
        tile_rot_set_member(base + i % 5, id, (i / 7) % 2);
        tile_rot_set_on(base + i % 5, i % 3 != 0);
        if (i % 50 == 0) { FILE * f = fopen("/dev/null", "w"); tile_rot_write(f); fclose(f); }
        char * t = tile_rot_export(base + i % 5);
        free(t);
        if (i % 97 == 0) tile_rot_clear(base + i % 5);
    }
    return NULL;
}
static void test_threads(void) {
    tile_rot_reset();
    pthread_t a, b;
    pthread_create(&a, NULL, worker, (void *)(intptr_t)0);
    pthread_create(&b, NULL, worker, (void *)(intptr_t)3);      /* overlapping slots on purpose */
    pthread_join(a, NULL); pthread_join(b, NULL);
    roundtrip();
    CHECK(1);
}

int main(void) {
    test_basic();
    test_roundtrip();
    test_unknown_kept();
    test_odd_input();
    test_limits();
    test_export_import();
    test_csv();
    test_threads();
    tile_rot_reset();
    if (fails) { fprintf(stderr, "%d check(s) failed\n", fails); return 1; }
    printf("tile_rot_test: all checks passed\n");
    return 0;
}
