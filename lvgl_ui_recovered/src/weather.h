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
    char  icon[8];           /* first letter compatible with wxicon_set */
} weather_hour_t;

typedef struct {
    volatile int    connected;
    volatile float  current_temp;     /* forecast for the current hour */
    volatile float  feel_temp;
    char            current_desc[80];
    char            current_icon[8];
    char            radar_url[128];   /* api.buienradar.nl/.../RadarMapNL?... */
    char            weatherreport_title[128];
    char            weatherreport_text[2400];   /* English in English mode when translated (weather_report_translated) */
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

/* Names the place the user has set (name + Lat/Lon). The saved answers of
 * the weather and the rain (fetchcache.h) are kept under it, so after a
 * change of place the answer of the old place is not shown. */
void weather_cache_key(char * out, size_t n);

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
/* The places the Buienradar location search finds for a name, Dutch first (the Settings > Weather place picker).
 * Fills out[0..n-1] and returns n (0 = nothing found or no answer). Blocks for up to 15 s: call it from a thread. */
typedef struct { int id; char name[48]; char cc[4]; double lat, lon; } weather_place_t;
int weather_search(const char * query, weather_place_t * out, int max);
/* "51.83" or "51,83" -> 51.83 */
double weather_coord_atof(const char * s);

/* ---- Radar GIF on demand ---------------------------------------------------
 * The radar GIF (WEATHER_RADAR_FILE, ~0.5-0.75 MB with every frame) is only
 * fetched while something shows it: the rain screen, the home radar tile, the
 * dim radar block, or a web client asking for /api/radar.gif. Each of them
 * calls weather_radar_want() while it is on show (the screen on display, the
 * tile on the page shown, the backlight on); the weather thread then fetches
 * at once if the GIF is missing or WEATHER_RADAR_REFRESH_S old, and again
 * every WEATHER_RADAR_REFRESH_S while the wish lasts. Nobody asking for
 * `ttl_s` seconds: no fetches.
 * `full`: the moving map is wanted (every frame); 2: the same, asked by a
 * person who opened the rain screen (not held back in the first minute after
 * a start); 0: only a still picture,
 * for which a GIF of RADAR_STILL_FRAMES frames is fetched (~118 KB instead
 * of ~0.7 MB; its last frame is the current time, "now"). A full GIF serves a
 * still view too. */
#define WEATHER_RADAR_FILE      "/tmp/toonui_radar.gif"
#define WEATHER_RADAR_REFRESH_S (5 * 60)
#define WEATHER_RADAR_WANT_UI_S 12          /* screens re-ask every 1 s (tile/dim) or 5 s (rain screen) */
#define WEATHER_RADAR_WANT_WEB_S (6 * 60 + 30)   /* a web page re-asks every 5 minutes */
/* A GIF older than this is not shown at all (a picture from hours ago would
 * pass for now): the view waits for the fresh one, as on a first start. */
#define WEATHER_RADAR_SHOW_MAX_S (30 * 60)
void weather_radar_want(int full, int ttl_s);
/* While the radar GIF is being fetched, curl writes it here (then `mv`s it to
 * WEATHER_RADAR_FILE). The rain screen shows the first frame from it as soon
 * as that frame is in, before the rest is. */
#define WEATHER_RADAR_PART      WEATHER_RADAR_FILE ".tmp"
/* 1 while a fetch writes WEATHER_RADAR_PART (it was emptied before it began). */
int  weather_radar_fetching(void);
/* 0: nobody shows the radar now, 1: a still picture is shown, 2: a moving map. */
int  weather_radar_wanted(void);
/* Age in seconds of a GIF with this mtime (a time ahead of the clock counts as
 * just written); for the "too old to show" test. */
long weather_radar_age(long mtime);
/* Frames in a GIF from its block structure (nothing decoded). 0: unreadable. */
int  weather_gif_frames(const char * path);
/* Decision (pure, for the tests): what to fetch at monotonic second `now`.
 * age: of the GIF on disk in s, -1 if there is none; file_full: it has more
 * than RADAR_STILL_FRAMES frames. 0: nothing, 1: the still GIF, 2: the full one. */
int  weather_radar_due(long now, long want_until, long full_until, long retry_at,
                       long age, int file_full);

#ifdef SIM
/* Synchronous lookup + forecast fetch that prints the result (sim `wxfetch`). */
int weather_fetch_now(void);
/* radar-demand-test: forget every wish; one pass of the fetch loop (returns
 * what it fetched: 0 nothing, 1 still, 2 full, -1 failed); counters. The
 * fetch copies $TOONUI_RADAR_SRC (full) / $TOONUI_RADAR_SRC_STILL instead of
 * asking Buienradar. */
void weather_radar_test_reset(void);
int  weather_radar_test_poll(void);
/* radar-test: pretend a fetch is writing WEATHER_RADAR_PART (1) or not (0) */
void weather_radar_test_fetching(int on);
void weather_radar_test_counts(int * attempts, int * fetches);
#endif

/* 1 when weatherreport_title/text hold the English translation (from the FreeToon VM,
 * by Google): the forecast screen then names the translator next to Buienradar. */
int weather_report_translated(void);
/* 1 once this Toon parsed a weather report / current conditions of its own (also in client
 * mode, where the weather thread runs too). The client then keeps its own texts instead of
 * the master's: those are in the master's language (client_link.c). */
int weather_own_report(void);
int weather_own_desc(void);

#endif
