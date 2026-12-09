/* For the host tests of hist_eneco.c: no shadow store, stock (not ReToon). */
#include "../src/hist_shadow.h"
void hist_shadow_write(const char * series, const char * res, const hist_pt_t * pts, int n) {
    (void)series; (void)res; (void)pts; (void)n;
}
int hist_shadow_read(const char * series, const char * res, long from, long to,
                     int max, hist_pt_t * out, int * n) {
    (void)series; (void)res; (void)from; (void)to; (void)max; (void)out; (void)n;
    return 0;
}
int hist_own_only(void) { return 0; }
int hist_shadow_own_read(const char * series, const char * res, long from, long to,
                         int max, hist_pt_t * out, int flags) {
    (void)series; (void)res; (void)from; (void)to; (void)max; (void)out; (void)flags;
    return HIST_EUNREACH;
}
int hist_shadow_own_write(const char * series, const char * res, const hist_pt_t * pts, int n) {
    (void)series; (void)res; (void)pts; (void)n;
    return HIST_EUNREACH;
}
/* hist_eneco.c reads settings.client_mode */
#include "../src/settings.h"
settings_t settings;
