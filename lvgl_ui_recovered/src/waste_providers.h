#ifndef WASTE_PROVIDERS_H
#define WASTE_PROVIDERS_H
/* The waste collectors of the ToonSoftwareCollective wastecollection plugins (plugin_index.json): the id of the
 * plugin (settings.waste_plugin), the name (the website of the collector or municipality, not a municipality's name),
 * and what the plugin needs: a postcode and house number, a calendar number (ICS id), a city and street, or nothing
 * (a link in a file, or a calendar file to copy by hand). Shared by the Afval window and the web page /afval. */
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

/* Fetch the list from the internet (blocking, a few seconds at most) unless it is already loaded; `force` fetches
 * again. Returns the number of collectors, 0 when the list is not available (no internet). Sorted by name, with
 * "overige gemeentes" (the generic plugin, id 33) first and "Alleen extra datums" (id 0) last. */
int waste_prov_load(int force);
/* Parse a plugin_index.json text instead (tests); replaces the list. Returns the number found. */
int waste_prov_parse(const char * json);
int waste_prov_count(void);
const waste_prov_t * waste_prov_get(int i);
int waste_prov_find(const char * id);                     /* index or -1 */
/* What a collector asks for, in words: "Postcode en huisnummer", "Kalendernummer", "Plaats en straat",
 * "Link in bestand", "Bestand kopieren" (with the diaeresis), "Extra datums". */
const char * waste_prov_need(const waste_prov_t * p);
/* The filter group: 0 = postcode, 1 = calendar number, 2 = other. */
int waste_prov_group(const waste_prov_t * p);

#endif
