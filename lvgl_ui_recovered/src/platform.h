#ifndef TOON_PLATFORM_H
#define TOON_PLATFORM_H
#include <stddef.h>

/* Which operating system FreeToon runs on (docs/RE-FREETOON_STRATEGY.md).
 *
 *   stock   the original Toon software (Quby rootfs): BoxTalk :1337,
 *           lighttpd :10080, happ_thermstat, inittab + ui_launcher.sh.
 *   ReToon  ReToon OS (/etc/retoon-version): the boiler belongs to
 *           toon-boilerd (MQTT 127.0.0.1:1883), FreeToon is started by
 *           /mnt/data/toon-os/bootscripts/99-freetoon.sh, and the stock
 *           hcb_comm / hcb_rrd may run in a chroot of the stock partition.
 *
 * The stock paths stay exactly as they were; ReToon only switches off what
 * would fight ReToon for the hardware (quby_bridge, the boiler sniffer, the
 * qt-gui switch) and swaps "switch to qt-gui" for "back to ReToon".
 * Sim: SIM_RETOON=1 pretends ReToon. */

int platform_is_retoon(void);

/* The touchscreen's evdev node: the first /sys/class/input/eventN whose
 * device name contains "ouchscreen" (stock Toon 2: event1 "Solomon SSD254x
 * Touchscreen"; ReToon Toon 2: event0 "Solomon SSD2543 Touchscreen").
 * Falls back to `dflt` when none is found. */
const char * platform_touch_device(char * buf, size_t n, const char * dflt);

/* ReToon: leave FreeToon and hand the screen back to ReToon's own UI. The
 * boot script sees the marker when toonui exits and starts S50toon-ui
 * instead of FreeToon again. Does not return. */
#define PLATFORM_TO_RETOON_MARKER "/run/freetoon-to-retoon"
void platform_exit_to_retoon(void);

/* ReToon: end its start-up picture (toon-splash) and wait until it has
 * exited, right before FreeToon's first frame (main.c). Until then the
 * picture stays up while FreeToon builds its screens. */
void platform_end_retoon_splash(void);

/* ReToon: the thermostat is ReToon's, so FreeToon's client mode is switched
 * off in memory at start-up (platform_retoon_startup, from main.c before the
 * thermostat sources start). settings_save() keeps the value in the settings
 * file, so the original software still starts as a client. */
extern int platform_client_mode_kept;
void platform_retoon_startup(void);
/* With this file a ReToon Toon stays a client of its master (#121 step 9):
 * the master's thermostat, program, energy and messages over the master's
 * :10081, as on stock. Switching client mode on in FreeToon on ReToon
 * creates it (platform_retoon_client_set), and "Naar FreeToon op ReToon"
 * creates it for a client; without it (an older setup) client mode is off
 * on ReToon and the Toon runs its own boiler through ReToon. */
#define PLATFORM_RETOON_CLIENT_FLAG "/mnt/data/freetoon_retoon_client"
/* ReToon: the user switched client mode on (creates the file) or off
 * (removes it). Nothing on the original software. */
void platform_retoon_client_set(int on);

/* Stock software: "Naar FreeToon op ReToon" (UI-modus) installs ReToon and
 * restarts into it, FreeToon on top. No ReToon app from the ToonStore needed:
 * PLATFORM_RETOON_HELPER install-retoon (run in the background) downloads
 * ReToon's own installer retoon.sh at a pinned release, checks its SHA-256
 * and runs it as root. That script installs ReToon (the first time it
 * downloads the newest image), reports in /tmp/retoon.status and restarts
 * the Toon into ReToon.
 * platform_retoon_install_available(): the original software on a Toon (not
 * ReToon, not the sim unless SIM_RETOON_APP).
 * platform_retoon_present(): ReToon was installed on this Toon before (#179).
 * platform_start_retoon(update): update 1 = install-retoon, which brings the
 * newest ReToon; 0 = start-retoon, which restarts into the one that is here
 * and downloads or updates nothing. 0 = installer started; -2 = not yet: the
 * statistics are not all in FreeToon's own store (ReToon has no hcb_rrd);
 * hist_ready_for_retoon() (hist.h) gives the Dutch text to show and starts
 * the import when needed. -1 = the installer could not be started. Right
 * before it FreeToon's boot script goes into ReToon's boot script folder
 * (PLATFORM_RETOON_HELPER place --enable; retoon.sh never touches that
 * folder), so the first ReToon start runs FreeToon: -3 = the boot script
 * could not be placed (missing helper, or not writable), -4 = the Z-Wave
 * driver /mnt/data/freetoon_zwave is missing. Both mean: update FreeToon
 * first. */
#define PLATFORM_RETOON_HELPER "/mnt/data/freetoon-retoon/freetoon-retoon.sh"
int platform_retoon_install_available(void);
int platform_retoon_present(void);
int platform_start_retoon(int update);
/* /tmp/retoon.status: {"state":..,"step":..,"steps":..,"text":..}.
 * 1 = read; state e.g. "busy", "ready", "error", "restarting". */
int platform_retoon_status(char * state, size_t sn, int * step, int * steps, char * text, size_t tn);

/* Before the switch to ReToon (UI-modus "Naar ReToon"): NULL when the
 * history can go along (it is in FreeToon's own store), else a short Dutch
 * text saying why not, shown to the user. Implemented in hist_shadow.c
 * (declared in hist.h as well). */
const char * hist_ready_for_retoon(void);
/* After a "not yet": 1 when waiting helps (the dialog retries by itself),
 * 0 when the user has to act (too little room). In hist_shadow.c. */
int hist_ready_transient(void);

#endif
