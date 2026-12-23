/* hist_retry.h: a refused history write is tried again after 5, 15 and 90 s.
 * Run: make test-hist-retry in src/. */
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "../src/hist_retry.h"

static int n, failed, puts_, refuse;
static char last[80];
int hist_put(const char * s, const char * r, long ts, double v) {
    puts_++;
    snprintf(last, sizeof last, "%s/%s %ld %.1f", s, r, ts, v);
    if (refuse > 0) { refuse--; return -1; }
    return 0;
}
static void check(int ok, const char * what) { n++; if (!ok) { failed++; printf("FAIL %s\n", what); } }
static int pending(const hist_retry_t * q) { int c = 0; for (int i = 0; i < HIST_RETRY_MAX; i++) c += q->e[i].series != 0; return c; }

int main(void) {
    hist_retry_t q = {0};
    puts_ = 0; hist_put_retry(&q, 1000, "a", "5min", 900, 1.5);
    hist_retry_run(&q, 1100);
    check(puts_ == 1 && !pending(&q), "accepted at once: written once");

    puts_ = 0; refuse = 1; hist_put_retry(&q, 1000, "a", "5min", 900, 1.5);
    hist_retry_run(&q, 1002); hist_retry_run(&q, 1004);
    check(puts_ == 1, "not again before 5 s");
    last[0] = 0; hist_retry_run(&q, 1006); hist_retry_run(&q, 1200);
    check(puts_ == 2 && !strcmp(last, "a/5min 900 1.5") && !pending(&q), "again after 5 s, the same bin and value, once");

    puts_ = 0; refuse = 99; hist_put_retry(&q, 1000, "a", "5min", 900, 1.5);
    long at[8]; int k = 0;
    for (long t = 1001; t < 1300; t++) { int p = puts_; hist_retry_run(&q, t); if (puts_ != p && k < 8) at[k++] = t - 1000; }
    check(k == 3 && at[0] == 5 && at[1] == 15 && at[2] == 90 && !pending(&q), "refused every time: 5, 15 and 90 s, then dropped");

    puts_ = 0; refuse = 99;
    for (int i = 0; i < HIST_RETRY_MAX + 5; i++) hist_put_retry(&q, 1000, "a", "5min", i, i);
    check(pending(&q) == HIST_RETRY_MAX, "a full queue takes no more");
    refuse = 0; hist_retry_run(&q, 1005);
    check(!pending(&q), "and empties");

    refuse = 3; hist_put_retry(&q, 1000, "a", "x", 1, 1); hist_put_retry(&q, 1000, "ab", "x", 1, 1); hist_put_retry(&q, 1000, "a", "y", 1, 1);
    hist_retry_drop(&q, "a");
    check(pending(&q) == 1, "drop one series, not the one whose name starts the same");
    hist_retry_drop(&q, NULL);
    check(!pending(&q), "drop all");

    puts_ = 0; refuse = 1; hist_put_retry(&q, 1000, "a", "x", 1, 1); hist_retry_run(&q, 500);
    check(puts_ == 1 && !pending(&q), "clock set back: dropped");
    puts_ = 0; hist_put_retry(&q, 1000, "a", "x", 1, NAN);
    check(puts_ == 0 && !pending(&q), "no value: nothing written");

    printf("%d checks, %d failed\n", n, failed);
    return failed != 0;
}
