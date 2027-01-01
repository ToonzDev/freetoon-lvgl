#ifndef TOON_HIST_SHADOW_H
#define TOON_HIST_SHADOW_H
/* Our own history store next to hcb_rrd (backlog #121 step B2); see
 * hist_shadow.c. Active only with /mnt/data/freetoon_hist/enabled, or on
 * ReToon, where it is the only store (hist_own_only, hist.h). */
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
/* B5: a read served from our own store (switch file "read_own"); 1 = served
 * (*n = count), 0 = ask hcb_rrd. */
int  hist_shadow_read(const char * series, const char * res, long from, long to,
                      int max, hist_pt_t * out, int * n);
/* ReToon (hist_own_only): every read and write, for every series, from /
 * to our own store. Read: the count or a HIST_E* code (HIST_ENOSERIES when
 * there is no such series or archive). Write: the number written or a
 * HIST_E* code. */
int  hist_shadow_own_read(const char * series, const char * res, long from, long to,
                          int max, hist_pt_t * out, int flags);
int  hist_shadow_own_write(const char * series, const char * res, const hist_pt_t * pts, int n);
/* One feed round now (the feed thread does one a minute); for the host test. */
void hist_shadow_feed_now(long now);
/* Original software: write a pending ReToon period (file "retoon_pending")
 * from our own store into hcb_rrd now. The import thread does this after
 * its run at start; this is for the host test. */
void hist_shadow_writeback_now(void);
/* The checks of a period that was written back (the feed thread looks once a
 * minute whether one is due); for the host test. */
void hist_shadow_wb_check_now(long now);
/* FreeToon is stopping (SIGTERM): write everything, open periods included. */
void hist_shadow_stop(void);
/* Flush and compare with hcb_rrd now (log lines "[hist-shadow] ..."). */
void hist_shadow_compare_now(void);

#endif
