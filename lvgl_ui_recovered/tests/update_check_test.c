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
static int  fake_online = 0;               /* what the probe finds */
static const char * fake_github = NULL;    /* what GitHub answers; NULL = nothing (curl failed) */
int http_fetch(const char * url, char * out, size_t out_max) {
    (void)url;
    if (!fake_online) return -1;
    snprintf(out, out_max, "success\n");
    return 0;
}
int http_fetch_secure(const char * url, char * out, size_t out_max, int timeout_s) {
    (void)url; (void)timeout_s;
    if (!fake_github) return -1;
    snprintf(out, out_max, "%s", fake_github);
    return 0;
}
int notify_show(const char * type, const char * subType, const char * text) {
    (void)type; (void)subType; (void)text;
    return 0;
}
/* The app check is what update_check_async() runs second: count its calls and see that two never overlap. */
static volatile int apps_checks = 0, apps_in_flight = 0, apps_overlap = 0;
void app_updates_rewire_missing(void) { }
void app_updates_check_now(void) {
    if (__sync_add_and_fetch(&apps_in_flight, 1) > 1) __atomic_store_n(&apps_overlap, 1, __ATOMIC_SEQ_CST);
    usleep(2000);
    __sync_fetch_and_add(&apps_checks, 1);
    __sync_sub_and_fetch(&apps_in_flight, 1);
}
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

static void * hammer(void * arg) {
    (void)arg;
    for (int i = 0; i < 50; i++) { update_check_async(); usleep(500); }
    return NULL;
}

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

    /* A build without a release number is taken as newer than every release: nothing is offered. */
    CHECK(version_is_numeric("1.0.36") && version_is_numeric("v1.0.36") && version_is_numeric("1.0.36-3-gabc123-dirty"), "release-like versions");
    CHECK(!version_is_numeric("dev") && !version_is_numeric("") && !version_is_numeric(NULL), "dev, empty and NULL are not versions");
    CHECK(!version_is_numeric("0615ae3") && !version_is_numeric("0615ae3-dirty"), "a commit hash that starts with digits is not a version");
    CHECK(!version_is_numeric("1.0") && !version_is_numeric("1.0.") && !version_is_numeric("1..2") && !version_is_numeric("1.0.x"), "incomplete versions");
    CHECK(!is_newer_than("1.0.36", "dev"), "a dev build is not offered 1.0.36");
    CHECK(!is_newer_than("1.0.36", "0615ae3"), "nor a hash-only build");
    CHECK(!is_newer_than("1.0.36", ""), "nor an empty build name");
    CHECK(!is_newer_than("1.0.36", "1.0.36-12-gabc-dirty"), "a build made after 1.0.36 is not offered 1.0.36");
    CHECK(is_newer_than("1.0.37", "1.0.36-12-gabc-dirty"), "but 1.0.37 is newer than that build");
    CHECK(!is_newer_than("latest", "1.0.1"), "a tag that is no version is never offered");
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

    /* update_check_async(): one worker; a request while it runs makes one more round, none is lost. */
    {
        settings.update_check_enabled = 1;
        apps_checks = 0;
        update_check_async();
        CHECK(update_is_checking() == 1, "checking is 1 at once, before the worker runs");
        update_check_async();                       /* while it runs (or just after: then a second worker) */
        for (int i = 0; i < 500 && update_is_checking(); i++) usleep(10000);
        CHECK(!update_is_checking(), "checking goes back to 0");
        CHECK(__atomic_load_n(&apps_checks, __ATOMIC_SEQ_CST) == 2, "two requests = two rounds (got %d)", apps_checks);
        CHECK(!__atomic_load_n(&apps_overlap, __ATOMIC_SEQ_CST), "two rounds never overlap");

        /* many threads asking at once: never two workers at the same time, ends with checking 0 */
        apps_checks = 0;
        pthread_t th[4];
        for (int i = 0; i < 4; i++) pthread_create(&th[i], NULL, hammer, NULL);
        for (int i = 0; i < 4; i++) pthread_join(th[i], NULL);
        for (int i = 0; i < 1000 && update_is_checking(); i++) usleep(10000);
        CHECK(!update_is_checking(), "checking is 0 after the storm");
        CHECK(!__atomic_load_n(&apps_overlap, __ATOMIC_SEQ_CST), "no two workers at the same time under load");
        CHECK(__atomic_load_n(&apps_checks, __ATOMIC_SEQ_CST) >= 2, "the storm ran at least a first and a last round (%d)", apps_checks);
    }

    /* release_publish(): what the state says after a check, for each kind of build. */
    {
        memset(&g_update_state, 0, sizeof g_update_state);
        release_publish("1.0.36", "u", "notes", "1.0.35");
        CHECK(g_update_state.available == 1 && g_update_state.dev_release == 0 && !strcmp(g_update_state.latest_version, "1.0.36"), "older build: update available");
        release_publish("1.0.36", "u", "notes", "1.0.36-3-gabc-dirty");
        CHECK(g_update_state.available == 0 && g_update_state.dev_release == 0, "build after the release: nothing, and the old offer is withdrawn");
        memset(&g_update_state, 0, sizeof g_update_state);
        release_publish("1.0.36", "https://x/1.0.36", "the notes", "dev");
        CHECK(g_update_state.available == 0 && g_update_state.dev_release == 1, "dev build: not available, but the release is offered as a button");
        CHECK(!strcmp(g_update_state.latest_version, "1.0.36") && !strcmp(g_update_state.release_notes, "the notes") && !strcmp(g_update_state.release_url, "https://x/1.0.36"),
              "dev build: the release is remembered (version, notes, link)");
        release_publish("1.0.36", "u", "n", "0615ae3");
        CHECK(g_update_state.available == 0 && g_update_state.dev_release == 1, "a commit-hash build is a dev build too");
        release_publish("latest", "u", "n", "dev");
        CHECK(g_update_state.dev_release == 0, "a tag that is no version is not offered, not even to a dev build");
        release_publish("1.0.36", "u", "n", "1.0.36");
        CHECK(g_update_state.available == 0 && g_update_state.dev_release == 0, "same version: nothing");
    }

    /* A check that gets no release: whose fault it is, and what an earlier check found stays (29 Dec 2026: GitHub answered
     * 504 with a page of HTML; the screen said "Checked" and the update was gone). */
    for (int ch = 0; ch <= 1; ch++) {
        static const char * const BAD[] = {
            NULL, "<!DOCTYPE html><html><title>Unicorn!</title>This page is taking too long to load.</html>",
            "{\"message\":\"API rate limit exceeded\",\"documentation_url\":\"https://docs.github.com/\"}", "[]", "{\"tag_name\":\"\"}" };
        static const char * const GOOD[] = {
            "{\"html_url\":\"https://x/9.9.9\",\"tag_name\":\"9.9.9\",\"body\":\"the notes\"}",
            "[{\"tag_name\":\"9.9.9\",\"body\":\"the notes\"},{\"tag_name\":\"9.9.8\",\"body\":\"older\"}]" };
        settings.update_check_enabled = 1;
        settings.update_channel = ch;
        memset(&g_update_state, 0, sizeof g_update_state);
        fake_online = 1; fake_github = GOOD[ch];
        update_check_now();
        CHECK(g_update_state.last_check_ok && g_update_state.available && !strcmp(g_update_state.latest_version, "9.9.9") &&
              strstr(g_update_state.changelog, "the notes"), "channel %d: a good answer offers 9.9.9", ch);
        for (int i = 0; i < 5; i++) for (int on = 0; on <= 1; on++) {
            fake_online = on; fake_github = BAD[i];
            g_update_state.last_check_epoch = 0;
            update_check_now();
            CHECK(!g_update_state.last_check_ok && g_update_state.last_check_epoch > 0, "channel %d, bad answer %d: the check failed", ch, i);
            CHECK(g_update_state.last_check_net == (i == 2 ? 2 : BAD[i] ? 1 : on), "channel %d, bad answer %d, probe %d: internet %d", ch, i, on, g_update_state.last_check_net);
            CHECK(g_update_state.available && !strcmp(g_update_state.latest_version, "9.9.9") && strstr(g_update_state.changelog, "the notes"),
                  "channel %d, bad answer %d: the update found before is still there", ch, i);
        }
        fake_github = GOOD[ch];
        update_check_now();
        CHECK(g_update_state.last_check_ok && g_update_state.last_check_net, "channel %d: a good answer again", ch);
    }

    printf("%d/%d checks passed\n", checks - fails, checks);
    return fails ? 1 : 0;
}
