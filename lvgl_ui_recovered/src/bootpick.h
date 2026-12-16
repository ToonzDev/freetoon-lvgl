#ifndef TOON_BOOTPICK_H
#define TOON_BOOTPICK_H

/* Boot picker mode — invoked when toonui is started with --bootpick by
 * /mnt/data/ui_launcher.sh. Renders a 10-second countdown screen offering
 * freetoon (dark dashboard), freetoon with the stock theme, or the stock
 * qt-gui. Returns:
 *   0   the user wants (or defaulted to) freetoon, either theme
 *   99  the user wants (or defaulted to) qt-gui
 *
 * The default is read from /mnt/data/ui_choice (plus settings.home_theme for
 * which freetoon variant); the picker draws the "current" button highlighted
 * and counts down from 10 to 0 before returning that default's rc.
 *
 * If boot_picker_enabled is 0 in toonui.cfg the function short-circuits
 * — no LVGL init, no screen draw — and returns the appropriate rc
 * immediately, so users who don't want the 10 s delay don't pay for it.
 * A warm restart (uptime past the boot window, or the restart marker set)
 * also skips the picker: it only shows a short "UI herstart" splash.
 *
 * Side effects: writes /mnt/data/ui_choice with the final selection so
 * the launcher's fallback path is consistent with what the user actually
 * picked, and saves home_theme when a freetoon variant was tapped (a
 * timeout leaves the saved theme alone). */
int bootpick_run(void);

#endif
