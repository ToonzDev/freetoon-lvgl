#ifndef TOON_APP_UPDATES_H
#define TOON_APP_UPDATES_H

/* Marketplace app updates (backlog #35).
 *
 * Once a day, next to the FreeToon release check (update_check.c), fetch the
 * marketplace catalog and compare each installed integration's manifest
 * version with the catalog version. The result drives the home-screen banner
 * ("2 app-updates"), the Marketplace tile subtitle in Settings and the opt-in
 * nightly "update apps automatically".
 *
 * Plugin ABI gate: a catalog entry may carry "min_toonui": "1.0.8". An update
 * that needs a newer toonui than the running build is never counted or
 * offered (the loader would refuse the new .so anyway, and the app would
 * vanish from the Toon until FreeToon itself is updated).
 *
 * All functions are safe to call from any thread. app_updates_check_now() and
 * app_updates_install_all() block (network / install helper) — never call
 * them on the LVGL thread. */

#include <stddef.h>

/* 1 when an entry with this min_toonui value may be installed on the
 * running build ("" / missing = always). Shared with screen_marketplace.c. */
int  app_catalog_compatible(const char * min_toonui);
int  app_build_compatible(const char * build, const char * min_toonui);   /* the same for a given build name */
/* A catalog entry may say "only_toon": "1" or "2". On the other Toon its
 * min_toonui becomes "Toon <n>", which app_catalog_compatible() never accepts:
 * the Marketplace then shows "Vereist Toon 2" and no update is offered. */
void app_catalog_only_toon(const char * only_toon, char * min_toonui, size_t n);
/* After a successful catalog fetch: the ids in it, for integrations-install.sh
 * "run", which does not start an installed app that left the catalog. Kept
 * in /mnt/data/integrations-catalog.ids. Refused (log only) when the list
 * looks broken: fewer than 5 apps, or more than 3 fewer than last time. */
void app_catalog_save_ids(const char * const * ids, int n);

/* Original firmware: gives every installed app that has no row in /etc/inittab
 * one (integrations-install.sh rewire). /mnt/data is shared with ReToon, which
 * has no rows, so an app installed there would not start after a switch back.
 * Does nothing on ReToon. Blocking. */
void app_updates_rewire_missing(void);
/* 1 when the text of inittab has the row that runs this app. */
int  app_inittab_has(const char * inittab, const char * id);

/* Matching '}' of the JSON object starting at `open` ('{'), skipping nested
 * objects and strings; NULL when unterminated. */
const char * app_json_obj_end(const char * open);

/* Fetch the catalog (TLS-verified) and recompute. Blocking. */
void app_updates_check_now(void);

/* Re-read the installed manifests against the last fetched catalog, without
 * network access. Call after an install/uninstall. */
void app_updates_recompute(void);

/* Number of installed apps with a compatible newer catalog version.
 * When `summary` is non-NULL it receives e.g. "Sonos Player 1.0.9, NOS
 * Teletekst 1.0.7" (truncated to `n`). */
int  app_updates_get(char * summary, size_t n);

/* One app with an update waiting, for the list on the Update screen. */
typedef struct {
    char name[48];
    char installed[24];   /* version on this Toon ("" when unknown) */
    char version[24];     /* version in the catalog */
} app_upd_info_t;

/* The apps with an update waiting, up to `max`. Returns how many there are in total. */
int  app_updates_list(app_upd_info_t * out, int max);

/* While app_updates_install_all() runs: 1, with the app being updated (name), its place
 * (done = apps finished so far, total). 0 when nothing runs. Safe from any thread. */
int  app_updates_progress(char * name, size_t name_n, int * done, int * total);

/* Simulator and tests only: pretend these apps have an update (replaces the real list until
 * the next real check). n = 0 clears it. */
void app_updates_set_mock(const app_upd_info_t * list, int n);

/* Run the install helper for every app with an update. Blocking. Returns the
 * number of apps updated successfully. The caller restarts the UI when > 0
 * (the new plugin .so is only loaded at start-up). */
int  app_updates_install_all(void);

/* Home banner: hide it until the set of available updates changes. The
 * dismissal survives a UI restart. */
int  app_updates_banner_wanted(void);
void app_updates_dismiss_banner(void);

#endif
