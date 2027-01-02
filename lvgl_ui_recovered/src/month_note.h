#ifndef TOON_MONTH_NOTE_H
#define TOON_MONTH_NOTE_H
/*
 * month_note: a message in Berichten when a month is over: its report (the web page /maand, month_report.h) is ready, and
 * in January the report of the year too (/jaar). docs/BACKLOG.md 191. Once per month, in its first week, from eight in
 * the morning, and only with enough days in the history (settings.month_note, month_told). Not on a client: its master
 * tells it. main.c / sim.c.
 */
#include <stddef.h>

void month_note_start(void);
/* The text for the report of this month; ip: the Toon's address ("" = not known). */
void month_note_text(int year, int month, const char * ip, char * out, size_t n);
void month_note_clear(void);            /* the switch goes off: the message goes */
/* The web addresses in such a text, for the QR codes (screen_inbox.c): how many (0..2). Also for the message of a master. */
int  month_note_urls(const char * text, char url[2][80]);

#endif
