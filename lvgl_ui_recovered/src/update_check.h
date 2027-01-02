#ifndef TOON_UPDATE_CHECK_H
#define TOON_UPDATE_CHECK_H

/* Periodic GitHub Releases poll. Every UPDATE_CHECK_INTERVAL_S (update_check.c)
 * the background thread hits the API for the latest release tag; if it is a
 * newer major.minor.patch than BUILD_VERSION (set at compile time from
 * `git describe`), it sets g_update_state.available = 1 and fills in
 * latest_version / release_url / release_notes for the home-tile banner +
 * modal to read. Never a downgrade.
 *
 * Cheap — one HTTP request a day, no auth needed for public repos.
 * Skipped entirely when settings.update_check_enabled is 0. */

#define UPDATE_VERSION_MAX 32
#define UPDATE_URL_MAX     200
/* The notes of one release, whole: a release of 1.0.50 has about 4 KB of markdown; 16 KB leaves room for a long one. */
#define UPDATE_NOTES_MAX   16384
/* The releases of the beta answer (RELEASES_API_BETA: 5), newest first, each a tag line and its whole notes. */
#define UPDATE_CHANGELOG_MAX 65536

typedef struct {
    volatile int  available;        /* 1 when a newer release was found */
    volatile int  dev_release;      /* 1 when this build has no release number and a release exists
                                     * (latest_version): not "available", but the Update screen offers
                                     * "Install release x" as a button the user presses on purpose */
    char latest_version[UPDATE_VERSION_MAX];
    char release_url[UPDATE_URL_MAX];
    char release_notes[UPDATE_NOTES_MAX];
    char changelog[UPDATE_CHANGELOG_MAX];   /* recent releases, newest first */
    volatile long last_check_epoch;
    volatile int  last_check_ok;    /* 1 if the last check got a release from GitHub */
    volatile int  last_check_net;   /* after a failed check: 1 = the internet works, so it was GitHub; 2 = GitHub refused: too many questions
                                     * from this house in an hour; 0 = no internet */
    volatile int  checking;         /* 1 while update_check_async() works (the Update screen shows a spinner) */
} update_state_t;

extern update_state_t g_update_state;

/* checking is written by the checker thread and read by the UI thread: always through this. */
static inline int update_is_checking(void) { return __atomic_load_n(&g_update_state.checking, __ATOMIC_ACQUIRE); }

int  update_check_start(void);
void update_check_now(void);         /* on-demand probe, runs in caller thread */
/* What the Update screen does when it opens: the release check and the app check, one after
 * the other, in a worker thread (returns at once). g_update_state.checking is 1 meanwhile. A request
 * while the worker runs makes it check once more; it never starts a second worker. */
void update_check_async(void);

/* Readers on another thread take this around reading versions, notes or the changelog; the
 * checker holds it while it rewrites them. Keep it short, and never fetch while holding it. */
void update_state_lock(void);
void update_state_unlock(void);
void update_install_now(void);       /* download + run the self-installer now */
/* Detached self-installer for g_update_state.latest_version (install.sh and
 * helper scripts from that tag), output to log_path, after delay_s. */
void update_spawn_installer(const char * log_path, int delay_s);

/* 1 for a release-like version ("1.0.54", "v1.0.54-3-gabc1234"), 0 for a build of one's own ("dev", or only a
 * commit name such as "1e746a4": a checkout without tags). */
int version_is_numeric(const char * s);

/* The version string the binary was compiled from. Set by the Makefile
 * via `-DBUILD_VERSION="..."`, or "dev" if the build env doesn't have
 * a git working tree. */
#ifndef BUILD_VERSION
#define BUILD_VERSION "dev"
#endif

#endif
