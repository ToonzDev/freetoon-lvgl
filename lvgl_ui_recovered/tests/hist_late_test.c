/* Host test for hist_late.h: a start later in the hour or day keeps the
 * readings that are stored.   make test-hist-late   (in src/) */
#include "../src/hist_late.h"
#include <stdio.h>

static int fails = 0, checks = 0;
#define CHECK(c, what) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, what); } } while (0)

static int s_ret; static double s_old; static int s_asked;
int hist_value_at(const char * series, const char * res, long ts, double * v, int flags) {
    (void)series; (void)res; (void)ts; (void)flags;
    s_asked++;
    if (s_ret == 1) *v = s_old;
    return s_ret;
}
static int keep(long after, int ret, double old, double v, int day) {
    const long ts = 1797984000;
    s_ret = ret; s_old = old;
    return hist_late_keep(ts + after, "gas_quantity", day ? "10yrdays" : "5yrhours", day, ts, v);
}

int main(void) {
    CHECK(!keep(2, 1, 181000, 181100, 0) && s_asked == 0, "on the mark: written, without asking");
    CHECK(keep(1800, 1, 181000, 181400, 0), "a start half an hour later: the hour stays");
    CHECK(keep(43200, 1, 111050, 116820, 1), "a start at noon: the day stays");
    CHECK(keep(1800, 1, 181000, 181000, 0), "no use since: stays");
    CHECK(!keep(1800, 0, 0, 181400, 0), "an empty bin is filled");
    CHECK(!keep(1800, 1, 18615330, 181400, 0), "a higher number, of another meter: replaced");
    CHECK(!keep(1800, 1, 0, 181400, 0), "0 is no reading");
    CHECK(!keep(1800, 1, 90000, 181400, 0), "far lower: another meter's");
    CHECK(keep(43200, 1, 90000, 181400, 1), "a day may hold more use than an hour");
    CHECK(keep(1800, HIST_EUNREACH, 0, 181400, 0), "the store does not answer: left alone");
    printf("%d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
