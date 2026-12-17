#ifndef TOON_CLIENT_LINK_H
#define TOON_CLIENT_LINK_H
#include <stddef.h>   /* size_t */
#include "plugs.h"    /* plug_t */

/* Client ("slave") mode: this Toon mirrors a master Toon over the master's
 * PWA HTTP API instead of talking to local HCB daemons. When settings.
 * client_mode is set, client_link_start() streams the master's
 * /api/state/stream into toon_state (+ ha_state curtains) and the control
 * helpers POST back to the master. The slave connects ONLY to the master. */

int client_link_start(void);             /* spawn the SSE reader if client_mode */
int client_link_setpoint(float temp);    /* POST /api/setpoint {"value":"x.xx"} */
int client_link_program(int state);      /* POST /api/program  {"state":n}      */
int client_link_manual_preset(int preset);/* manual hold at preset temperature   */
int client_link_resume_schedule(void);   /* resume schedule on master Toon      */
int client_link_hold_preset(int preset); /* POST /api/program  {"hold":n}       */
int client_link_master_is_freetoon(void);
/* GET /api/rrd?<qs> on the master with its login (session cookie); the
 * answer body in out. 0 = ok. */
int client_link_master_rrd(const char * qs, char * out, size_t sz);
/* Check a master before saving Client mode (blocks up to ~15 s, not on the
   UI thread); msg gets one line for the screen. */
#define CL_CHECK_OK           0
#define CL_CHECK_STOCK        1
#define CL_CHECK_BAD_LOGIN   -1
#define CL_CHECK_UNREACHABLE -2
int client_link_check_master(const char * host, const char * user, const char * pass,
                             char * msg, size_t n);
int client_link_heating_set(const char * json);  /* POST /api/heating (FreeToon master) */
int client_link_socket_set(int i, int on);    /* POST /api/hw/socket, off-thread */
int client_link_zwave_set(const char * uuid, int on);   /* POST /api/zwave/switch, off-thread */

/* Client mode without Eneco software (#121 step 9): what a client used to
 * reach on its master's happ_thermstat / hcb_config / BoxTalk goes to a
 * FreeToon master's :10081 API (also a master on ReToon). -1 = not done
 * (no FreeToon master, or one from before these endpoints); the callers then
 * use the stock-master route when client_link_master_known_freetoon() is 0. */
int client_link_master_known_freetoon(void);   /* answered as FreeToon */
int client_link_presets_get(int centi[4]);     /* GET  /api/presets             */
int client_link_preset_set(int state, int centi); /* POST /api/presets          */
int client_link_schedule_load(void);           /* GET  /api/schedule -> entries */
int client_link_schedule_save(void);           /* POST /api/schedule            */
int client_link_inbox_delete(const char * uuid, const char * type, const char * sub); /* off-thread */
/* The master's smart plugs (GET /api/plugs) for the Stats screen; count. */
int client_link_plugs(plug_t * out, int max);

/* Parse one /api/state JSON snapshot and merge it into toon_state + ha_state.
 * Same implementation the reader thread uses on each SSE frame, exposed so the
 * WASM build (no curl, no thread — JS does the EventSource) can feed frames in
 * from the JS bridge via wasm_push_state(). */
void client_link_apply_state(const char * json);

#endif
