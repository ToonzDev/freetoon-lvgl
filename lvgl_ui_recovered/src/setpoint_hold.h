#ifndef TOON_SETPOINT_HOLD_H
#define TOON_SETPOINT_HOLD_H
/*
 * setpoint_hold.h: toon_state.setpoint between a change made here and the
 * thermostat that follows it (backlog #151).
 *
 * + and - send "what is on the screen, plus 0.5". With quick taps the report
 * of an earlier tap came in after a later one and put the older value back, so
 * the next step started too low and steps were lost. Our own last change now
 * counts for SETPOINT_HOLD_MS; a report in that time is kept aside, and the
 * last one shows when the time is over (also when the thermostat refused the
 * change). Without a report our own value stays until the next one.
 *
 * Any thread; the lock in here is taken last (also under boxtalk_lock).
 */
#define SETPOINT_HOLD_MS 4000

void setpoint_own(float temp);      /* a change made here was sent */
void setpoint_report(float temp);   /* the thermostat's (or the master's) value */
void setpoint_follow(void);         /* a program or preset was sent: its temperature is not ours to know */
void setpoint_tick(void);           /* UI loop: the time is over, show the last report */

#endif
