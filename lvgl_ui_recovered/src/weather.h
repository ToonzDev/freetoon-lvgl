#ifndef TOON_WEATHER_H
#define TOON_WEATHER_H
#include <stddef.h>

#define WEATHER_FORECAST_DAYS  5
/* 6 so the home/dim strips can render 5 future slots after skipping
 * slot 0 (which feeds the "Medemblik - 14.7 C now" header above). */
#define WEATHER_FORECAST_HOURS 6    /* number of 3-hour slots we surface */

/* Hourly slot in a day's 24-hour forecast */
typedef struct {
    char  label[8];          /* "15:00" */
    float temperature;       /* °C */
    float feel_temp;         /* °C */
    int   rain_chance;       /* % (0..100) */
    float rain_mm;           /* mm */
    int   wind_bft;          /* Beaufort */
    char  wind_dir[6];       /* "ZW" */
    int   wind_deg;          /* degrees 0..360 */
    char  icon[8];           /* single-letter icon code */
} weather_hourly_slot_t;

/* One day in the 5-day forecast */
typedef struct {
    char  day[16];           /* "ma 13-5" — Dutch short-day + dd-m */
    char  date_iso[16];      /* "2026-10-28" */
    float min_temp;          /* °C */
    float max_temp;
    int   rain_chance;       /* % */
    int   wind_bft;          /* wind force in Beaufort */
    char  wind_dir[6];       /* "ZW", "NW", "ZZW", etc. */
    int   wind_deg;          /* dominant direction in degrees */
    char  icon[8];           /* single-letter icon code, e.g. "a", "f" */
    char  desc[64];          /* short Dutch weatherdescription */
    weather_hourly_slot_t hours[24];
    int   hour_count;
} weather_day_t;

/* One slot in the 3-hourly forecast — fields parsed from
   forecast.buienradar.nl/2.0/forecast/<id>/days[]/hours[]. */
typedef struct {
    char  label[8];          /* "15:00" — local time of the slot */
    float temperature;       /* °C */
    float feel_temp;         /* °C (feel temperature) */
    int   wind_bft;
    char  wind_dir[6];
    char  icon[8];           /* first letter compatible with weather_icon_for */
} weather_hour_t;

typedef struct {
    volatile int    connected;
    volatile float  current_temp;     /* forecast for the current hour */
    volatile float  feel_temp;
    char            current_desc[80];
    char            current_icon[8];
    char            radar_url[128];   /* api.buienradar.nl/.../RadarMapNL?... */
    char            weatherreport_title[128];
    char            weatherreport_text[2400];
    weather_day_t   days[WEATHER_FORECAST_DAYS];
    int             day_count;
    weather_hour_t  hours[WEATHER_FORECAST_HOURS];
    int             hour_count;       /* 0 → use daily band, >0 → use hourly */
} weather_state_t;

extern weather_state_t weather_state;

/* The 14-day forecast (same Buienradar answer: hours for the first week,
 * day values only after that). Kept apart from weather_state so its layout
 * (client link, web API, strips) stays as it is. Read under weather_lock(). */
#define WEATHER_EXT_DAYS 14
typedef struct {
    char  day[16];           /* "ma 13-5" */
    char  date_iso[16];      /* "2026-10-28" */
    float min_temp, max_temp;
    int   rain_chance;       /* % */
    float rain_mm;           /* mm for the day */
    int   wind_bft;
    char  wind_dir[6];
    int   wind_deg;
    int   cloud;             /* cloud cover %, -1 unknown */
    char  sunrise[6], sunset[6];   /* "08:32" */
    char  icon[8];
    char  desc[64];
} weather_ext_day_t;
extern weather_ext_day_t weather_ext[WEATHER_EXT_DAYS];
extern int weather_ext_count;

/* Returns either real temperature (default) or feel temperature per settings.weather_use_feel */
float weather_display_temp(void);
/* The other one of the two, as "voelt 3°" / "echt 6°" ("" when offline). */
void weather_other_temp_text(char * out, size_t n);
float weather_hour_display_temp(const weather_hour_t * h);
void weather_get_lat_lon(double * lat, double * lon);

/* Thread safety primitives */
void weather_lock(void);
void weather_unlock(void);
void weather_get_snapshot(weather_state_t * out);

int  weather_start(void);
/* Location settings changed: re-resolve lat/lon (manual Lat/Lon, else the city)
 * and refetch. */
void weather_relocate_async(void);

/* Resolve a city name to a Buienradar/GeoNames location id (Buienradar
 * location search, Dutch places first). Returns the id or 0 if not found. */
int weather_geocode(const char * city);

/* Nearest Buienradar place to a coordinate (location/geo). Returns its id
 * (0 = no answer / nothing found) and copies its name into name. */
#include <stddef.h>
int weather_geocode_coords(double lat, double lon, char * name, size_t namesz);
/* "51.83" or "51,83" -> 51.83 */
double weather_coord_atof(const char * s);

#ifdef SIM
/* Synchronous lookup + forecast fetch that prints the result (sim `wxfetch`). */
int weather_fetch_now(void);
#endif

#endif
