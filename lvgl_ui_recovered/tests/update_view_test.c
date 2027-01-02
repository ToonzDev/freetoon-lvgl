/* Host test for update_view.c: what the Update screen shows and allows in every situation.
 *   make test-update-view   (in src/) */
#include "../src/update_view.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int fails = 0, checks = 0;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static upd_in_t base(void) {
    upd_in_t in;
    memset(&in, 0, sizeof in);
    in.checks_enabled = 1;
    in.last_epoch = 2000; in.last_ok = 1; in.opened_epoch = 1000;
    return in;
}
static upd_view_t view(const upd_in_t * in) { upd_view_t v; upd_view_compute(in, &v); return v; }

static void test_status_text(void) {
    /* Opened, check not finished yet: "Checking..." with the spinner. */
    CHECK(upd_check_kind(1, 1, 0, 0, 0, 1000) == UPD_CHK_BUSY, "busy while checking");
    CHECK(upd_check_kind(1, 1, 2000, 1, 1, 1000) == UPD_CHK_BUSY, "busy wins over an old good result");
    CHECK(upd_check_kind(1, 0, 2000, 1, 1, 1000) == UPD_CHK_OK, "ok after a good check");
    CHECK(upd_check_kind(1, 0, 2000, 0, 0, 1000) == UPD_CHK_FAIL, "fail after a failed check");
    CHECK(upd_check_kind(1, 0, 2000, 0, 1, 1000) == UPD_CHK_SERVER, "the internet works: it was GitHub");
    CHECK(upd_check_kind(1, 0, 2000, 0, 2, 1000) == UPD_CHK_LIMIT, "GitHub refused: the limit");
    CHECK(upd_check_kind(1, 0, 500, 0, 1, 1000) == UPD_CHK_NONE, "an old GitHub failure does not count as this check");
    CHECK(upd_check_kind(1, 1, 2000, 0, 1, 1000) == UPD_CHK_BUSY, "busy wins over an old GitHub failure");
    /* A result from before the screen opened is not this screen's check. */
    CHECK(upd_check_kind(1, 0, 500, 1, 1, 1000) == UPD_CHK_NONE, "old result does not count as this check");
    CHECK(upd_check_kind(1, 0, 0, 0, 0, 1000) == UPD_CHK_NONE, "never checked");
    CHECK(upd_check_kind(0, 0, 2000, 1, 1, 1000) == UPD_CHK_OFF, "checks switched off");
    CHECK(upd_check_kind(0, 1, 0, 0, 0, 1000) == UPD_CHK_BUSY, "busy even when the flag turned off meanwhile");
}

static void test_up_to_date(void) {
    upd_in_t in = base();
    upd_view_t v = view(&in);
    CHECK(!v.show_install_btn && !v.show_skipped_row, "up to date: no update button, no skipped line");
    CHECK(!v.show_apps_btn, "no apps waiting: no apps button");
    CHECK(v.controls_enabled && v.buttons_enabled, "idle: everything usable");
    CHECK(v.check == UPD_CHK_OK, "status ok");
}

static void test_update_available(void) {
    upd_in_t in = base();
    in.update_available = 1; snprintf(in.latest, sizeof in.latest, "6.3.0");
    upd_view_t v = view(&in);
    CHECK(v.show_install_btn, "update: Install");
    CHECK(!v.install_anyway, "plain Install update");
    CHECK(!v.show_skipped_row, "nothing skipped: no skipped line");
}

static void test_dev_release(void) {
    /* A dev build: the release is a button the user presses on purpose, never an update. */
    upd_in_t in = base();
    in.dev_release = 1; snprintf(in.latest, sizeof in.latest, "1.0.36");
    upd_view_t v = view(&in);
    CHECK(v.show_install_btn && v.install_release, "dev build: Install release");
    CHECK(!v.show_skipped_row && !v.install_anyway, "dev build: no skipped row");
    snprintf(in.skipped, sizeof in.skipped, "1.0.36");
    v = view(&in);
    CHECK(!v.show_skipped_row && !v.install_anyway && v.install_release, "an old skip does not change a dev build's button");
    in.installing = 1;
    v = view(&in);
    CHECK(v.install_busy && v.show_install_btn, "installing: the button stays, busy");
    /* A release build with an update is not "release" mode. */
    memset(&in, 0, sizeof in); in.checks_enabled = 1;
    in.update_available = 1; snprintf(in.latest, sizeof in.latest, "1.0.36");
    CHECK(!view(&in).install_release, "an ordinary update is not 'Install release'");
    memset(&in, 0, sizeof in); in.checks_enabled = 1;
    CHECK(!view(&in).show_install_btn, "nothing known: no install button");
}

static void test_skipped(void) {
    upd_in_t in = base();
    in.update_available = 1;
    snprintf(in.latest, sizeof in.latest, "6.3.0");
    snprintf(in.skipped, sizeof in.skipped, "6.3.0");
    upd_view_t v = view(&in);
    CHECK(v.show_skipped_row, "skipped release is the latest: show the line");
    CHECK(v.show_install_btn && v.install_anyway, "Install 6.3.0 anyway");

    /* A newer release than the skipped one is offered again, no skipped line. */
    snprintf(in.latest, sizeof in.latest, "6.4.0");
    v = view(&in);
    CHECK(!v.show_skipped_row, "newer than the skipped one: no skipped line");
    CHECK(v.show_install_btn && !v.install_anyway, "newer than the skipped one: a plain Install update");

    /* The skipped release is no longer the latest and nothing is available: nothing to show. */
    in.update_available = 0; in.latest[0] = 0;
    snprintf(in.skipped, sizeof in.skipped, "6.3.0");
    v = view(&in);
    CHECK(!v.show_skipped_row && !v.show_install_btn, "up to date with an old skip: nothing about it");
}

static void test_apps_button(void) {
    upd_in_t in = base();
    in.apps_n = 2;
    upd_view_t v = view(&in);
    CHECK(v.show_apps_btn && !v.apps_busy, "apps waiting: Update all apps");
    in.apps_n = 0;
    CHECK(!view(&in).show_apps_btn, "no apps waiting: no button");
    /* The button stays while it runs, even when the list is already empty halfway. */
    in.apps_updating = 1; in.apps_n = 0;
    v = view(&in);
    CHECK(v.show_apps_btn && v.apps_busy, "running: button stays as Updating apps");
}

static void test_busy_locks(void) {
    upd_in_t in = base();
    in.update_available = 1; snprintf(in.latest, sizeof in.latest, "6.3.0"); in.apps_n = 2;
    in.installing = 1;
    upd_view_t v = view(&in);
    CHECK(v.install_busy && !v.apps_busy, "freetoon installing: install button busy");
    CHECK(!v.buttons_enabled && !v.controls_enabled, "freetoon installing: other buttons, channel and switches locked");
    CHECK(v.show_apps_btn && v.show_install_btn, "buttons stay in place while installing");
    in.installing = 0; in.apps_updating = 1;
    v = view(&in);
    CHECK(v.apps_busy && !v.install_busy, "apps updating: apps button busy");
    CHECK(!v.buttons_enabled && !v.controls_enabled, "apps updating: everything else locked");
    in.apps_updating = 0;
    v = view(&in);
    CHECK(v.buttons_enabled && v.controls_enabled, "done: unlocked again");
    /* while the screen's own check runs, Install would take an older check's release */
    in.checking = 1;
    v = view(&in);
    CHECK(!v.buttons_enabled && v.controls_enabled, "checking: buttons wait for the check, channel stays usable");
    CHECK(v.show_install_btn, "checking: buttons stay in place (greyed)");
}

static void test_log(void) {
    upd_log_t lg;
    upd_log_parse(NULL, &lg);
    CHECK(lg.step == 0 && lg.failed_step == 0, "no log");
    upd_log_parse("", &lg);
    CHECK(upd_inst_phase(&lg, 1) == UPD_INST_IDLE, "empty log is idle");

    upd_log_parse("@@STEP 1/6: Nieuwste versie opzoeken\n@@STEP 2/6: Binary downloaden\n@@STEP 3/6: Download controleren\n", &lg);
    CHECK(lg.step == 3 && !lg.failed_step, "step 3 running");
    CHECK(upd_inst_phase(&lg, 5) == UPD_INST_RUNNING, "running");
    CHECK(upd_inst_phase(&lg, UPD_LOG_RUNNING_MAX_AGE_S + 1) == UPD_INST_IDLE, "log nobody wrote to for 5 min: not running");

    upd_log_parse("@@STEP 4/6: Helpers\n@@SUB 3/12 naam\n", &lg);
    CHECK(lg.step == 4 && lg.sub_n == 3 && lg.sub_t == 12, "sub progress %d/%d", lg.sub_n, lg.sub_t);
    upd_log_parse("@@STEP 4/6: Helpers\n@@SUB 12/12 naam\n@@STEP 5/6: Binary plaatsen\n", &lg);
    CHECK(lg.step == 5 && lg.sub_n == 0, "a new step clears the sub progress");

    upd_log_parse("@@STEP 1/6: a\n@@STEP 2/6: b\n@@STEP 3/6: c\n@@FAIL Downloaden van x mislukt of beschadigd\n", &lg);
    CHECK(lg.failed_step == 3, "failed at step 3, got %d", lg.failed_step);
    CHECK(strcmp(lg.fail_msg, "Downloaden van x mislukt of beschadigd") == 0, "fail text '%s'", lg.fail_msg);
    CHECK(upd_inst_phase(&lg, 30) == UPD_INST_FAILED, "failed");
    CHECK(upd_inst_phase(&lg, UPD_LOG_FAILED_MAX_AGE_S + 1) == UPD_INST_IDLE, "an old failure is forgotten");

    upd_log_parse("@@FAIL no step yet\n", &lg);
    CHECK(lg.failed_step == 1, "fail before any step counts as step 1");

    upd_log_parse("@@STEP 5/6: x\n@@STEP 6/6: UI herstarten\n", &lg);
    CHECK(upd_inst_phase(&lg, 2) == UPD_INST_DONE, "step 6 = done, restart follows");
    upd_log_parse("@@STEP 6/6: UI herstarten\r\n", &lg);
    CHECK(lg.step == 6, "CRLF log");
}

static void test_first_release(void) {
    char tag[32], notes[256];
    const char * cl = "6.3.0\n- Waste icons\n- Fix radar\n\n6.2.1\n- Dim grid\n";
    CHECK(upd_first_release(cl, tag, sizeof tag, notes, sizeof notes), "found");
    CHECK(strcmp(tag, "6.3.0") == 0, "tag '%s'", tag);
    CHECK(strcmp(notes, "- Waste icons\n- Fix radar") == 0, "notes '%s'", notes);
    CHECK(upd_first_release("v6.2.1\n(no notes)\n", tag, sizeof tag, notes, sizeof notes) && strcmp(tag, "v6.2.1") == 0, "v prefix");
    CHECK(strcmp(notes, "(no notes)") == 0, "no-notes text");
    /* A version number inside the notes, not after a blank line, is not the next release. */
    CHECK(upd_first_release("6.3.0\nUpgrade from\n6.2.0\nis supported\n\n6.2.1\nx\n", tag, sizeof tag, notes, sizeof notes), "found");
    CHECK(strstr(notes, "6.2.0") && strstr(notes, "supported") && !strstr(notes, "x"), "notes '%s'", notes);
    CHECK(!upd_first_release("", tag, sizeof tag, notes, sizeof notes), "empty changelog");
    CHECK(!upd_first_release("not a tag\nbody\n", tag, sizeof tag, notes, sizeof notes), "first line is no tag");
    CHECK(!upd_first_release(NULL, tag, sizeof tag, notes, sizeof notes), "NULL changelog");
    CHECK(upd_first_release("6.3.0\n", tag, sizeof tag, notes, sizeof notes) && notes[0] == 0, "tag without notes");
    CHECK(upd_first_release("6.3.0-rc1\nx\n", tag, sizeof tag, notes, sizeof notes) && strcmp(tag, "6.3.0-rc1") == 0, "rc tag");
    /* every release of the changelog, one by one (the release notes page shows them one at a time) */
    const char * cl3 = "6.3.0\n## New\n- A\nUpgrade from\n6.2.0\n\n6.2.1\n- B\n\n\nv6.1.0\n- C\n";
    CHECK(upd_release_count(cl3) == 3, "three releases (%d)", upd_release_count(cl3));
    CHECK(upd_nth_release(cl3, 0, tag, sizeof tag, notes, sizeof notes) && !strcmp(tag, "6.3.0") && strstr(notes, "6.2.0") && !strstr(notes, "- B"), "release 0 '%s'", notes);
    CHECK(upd_nth_release(cl3, 1, tag, sizeof tag, notes, sizeof notes) && !strcmp(tag, "6.2.1") && !strcmp(notes, "- B"), "release 1 '%s'", notes);
    CHECK(upd_nth_release(cl3, 2, tag, sizeof tag, notes, sizeof notes) && !strcmp(tag, "v6.1.0") && !strcmp(notes, "- C"), "release 2 '%s'", notes);
    CHECK(!upd_nth_release(cl3, 3, tag, sizeof tag, notes, sizeof notes) && !tag[0], "no release 3");
    CHECK(upd_release_count("not a tag\n\n6.3.0\nx\n") == 0 && upd_release_count(NULL) == 0, "no releases without a tag first");
    /* long notes are kept whole (the notes of 1.0.50 are about 4 KB) */
    static char big[20000], bn[16384];
    size_t o = (size_t)snprintf(big, sizeof big, "1.0.50\n");
    for (int i = 0; i < 120; i++) o += (size_t)snprintf(big + o, sizeof big - o, "- point %03d with a line of text\n", i);
    snprintf(big + o, sizeof big - o, "- the last point\n\n1.0.49\n- old\n");
    CHECK(upd_nth_release(big, 0, tag, sizeof tag, bn, sizeof bn) && strstr(bn, "- the last point") && !strstr(bn, "old"), "long notes whole (%d bytes)", (int)strlen(bn));
}

static void test_when(void) {
    setenv("TZ", "UTC", 1); tzset();
    struct tm t = {0};
    t.tm_year = 126; t.tm_mon = 11; t.tm_mday = 14; t.tm_hour = 16; t.tm_min = 40;   /* 14 Dec 2026 16:40 */
    time_t now = timegm(&t);
    char out[64];
    upd_fmt_when((long)now - 300, (long)now, 0, out, sizeof out);
    CHECK(strcmp(out, "today 16:35") == 0, "'%s'", out);
    upd_fmt_when((long)now - 300, (long)now, 1, out, sizeof out);
    CHECK(strcmp(out, "vandaag 16:35") == 0, "'%s'", out);
    upd_fmt_when((long)now - 86400, (long)now, 0, out, sizeof out);
    CHECK(strcmp(out, "yesterday 16:40") == 0, "'%s'", out);
    upd_fmt_when((long)now - 86400, (long)now, 1, out, sizeof out);
    CHECK(strcmp(out, "gisteren 16:40") == 0, "'%s'", out);
    upd_fmt_when((long)now - 3 * 86400, (long)now, 0, out, sizeof out);
    CHECK(strcmp(out, "11 Dec 16:40") == 0, "'%s'", out);
    upd_fmt_when((long)now - 3 * 86400, (long)now, 1, out, sizeof out);
    CHECK(strcmp(out, "11 dec 16:40") == 0, "'%s'", out);
    /* Just after midnight, a check at 23:50 is still "yesterday", not "today". */
    struct tm m = {0}; m.tm_year = 126; m.tm_mon = 11; m.tm_mday = 15; m.tm_hour = 0; m.tm_min = 10;
    time_t mid = timegm(&m);
    upd_fmt_when((long)mid - 1200, (long)mid, 0, out, sizeof out);
    CHECK(strcmp(out, "yesterday 23:50") == 0, "'%s'", out);
    upd_fmt_when((long)now, (long)now - 60, 0, out, sizeof out);   /* a clock that stepped back: never "tomorrow" */
    CHECK(strncmp(out, "today", 5) == 0, "'%s'", out);
}

int main(void) {
    test_status_text();
    test_up_to_date();
    test_update_available();
    test_dev_release();
    test_skipped();
    test_apps_button();
    test_busy_locks();
    test_log();
    test_first_release();
    test_when();
    printf("update_view_test: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
