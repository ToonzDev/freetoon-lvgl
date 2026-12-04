/* For the host tests of hist_eneco.c: no shadow store. */
#include "../src/hist_shadow.h"
void hist_shadow_write(const char * series, const char * res, const hist_pt_t * pts, int n) {
    (void)series; (void)res; (void)pts; (void)n;
}
