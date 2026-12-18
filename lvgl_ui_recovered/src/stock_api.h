/*
 * stock_api: the Eneco Toon's own HTTP calls, answered by FreeToon on :10081
 * (backlog #138). Tools such as the Domoticz Toon plugin read and set the
 * thermostat through /happ_thermstat, /hcb_config, /hdrv_zwave and /hcb_rrd
 * on the original software. On ReToon those programs are gone; with this a
 * tool keeps working once its port is set to 10081. The answers have the
 * stock JSON shape (checked against a stock Toon 1, 2026-12-17) but come from
 * FreeToon's own state, whatever runs the thermostat.
 *
 * Off unless settings.stock_api (Instellingen > Webtoegang), and then only
 * for callers on the LAN: the stock calls carry no login.
 */
#ifndef STOCK_API_H
#define STOCK_API_H

#include <stddef.h>

/* 1 when path (with its query) is one of the stock calls below */
int stock_api_path(const char * path);

#define STOCK_API_NONE 0   /* not a stock call: 404 */
#define STOCK_API_JSON 1   /* *code and the JSON body in out */
#define STOCK_API_RRD  2   /* /hcb_rrd: the caller answers it as /api/rrd with the same query */

/* Answer one stock call. Thermostat calls act at once (setSetpoint,
 * changeSchemeState). */
int stock_api_answer(const char * path, char * out, size_t sz, int * code);

/* POST: only /hdrv_zwave (action=basicCommand&nodeID=<n>&state=0|1 switches
 * a plug, action=GetBasic&nodeID=<n> is accepted). */
int stock_api_post(const char * path, const char * body, char * out, size_t sz, int * code);

/* The Content-Type a stock Toon's lighttpd sends for path: tools check it
 * (Home Assistant's aiohttp json(content_type=...)). */
const char * stock_api_ctype(const char * path);

#endif
