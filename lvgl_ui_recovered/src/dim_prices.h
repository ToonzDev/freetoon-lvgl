#ifndef TOON_DIM_PRICES_H
#define TOON_DIM_PRICES_H
/*
 * The block Stroomprijs of the dim screen (DB_PRICES, BACKLOG #199): what electricity costs now with a dynamic contract,
 * a bar per hour from now on, and when it is cheapest. Prices: energy_prices.h. UI thread.
 */
#include "lvgl/lvgl.h"

#define DP_MAX 36                       /* hours: all that is known shortly after 13:00 */
enum { DP_NONE, DP_NORMAL, DP_CHEAP, DP_DEAR };

typedef struct {
    lv_obj_t * now, * per, * low, * msg, * bars;
    int   w, h, top;                    /* the block; where the bars start */
    int   fit;                          /* hours that fit in the width */
    int   n, slots;                     /* bars with a price (up to the last one), and the places the width is divided in */
    long  h0;                           /* the hour (epoch / 3600) of the first bar */
    int   wait;
    float v[DP_MAX];                    /* all-in, EUR per kWh; NAN = not known */
    unsigned char c[DP_MAX];            /* DP_* */
    uint32_t grey;
} dim_prices_t;

void dim_prices_create(lv_obj_t * box, int w, int h);
/* Every second; grey: the colour of the captions. Looks the prices up on a new hour and every 15 s. */
void dim_prices_update(uint32_t grey);
#ifdef SIM
dim_prices_t * dim_prices_sim(void);
#endif
#endif
