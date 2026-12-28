#ifndef TOON_WATERPRESS_H
#define TOON_WATERPRESS_H
/*
 * waterpress: is the pressure of the heating water all right? For the Ketel page (screen_boiler.c).
 *
 * Warm water takes more room: while the boiler burns the pressure reads 0.3 to 0.5 bar higher, and it falls back
 * after. Judged by the reading of the moment, a system of 1.1 bar was orange at rest and green while it burned. So the
 * low side is judged by the pressure AT REST: the lowest of the last day. The high side is the reading itself (a safety
 * valve opens at about 3 bar, warm or not).
 */
typedef enum { WP_NONE, WP_OK, WP_LOW_SOON, WP_LOW, WP_HIGH_SOON, WP_HIGH } waterpress_t;

#define WP_LOW_BAR       0.8f    /* the Telegram warning uses this too */
#define WP_LOW_SOON_BAR  1.0f
#define WP_HIGH_SOON_BAR 2.5f
#define WP_HIGH_BAR      3.0f

/* The pressure at rest from the readings of the last day, oldest first, the reading of now last. 0 = no reading.
 * After topping up the readings from before no longer count: once all newer ones are above everything before them. */
static inline float waterpress_rest(const float * s, int n) {
    int from = 0;
    for (int k = 1; k < n; k++) {                 /* s[0..k-1] before, s[k..n-1] after */
        float hi = 0, lo = 99;
        for (int i = 0; i < k; i++) if (s[i] > hi) hi = s[i];
        for (int i = k; i < n; i++) if (s[i] > 0 && s[i] < lo) lo = s[i];
        if (lo < 99 && lo > hi + 0.09f) from = k;
    }
    float rest = 0;
    for (int i = from; i < n; i++) if (s[i] > 0 && (rest == 0 || s[i] < rest)) rest = s[i];
    return rest;
}

/* now = the reading of the moment, rest = waterpress_rest() (0 = not known: then `now` counts). */
static inline waterpress_t waterpress_class(float now, float rest) {
    if (now <= 0) return WP_NONE;
    if (now > WP_HIGH_BAR) return WP_HIGH;
    if (rest <= 0 || rest > now) rest = now;
    /* the boiler reports tenths: 0.8 and 1.0 themselves are still on the good side */
    if (rest < WP_LOW_BAR - 0.01f) return WP_LOW;
    if (rest < WP_LOW_SOON_BAR - 0.01f) return WP_LOW_SOON;
    return now > WP_HIGH_SOON_BAR ? WP_HIGH_SOON : WP_OK;
}

#endif /* TOON_WATERPRESS_H */
