#ifndef TOON_ENERGY_CHECK_H
#define TOON_ENERGY_CHECK_H
/*
 * energy_check.c - does a chart jump after a meter change? (Settings > Stroom en gas, Statistieken)
 *
 *   At the change   the counter of the old meter and the new one are compared. They differ: "Grafiek laten
 *                   aansluiten?" (Laat zoals het is / Sluit de grafiek aan, which moves the old readings by the
 *                   difference, rrd_repair_shift_start). The same: a green line in the window. A reading is
 *                   missing: "Vergelijken lukte niet".
 *   At night        for 14 nights after a change the Toon looks at the last 120 days (rrd_repair_scan_start, at
 *                   03:30). A jump found: a message in Berichten, a line in Statistieken with "Herstellen..."
 *                   and "Grafiek nakijken" in orange on the Stroom en gas tile. A repair always needs a tap.
 *   Any time        "Grafiek nakijken..." (Statistieken, bottom left) looks now.
 * Popups are made on `parent`: the window (cur_modal) or the page (Statistieken).
 */
#include "lvgl.h"
#include <stddef.h>

void energy_check_start(void);                     /* main.c / sim.c: the night check */

/* A counter value moved from one meter to another. Readings < 0 = none. */
typedef struct {
    int moved_elec, moved_gas;
    const char * old_name, * new_name;             /* the meters ("Toon-adapter", "HomeWizard P1") */
    double old_t1, old_t2, new_t1, new_t2;         /* kWh, 1 = low (dal), 2 = normal */
    double old_gas, new_gas;                       /* m³ */
} energy_switch_t;
/* Compares and asks. Returns 1 when a popup was shown, 0 when the counters meet (show the green line), -1 when
 * no counter moved. Records the time of the change for the night check when a counter moved. */
int  energy_check_after_switch(lv_obj_t * parent, const energy_switch_t * s);

/* The night check found a jump: 1 and a short line ("De gasgrafiek springt op 22 dec."), else 0. */
int  energy_check_found(char * line, size_t n);
/* "Grafiek herstellen?": what the night check found, Laat zoals het is / Herstel de grafiek. */
void energy_check_fix_open(lv_obj_t * parent);
/* "Grafiek nakijken": look now (nothing changes), then Sluiten, or Sluiten and Herstel de grafieken. */
void energy_check_open(lv_obj_t * parent);

/* The popup of these windows: a dark backdrop over `parent`, a card w x h design px in the middle with a title.
 * Returns the card; the backdrop is its parent. energy_popup_close(card) removes it after the click. */
lv_obj_t * energy_popup(lv_obj_t * parent, int w, int h, const char * title);
void energy_popup_close(lv_obj_t * card);
void energy_popup_close_all(void);                 /* a page that stays alive closes (Statistieken) */

#ifdef SIM
void energy_check_sim_found(int on);               /* screenshots: as if the night check found a gas jump */
#endif

#endif
