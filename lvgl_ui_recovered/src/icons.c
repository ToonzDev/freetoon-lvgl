/* Single-TU wrapper that pulls in the generated bitmap headers, plus the small
 * helpers that pick an icon variant: wind arrow angle, waste accent colour,
 * moon phase and day/night. */
#include "icons.h"
#include "wastekind.h"
#include "settings.h"
#include "icon_flame.h"
#include "icon_flame_1.h"
#include "icon_flame_2.h"
#include "icon_flame_3.h"
#include "icon_flame_4.h"
#include "icon_chart.h"
#include "icon_faucet.h"
#include "icon_drop.h"
#include "icon_fan.h"
#include "icon_radiator.h"
#include "icon_radiator_1.h"
#include "icon_radiator_2.h"
#include "icon_radiator_3.h"
#include "icon_radiator_4.h"
#include "icon_ha.h"
#include "icon_domoticz.h"
#include "icon_trash_lg.h"
#include "icon_trash.h"
#include "icon_wind_arrow.h"
#include <string.h>
#include <time.h>
#include <math.h>

int wind_dir_angle(const char * dir) {
    if (!dir || !*dir) return -1;
    /* Buienradar codes (Dutch): N/O/Z/W. Two-letter combos for diagonals,
     * three-letter for the in-between bearings. The code names where the wind
     * comes FROM (a "noordenwind" / N is from the north); the arrow shows where
     * it blows TO, so add 180° to the bearing. Compass north = 0°, clockwise
     * positive. LVGL uses 0.1° units. */
    static const struct { const char * c; int deg; } map[] = {
        {"N",      0}, {"NNO",  22}, {"NO",   45}, {"ONO",  67},
        {"O",     90}, {"OZO", 112}, {"ZO",  135}, {"ZZO", 157},
        {"Z",    180}, {"ZZW", 202}, {"ZW",  225}, {"WZW", 247},
        {"W",    270}, {"WNW", 292}, {"NW",  315}, {"NNW", 337},
        /* English fallbacks in case the buienradar locale changes (N, W, NW,
         * WNW and NNW are the same in both languages). */
        {"NNE",   22}, {"NE",   45}, {"ENE",  67},
        {"E",     90}, {"ESE", 112}, {"SE",  135}, {"SSE", 157},
        {"S",    180}, {"SSW", 202}, {"SW",  225}, {"WSW", 247},
    };
    for (size_t i = 0; i < sizeof(map)/sizeof(map[0]); i++)
        if (strcmp(dir, map[i].c) == 0) return ((map[i].deg + 180) % 360) * 10;
    return -1;
}

/* The text accent of a waste type: the colour of its icon (see wastekind.c). */
unsigned int waste_accent_for_label(const char * label) {
    return waste_kind_colour(waste_kind_for_label(label), settings.home_light_mode);
}

/* Moon phase 0..1 (0 = new, 0.5 = full) now: time since a known new moon
 * (2000-01-06 18:14 UTC) modulo the mean synodic month. Off by at most
 * ~15 h against the true phase, well within one of the 8 icon slots.
 * (The previous formula ran ~3.5 days behind: a half moon was shown when
 * the moon was nearly full.) */
static double current_moon_phase01(void) {
    const double ref_new_moon = 947182440.0;      /* 2000-01-06 18:14:00 UTC */
    const double synodic_s    = 29.530588853 * 86400.0;
    double p = fmod(((double)time(NULL) - ref_new_moon) / synodic_s, 1.0);
    return p < 0 ? p + 1.0 : p;
}

/* Day/night via the standard sunrise equation for the Netherlands
 * (~52.8°N, 5.0°E — Medemblik area). Accurate to a few minutes, which is
 * plenty to decide whether to show the night moon. Season-aware (uses the
 * day-of-year), so it tracks the long summer / short winter daylight. */
int is_daytime_now(void) {
    time_t now = time(NULL);
    struct tm lt, ut;
    localtime_r(&now, &lt);
    gmtime_r(&now, &ut);

    const double lat = 52.8, lon = 5.0;
    const double ZENITH = 90.833;          /* official sunrise/sunset */
    const double D2R = M_PI / 180.0, R2D = 180.0 / M_PI;
    const double lngHour = lon / 15.0;
    int N = lt.tm_yday + 1;                 /* day of year */

    double t_event[2] = { N + ((6  - lngHour) / 24.0),    /* rise */
                          N + ((18 - lngHour) / 24.0) };  /* set  */
    double ut_event[2] = { -1, -1 };
    int always_up = 0, always_down = 0;

    for (int w = 0; w < 2; w++) {
        double t = t_event[w];
        double M = (0.9856 * t) - 3.289;
        double L = M + (1.916 * sin(M * D2R)) + (0.020 * sin(2 * M * D2R)) + 282.634;
        L = fmod(L + 360.0, 360.0);
        double RA = R2D * atan(0.91764 * tan(L * D2R));
        RA = fmod(RA + 360.0, 360.0);
        RA += (floor(L / 90.0) * 90.0) - (floor(RA / 90.0) * 90.0);
        RA /= 15.0;
        double sinDec = 0.39782 * sin(L * D2R);
        double cosDec = cos(asin(sinDec));
        double cosH = (cos(ZENITH * D2R) - (sinDec * sin(lat * D2R)))
                      / (cosDec * cos(lat * D2R));
        if (cosH > 1.0)  { always_down = 1; continue; }   /* sun never rises */
        if (cosH < -1.0) { always_up   = 1; continue; }   /* sun never sets  */
        double H = (w == 0) ? (360.0 - R2D * acos(cosH)) : (R2D * acos(cosH));
        H /= 15.0;
        double T = H + RA - (0.06571 * t) - 6.622;
        ut_event[w] = fmod(T - lngHour + 48.0, 24.0);
    }
    if (always_up)   return 1;
    if (always_down) return 0;

    double nowUT = ut.tm_hour + ut.tm_min / 60.0 + ut.tm_sec / 3600.0;
    double rise = ut_event[0], set = ut_event[1];
    if (rise <= set) return (nowUT >= rise && nowUT < set);
    return !(nowUT >= set && nowUT < rise);    /* event wraps midnight UTC */
}

/* The moon phase as one of 8 slots: 0 new, 2 first quarter, 4 full, 6 last quarter. */
int moon_phase_slot(void) {
    return (int)(current_moon_phase01() * 8.0 + 0.5) % 8;
}


