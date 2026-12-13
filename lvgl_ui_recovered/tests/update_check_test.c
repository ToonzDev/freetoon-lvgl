/* Host test for the update checker's pure helpers in update_check.c: version
 * compare, the tag check that guards a shell command, and the release JSON
 * reader. The .c file is included so its static helpers can be reached; the
 * network, settings and UI calls it makes are stubbed below.
 *   make test-update   (in src/) */
#define BUILD_VERSION "0.9.5"
#include "../src/update_check.c"
#include <stdio.h>
#include <string.h>

/* ---- stubs: nothing here touches the network, the settings file or the screen ---- */
settings_t settings;
int http_fetch(const char * url, char * out, size_t out_max) {
    (void)url; (void)out; (void)out_max;
    return -1;
}
int http_fetch_secure(const char * url, char * out, size_t out_max, int timeout_s) {
    (void)url; (void)out; (void)out_max; (void)timeout_s;
    return -1;
}
int notify_show(const char * type, const char * subType, const char * text) {
    (void)type; (void)subType; (void)text;
    return 0;
}
void app_updates_check_now(void) {}
int app_updates_get(char * summary, size_t n) {
    if (n) summary[0] = 0;
    return 0;
}
int app_updates_install_all(void) { return 0; }
void ui_request_restart(void) {}
/* The background-fetch queue (bgjob.c) is not part of this test: the update thread is never started. */
void bg_thread_begin(int prio) { (void)prio; }
void bg_wait_idle(int min_age_s, int quiet_s, int max_s) { (void)min_age_s; (void)quiet_s; (void)max_s; }
/* ReToon detection: the tests act as a stock FreeToon, so the answer is no. */
int platform_is_retoon(void) { return 0; }

static int fails = 0, checks = 0;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

int main(void) {
    /* Version compare: numbers, not text; an older release is never offered. */
    CHECK(is_newer_than_build("v0.9.6"), "patch newer");
    CHECK(!is_newer_than_build("v0.9.5"), "same version is not newer");
    CHECK(!is_newer_than_build("v0.9.4"), "older release is not offered");
    CHECK(is_newer_than_build("v0.10.0"), "minor newer");
    CHECK(is_newer_than_build("v0.9.10"), "0.9.10 is newer than 0.9.5");
    CHECK(is_newer_than_build("1.0.0"), "tag without the v");
    CHECK(is_newer_than_build("V1.0.0"), "capital V");
    CHECK(!is_newer_than_build("v0.9.5-3-gabc123"), "git-describe suffix ignored");
    CHECK(!is_newer_than_build(""), "empty tag");
    CHECK(!is_newer_than_build(NULL), "NULL tag");
    CHECK(ver_cmp("v0.9.10", "v0.9.9") > 0, "ver_cmp is numeric");
    CHECK(ver_cmp("v0.9.4", "v0.9.5") < 0, "ver_cmp: older");
    CHECK(ver_cmp("v1.2.3", "1.2.3") == 0, "ver_cmp ignores the v");
    CHECK(ver_cmp("v2.0.0", "v1.99.99") > 0, "major beats minor");

    int a = -1, b = -1, c = -1;
    parse_ver("v1.2.3-rc1", &a, &b, &c);
    CHECK(a == 1 && b == 2 && c == 3, "parse_ver: %d.%d.%d", a, b, c);
    parse_ver("nonsense", &a, &b, &c);
    CHECK(a == 0 && b == 0 && c == 0, "parse_ver: junk gives 0.0.0");

    /* The tag is pasted into a shell command: only [A-Za-z0-9._-] may pass. */
    CHECK(tag_is_safe("v0.9.5"), "plain tag");
    CHECK(tag_is_safe("1.0.14"), "digits and dots");
    CHECK(tag_is_safe("v1.0.0-rc_1.2"), "dash, underscore, dot");
    CHECK(!tag_is_safe(NULL), "NULL tag");
    CHECK(!tag_is_safe(""), "empty tag");
    CHECK(!tag_is_safe("v0.9.5;reboot"), "semicolon");
    CHECK(!tag_is_safe("v0.9.5 && reboot"), "space and ampersand");
    CHECK(!tag_is_safe("v$(reboot)"), "command substitution");
    CHECK(!tag_is_safe("v`reboot`"), "backticks");
    CHECK(!tag_is_safe("v0.9.5'"), "single quote");
    CHECK(!tag_is_safe("v0.9.5\""), "double quote");
    CHECK(!tag_is_safe("v0.9.5|cat"), "pipe");
    CHECK(!tag_is_safe("../v0.9.5"), "slash");
    CHECK(!tag_is_safe("v0.9.5\n"), "newline");

    CHECK(!nonempty(NULL) && !nonempty("") && !nonempty(" \t\r\n"), "blank text is empty");
    CHECK(nonempty(" x "), "text is not empty");

    /* Release JSON reader: plain values, escapes, \u, and failures. */
    const char * rel = "{\"tag_name\": \"v0.9.6\", \"n\": 12, "
                       "\"body\": \"a\\nb \\\"q\\\" \\\\ \\/ x\\tY\\r\"}";
    char out[64];
    CHECK(json_extract_str(rel, "tag_name", out, sizeof out) && !strcmp(out, "v0.9.6"),
          "tag_name");
    CHECK(json_extract_str(rel, "body", out, sizeof out) &&
          !strcmp(out, "a\nb \"q\" \\ / x Y"), "body escapes: [%s]", out);
    CHECK(!json_extract_str(rel, "missing", out, sizeof out), "missing key");
    CHECK(!json_extract_str(rel, "n", out, sizeof out), "number is not a string");
    CHECK(!json_extract_str("{\"tag_name\"}", "tag_name", out, sizeof out), "no colon");
    const char * uni = "{\"s\":\"\\u00e9 \\u20ac \\ud83d\\ude00 \\uZZ\"}";
    CHECK(json_extract_str(uni, "s", out, sizeof out) &&
          !strcmp(out, "\xc3\xa9 \xe2\x82\xac  ZZ"), "unicode escapes: [%s]", out);
    char five[6];
    CHECK(json_extract_str("{\"k\":\"abcdefgh\"}", "k", five, sizeof five) &&
          !strcmp(five, "abcde"), "value cut to outsz-1");
    char three[3];
    CHECK(json_extract_str("{\"k\":\"\\u20ac\"}", "k", three, sizeof three) && three[0] == 0,
          "no partial UTF-8 when it does not fit");

    printf("%d/%d checks passed\n", checks - fails, checks);
    return fails ? 1 : 0;
}
