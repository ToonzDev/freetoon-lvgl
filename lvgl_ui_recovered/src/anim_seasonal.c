/* anim_seasonal.c: the calendar of the seasonal overlay effects (see
 * anim_seasonal.h for the table). Pure date arithmetic, host-testable. */
#include "anim_seasonal.h"

/* Day of the year (0-based, like tm_yday) of a month and day in a year. */
static int yday_of(int year, int mon, int mday) {
    static const int before[12] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
    int leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    return before[mon - 1] + mday - 1 + (leap && mon > 2 ? 1 : 0);
}

/* Easter Sunday of a year (Gregorian computus, "Anonymous" algorithm), as a day of the year. */
static int easter_yday(int year) {
    int a = year % 19, b = year / 100, c = year % 100;
    int d = b / 4, e = b % 4, f = (b + 8) / 25, g = (b - f + 1) / 3;
    int h = (19 * a + b - d - g + 15) % 30;
    int i = c / 4, k = c % 4;
    int l = (32 + 2 * e + 2 * i - h - k) % 7;
    int m = (a + 11 * h + 22 * l) / 451;
    int month = (h + l - 7 * m + 114) / 31;
    int day = (h + l - 7 * m + 114) % 31 + 1;
    return yday_of(year, month, day);
}

anim_effect_t anim_seasonal_effect(const struct tm * tm) {
    int mon = tm->tm_mon + 1, mday = tm->tm_mday, hour = tm->tm_hour;
    if ((mon == 12 && mday == 31 && hour >= 18) || (mon == 1 && mday == 1 && hour < 6))
        return ANIM_EFFECT_FIREWORKS;
    if (mon == 12 && mday == 5)                return ANIM_EFFECT_SINT;
    if (mon == 2 && mday == 14)                return ANIM_EFFECT_HEARTS;
    if (mon == 12 && mday >= 24 && mday <= 26) return ANIM_EFFECT_CHRISTMAS;

    /* Easter Sunday and Easter Monday. */
    int ey = easter_yday(tm->tm_year + 1900);
    if (tm->tm_yday == ey || tm->tm_yday == ey + 1) return ANIM_EFFECT_EASTER;

    /* King's Day: 27 April, or Saturday 26 April when the 27th is a Sunday. */
    if (mon == 4 && ((mday == 27 && tm->tm_wday != 0) || (mday == 26 && tm->tm_wday == 6)))
        return ANIM_EFFECT_KINGSDAY;

    return ANIM_EFFECT_NONE;
}

/* Buienradar's snow codes, as wxicon.c draws them: i, t, u, v, w. */
int anim_icon_is_snow(const char * icon) {
    if (!icon) return 0;
    switch (icon[0]) {
        case 'i': case 't': case 'u': case 'v': case 'w': return 1;
        default: return 0;
    }
}
