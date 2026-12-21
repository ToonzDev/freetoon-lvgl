/* energy_rrd.h — hcb_rrd energy history from an ESPHome P1 or Home Assistant
 * energy source (energy_rrd.c). */
#ifndef ENERGY_RRD_H
#define ENERGY_RRD_H

/* Start the writer thread (not on a client Toon). 0 = ok. */
int energy_rrd_start(void);

#endif /* ENERGY_RRD_H */
