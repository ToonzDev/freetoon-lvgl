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

#endif
