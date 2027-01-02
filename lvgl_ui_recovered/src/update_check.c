/*
 * Background update checker. Polls the GitHub releases of
 * ToonzDev/freetoon-lvgl (RELEASES_API_* below, per update channel) once a
 * day, compares the newest tag_name against BUILD_VERSION and sets
 * g_update_state.* so the home tile can render a "vX.Y.Z available" banner.
 * Release notes (body field) are stored too for the tap-to-show modal.
 * Also runs the nightly auto-update (FreeToon and marketplace apps).
 */
#include "update_check.h"
#include "http.h"
#include "bgjob.h"
#include "settings.h"
#include "i18n.h"
#include "notify.h"
#include "app_updates.h"
#include "platform.h"
void ui_request_restart(void);   /* ui_stack.c (screens.h pulls in LVGL) */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define UPDATE_CHECK_INTERVAL_S (24 * 3600)  /* 24 h (once a day) between polls */
/* Two update channels (settings.update_channel):
 *   1 = beta/dev: newest release INCLUDING prereleases. We fetch a
 *       page of recent releases and pick the HIGHEST SEMVER tag ourselves —
 *       NOT index 0 — because GitHub orders /releases by created_at, so a
 *       later edit/re-create of an older release (e.g. v0.9.8) could otherwise
 *       surface as "newest" and mask v0.9.13+.
 *   0 = stable/official only (default since 1.0.56): /releases/latest, which GitHub returns only for
 *       non-prerelease, non-draft releases (404 → no update, banner stays off).
 * Since 1.0.14 releases are published as normal (non-prerelease) releases,
 * so both channels find them; beta/dev additionally gets test prereleases. */
/* per_page kept modest: the asset-metadata blob per release is large and the
 * shared http_fetch caps the transfer at a few seconds, so a 30-release page
 * could run past the timeout on the Toon's slow link and fail the whole check.
 * 5 newest is enough to find the highest semver even when GitHub's
 * created_at order is scrambled by a re-created older release. */
#define RELEASES_API_BETA   "https://api.github.com/repos/ToonzDev/freetoon-lvgl/releases?per_page=5"
#define RELEASES_API_STABLE "https://api.github.com/repos/ToonzDev/freetoon-lvgl/releases/latest"

/* Lightweight connectivity probe used to tell "the GitHub API itself is
 * unreachable / rate-limited / blocked" apart from "the Toon has no internet
 * at all". This is the SAME reliable host the working tiles can reach over
 * plain HTTP, so a green here means general internet is fine even when the
 * api.github.com fetch returned nothing (e.g. Pi-Hole/proxy quirks, the 60/hr
 * unauthenticated GitHub API rate-limit, or a transfer that ran past the
 * fetch timeout). When this succeeds we must NOT report "check internet". */
#define CONNECTIVITY_PROBE_URL "http://detectportal.firefox.com/success.txt"

update_state_t g_update_state = {0};

/* 1 if real internet is reachable right now, 0 otherwise. Cheap captive-portal
 * style probe (small body, plain HTTP, no TLS handshake to gate on). */
static int internet_reachable(void) {
    char tmp[64];
    int rc = http_fetch(CONNECTIVITY_PROBE_URL, tmp, sizeof tmp);
    return (rc == 0 && strstr(tmp, "success")) ? 1 : 0;
}

/* Pull "key":"value" out of a JSON blob. Brittle but jq-free. */
static int json_extract_str(const char * src, const char * key,
                            char * out, size_t outsz) {
    char pat[64];
    snprintf(pat, sizeof pat, "\"%s\"", key);
    const char * p = strstr(src, pat);
    if (!p) return 0;
    p = strchr(p, ':');
    if (!p) return 0;
    p++;
    while (*p == ' ' || *p == '\n' || *p == '\t') p++;
    if (*p != '"') return 0;
    p++;
    size_t n = 0;
    while (*p && *p != '"' && n + 1 < outsz) {
        /* Tolerate JSON-escaped chars in the body (we mostly care about
         * \n in release notes). Pass them through; the renderer can
         * handle them or strip. */
        if (*p == '\\' && p[1]) {
            if (p[1] == 'n' && n + 1 < outsz) {
                out[n++] = '\n';
                p += 2;
                continue;
            }
            if (p[1] == '\\' && n + 1 < outsz) {
                out[n++] = '\\';
                p += 2;
                continue;
            }
            if (p[1] == '"' && n + 1 < outsz) {
                out[n++] = '"';
                p += 2;
                continue;
            }
            if (p[1] == 'r') { p += 2; continue; }            /* CRLF notes: drop \r */
            if (p[1] == 't') { out[n++] = ' '; p += 2; continue; }
            if (p[1] == '/') { out[n++] = '/'; p += 2; continue; }
            if (p[1] == 'u') {                                 /* \uXXXX -> UTF-8 */
                unsigned cp = 0; int ok = 1;
                for (int i = 2; i < 6; i++) {
                    char c = p[i]; cp <<= 4;
                    if (c >= '0' && c <= '9') cp |= (unsigned)(c - '0');
                    else if (c >= 'a' && c <= 'f') cp |= (unsigned)(c - 'a' + 10);
                    else if (c >= 'A' && c <= 'F') cp |= (unsigned)(c - 'A' + 10);
                    else { ok = 0; break; }
                }
                if (!ok) { p += 2; continue; }
                p += 6;
                if (cp >= 0xD800 && cp <= 0xDFFF) continue;    /* surrogate half (emoji): drop */
                if (cp < 0x80) out[n++] = (char)cp;
                else if (cp < 0x800) {
                    if (n + 2 >= outsz) break;
                    out[n++] = (char)(0xC0 | (cp >> 6));
                    out[n++] = (char)(0x80 | (cp & 0x3F));
                } else {
                    if (n + 3 >= outsz) break;
                    out[n++] = (char)(0xE0 | (cp >> 12));
                    out[n++] = (char)(0x80 | ((cp >> 6) & 0x3F));
                    out[n++] = (char)(0x80 | (cp & 0x3F));
                }
                continue;
            }
            p += 2;   /* skip other escapes (\b, \f) entirely */
            continue;
        }
        out[n++] = *p++;
    }
    out[n] = 0;
    return 1;
}

/* 1 when s has anything but whitespace: empty/whitespace strings get treated
 * as "missing". Used so notes containing nothing don't get rendered as
 * "release notes:" with an empty body. */
static int nonempty(const char * s) {
    if (!s) return 0;
    while (*s) {
        if (*s != ' ' && *s != '\t' && *s != '\n' && *s != '\r') return 1;
        s++;
    }
    return 0;
}

/* "v0.7.2" -> 0, 7, 2 and "1.0.36-3-gabc" -> 1, 0, 36 (an optional leading
 * 'v'; missing parts are 0). The numbers are compared as numbers, so
 * 0.7.10 > 0.7.2. */
static void parse_ver(const char * s, int * a, int * b, int * c) {
    if (*s == 'v' || *s == 'V') s++;
    *a = *b = *c = 0;
    /* sscanf stops at the first non-digit/dot, so any `-dirty` / `-3-gabc`
     * git-describe suffix on the running build is ignored. */
    sscanf(s, "%d.%d.%d", a, b, c);
}

/* Is this a release-like version: digits.digits.digits (optional leading v), then nothing or a
 * "-suffix" (git describe: "1.0.36-3-gabc1234-dirty")? Anything else ("dev", "0615ae3", "") is
 * an unversioned build of the tester's own. sscanf alone is not enough: it reads the "0615" of a
 * commit hash as a version. */
int version_is_numeric(const char * s) {
    if (!s) return 0;
    if (*s == 'v' || *s == 'V') s++;
    for (int part = 0; part < 3; part++) {
        if (*s < '0' || *s > '9') return 0;
        while (*s >= '0' && *s <= '9') s++;
        if (part < 2) {
            if (*s != '.') return 0;
            s++;
        }
    }
    return *s == 0 || *s == '-' || *s == '+';
}

/* Return 1 ONLY when `tag` is a strictly NEWER release than `build` (numeric major.minor.patch).
 * Equal or older → 0, so we never offer a downgrade: a build of v0.9.5 won't flag the latest
 * release v0.9.4 as "available". A build without a release number (a development build, or one
 * the user put on the Toon by hand) is taken as newer than every release: nothing is offered,
 * and the nightly auto-update does not overwrite it. */
static int is_newer_than(const char * tag, const char * build) {
    if (!nonempty(tag) || !version_is_numeric(tag) || !version_is_numeric(build)) return 0;
    int ta, tb, tc, ba, bb, bc;
    parse_ver(tag, &ta, &tb, &tc);
    parse_ver(build, &ba, &bb, &bc);
    if (ta != ba) return ta > ba;
    if (tb != bb) return tb > bb;
    return tc > bc;
}

static int is_newer_than_build(const char * tag) {
    return is_newer_than(tag, BUILD_VERSION);
}

/* Numeric major.minor.patch compare: >0 if a newer than b, <0 older, 0 equal. */
static int ver_cmp(const char * a, const char * b) {
    int aa, ab, ac, ba, bb, bc;
    parse_ver(a, &aa, &ab, &ac);
    parse_ver(b, &ba, &bb, &bc);
    if (aa != ba) return aa - ba;
    if (ab != bb) return ab - bb;
    return ac - bc;
}

/* The daily thread and the Update screen both check; they share one 512 KB buffer, so they
 * take turns. */
static pthread_mutex_t s_check_mutex = PTHREAD_MUTEX_INITIALIZER;
static void update_check_locked(void);

/* Put the newest release found into the shared state (the caller holds the state lock).
 *   - newer than the build: `available` (the banner, the Update screen, the nightly auto-update);
 *   - the build has no release number (a dev build, or one put on by hand): it is never offered
 *     as an update, but the release is remembered (`dev_release`) so the Update screen can show an
 *     "Install release x" button that the user presses on purpose;
 *   - otherwise: nothing to offer. */
static void release_publish(const char * tag, const char * url, const char * notes, const char * build) {
    int newer = is_newer_than(tag, build);
    int dev = !newer && version_is_numeric(tag) && !version_is_numeric(build);
    if (newer || dev) {
        snprintf(g_update_state.latest_version, sizeof g_update_state.latest_version, "%s", tag);
        snprintf(g_update_state.release_url, sizeof g_update_state.release_url, "%s", url);
        snprintf(g_update_state.release_notes, sizeof g_update_state.release_notes, "%s", notes);
    }
    if (newer && !g_update_state.available)
        fprintf(stderr, "[update] new version available: %s (running %s)\n", tag, build);
    if (!newer && g_update_state.available)
        fprintf(stderr, "[update] caught up to %s\n", build);
    g_update_state.available = newer;
    g_update_state.dev_release = dev;
}

void update_check_now(void) {
    pthread_mutex_lock(&s_check_mutex);
    update_check_locked();
    pthread_mutex_unlock(&s_check_mutex);
}

/* ---- the shared state ---- */
static pthread_mutex_t s_state_mutex = PTHREAD_MUTEX_INITIALIZER;
void update_state_lock(void)   { pthread_mutex_lock(&s_state_mutex); }
void update_state_unlock(void) { pthread_mutex_unlock(&s_state_mutex); }

/* ---- the check the Update screen asks for ----
 * One worker at a time. A second request while it runs is not lost and does not start a second
 * worker: the worker goes round once more when it is done (the channel can change mid-check).
 * `checking` stays 1 for the whole time, so the screen shows no gap between the two rounds. */
static pthread_mutex_t s_run_mutex = PTHREAD_MUTEX_INITIALIZER;
static int s_running = 0, s_again = 0;

static void * check_worker(void * arg) {
    (void)arg;
    for (;;) {
        update_check_now();
        app_updates_check_now();
        pthread_mutex_lock(&s_run_mutex);
        if (s_again) { s_again = 0; pthread_mutex_unlock(&s_run_mutex); continue; }
        s_running = 0;
        __atomic_store_n(&g_update_state.checking, 0, __ATOMIC_RELEASE);
        pthread_mutex_unlock(&s_run_mutex);
        return NULL;
    }
}

void update_check_async(void) {
    pthread_mutex_lock(&s_run_mutex);
    if (s_running) {
        s_again = 1;
        pthread_mutex_unlock(&s_run_mutex);
        return;
    }
    s_running = 1;
    s_again = 0;
    __atomic_store_n(&g_update_state.checking, 1, __ATOMIC_RELEASE);     /* shown at once, before the worker has started */
    pthread_t t;
    if (pthread_create(&t, NULL, check_worker, NULL) == 0) {
        pthread_detach(t);
    } else {
        s_running = 0;
        __atomic_store_n(&g_update_state.checking, 0, __ATOMIC_RELEASE);
    }
    pthread_mutex_unlock(&s_run_mutex);
}

/* 1 = the answer holds a release. An error page (GitHub down: 504 with a page of HTML) or "API rate limit exceeded" does
 * not, and curl calls those a success too. */
static int answer_has_release(const char * body) {
    char tag[UPDATE_VERSION_MAX] = {0};
    return json_extract_str(body, "tag_name", tag, sizeof tag) && tag[0];
}

/* GitHub answers a house about 60 times an hour, all its Toons and computers together */
static int answer_is_limit(const char * body) { return strstr(body, "rate limit exceeded") != NULL; }

static void update_check_locked(void) {
    if (!settings.update_check_enabled) return;
#ifdef SIM
    /* The tests do not ask the real GitHub: a full run asked over 24 times, and then the Toons in the house were refused. */
    if (!getenv("SIM_UPDATE_NET")) return;
#endif
    /* 512 KB (static: too big for the thread stack): /releases/latest is
     * ~8-12 KB once asset metadata is in there, a listing of RELEASES_API_BETA's
     * releases with full asset metadata ~30 KB each — this keeps comfortable
     * headroom so the changelog isn't truncated mid-release. http_fetch caps
     * at the buffer and treats a full buffer as success, so even an over-long
     * payload keeps the newest releases (they're first in the JSON). Longer
     * timeout for the bigger transfer. */
    static char body[524288];
    body[0] = 0;
    const char * api = settings.update_channel == 0
                       ? RELEASES_API_STABLE : RELEASES_API_BETA;
    /* TLS-verified: this decides which release auto-update installs. */
    int rc = http_fetch_secure(api, body, sizeof body, 20);
    /* http_fetch_secure returns 0 on success (not byte count). Treat anything
     * non-zero as failure, and an answer without a release too: what an earlier
     * check found (an update, the version history) then stays as it is. */
    if (rc != 0 || !answer_has_release(body)) {
        /* The api.github.com fetch failed — but that is NOT proof the Toon is
         * offline. The GitHub *API* host is the flaky one: unauthenticated
         * requests are rate-limited (60/hr → 403/empty), a Pi-Hole/proxy can
         * single it out, and the larger /releases payload can run past the
         * fetch timeout on a slow link. Meanwhile buienradar/news/waste/
         * domoticz all fetch fine. So only report "no internet" when a real
         * connectivity probe ALSO fails; otherwise the screen says that GitHub
         * does not answer. Any answer from GitHub means the internet works. */
        int online = (rc == 0 && body[0]) ? 1 + answer_is_limit(body) : internet_reachable();   /* the network probe runs before the lock is taken */
        update_state_lock();
        g_update_state.last_check_net = online;
        g_update_state.last_check_ok = 0;
        g_update_state.last_check_epoch = (long)time(NULL);   /* after the result: a reader never pairs a new time with an old result */
        update_state_unlock();
        fprintf(stderr, "[update] no release from GitHub (rc=%d, %d bytes), internet=%d\n", rc, (int)strlen(body), online);
        return;
    }
    /* From here to the end the shared state is rewritten (versions, notes, the changelog): readers
     * on the UI thread take the same lock, so they never see half a string. No network in here. */
    update_state_lock();
    g_update_state.last_check_net = 1;
    g_update_state.last_check_ok = 1;
    g_update_state.last_check_epoch = (long)time(NULL);

    char tag[UPDATE_VERSION_MAX] = {0};
    char url[UPDATE_URL_MAX]     = {0};
    static char notes[UPDATE_NOTES_MAX];   /* static: too big for the check thread's stack; the check mutex is held */
    notes[0] = 0;

    if (settings.update_channel == 0) {
        /* /releases/latest → a single release object. */
        json_extract_str(body, "tag_name", tag,   sizeof tag);
        json_extract_str(body, "html_url", url,   sizeof url);
        json_extract_str(body, "body",     notes, sizeof notes);
        snprintf(g_update_state.changelog, sizeof g_update_state.changelog,
                 "%s\n%s\n", tag, nonempty(notes) ? notes : tr("(geen notities)", "(no notes)"));
    } else {
        /* Beta channel: body is an array of releases. Walk every "tag_name",
         * keep the highest semver for the banner (don't trust GitHub's date
         * order), AND append each release's notes to the changelog (in the
         * order returned — newest first) for the About modal's history view. */
        const char * best_at = NULL;
        const char * pos = body;
        char cur[UPDATE_VERSION_MAX];
        static char rbody[UPDATE_NOTES_MAX];   /* a release's notes whole, not the first 1600 bytes */
        const char * t;
        char * cl = g_update_state.changelog;
        size_t cl_cap = sizeof g_update_state.changelog, cl_len = 0;
        int cl_full = 0;
        cl[0] = 0;
        while ((t = strstr(pos, "\"tag_name\"")) != NULL) {
            if (json_extract_str(t, "tag_name", cur, sizeof cur) && cur[0]) {
                if (!tag[0] || ver_cmp(cur, tag) > 0) {
                    snprintf(tag, sizeof tag, "%s", cur);
                    best_at = t;
                }
                if (!cl_full) {
                    rbody[0] = 0;
                    json_extract_str(t, "body", rbody, sizeof rbody);
                    int rem = (int)(cl_cap - cl_len);
                    int w = snprintf(cl + cl_len, (size_t)rem, "%s%s\n%s\n",
                                     cl_len ? "\n" : "", cur,
                                     nonempty(rbody) ? rbody : tr("(geen notities)", "(no notes)"));
                    if (w > 0 && w < rem) cl_len += (size_t)w;
                    else { cl[cl_len] = 0; cl_full = 1; }   /* stop at first that won't fit */
                }
            }
            pos = t + 10;
        }
        if (tag[0]) {
            /* html_url is deterministic — build it instead of parsing the
             * matching release object out of the array (brittle with nested
             * author/assets objects). */
            snprintf(url, sizeof url,
                "https://github.com/ToonzDev/freetoon-lvgl/releases/tag/%s", tag);
            /* notes = the "body" field that follows this release's tag_name. */
            if (best_at) json_extract_str(best_at, "body", notes, sizeof notes);
        }
    }

    release_publish(tag, url, notes, BUILD_VERSION);
    update_state_unlock();
}

/* A release tag goes into a shell command: only [A-Za-z0-9._-]. */
static int tag_is_safe(const char * t) {
    if (!t || !t[0]) return 0;
    for (; *t; t++)
        if (!((*t >= 'a' && *t <= 'z') || (*t >= 'A' && *t <= 'Z') ||
              (*t >= '0' && *t <= '9') || *t == '.' || *t == '_' || *t == '-'))
            return 0;
    return 1;
}

/* Run the self-installer detached, logging to log_path (#32). It installs
 * the release this Toon found for its own channel: install.sh is taken from
 * that tag and gets the tag as FREETOON_TAG, so binaries and helper scripts
 * all come from the same release - a push to main no longer changes what
 * updating Toons install, and a stable-channel Toon never gets a beta.
 * Falls back to main's install.sh (still pinned to the tag) if the tagged
 * file can't be fetched, and to the old unpinned behaviour without a tag.
 * install.sh runs from stdin (sh -s) as before, so its $0 / HERE is
 * unchanged. The same on ReToon (#121): install.sh sees /etc/retoon-version
 * and then only replaces FreeToon's files in /mnt/data (toonui, the Z-Wave
 * driver, the boot script, helpers) and restarts the driver and FreeToon
 * through the boot script's loops; nothing of the original software. Every
 * release newer than this build has that branch. */
void update_spawn_installer(const char * log_path, int delay_s) {
    if (platform_is_retoon())
        fprintf(stderr, "[update] ReToon: running install.sh's ReToon branch\n");
    static const char raw[] = "https://raw.githubusercontent.com/ToonzDev/freetoon-lvgl/";
    char tag[UPDATE_VERSION_MAX];
    snprintf(tag, sizeof tag, "%s", g_update_state.latest_version);   /* other thread writes it */
    char cmd[1024];
    /* Only the release's own install.sh, from its tag: main's may be another version than the
     * release it installs (other file names, other steps). It used to be the fallback when the
     * tag's could not be fetched, and the only choice for a tag name that looked odd. Now a few
     * tries, then nothing is installed: the next update check (or a tap on Installeren) tries
     * again. The "@@FAIL" line is what the update screen shows. */
    if (!tag_is_safe(tag)) {
        fprintf(stderr, "[update] no usable release tag ('%s'): not updating\n", tag);
        FILE * lf = fopen(log_path, "w");
        if (lf) {
            fprintf(lf, "@@FAIL Geen geldige versie gevonden om te installeren\n"
                        "[update] no usable release tag ('%s'): nothing installed\n", tag);
            fclose(lf);
        }
        return;
    }
    snprintf(cmd, sizeof cmd,
        "nohup sh -c ': > %s; sleep %d; f=/var/volatile/tmp/ft_install.sh; rm -f $f; n=0; "
        "until curl -fsSL -4 --connect-timeout 10 --max-time 60 -o $f %s%s/install.sh && sh -n $f; do "
        "n=$((n + 1)); rm -f $f; [ $n -ge 3 ] && break; sleep 10; done; "
        "if [ -s $f ]; then env FORCE_DOWNLOAD=1 FREETOON_TAG=%s sh -s -- --update < $f; "
        "else echo \"@@FAIL Kon install.sh van versie %s niet downloaden; later opnieuw\"; "
        "echo \"[update] install.sh of %s could not be fetched (3 tries): nothing installed\"; fi; "
        "rm -f $f' >> %s 2>&1 &",
        log_path, delay_s, raw, tag, tag, tag, tag, log_path);
    system(cmd);
}

/* Kick off the on-device self-installer (detached) + a Toon banner. Used by
 * the nightly auto-update and the web app's update button (POST /api/update),
 * both off the UI thread. It checks again first: the release found by the
 * last check (up to a day old) may no longer be the newest, and installing it
 * would leave the Toon one release behind (.18, 2026-12-17: 1.0.37 installed
 * after 1.0.38 was out). */
void update_install_now(void) {
    update_check_now();
    update_state_lock();
    int avail = g_update_state.available || g_update_state.dev_release;
    update_state_unlock();
    if (!avail) {
        fprintf(stderr, "[update] install asked, but no newer release found (running %s)\n", BUILD_VERSION);
        return;
    }
    char msg[96];
    snprintf(msg, sizeof msg, tr("Updaten naar %s...", "Updating to %s..."),
             g_update_state.latest_version[0] ? g_update_state.latest_version : tr("nieuwste versie", "latest version"));
    notify_show("update", "freetoon", msg);
    fprintf(stderr, "[update] installing now: %s\n", g_update_state.latest_version);
    update_spawn_installer("/var/volatile/tmp/selfinstall.log", 2);
}

static void * update_thread(void * arg) {
    (void)arg;
    /* The update check is the last job of a start: wait until the process is
     * 90 s old and no other background fetch has run for 15 s (weather, rain,
     * calendar, waste, radar, news). At most 10 minutes. */
    bg_thread_begin(BG_PRIO_UPDATE);
    bg_wait_idle(90, 15, 600);
    app_updates_rewire_missing();   /* before the network: apps installed on ReToon start here too */
    update_check_now();
    app_updates_check_now();      /* marketplace apps, same daily cadence */
    long last_check = (long)time(NULL);
    int  last_auto_yday = -1;     /* so a manual reboot at the hour doesn't double-fire */
    while (1) {
        sleep(60);                /* wake every minute to service the auto-update window */
        long now = (long)time(NULL);
        if (now - last_check >= UPDATE_CHECK_INTERVAL_S) {
            update_check_now();
            app_updates_check_now();
            last_check = now;
        }
        /* Nightly auto-update: once per day, at the configured hour. Apps
         * first (the helper runs synchronously), then FreeToon itself — its
         * installer is detached and restarts the UI on its own. A new plugin
         * .so is only loaded at start-up, so restart when only apps changed. */
        int want_ft   = settings.auto_update_enabled && g_update_state.available;
        int want_apps = settings.auto_update_apps && app_updates_get(NULL, 0) > 0;
        if (want_ft || want_apps) {
            time_t t = time(NULL); struct tm tm;
            localtime_r(&t, &tm);
            if (tm.tm_hour == settings.auto_update_hour && tm.tm_yday != last_auto_yday) {
                last_auto_yday = tm.tm_yday;
                int apps_done = want_apps ? app_updates_install_all() : 0;
                if (want_ft) {
                    update_install_now();
                } else if (apps_done > 0) {
                    char msg[64];
                    snprintf(msg, sizeof msg, tr("%d app-update(s) geinstalleerd", "%d app update(s) installed"), apps_done);
                    notify_show("update", "freetoon", msg);
                    fprintf(stderr, "[apps] %d app(s) updated — restarting UI\n", apps_done);
                    sleep(3);
                    ui_request_restart();
                }
            }
        }
    }
    return NULL;
}

int update_check_start(void) {
    static volatile int started = 0;
    if (!settings.update_check_enabled) {
        fprintf(stderr, "[update] checks disabled in settings\n");
        return 0;
    }
    /* Once: at boot, or from the Update modal when an auto-update switch
     * turns checks back on (update_check_enable()). */
    if (!__sync_bool_compare_and_swap(&started, 0, 1)) return 0;
    pthread_t t;
    if (pthread_create(&t, NULL, update_thread, NULL) != 0) { started = 0; return -1; }
    pthread_detach(t);
    fprintf(stderr, "[update] checker started (running %s, every %d s)\n",
            BUILD_VERSION, UPDATE_CHECK_INTERVAL_S);
    return 0;
}
