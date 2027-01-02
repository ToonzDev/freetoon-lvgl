/* When a service counts as down and when its message comes and goes (healthcheck.c). No I/O: make test-healthcheck. */
#ifndef TOON_HEALTHCHECK_STEP_H
#define TOON_HEALTHCHECK_STEP_H

/* Down only after this many failed probes in a row (~3 minutes): one lost request is not an outage. */
#define HC_FAILS_DOWN 3
/* The internet and what comes from it: no message before it was away this long (#197). The Wi-Fi of a house is gone for
 * a few minutes now and then, and nobody can do anything with a message about that. */
#define HC_NET_HOLD_S 1800

typedef struct {
    int  hold_s;      /* no message before it was down this long (seconds) */
    int  needs_net;   /* without internet it cannot work: the internet check tells that, not this one */
    int  seen_up;     /* it worked once since the start: a host that was never there gives no message */
    int  fails;       /* failed probes in a row */
    int  notified;    /* its message is in the Inbox */
    long since;       /* the first of those failed probes (monotonic seconds) */
} hc_state_t;

/* The internet is away, going by the last probe. A network that never lets the probe through says nothing. */
static inline int hc_net_away(const hc_state_t * net) { return net->seen_up && net->fails > 0; }

/* One probe. 1 = show the message, -1 = take it away, 0 = nothing. */
static inline int hc_step(hc_state_t * s, int ok, int net_away, long now) {
    if (ok) {
        int was = s->notified;
        s->seen_up = 1;
        s->fails = s->notified = 0;
        return was ? -1 : 0;
    }
    if (s->needs_net && net_away && !s->notified) { s->fails = 0; return 0; }   /* its own time starts when the internet is back */
    if (!s->fails) s->since = now;
    if (s->fails < 1000) s->fails++;
    if (!s->seen_up || s->notified || s->fails < HC_FAILS_DOWN || now - s->since < s->hold_s) return 0;
    s->notified = 1;
    return 1;
}
#endif
