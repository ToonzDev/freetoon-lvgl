/* Host test of waterpress.h: the pressure at rest, topping up, a leak.  make test-waterpress */
#include "../src/waterpress.h"
#include <stdio.h>
#include <math.h>
static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
#define N(a) (int)(sizeof(a) / sizeof(a)[0])
#define NEAR(a, b) (fabsf((a) - (b)) < 0.005f)
#define REST(...) ({ const float s_[] = { __VA_ARGS__ }; waterpress_rest(s_, N(s_)); })

int main(void) {
    /* a real system: 1.1 at rest, 1.4 while it burns. The same verdict whether it burns now or not */
    CHECK(NEAR(REST(1.1f, 1.4f, 1.1f, 1.3f, 1.1f, 1.4f), 1.1f), "rest while burning");
    CHECK(NEAR(REST(1.4f, 1.1f, 1.4f, 1.4f, 1.1f), 1.1f), "rest at rest");
    CHECK(waterpress_class(1.4f, 1.1f) == WP_OK && waterpress_class(1.1f, 1.1f) == WP_OK, "1.1 is fine, warm and cold");
    CHECK(NEAR(REST(1.1f, 1.1f, 1.1f, 1.4f, 1.4f, 1.4f, 1.4f), 1.4f), "burning for hours looks like topping up: no false alarm");
    /* low */
    CHECK(waterpress_class(1.3f, 0.9f) == WP_LOW_SOON, "0.9 at rest, also while it burns");
    CHECK(waterpress_class(1.0f, 0.7f) == WP_LOW, "0.7 at rest");
    CHECK(waterpress_class(1.0f, 1.0f) == WP_OK && waterpress_class(0.8f, 0.8f) == WP_LOW_SOON, "on the line");
    /* topped up from 0.9 to 1.5: fine at once, and the next hours, warm and cold */
    float r = REST(0.9f, 1.2f, 0.9f, 1.2f, 0.9f, 1.5f);
    CHECK(NEAR(r, 1.5f) && waterpress_class(1.5f, r) == WP_OK, "right after topping up: %.2f", r);
    r = REST(0.9f, 1.2f, 0.9f, 1.5f, 1.8f, 1.5f, 1.9f, 1.4f);
    CHECK(NEAR(r, 1.4f), "hours later: %.2f", r);
    r = REST(0.9f, 1.2f, 0.9f, 1.1f);
    CHECK(NEAR(r, 0.9f), "a little water changes nothing yet: %.2f", r);
    /* a leak: the newest is the lowest */
    r = REST(1.5f, 1.8f, 1.4f, 1.2f, 1.0f, 0.7f);
    CHECK(NEAR(r, 0.7f) && waterpress_class(0.7f, r) == WP_LOW, "a leak shows at once: %.2f", r);
    /* high, and nothing known */
    CHECK(waterpress_class(2.5f, 1.8f) == WP_OK && waterpress_class(2.7f, 2.0f) == WP_HIGH_SOON && waterpress_class(3.1f, 2.4f) == WP_HIGH, "high");
    CHECK(waterpress_class(0, 0) == WP_NONE && waterpress_class(0, 1.1f) == WP_NONE, "a boiler that does not report it");
    CHECK(waterpress_class(1.6f, 0) == WP_OK && waterpress_class(0.9f, 0) == WP_LOW_SOON, "no history yet: the reading of now");
    CHECK(REST(0.0f, 0.0f) == 0 && waterpress_rest(0, 0) == 0 && NEAR(REST(0.0f, 1.2f, 0.0f), 1.2f), "gaps");
    printf("waterpress_test: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
