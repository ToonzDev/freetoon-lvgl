#ifndef TOON_MONTH_REPORT_H
#define TOON_MONTH_REPORT_H
/*
 * month_report: the web page /maand, one month on one A4 with a Print button (docs/BACKLOG.md 164): what the house used
 * next to the month before and the same month last year, gas corrected for the weather, a chart per day, what stood out and
 * the meter readings.
 *
 * Everything comes from what the Toon already keeps (hist.h, daytemp.h, energy_prices.h); nothing is stored. A month
 * runs from 00:00 UTC on the 1st, as in Statistieken: the same days, the same numbers. The running month counts whole
 * days only, and is compared with the same number of days.
 *
 * Runs on a web thread and waits for the history (and, a few seconds at most, for prices). No LVGL.
 */
#include <stddef.h>

/* The page for `query` ("m=2026-11"; NULL or anything else = the last whole month) as a malloc'd HTML text; NULL when
 * there is no memory. */
char * month_report_html(const char * query);
/* The web page /jaar (docs/BACKLOG.md 189): the same for a year ("j=2026"; anything else = the last whole year), per month
 * and next to the year before. */
char * year_report_html(const char * query);

/* Days of that month with a reading of electricity or gas; -1 = the history cannot be read now. Waits for the history. */
int month_report_days(int year, int month);

#endif
