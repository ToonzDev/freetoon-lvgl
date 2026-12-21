#ifndef WASTE_PROVIDERS_H
#define WASTE_PROVIDERS_H
/* The waste collectors of the ToonSoftwareCollective wastecollection plugins (plugin_index.json): the id of the
 * plugin (settings.waste_plugin), the name (the website of the collector or municipality, not a municipality's name),
 * and what the plugin needs: a postcode and house number, a calendar number (ICS id), a city and street, or nothing
 * (a link in a file, or a calendar file to copy by hand). Shared by the Afval window and the web page /afval.
 *
 * Loading never blocks the screen: waste_prov_init() reads the copy saved on the Toon (instant), and
 * waste_prov_refresh_async() fetches the list on a thread of its own and saves it; the UI thread picks the new list up
 * with waste_prov_poll(). The list is only needed while configuring and rarely changes: it is fetched when there is no copy
 * (the window then opens greyed with a spinner until it arrives; the copy is in /tmp, so that is once per boot), when it is older than 14 days, or on "Opnieuw proberen". */
#include <stddef.h>

enum {
    WPF_ZIP   = 1,      /* "zipcode" + "housenr": postcode and house number */
    WPF_ICSID = 2,      /* "ICSId": the calendar number */
    WPF_CITY  = 4,      /* "city" + "streetName": place and street */
};
typedef enum {
    WPK_FIELDS = 0,     /* flags say what to fill in */
    WPK_LINKFILE,       /* the link goes in a file on the Toon ("ICSUrl" in wastecollection.userSettings.json) */
    WPK_COPYFILE,       /* a calendar file to copy to the Toon by hand */
    WPK_EXTRA,          /* "Alleen extra datums" (plugin 0): no collector; the Afval window calls this the own link */
} waste_prov_kind_t;

typedef struct {
    char id[8];             /* "33" */
    char name[48];          /* "overige gemeentes", "almere.nl" */
    unsigned flags;         /* WPF_* */
    waste_prov_kind_t kind;
    char info[320];         /* the plugin's own explanation (Dutch) */
} waste_prov_t;

#define WASTE_PROV_MAX 80

/* The list saved on the Toon (WASTE_PROV_CACHE), read once; returns the number of collectors (0 = none saved yet). */
int waste_prov_init(void);
/* Fetch the list on a thread of its own and save it. Not again while one runs, nor when there is a copy younger than
 * 14 days, unless force. The environment variable WASTE_PROV_NO_NET switches it off (tests). */
void waste_prov_refresh_async(int force);
int  waste_prov_busy(void);                 /* 1 while the thread runs */
/* UI thread: take over a list the thread has fetched. Returns 1 when the list changed. */
int  waste_prov_poll(void);
/* Parse a plugin_index.json text (tests); replaces the list. Returns the number found. */
int waste_prov_parse(const char * json);
int waste_prov_count(void);
const waste_prov_t * waste_prov_get(int i);
int waste_prov_find(const char * id);                     /* index or -1 */
/* What a collector asks for, in words: "Postcode en huisnummer", "Kalendernummer", "Plaats en straat",
 * "Link in bestand", "Bestand kopieren" (with the diaeresis), "Extra datums". */
const char * waste_prov_need(const waste_prov_t * p);
/* The filter group: 0 = postcode, 1 = calendar number, 2 = other. */
int waste_prov_group(const waste_prov_t * p);

#define WASTE_PROV_CACHE "/tmp/waste_providers.json"      /* the volatile part of the Toon: no flash wear, gone after a reboot */
#define WASTE_PROV_MAX_AGE (14L * 24 * 3600)

/* tests: pretend a download is running / has delivered this plugin_index.json */
void waste_prov_test_busy(int busy);
void waste_prov_test_deliver(const char * json);

#endif
