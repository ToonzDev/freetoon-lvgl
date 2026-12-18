/* Host test for schedule_retoon.c: the weekly program and the preset
 * temperatures in toon-boilerd's thermostat.json (#121). Synthetic file in
 * ReToon's format; `make test-retoon-json`. */
#include "../src/schedule.h"
#include "../src/minijson.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

schedule_entry_t schedule_entries[SCHEDULE_MAX];
int schedule_count;

static int fails;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static const char * SAMPLE =
    "{\n"
    "  \"version\": 2,\n"
    "  \"presets\": {\n"
    "    \"comfort\": 20.0,\n"
    "    \"home\": 19.5,\n"
    "    \"sleep\": 15.5,\n"
    "    \"away\": 12\n"
    "  },\n"
    "  \"program_enabled\": true,\n"
    "  \"program\": [\n"
    "    [[\"06:30\", \"comfort\"], [\"22:30\", \"sleep\"]],\n"
    "    [[\"06:30\", \"comfort\"], [\"22:30\", \"sleep\"]],\n"
    "    [[\"06:30\", \"comfort\"], [\"22:30\", \"sleep\"]],\n"
    "    [[\"06:30\", \"comfort\"], [\"22:30\", \"sleep\"]],\n"
    "    [[\"06:30\", \"comfort\"], [\"08:00\", \"away\"], [\"17:00\", \"home\"], [\"22:30\", \"sleep\"]],\n"
    "    [[\"08:00\", \"home\"], [\"23:00\", \"sleep\"]],\n"
    "    [[\"08:00\", \"home\"], [\"23:00\", \"sleep\"]]\n"
    "  ],\n"
    "  \"extra\": {\"comfort\": \"not a preset\"}\n"
    "}\n";

static double preset(const char * js, const char * name) {
    char k[32]; double v = -1;
    snprintf(k, sizeof k, "presets.%s", name);
    return mj_num(js, k, &v) ? v : -1;
}

int main(void) {
    static char out[32768], out2[32768];
    /* a preset changed, everything else byte for byte */
    CHECK(schedule_retoon_preset_splice(SAMPLE, 2, 1450, out, sizeof out) == 0);
    CHECK(preset(out, "sleep") == 14.5);
    CHECK(preset(out, "comfort") == 20.0 && preset(out, "home") == 19.5 && preset(out, "away") == 12);
    CHECK(strstr(out, "\"sleep\": 14.5,\n") != NULL);
    CHECK(strlen(out) == strlen(SAMPLE));                     /* "15.5" -> "14.5": same length */
    CHECK(strstr(out, "\"extra\": {\"comfort\": \"not a preset\"}") != NULL);
    CHECK(schedule_retoon_parse(out) == 16);
    /* whole degrees and the last key (no comma after it) */
    CHECK(schedule_retoon_preset_splice(SAMPLE, 3, 1600, out, sizeof out) == 0);
    CHECK(preset(out, "away") == 16.0);
    CHECK(strstr(out, "\"away\": 16.0\n  }") != NULL);
    /* two decimals kept */
    CHECK(schedule_retoon_preset_splice(SAMPLE, 0, 2125, out, sizeof out) == 0);
    CHECK(preset(out, "comfort") == 21.25);
    /* a preset missing from the object is added */
    const char * nohome = "{\"presets\": {\"comfort\": 20, \"sleep\": 15}, \"program\": []}";
    CHECK(schedule_retoon_preset_splice(nohome, 1, 1900, out, sizeof out) == 0);
    CHECK(preset(out, "home") == 19.0 && preset(out, "comfort") == 20 && preset(out, "sleep") == 15);
    const char * empty = "{\"presets\": {}, \"program\": []}";
    CHECK(schedule_retoon_preset_splice(empty, 1, 1900, out, sizeof out) == 0);
    CHECK(!strcmp(out, "{\"presets\": {\"home\": 19.0}, \"program\": []}"));
    /* refused: no presets object, a non-number, a bad preset, too small a buffer */
    CHECK(schedule_retoon_preset_splice("{\"program\": []}", 1, 1900, out, sizeof out) != 0);
    CHECK(schedule_retoon_preset_splice("{\"presets\": {\"home\": \"x\"}}", 1, 1900, out, sizeof out) != 0);
    CHECK(schedule_retoon_preset_splice(SAMPLE, 4, 1900, out, sizeof out) != 0);
    CHECK(schedule_retoon_preset_splice(SAMPLE, 1, 1900, out, 40) != 0);

    /* top-level fields: temp_offset and preheat, as ReToon's web page keeps them */
    double v = 0;
    CHECK(schedule_retoon_key_splice(SAMPLE, "temp_offset", "-1.5", out, sizeof out) == 0);   /* added */
    CHECK(mj_num(out, "temp_offset", &v) && v == -1.5);
    CHECK(!strncmp(out, "{\n\t\"temp_offset\":\t-1.5,\n  \"version\": 2,", 39));
    CHECK(schedule_retoon_parse(out) == 16 && preset(out, "sleep") == 15.5);
    CHECK(schedule_retoon_key_splice(out, "temp_offset", "0.5", out2, sizeof out2) == 0);     /* replaced */
    CHECK(mj_num(out2, "temp_offset", &v) && v == 0.5 && strstr(out2, "-1.5") == NULL);
    CHECK(schedule_retoon_key_splice(out2, "temp_offset", NULL, out, sizeof out) == 0);       /* removed */
    CHECK(!strcmp(out, SAMPLE));                              /* exactly the file it was */
    CHECK(schedule_retoon_key_splice(SAMPLE, "temp_offset", NULL, out, sizeof out) == 0 && !strcmp(out, SAMPLE));
    /* the last field (no comma after it) removed with the comma before it */
    CHECK(schedule_retoon_key_splice("{\"program\": [], \"preheat\": true}", "preheat", NULL, out, sizeof out) == 0);
    CHECK(!strcmp(out, "{\"program\": []}"));
    CHECK(schedule_retoon_key_splice("{\"preheat\": true, \"program\": []}", "preheat", "false", out, sizeof out) == 0);
    CHECK(!strcmp(out, "{\"preheat\": false, \"program\": []}") && !mj_bool(out, "preheat"));
    CHECK(schedule_retoon_key_splice("{}", "preheat", "true", out, sizeof out) == 0);
    CHECK(mj_bool(out, "preheat"));
    /* refused: an object where a plain value belongs */
    CHECK(schedule_retoon_key_splice("{\"preheat\": {\"a\": 1}}", "preheat", "true", out, sizeof out) != 0);
    /* strings (max_flow_mode), and max_flow next to max_flow_mode / max_flow_curve */
    const char * TH = "{\"max_flow_mode\": \"boiler\", \"max_flow\": 45, \"max_flow_curve\": {\"cold\": -10}, \"max_rate\": 3}";
    CHECK(schedule_retoon_key_splice(TH, "max_flow_mode", "\"fixed\"", out, sizeof out) == 0);
    CHECK(!strcmp(out, "{\"max_flow_mode\": \"fixed\", \"max_flow\": 45, \"max_flow_curve\": {\"cold\": -10}, \"max_rate\": 3}"));
    CHECK(schedule_retoon_key_splice(out, "max_flow", "60", out2, sizeof out2) == 0);
    CHECK(!strcmp(out2, "{\"max_flow_mode\": \"fixed\", \"max_flow\": 60, \"max_flow_curve\": {\"cold\": -10}, \"max_rate\": 3}"));
    CHECK(schedule_retoon_key_splice("{\"a\": \"x\\\"y\", \"b\": 1}", "a", "\"z\"", out, sizeof out) == 0 &&
          !strcmp(out, "{\"a\": \"z\", \"b\": 1}"));                    /* an escaped quote inside */
    CHECK(schedule_retoon_key_splice("{\"a\": \"open", "a", "\"z\"", out, sizeof out) != 0);   /* unterminated */

    /* through the file: preset then program, both kept */
    char path[] = "/tmp/rt_thermo_XXXXXX";
    int fd = mkstemp(path);
    CHECK(fd >= 0);
    CHECK(write(fd, SAMPLE, strlen(SAMPLE)) == (ssize_t)strlen(SAMPLE));
    close(fd);
    setenv("RETOON_THERMOSTAT_JSON", path, 1);
    CHECK(schedule_retoon_set_preset(1, 1850) == 0);
    CHECK(schedule_retoon_load() == 0 && schedule_count == 16);
    schedule_entries[0].start_hour = 7;
    CHECK(schedule_retoon_save() == 0);
    FILE * f = fopen(path, "r");
    size_t n = f ? fread(out2, 1, sizeof out2 - 1, f) : 0;
    if (f) fclose(f);
    out2[n] = 0;
    CHECK(preset(out2, "home") == 18.5 && preset(out2, "sleep") == 15.5);
    CHECK(strstr(out2, "[\"07:30\", \"comfort\"]") != NULL);
    CHECK(strstr(out2, "\"program_enabled\": true") && strstr(out2, "\"version\": 2") && strstr(out2, "\"extra\""));
    CHECK(schedule_retoon_set_preset(1, 400) != 0);            /* out of range: file untouched */
    unlink(path);
    CHECK(schedule_retoon_set_preset(1, 1900) != 0);           /* no file */

    if (fails) { fprintf(stderr, "%d check(s) failed\n", fails); return 1; }
    printf("schedule_retoon: all checks passed\n");
    return 0;
}
