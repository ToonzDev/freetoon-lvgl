/*
 * use_sun.h: what the house itself used, from five-minute power (BACKLOG #146).
 *
 *   house = from the grid + made by the panels - delivered back
 *
 * for the Lijn view of Statistieken > Elektriciteit > Uren (screen_stats.c). Pure code, tested on the host by
 * tests/use_sun_test.c. A value that is missing gives no house value there, never a guess; with a few exceptions that
 * are none: the panels at night, and a gap of at most ten minutes in the solar values.
 */
#ifndef USE_SUN_H
#define USE_SUN_H

#include <math.h>

typedef struct {
    float house_kwh, sun_kwh;    /* over the whole period */
    float own_kwh;               /* the part of the sun that the house used itself */
    int   known;                 /* 0 = more than 5 % of the values are missing: the sums say nothing */
} use_sun_t;

#define USE_SUN_NIGHT_W 20.0f    /* below this the panels are as good as off */
#define USE_SUN_GAP     2        /* so many missing solar values in a row are filled in */

/* The missing solar values that are known all the same: a gap of ten minutes on a straight line, and the night (an
 * inverter that is off reports nothing): no power just before nor after it, and nothing delivered back meanwhile. */
static inline void use_sun_fill(float * sun, const float * out, int n) {
    for (int i = 0; i < n; ) {
        if (!isnan(sun[i])) { i++; continue; }
        int a = i, b = i;                                /* the gap is [a, b) */
        while (b < n && isnan(sun[b])) b++;
        float v0 = a > 0 ? sun[a - 1] : 0, v1 = b < n ? sun[b] : 0;
        int dark = v0 <= USE_SUN_NIGHT_W && v1 <= USE_SUN_NIGHT_W && !(a == 0 && b == n);
        for (int k = a; k < b && dark; k++) if (!isnan(out[k]) && out[k] > 0) dark = 0;
        if (dark) for (int k = a; k < b; k++) sun[k] = 0;
        else if (b - a <= USE_SUN_GAP && a > 0 && b < n)
            for (int k = a; k < b; k++) sun[k] = v0 + (v1 - v0) * (float)(k - a + 1) / (float)(b - a + 1);
        i = b;
    }
}

/* n values of 5 minutes in W, NAN = no data: in = from the grid, out = delivered back, sun (gets its gaps filled).
 * house gets what the house used. 1 = the chart can be shown; 0 = there is no solar production in these values, or
 * the meter does not measure what goes back: then the power from the grid stands at exactly 0 while the sun shines. */
static inline int use_sun(const float * in, const float * out, float * sun, int n, float * house, use_sun_t * s) {
    int some = 0, blind = 0, got = 0;
    double kh = 0, ks = 0, ko = 0;
    for (int i = 0; i < n; i++) if (!isnan(sun[i]) && sun[i] > 0) some = 1;
    s->house_kwh = s->sun_kwh = s->own_kwh = 0;
    s->known = 0;
    use_sun_fill(sun, out, n);
    for (int i = 0; i < n; i++) {
        house[i] = NAN;
        if (isnan(in[i]) || isnan(sun[i])) continue;
        float o = isnan(out[i]) ? 0 : out[i];
        if (in[i] <= 0 && o <= 0 && sun[i] > 100) blind++;
        float h = in[i] + sun[i] - o;
        house[i] = h > 0 ? h : 0;                        /* two meters, some seconds apart */
        got++;
        kh += (double)house[i] / 12000.0;
        ks += (double)sun[i] / 12000.0;
        ko += (double)(sun[i] < house[i] ? sun[i] : house[i]) / 12000.0;
    }
    if (!some || !got || blind >= 3) return 0;
    s->house_kwh = (float)kh; s->sun_kwh = (float)ks; s->own_kwh = (float)ko;
    s->known = got * 20 >= n * 19;
    return 1;
}

#endif
