#ifndef TOON_HIST_SHADOW_H
#define TOON_HIST_SHADOW_H
/* Our own history store next to hcb_rrd (backlog #121 step B2); see
 * hist_shadow.c. Active only with /mnt/data/freetoon_hist/enabled. */
#include "hist.h"

int  hist_shadow_start(void);          /* master / standalone; 0 = ok or off */
/* A copy of what hist_write sends to hcb_rrd (called by hist_eneco.c). */
void hist_shadow_write(const char * series, const char * res, const hist_pt_t * pts, int n);
/* An answer to one of our BoxTalk queries (called by boxtalk.c for every
 * query response); 1 = it was ours. */
int  hist_shadow_on_response(const char * xml);
/* A notification on the bus (called by boxtalk.c for every notify): a
 * value from a device a logger follows is stored, as hcb_rrd does. */
void hist_shadow_on_notify(const char * src_uuid, const char * xml);
/* FreeToon is stopping (SIGTERM): write everything, open periods included. */
void hist_shadow_stop(void);
/* Flush and compare with hcb_rrd now (log lines "[hist-shadow] ..."). */
void hist_shadow_compare_now(void);

#endif
