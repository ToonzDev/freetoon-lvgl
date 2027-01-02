/* Host test for tile_slots.c: every app's tile value stays its own.
 *  - an app whose state.json has no top-level "value" (PostNL, P2000) starts
 *    empty, not with the previous app's value (it showed the AEX change);
 *  - a nested or non-string "value" is not a tile value;
 *  - a rescan (Marketplace: install / remove / refresh) keeps each app's
 *    posted value, by id, also when the directory order changes;
 *  - a removed app is gone, a new one starts empty.
 * Fake apps in a temp dir via $TOONUI_INTEG_ROOT.  make test-tiles (in src/) */
#include "../src/tile_rot.c"
#include "../src/tile_slots.c"
#include <stdarg.h>
#include <unistd.h>

settings_t settings;
vent_state_t vent_state;
ha_state_t ha_state;
int water_configured(void) { return 0; }
void settings_save(void) {}
int boxtalk_subscribe_service(const char * s) { (void)s; return 0; }
static int n_shown = 0;
int notify_show(const char * src, const char * key, const char * text) { (void)src; (void)key; (void)text; n_shown++; return 0; }
int notify_clear(const char * src, const char * key) { (void)src; (void)key; return 0; }
void tile_app_rescan(void) {}      /* the apps' own tiles (tile_app.c): scripts/app_tile_test.sh */
/* the BLE tiles (blesens.c) are not part of this test */
const char * blesens_tile_label(int k) { (void)k; return ""; }
int blesens_tile_enabled(int k) { (void)k; return 0; }
const char * blesens_tile_id(int k) { (void)k; return ""; }

static int fails = 0;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static char root[256];

static void put(const char * rel, const char * fmt, ...) {
    char p[512];
    snprintf(p, sizeof p, "%s/%s", root, rel);
    FILE * f = fopen(p, "w");
    if (!f) { perror(p); exit(2); }
    va_list ap; va_start(ap, fmt); vfprintf(f, fmt, ap); va_end(ap);
    fclose(f);
}

static void app(const char * id, const char * vfield) {
    char d[512];
    snprintf(d, sizeof d, "%s/%s", root, id);
    mkdir(d, 0755);
    char rel[96];
    snprintf(rel, sizeof rel, "%s/manifest.json", id);
    put(rel, "{ \"id\": \"%s\", \"name\": \"%s\", \"service_id\": \"%s\",\n"
             "  \"tile\": { \"title\": \"%s\", \"value_field\": \"%s\", \"subtitle_field\": \"sub\" },\n"
             "  \"detail_screen\": { \"type\": \"plugin\", \"library\": \"%s_ui.so\" } }\n",
        id, id, id, id, vfield, id);
}

static const char * val(const char * id) {
    const integration_meta_t * m = tile_slots_integration_by_id(id);
    return m ? (const char *)m->latest_value : NULL;
}
static const char * sub(const char * id) {
    const integration_meta_t * m = tile_slots_integration_by_id(id);
    return m ? (const char *)m->latest_subtitle : NULL;
}

int main(void) {
    snprintf(root, sizeof root, "/tmp/tile_slots_test.%d", (int)getpid());
    mkdir(root, 0755);
    setenv("TOONUI_INTEG_ROOT", root, 1);

    /* json_top_str */
    char o[64];
    CHECK(json_top_str("{\"a\":{\"value\":\"x\"},\"value\":\"y\"}", "value", o, sizeof o) && !strcmp(o, "y"));
    CHECK(!json_top_str("{\"list\":[{\"value\":\"x\"}]}", "value", o, sizeof o) && o[0] == 0);
    CHECK(!json_top_str("{\"value\": 12}", "value", o, sizeof o) && o[0] == 0);
    CHECK(!json_top_str("{\"title\":\"value\"}", "value", o, sizeof o) && o[0] == 0);   /* a value, not a key */
    CHECK(json_top_str("{ \"note\":\"a \\\"value\\\": b\", \"value\" : \"1,5\" }", "value", o, sizeof o) && !strcmp(o, "1,5"));
    CHECK(json_top_str("{\"value\":\"abcdefghij\"}", "value", o, 5) && !strcmp(o, "abcd"));

    /* the .16 set: stocks has a tile-shaped state.json, postnl a parcel list */
    const char * ids[] = { "agenda", "domoticz", "homeassistant", "nlalert", "p2000",
                           "sonos", "teletekst", "temperaturelogger" };
    for (size_t i = 0; i < sizeof ids / sizeof ids[0]; i++) app(ids[i], "value");
    app("stocks", "price");
    app("postnl", "value");
    put("stocks/state.json", "{\n  \"ticker\": \"^AEX\",\n  \"value\": \"912,34\",\n  \"subtitle\": \"+0,45%%\"\n}\n");
    put("postnl/state.json", "{\"updated\":1,\"configured\":1,\"receiver\":[{\"carrier\":\"DHL\",\"title\":\"x\"}],\"sender\":[]}");
    put("p2000/state.json", "{\"items\":[{\"value\":\"nested\",\"subtitle\":\"nested\"}]}");

    tile_slots_init();
    CHECK(tile_slots_integration_count() == 10);
    CHECK(!strcmp(val("stocks"), "912,34") && !strcmp(sub("stocks"), "+0,45%"));
    CHECK(!strcmp(val("postnl"), "") && !strcmp(sub("postnl"), ""));
    CHECK(!strcmp(val("p2000"), "") && !strcmp(sub("p2000"), ""));
    CHECK(!strcmp(val("teletekst"), ""));

    /* posts land on their own app only */
    tile_slots_set_value("postnl", "Geen", "Geen pakketten verwacht", "");
    tile_slots_set_title("postnl", "DHL");
    tile_slots_set_value("stocks", "915,00", "+0,70%", NULL);
    CHECK(!strcmp(val("postnl"), "Geen") && !strcmp(sub("postnl"), "Geen pakketten verwacht"));
    CHECK(!strcmp(val("stocks"), "915,00"));
    CHECK(!strcmp(val("sonos"), ""));

    /* a rescan (Marketplace refresh) keeps the posted values */
    tile_slots_init();
    CHECK(!strcmp(val("postnl"), "Geen") && !strcmp(sub("postnl"), "Geen pakketten verwacht"));
    CHECK(!strcmp(val("stocks"), "915,00") && !strcmp(sub("stocks"), "+0,70%"));

    /* install one, remove one: the directory order changes, values stay by id */
    app("verkeer", "value");
    char cmd[600];
    snprintf(cmd, sizeof cmd, "rm -rf %s/teletekst", root);
    CHECK(system(cmd) == 0);
    tile_slots_init();
    CHECK(tile_slots_integration_count() == 10);
    CHECK(tile_slots_integration_by_id("teletekst") == NULL);
    CHECK(!strcmp(val("verkeer"), ""));
    CHECK(!strcmp(val("postnl"), "Geen") && !strcmp(val("stocks"), "915,00"));
    for (int i = 0; i < tile_slots_integration_count(); i++) {
        const integration_meta_t * m = tile_slots_integration_at(i);
        if (strcmp(m->id, "postnl") && strcmp(m->id, "stocks"))
            CHECK(((const char *)m->latest_value)[0] == 0);
    }

    /* auto-rotate: the member in turn is shown; a member that is not usable (an app that was
     * uninstalled) is skipped; none usable = the tile's own fixed binding */
    tile_rot_reset();
    tile_slots_bind(4, "local:energy");
    tile_rot_set_member(4, "stocks", 1); tile_rot_set_member(4, "gone-app", 1); tile_rot_set_on(4, 1);
    for (int i = 0; i < 3; i++) CHECK(tile_slots_binding(4) && !strcmp(tile_slots_binding(4), "stocks"));
    CHECK(!strcmp(tile_slots_binding_raw(4), "local:energy"));            /* the fixed one is untouched */
    CHECK(tile_slots_rotating(4));
    tile_rot_reset();
    tile_rot_set_member(4, "gone-1", 1); tile_rot_set_member(4, "gone-2", 1); tile_rot_set_on(4, 1);
    CHECK(!strcmp(tile_slots_binding(4), "local:energy"));                /* nothing usable: back to the fixed one */
    tile_rot_reset();
    tile_rot_set_member(4, "stocks", 1); tile_rot_set_member(4, "postnl", 1); tile_rot_set_member(4, "-", 1); tile_rot_set_on(4, 1);
    { const char * b = tile_slots_binding(4);
      CHECK(!b || !strcmp(b, "stocks") || !strcmp(b, "postnl")); }       /* "-" = the tile's own content = NULL */
    tile_rot_set_on(4, 0);
    CHECK(!strcmp(tile_slots_binding(4), "local:energy") && !tile_slots_rotating(4));
    tile_rot_reset();
    tile_rot_set_member(0, "-", 1); tile_rot_set_on(0, 1);
    CHECK(tile_slots_binding(0) == NULL);                                  /* a fixed home tile showing its own content */
    CHECK(tile_slots_binding(-1) == NULL && tile_slots_binding(TILE_SLOT_COUNT) == NULL);
    /* a changed list is seen at once (the answer is cached per turn); the position; a touch freezes the rotation */
    tile_rot_reset();
    tile_rot_set_member(4, "stocks", 1); tile_rot_set_member(4, "postnl", 1); tile_rot_set_on(4, 1);
    { int n = 0; int pos = tile_slots_rot_pos(4, &n); CHECK(n == 2 && pos >= 0 && pos < 2); }
    tile_rot_set_member(4, "stocks", 0);                                   /* only postnl is left */
    CHECK(!strcmp(tile_slots_binding(4), "postnl"));
    { int n = 0; CHECK(tile_slots_rot_pos(4, &n) == 0 && n == 1); }
    tile_rot_set_member(4, "stocks", 1);
    tile_rot_set_member(4, "p2000", 1);             /* three: 3.3 s can be one or two turns, both change it */
    tile_rot_set_secs(4, 3);
    { char first[64]; snprintf(first, sizeof first, "%s", tile_slots_binding(4));
      usleep(3300000);                                                     /* one turn (3 s) later: the other member */
      CHECK(strcmp(first, tile_slots_binding(4)) != 0); }
    CHECK(!tile_slots_rot_paused());
    tile_slots_rot_touch();
    CHECK(tile_slots_rot_paused());
    { char keep[64]; snprintf(keep, sizeof keep, "%s", tile_slots_binding(4));
      usleep(3300000);                                                     /* longer than one turn (3 s) */
      CHECK(!strcmp(tile_slots_binding(4), keep)); }                       /* still the one that was shown at the touch */
    tile_rot_reset();

    snprintf(cmd, sizeof cmd, "rm -rf %s", root);
    CHECK(system(cmd) == 0);
    if (fails) { fprintf(stderr, "tile_slots_test: %d FAILED\n", fails); return 1; }
    printf("tile_slots_test: all OK\n");
    return 0;
}
