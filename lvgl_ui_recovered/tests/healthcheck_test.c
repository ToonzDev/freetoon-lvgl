/* healthcheck_step.h: when the messages "Geen internet" and "X niet bereikbaar" come and go.  make test-healthcheck */
#include "../src/healthcheck_step.h"
#include <stdio.h>

static int fails, n;
static void check(int ok, const char * what) { n++; if (!ok) { fails++; printf("FAIL %s\n", what); } }

static hc_state_t net, rain, ha;
static int net_up, net_dn, rain_up, rain_dn, ha_up, ha_dn;       /* messages shown and taken away */
static long now;
static void reset(void) {
    net = (hc_state_t){ .hold_s = HC_NET_HOLD_S }; rain = (hc_state_t){ .hold_s = HC_NET_HOLD_S, .needs_net = 1 }; ha = (hc_state_t){ 0 };
    net_up = net_dn = rain_up = rain_dn = ha_up = ha_dn = 0;
}
static void count(int r, int * up, int * dn) { if (r > 0) ++*up; if (r < 0) ++*dn; }
static void minutes(int m, int net_ok, int rain_ok, int ha_ok) { /* rounds of 60 s, in the order of healthcheck.c */
    for (int i = 0; i < m; i++, now += 60) {
        count(hc_step(&net, net_ok, hc_net_away(&net), now), &net_up, &net_dn);
        count(hc_step(&ha, ha_ok, hc_net_away(&net), now), &ha_up, &ha_dn);
        count(hc_step(&rain, rain_ok, hc_net_away(&net), now), &rain_up, &rain_dn);
    }
}

int main(void) {
    reset(); minutes(2, 1, 1, 1); minutes(5, 0, 0, 1); minutes(40, 1, 1, 1);
    check(!net_up && !rain_up && !net_dn && !rain_dn, "the Wi-Fi away for 5 minutes: no message");
    reset(); minutes(2, 1, 1, 1); minutes(30, 0, 0, 1);
    check(!net_up && !rain_up, "29 minutes: nothing yet");
    minutes(1, 0, 0, 1);
    check(net_up == 1 && !rain_up, "30 minutes: no internet, and nothing about Buienradar");
    minutes(200, 0, 0, 1);
    check(net_up == 1 && !rain_up, "told once");
    minutes(1, 1, 1, 1);
    check(net_dn == 1 && !rain_dn, "internet back: the message goes");
    reset(); minutes(2, 1, 1, 1);
    for (int i = 0; i < 20; i++) { minutes(5, 0, 0, 1); minutes(1, 1, 1, 1); }
    check(!net_up && !rain_up, "away for 5 minutes again and again: no message");
    reset(); minutes(2, 1, 1, 1); minutes(30, 1, 0, 1); check(!rain_up, "Buienradar itself away: not within the half hour");
    minutes(1, 1, 0, 1); check(rain_up == 1 && !net_up, "after it, its own message");
    minutes(5, 0, 0, 1); minutes(5, 1, 0, 1); check(rain_up == 1 && !rain_dn, "which stays when the internet goes too");
    minutes(1, 1, 1, 1); check(rain_dn == 1, "and goes when Buienradar is back");
    reset(); minutes(2, 1, 1, 1); minutes(25, 0, 0, 1); minutes(20, 1, 0, 1);
    check(!rain_up, "the time without internet does not count for Buienradar");
    reset(); minutes(100, 0, 1, 1); minutes(31, 0, 0, 1);
    check(!net_up && rain_up == 1, "a network that never lets the probe through: no message about the internet, Buienradar has its own");
    reset(); minutes(2, 1, 1, 1); minutes(2, 1, 1, 0); check(!ha_up, "Home Assistant: not after two probes");
    minutes(1, 1, 1, 0); check(ha_up == 1, "after three, as before");
    reset(); minutes(60, 0, 0, 0); check(!net_up && !rain_up && !ha_up, "nothing worked since the start: no message");
    printf("healthcheck_test: %d checks, %d failed\n", n, fails);
    return fails != 0;
}
