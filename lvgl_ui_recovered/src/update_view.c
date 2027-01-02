/* update_view.c: the decisions behind the Update screen. See update_view.h. */
#include "update_view.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

upd_chk_t upd_check_kind(int checks_enabled, int checking, long last_epoch, int last_ok, int last_net, long opened_epoch) {
    if (checking) return UPD_CHK_BUSY;
    if (!checks_enabled) return UPD_CHK_OFF;
    /* A result from before the screen opened is not "this check": the screen always asks again. */
    if (last_epoch <= 0 || last_epoch < opened_epoch) return UPD_CHK_NONE;
    if (last_ok) return UPD_CHK_OK;
    return last_net == 2 ? UPD_CHK_LIMIT : last_net ? UPD_CHK_SERVER : UPD_CHK_FAIL;
}

void upd_fmt_when(long epoch, long now, int dutch, char * out, size_t n) {
    static const char * const MON_EN[12] = {"Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"};
    static const char * const MON_NL[12] = {"jan","feb","mrt","apr","mei","jun","jul","aug","sep","okt","nov","dec"};
    time_t te = (time_t)epoch, tn = (time_t)now;
    struct tm e, c;
    localtime_r(&te, &e);
    localtime_r(&tn, &c);
    /* Day difference by calendar day (not by 24 h): 23:50 yesterday is "yesterday" at 00:10 too.
     * The +12 h rounds the midnight-to-midnight difference, so a 23 h or 25 h DST day still counts as one. */
    time_t de = te - (time_t)(e.tm_hour * 3600 + e.tm_min * 60 + e.tm_sec);
    time_t dc = tn - (time_t)(c.tm_hour * 3600 + c.tm_min * 60 + c.tm_sec);
    long days = (long)((dc - de + 43200) / 86400);
    if (days <= 0)      snprintf(out, n, "%s %02d:%02d", dutch ? "vandaag" : "today", e.tm_hour, e.tm_min);
    else if (days == 1) snprintf(out, n, "%s %02d:%02d", dutch ? "gisteren" : "yesterday", e.tm_hour, e.tm_min);
    else                snprintf(out, n, "%d %s %02d:%02d", e.tm_mday, (dutch ? MON_NL : MON_EN)[e.tm_mon % 12], e.tm_hour, e.tm_min);
}

void upd_view_compute(const upd_in_t * in, upd_view_t * v) {
    memset(v, 0, sizeof *v);
    v->check = upd_check_kind(in->checks_enabled, in->checking, in->last_epoch, in->last_ok, in->last_net, in->opened_epoch);
    int skipped_now = in->update_available && in->skipped[0] && strcmp(in->skipped, in->latest) == 0;
    int busy = in->installing || in->apps_updating;
    v->show_skipped_row  = skipped_now;
    v->install_anyway    = skipped_now;
    /* While the freetoon installer runs, its button stays (as "Updating freetoon") and Skip
     * stays too, greyed out, so the buttons do not jump around. */
    v->show_install_btn  = in->update_available || in->dev_release || in->installing;
    v->install_release   = in->dev_release && !in->update_available;
    v->show_apps_btn     = in->apps_n > 0 || in->apps_updating;
    v->install_busy      = in->installing;
    v->apps_busy         = in->apps_updating;
    /* Not while the check runs either: Install would install the release found by an earlier
     * check (a Toon that knew 1.0.37 and is asked to update after 1.0.38 came out got 1.0.37
     * again, .18 on 2026-12-17). The screen checks every time it opens. */
    v->buttons_enabled   = !busy && !in->checking;
    v->controls_enabled  = !busy;
}

void upd_log_parse(const char * text, upd_log_t * out) {
    memset(out, 0, sizeof *out);
    if (!text) return;
    const char * p = text;
    while (*p) {
        const char * e = strchr(p, '\n');
        size_t len = e ? (size_t)(e - p) : strlen(p);
        char line[256];
        if (len >= sizeof line) len = sizeof line - 1;
        memcpy(line, p, len);
        line[len] = 0;
        int a, b;
        if (sscanf(line, "@@STEP %d/", &a) == 1) {
            if (a > out->step) { out->step = a; out->sub_n = out->sub_t = 0; }   /* a new step: its own progress */
        } else if (sscanf(line, "@@SUB %d/%d", &a, &b) == 2) {
            out->sub_n = a;
            out->sub_t = b;
        } else if (strncmp(line, "@@FAIL ", 7) == 0 || strcmp(line, "@@FAIL") == 0) {
            out->failed_step = out->step > 0 ? out->step : 1;
            snprintf(out->fail_msg, sizeof out->fail_msg, "%s", line[6] ? line + 7 : "");
            size_t L = strlen(out->fail_msg);
            while (L && (out->fail_msg[L - 1] == '\r' || out->fail_msg[L - 1] == ' ')) out->fail_msg[--L] = 0;
        }
        if (!e) break;
        p = e + 1;
    }
}

upd_inst_t upd_inst_phase(const upd_log_t * lg, long age_s) {
    if (lg->failed_step > 0) return age_s <= UPD_LOG_FAILED_MAX_AGE_S ? UPD_INST_FAILED : UPD_INST_IDLE;
    if (lg->step <= 0) return UPD_INST_IDLE;
    if (age_s > UPD_LOG_RUNNING_MAX_AGE_S) return UPD_INST_IDLE;
    return lg->step >= UPD_STEPS_TOTAL ? UPD_INST_DONE : UPD_INST_RUNNING;
}

/* A tag line: optional v, then digits.digits.digits and nothing but a suffix like -rc1. */
static int is_tag_line(const char * s, size_t len) {
    size_t i = 0;
    if (i < len && (s[i] == 'v' || s[i] == 'V')) i++;
    int dots = 0, digits = 0;
    for (; i < len; i++) {
        if (isdigit((unsigned char)s[i])) digits++;
        else if (s[i] == '.' && digits) { dots++; digits = 0; }
        else break;
    }
    if (dots != 2 || !digits) return 0;
    return i == len || s[i] == '-' || s[i] == '+';
}

/* Release n (0 = the newest) of a changelog: where its tag line starts, or NULL. A release starts at a tag line that is
 * the first line or follows a blank line (a bullet list may hold a line like "1.2.3" itself, but not after an empty one). */
static const char * release_start(const char * changelog, int n) {
    if (!changelog || n < 0) return NULL;
    const char * q = changelog;
    while (*q == '\n' || *q == ' ' || *q == '\r') q++;
    int prev_blank = 1, seen = -1;
    while (*q) {
        const char * le = strchr(q, '\n');
        size_t ll = le ? (size_t)(le - q) : strlen(q);
        size_t tl = ll;
        while (tl && (q[tl - 1] == '\r' || q[tl - 1] == ' ')) tl--;
        if (prev_blank && tl && is_tag_line(q, tl) && ++seen == n) return q;
        if (seen < 0 && !(tl && is_tag_line(q, tl))) return NULL;   /* the text does not start with a release */
        prev_blank = (tl == 0);
        if (!le) break;
        q = le + 1;
    }
    return NULL;
}

int upd_release_count(const char * changelog) {
    int n = 0;
    while (release_start(changelog, n)) n++;
    return n;
}

int upd_nth_release(const char * changelog, int n, char * tag, size_t tag_n, char * notes, size_t notes_n) {
    if (tag_n) tag[0] = 0;
    if (notes_n) notes[0] = 0;
    const char * p = release_start(changelog, n);
    if (!p) return 0;
    const char * e = strchr(p, '\n');
    size_t tl = e ? (size_t)(e - p) : strlen(p);
    while (tl && (p[tl - 1] == '\r' || p[tl - 1] == ' ')) tl--;
    snprintf(tag, tag_n, "%.*s", (int)tl, p);
    if (!e) return 1;
    const char * body = e + 1;
    const char * next = release_start(changelog, n + 1);
    const char * end = next ? next : body + strlen(body);
    if (end < body) end = body;
    size_t bl = (size_t)(end - body);
    while (bl && (body[bl - 1] == '\n' || body[bl - 1] == '\r' || body[bl - 1] == ' ')) bl--;
    snprintf(notes, notes_n, "%.*s", (int)bl, body);
    return 1;
}

int upd_first_release(const char * changelog, char * tag, size_t tag_n, char * notes, size_t notes_n) {
    return upd_nth_release(changelog, 0, tag, tag_n, notes, notes_n);
}
