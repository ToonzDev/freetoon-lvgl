/*
 * Weather poller — Buienradar only. Current conditions + 5-day + hourly come
 * from Buienradar's per-place forecast (forecast.buienradar.nl/2.0/forecast/<id>),
 * the place name is looked up with Buienradar's location search, and the data
 * feed supplies the radar-map URL and the Dutch weather report (plus the
 * nearest station's temperature if the forecast is unreachable). The rain tile
 * (buienradar_rain.c) uses this module's coordinates: manual Lat/Lon, else the
 * place's own. Icon codes are Buienradar's own a..z letters.
 *
 * No JSON library: small strstr-based extractors plus a depth-aware key lookup
 * (obj_get) for the forecast's nested day objects.
 */
#include "weather.h"
#include "bgjob.h"
#include "fetchcache.h"
#include "shell_util.h"
#include "http.h"
#include "settings.h"
#include "i18n.h"
#include "radar_math.h"   /* rp_gif_frames */
#include "display.h"   /* RADAR_W, RADAR_H */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>   /* strncasecmp */
#include <unistd.h>
#include <pthread.h>
#include <time.h>
#include <sys/stat.h>

weather_state_t weather_state = {0};
static pthread_mutex_t g_wx_mtx = PTHREAD_MUTEX_INITIALIZER;

void weather_lock(void) {
    pthread_mutex_lock(&g_wx_mtx);
}

void weather_unlock(void) {
    pthread_mutex_unlock(&g_wx_mtx);
}

void weather_get_snapshot(weather_state_t * out) {
    if (!out) return;
    pthread_mutex_lock(&g_wx_mtx);
    *out = weather_state;
    pthread_mutex_unlock(&g_wx_mtx);
}

float weather_display_temp(void) {
    if (settings.weather_use_feel)
        return weather_state.feel_temp;
    return weather_state.current_temp;
}

/* The temperature the big number does NOT show, as a short caption for next
 * to the weather icon: "voelt 3°" under the real temperature, "echt 6°"
 * under the feel temperature (Instellingen > Weer decides which is big). */
void weather_other_temp_text(char * out, size_t n) {
    if (!out || !n) return;
    if (!weather_state.connected) { out[0] = 0; return; }
    float v = settings.weather_use_feel ? weather_state.current_temp : weather_state.feel_temp;
    int t = (int)(v < 0 ? v - 0.5f : v + 0.5f);
    snprintf(out, n, settings.weather_use_feel ? tr("echt %d°", "actual %d°")
                                               : tr("voelt %d°", "feels %d°"), t);
}

float weather_hour_display_temp(const weather_hour_t * h) {
    if (!h) return 0.0f;
    if (settings.weather_use_feel)
        return h->feel_temp;
    return h->temperature;
}

/* Coordinates for the rain tile: manual Lat/Lon, else the place found by the
 * location search, else the forecast's own location. 0 = unresolved. */
static double g_cfg_lat = 0.0, g_cfg_lon = 0.0;
static volatile int g_wx_wake = 0;
static volatile int g_wx_relocate = 0;   /* settings changed: resolve lat/lon again */

/* "51.83" or "51,83" (Dutch decimal comma) -> 51.83; atof stopped at the comma. */
static double coord_atof(const char * s) {
    char b[24]; size_t i = 0;
    for (; s && s[i] && i < sizeof b - 1; i++) b[i] = (s[i] == ',') ? '.' : s[i];
    b[i] = 0;
    return atof(b);
}

void weather_get_lat_lon(double * lat, double * lon) {
    if (lat) *lat = (g_cfg_lat != 0.0 ? g_cfg_lat : (settings.weather_lat[0] ? coord_atof(settings.weather_lat) : 0.0));
    if (lon) *lon = (g_cfg_lon != 0.0 ? g_cfg_lon : (settings.weather_lon[0] ? coord_atof(settings.weather_lon) : 0.0));
}

/* Case-insensitive strstr. Buienradar's data feed switched from lowercase keys
 * ("stationid","temperature","iconurl","actualradarurl"…) to PascalCase
 * ("StationId","Temperature","IconUrl","ActualRadarUrl"…), which silently broke
 * the current-weather + radar parse. Matching keys case-insensitively makes the
 * parser survive either casing (and any future flip). */
static const char * ci_strstr(const char * hay, const char * needle) {
    if (!hay || !needle) return NULL;
    size_t nl = strlen(needle);
    if (nl == 0) return hay;
    for (; *hay; hay++)
        if (strncasecmp(hay, needle, nl) == 0) return hay;
    return NULL;
}

/* Scan a substring of json for "key":<number>; returns parsed double, dflt if missing. */
static double js_num(const char * begin, const char * end, const char * key, double dflt) {
    char n[64];
    snprintf(n, sizeof(n), "\"%s\":", key);
    const char * p = ci_strstr(begin, n);
    if (!p || p >= end) return dflt;
    p += strlen(n);
    while (*p == ' ' || *p == '\t') p++;
    if (*p == 'n' || *p == '"') {
        /* "null" or quoted-number like "13" — handle both */
        if (*p == '"') p++; else return dflt;
    }
    return strtod(p, NULL);
}

/* Scan a substring for "key":"VALUE" — copies into out (max outsz-1). */
/* The Buienradar weather report is Dutch only. In English mode a Google
 * translation made on the FreeToon VM (server/weather-en, once per report) is
 * shown instead, but only when it is of the same report ("published"); else, or
 * when the VM cannot be reached, the Dutch text stays. */
#define WX_REPORT_EN_URL "http://158.178.156.110/freetoon/weatherreport_en.json"
static char g_wr_published[40];        /* "published" of the report in weather_state */
static volatile int g_wr_translated;   /* weather_state holds the English translation */

int weather_report_translated(void) { return g_wr_translated; }
static volatile int g_own_desc;        /* current_desc came from this Toon's own forecast */
int weather_own_report(void) { return g_wr_published[0] != 0; }
int weather_own_desc(void) { return g_own_desc; }

static int js_str(const char * begin, const char * end, const char * key,
                  char * out, size_t outsz) {
    char n[64];
    snprintf(n, sizeof(n), "\"%s\":\"", key);
    const char * p = ci_strstr(begin, n);
    if (!p || p >= end) { if (outsz) out[0] = 0; return 0; }
    p += strlen(n);
    const char * e = p;
    while (e < end && *e != '"') {
        if (*e == '\\' && e + 1 < end) e++;
        e++;
    }
    /* Decode the JSON string escapes while copying. Buienradar escapes URLs as
     * "https:\/\/…RadarMapNL?w=500&h=512" — copied raw, the literal \/ and
     * & make curl reject the radar/icon URL ("radar fetch failed"). */
    size_t o = 0;
    for (const char * q = p; q < e && o < outsz - 1; q++) {
        if (*q == '\\' && q + 1 < e) {
            char c = q[1];
            if (c == '/' || c == '"' || c == '\\') { out[o++] = c; q++; }
            else if (c == 'n' || c == 't' || c == 'r') { out[o++] = ' '; q++; }
            else if (c == 'u' && q + 5 < e) {
                unsigned v = 0; int ok = 1;
                for (int k = 2; k <= 5; k++) {
                    char h = q[k]; v <<= 4;
                    if      (h >= '0' && h <= '9') v |= (unsigned)(h - '0');
                    else if (h >= 'a' && h <= 'f') v |= (unsigned)(h - 'a' + 10);
                    else if (h >= 'A' && h <= 'F') v |= (unsigned)(h - 'A' + 10);
                    else { ok = 0; break; }
                }
                if (ok && v && v < 0x80) { out[o++] = (char)v; q += 5; }
                else                     { out[o++] = *q; }   /* non-ASCII \uXXXX: leave as-is */
            }
            else { out[o++] = *q; }       /* unknown escape: keep the backslash */
        } else {
            out[o++] = *q;
        }
    }
    out[o] = 0;
    return 1;
}

/* Buienradar wind codes are Dutch (N/O/Z/W: "ZW", "NNO", "OZO"). In English
 * mode turn them into N/E/S/W in place ("SW", "NNE", "ESE"); in Dutch mode an
 * English code (client of an English master) goes the other way. wind_dir_angle()
 * (icons.c) knows both sets. The UI restarts on a language change, so doing
 * this once at parse time is enough. */
static void wind_dir_localise(char * dir) {
    int en = settings.language == LANG_EN;
    for (; dir && *dir; dir++) {
        if (en)  { if (*dir == 'O') *dir = 'E'; else if (*dir == 'Z') *dir = 'S'; }
        else     { if (*dir == 'E') *dir = 'O'; else if (*dir == 'S') *dir = 'Z'; }
    }
}

/* Short-day label "ma 13-5" / "Mon 13-5" from a "2026-05-14T00:00:00" string. */
static void format_day_label(const char * iso_date, char * out, size_t outsz) {
    if (strlen(iso_date) < 10) { snprintf(out, outsz, "?"); return; }
    int y = atoi(iso_date);
    int mo = atoi(iso_date + 5);
    int d = atoi(iso_date + 8);
    /* Zeller's congruence for day of week */
    int yy = (mo < 3) ? y - 1 : y;
    int mm = (mo < 3) ? mo + 12 : mo;
    int K = yy % 100, J = yy / 100;
    int h = (d + (13*(mm+1))/5 + K + K/4 + J/4 + 5*J) % 7;  /* 0=Sat,1=Sun,2=Mon */
    int dow = (h + 6) % 7;  /* 0=Sun..6=Sat */
    snprintf(out, outsz, "%s %d-%d", i18n_day_short(dow), d, mo);
}

/* ---- Buienradar forecast: current + 5-day + hourly by location id ----------
 * forecast.buienradar.nl/2.0/forecast/<GeoNames id> is a per-place forecast
 * (not the ~52 KNMI stations of the data feed), with hourly temperature and
 * feel temperature for today and the next week. "Now" is the hourly slot
 * nearest the current time.
 *
 * Shape (keys we use):
 *   { "location":{"lat":52.03,"lon":5.66},
 *     "days":[ { …, "morning":{…}, "afternoon":{…}, …,        <- nested parts
 *                "date":"2026-11-12T00:00:00", "mintemperature":2.6,
 *                "maxtemperature":7.9, "iconcode":"j", "precipitation":20,
 *                "beaufort":1, "winddirection":"NW", "winddirectiondegrees":300,
 *                "hours":[ {"datetime":"2026-11-12T09:00:00", "temperature":2.9,
 *                           "feeltemperature":0.6, "iconcode":"nn",
 *                           "precipitation":27, "precipitationmm":0.2, …}, … ] },
 *              … ] }
 * The day-level keys also occur inside morning/afternoon/…, so day values are
 * read at the day object's own nesting level (obj_get). Today's hours start at
 * the coming hour; later days have 24 hours; days after the first week have
 * no hours. Icon codes are Buienradar's own letters, doubled at night ("aa"). */

/* Buienradar icon letter -> short NL/EN description (codes as documented by
 * python-buienradar's condition table). */
struct br_cond { char letter; const char * nl; const char * en; };
static const struct br_cond BR_COND[] = {
    {'a', "Onbewolkt",               "Clear"},
    {'b', "Half bewolkt",            "Partly cloudy"},
    {'j', "Licht bewolkt",           "Mostly clear"},
    {'o', "Half bewolkt",            "Partly cloudy"},
    {'r', "Half bewolkt",            "Partly cloudy"},
    {'c', "Zwaar bewolkt",           "Overcast"},
    {'p', "Bewolkt",                 "Cloudy"},
    {'d', "Bewolkt, lokaal mist",    "Cloudy, local fog"},
    {'n', "Mist",                    "Fog"},
    {'f', "Kans op lichte regen",    "Chance of light rain"},
    {'k', "Lichte buien",            "Light showers"},
    {'m', "Lichte regen",            "Light rain"},
    {'h', "Buien",                   "Showers"},
    {'l', "Regen",                   "Rain"},
    {'q', "Regen",                   "Rain"},
    {'w', "Natte sneeuw",            "Sleet"},
    {'u', "Lichte sneeuw",           "Light snow"},
    {'v', "Lichte sneeuw",           "Light snow"},
    {'i', "Sneeuwbuien",             "Snow showers"},
    {'t', "Zware sneeuw",            "Heavy snow"},
    {'g', "Kans op onweer",          "Chance of thunder"},
    {'s', "Onweersbuien",            "Thunderstorms"},
};
static const char * br_desc(const char * icon) {
    char l = (icon && icon[0]) ? icon[0] : 'c';
    for (size_t i = 0; i < sizeof(BR_COND)/sizeof(BR_COND[0]); i++)
        if (BR_COND[i].letter == l)
            return settings.language ? BR_COND[i].en : BR_COND[i].nl;
    return settings.language ? "Cloudy" : "Bewolkt";
}

/* p at '{' or '[': returns the char after the matching close (strings skipped),
 * or end if unbalanced/truncated. */
static const char * json_skip(const char * p, const char * end) {
    int depth = 0;
    for (; p < end; p++) {
        char c = *p;
        if (c == '"') {
            for (p++; p < end && *p != '"'; p++)
                if (*p == '\\' && p + 1 < end) p++;
        } else if (c == '{' || c == '[') {
            depth++;
        } else if (c == '}' || c == ']') {
            if (--depth == 0) return p + 1;
        }
    }
    return end;
}

/* Value of "key" at the object's OWN level (not inside nested objects/arrays).
 * ob points at '{', oe past its '}'. Returns a pointer to the value, or NULL. */
static const char * obj_get(const char * ob, const char * oe, const char * key) {
    size_t kl = strlen(key);
    const char * p = ob + 1;
    while (p < oe) {
        char c = *p;
        if (c == '{' || c == '[') { p = json_skip(p, oe); continue; }
        if (c == '"') {
            const char * ks = p + 1, * ke = ks;
            while (ke < oe && *ke != '"') { if (*ke == '\\' && ke + 1 < oe) ke++; ke++; }
            const char * q = ke + 1;
            while (q < oe && (*q == ' ' || *q == '\t' || *q == '\n' || *q == '\r')) q++;
            if (q < oe && *q == ':') {
                q++;
                while (q < oe && (*q == ' ' || *q == '\t' || *q == '\n' || *q == '\r')) q++;
                if ((size_t)(ke - ks) == kl && strncasecmp(ks, key, kl) == 0) return q;
                p = q;          /* skip the value: nested values via the loop above */
                if (p < oe && *p == '"') {   /* string value: skip it whole */
                    for (p++; p < oe && *p != '"'; p++)
                        if (*p == '\\' && p + 1 < oe) p++;
                    p++;
                }
                continue;
            }
            p = ke + 1;
            continue;
        }
        p++;
    }
    return NULL;
}
static double obj_num(const char * ob, const char * oe, const char * key, double dflt) {
    const char * v = obj_get(ob, oe, key);
    if (!v) return dflt;
    if (*v == '"') v++;
    if (!((*v >= '0' && *v <= '9') || *v == '-' || *v == '.')) return dflt;   /* null */
    return strtod(v, NULL);
}
static void obj_str(const char * ob, const char * oe, const char * key, char * out, size_t outsz) {
    if (outsz) out[0] = 0;
    const char * v = obj_get(ob, oe, key);
    if (!v || *v != '"') return;
    v++;
    size_t o = 0;
    while (v < oe && *v != '"' && o + 1 < outsz) out[o++] = *v++;
    out[o] = 0;
}

/* Calls fn(ob, oe, ctx) for each object element of the array at arr ('['). */
typedef void (*obj_fn)(const char * ob, const char * oe, void * ctx);
static void each_obj(const char * arr, const char * end, obj_fn fn, void * ctx) {
    if (!arr || *arr != '[') return;
    const char * ae = json_skip(arr, end);
    for (const char * p = arr + 1; p < ae; ) {
        if (*p == '{') {
            const char * oe = json_skip(p, ae);
            if (oe >= ae && ae == end) break;          /* truncated last element */
            fn(p, oe, ctx);
            p = oe;
        } else p++;
    }
}

static void fill_hour(const char * ob, const char * oe, void * ctx) {
    weather_day_t * D = (weather_day_t *)ctx;
    if (D->hour_count >= 24) return;
    weather_hourly_slot_t * H = &D->hours[D->hour_count];
    memset(H, 0, sizeof *H);
    char iso[24];
    obj_str(ob, oe, "datetime", iso, sizeof iso);
    if (strlen(iso) < 16) return;                       /* no time: skip the slot */
    snprintf(H->label, sizeof H->label, "%.5s", iso + 11);
    H->temperature = (float)obj_num(ob, oe, "temperature", 0);
    H->feel_temp   = (float)obj_num(ob, oe, "feeltemperature", H->temperature);
    H->rain_chance = (int)obj_num(ob, oe, "precipitation", 0);
    H->rain_mm     = (float)obj_num(ob, oe, "precipitationmm", 0);
    H->wind_bft    = (int)obj_num(ob, oe, "beaufort", 0);
    H->wind_deg    = (int)obj_num(ob, oe, "winddirectiondegrees", 0);
    obj_str(ob, oe, "winddirection", H->wind_dir, sizeof H->wind_dir);
    wind_dir_localise(H->wind_dir);
    obj_str(ob, oe, "iconcode", H->icon, sizeof H->icon);
    D->hour_count++;
}

weather_ext_day_t weather_ext[WEATHER_EXT_DAYS];
int weather_ext_count = 0;

/* "2026-12-05T08:32:45" -> "08:32" */
static void iso_hhmm(const char * ob, const char * oe, const char * key, char * out, size_t n) {
    char iso[24] = "";
    obj_str(ob, oe, key, iso, sizeof iso);
    if (strlen(iso) >= 16) snprintf(out, n, "%.5s", iso + 11);
    else out[0] = 0;
}

static void fill_ext_day(const char * ob, const char * oe) {
    if (weather_ext_count >= WEATHER_EXT_DAYS) return;
    weather_ext_day_t * E = &weather_ext[weather_ext_count];
    memset(E, 0, sizeof *E);
    char iso[24];
    obj_str(ob, oe, "date", iso, sizeof iso);
    if (strlen(iso) < 10) return;
    snprintf(E->date_iso, sizeof E->date_iso, "%.10s", iso);
    format_day_label(iso, E->day, sizeof E->day);
    E->min_temp    = (float)obj_num(ob, oe, "mintemperature", 0);
    E->max_temp    = (float)obj_num(ob, oe, "maxtemperature", 0);
    E->rain_chance = (int)obj_num(ob, oe, "precipitation", 0);
    E->rain_mm     = (float)obj_num(ob, oe, "precipitationmm", 0);
    E->wind_bft    = (int)obj_num(ob, oe, "beaufort", 0);
    E->wind_deg    = (int)obj_num(ob, oe, "winddirectiondegrees", 0);
    E->cloud       = (int)obj_num(ob, oe, "cloudcover", -1);
    obj_str(ob, oe, "winddirection", E->wind_dir, sizeof E->wind_dir);
    wind_dir_localise(E->wind_dir);
    iso_hhmm(ob, oe, "sunrise", E->sunrise, sizeof E->sunrise);
    iso_hhmm(ob, oe, "sunset", E->sunset, sizeof E->sunset);
    obj_str(ob, oe, "iconcode", E->icon, sizeof E->icon);
    E->icon[1] = 0;
    snprintf(E->desc, sizeof E->desc, "%s", br_desc(E->icon));
    weather_ext_count++;
}

static void fill_day(const char * ob, const char * oe, void * ctx) {
    (void)ctx;
    fill_ext_day(ob, oe);
    int dc = weather_state.day_count;
    if (dc >= WEATHER_FORECAST_DAYS) return;
    weather_day_t * D = &weather_state.days[dc];
    memset(D, 0, sizeof *D);
    char iso[24];
    obj_str(ob, oe, "date", iso, sizeof iso);
    if (strlen(iso) < 10) return;
    snprintf(D->date_iso, sizeof D->date_iso, "%.10s", iso);
    format_day_label(iso, D->day, sizeof D->day);
    D->min_temp    = (float)obj_num(ob, oe, "mintemperature", 0);
    D->max_temp    = (float)obj_num(ob, oe, "maxtemperature", 0);
    D->rain_chance = (int)obj_num(ob, oe, "precipitation", 0);
    D->wind_bft    = (int)obj_num(ob, oe, "beaufort", 0);
    D->wind_deg    = (int)obj_num(ob, oe, "winddirectiondegrees", 0);
    obj_str(ob, oe, "winddirection", D->wind_dir, sizeof D->wind_dir);
    wind_dir_localise(D->wind_dir);
    obj_str(ob, oe, "iconcode", D->icon, sizeof D->icon);
    D->icon[1] = 0;                                     /* day overview: day variant */
    snprintf(D->desc, sizeof D->desc, "%s", br_desc(D->icon));
    each_obj(obj_get(ob, oe, "hours"), oe, fill_hour, D);
    weather_state.day_count = dc + 1;
}

/* Parses the forecast into weather_state (caller holds the lock). Fills
 * lat/lon with the forecast's own location. Returns 0 on success. */
static int parse_br_forecast(const char * body, double * lat, double * lon) {
    const char * end = body + strlen(body);
    const char * root = strchr(body, '{');
    if (!root) return -1;
    const char * re = json_skip(root, end);
    const char * days = obj_get(root, re, "days");
    if (!days || *days != '[') return -1;

    const char * loc = obj_get(root, re, "location");
    if (loc && *loc == '{') {
        const char * le = json_skip(loc, re);
        *lat = obj_num(loc, le, "lat", 0);
        *lon = obj_num(loc, le, "lon", 0);
    }

    static weather_day_t prev[WEATHER_FORECAST_DAYS];   /* keep the old forecast if this one is empty */
    static weather_ext_day_t prev_ext[WEATHER_EXT_DAYS];
    memcpy(prev, weather_state.days, sizeof prev);
    memcpy(prev_ext, weather_ext, sizeof prev_ext);
    int prev_dc = weather_state.day_count, prev_ec = weather_ext_count;
    weather_state.day_count = 0;
    weather_ext_count = 0;
    each_obj(days, re, fill_day, NULL);
    if (weather_state.day_count == 0) {
        memcpy(weather_state.days, prev, sizeof prev);
        weather_state.day_count = prev_dc;
        memcpy(weather_ext, prev_ext, sizeof prev_ext);
        weather_ext_count = prev_ec;
        return -1;
    }

    /* All hourly slots in time order, across days. */
    static const weather_hourly_slot_t * flat[WEATHER_FORECAST_DAYS * 24];
    int nf = 0;
    for (int d = 0; d < weather_state.day_count; d++)
        for (int h = 0; h < weather_state.days[d].hour_count; h++)
            flat[nf++] = &weather_state.days[d].hours[h];
    if (nf == 0) return -1;

    /* "Now" = the first-day slot nearest the current local time (today's hours
       start at the coming hour, so this is normally the first one). */
    time_t now = time(NULL); struct tm lt; localtime_r(&now, &lt);
    int now_min = lt.tm_hour * 60 + lt.tm_min, cur = 0, best = 1 << 30;
    for (int i = 0; i < weather_state.days[0].hour_count; i++) {
        const char * l = weather_state.days[0].hours[i].label;
        /* Clock-time distance across midnight: at 23:34 the 00:00 slot is 26
         * minutes away, not 23 h 34 min. Without the wrap, a first "day"
         * that already holds the next day's hours made tomorrow's 23:00 slot
         * "now" (user saw 9.1 °C instead of 1.8 °C just before midnight). */
        int diff = atoi(l) * 60 + atoi(l + 3) - now_min;
        if (diff < -720) diff += 1440;
        if (diff >  720) diff -= 1440;
        if (diff < 0) diff = -diff;
        if (diff < best) { best = diff; cur = i; }
    }
    const weather_hourly_slot_t * C = flat[cur];
    weather_state.current_temp = C->temperature;
    weather_state.feel_temp    = C->feel_temp;
    snprintf(weather_state.current_icon, sizeof weather_state.current_icon, "%s", C->icon);
    snprintf(weather_state.current_desc, sizeof weather_state.current_desc, "%s", br_desc(C->icon));
    g_own_desc = 1;

    /* Home/dim strip: 3-hour steps from "now". */
    int hc = 0;
    for (int i = cur; i < nf && hc < WEATHER_FORECAST_HOURS; i += 3) {
        const weather_hourly_slot_t * S = flat[i];
        weather_hour_t * H = &weather_state.hours[hc++];
        memset(H, 0, sizeof *H);
        snprintf(H->label, sizeof H->label, "%s", S->label);
        H->temperature = S->temperature;
        H->feel_temp   = S->feel_temp;
        H->wind_bft    = S->wind_bft;
        snprintf(H->wind_dir, sizeof H->wind_dir, "%s", S->wind_dir);
        snprintf(H->icon, sizeof H->icon, "%s", S->icon);
    }
    weather_state.hour_count = hc;
    return 0;
}

/* The forecast answer (~80 KB; shared with the saved-answer load at start). */
static char g_fc_body[160 * 1024];
#define WX_CACHE_FC_S    (60 * 60)       /* saved forecast: good for 1 hour */
#define WX_CACHE_FEED_S  (3 * 3600)      /* saved buienradar feed: 3 hours */

void weather_cache_key(char * out, size_t n) {
    char loc[sizeof settings.weather_location];
    snprintf(loc, sizeof loc, "%s", settings.weather_location);
    for (char * c = loc; *c; c++) if (*c == '\n' || *c == '\r') *c = ' ';
    snprintf(out, n, "%s|%s|%s", loc, settings.weather_lat, settings.weather_lon);
}

static int fetch_br_forecast(int id) {
    if (id <= 0) return -1;
    char url[96];
    snprintf(url, sizeof url, "https://forecast.buienradar.nl/2.0/forecast/%d", id);
    char * body = g_fc_body;            /* ~80 KB today; room for growth */
    char key[96];
    weather_cache_key(key, sizeof key); /* the place this fetch is for, not one set meanwhile */
    for (int attempt = 0; attempt < 2; attempt++) {
        if (attempt > 0) sleep(2);
        if (http_fetch_to(url, body, sizeof g_fc_body, 20) != 0) continue;   /* ~80 KB https; slow TLS on a Toon 1 */
        double lat = 0, lon = 0;
        weather_lock();
        int rc = parse_br_forecast(body, &lat, &lon);
        weather_unlock();
        if (rc == 0) {
            fc_save("wxfc", key, body, strlen(body));
            /* No coordinates yet (name lookup failed, no manual Lat/Lon): use
               the forecast's own location for the rain tile. */
            if (g_cfg_lat == 0.0 && g_cfg_lon == 0.0 && (lat != 0.0 || lon != 0.0)) {
                g_cfg_lat = lat; g_cfg_lon = lon;
                extern void buienradar_rain_refresh_async(void);
                buienradar_rain_refresh_async();
            }
            return 0;
        }
    }
    return -1;
}

/* Decode HTML entities, convert UTF-8 diacritics to clean ASCII for fonts,
 * strip HTML tags, and insert paragraph breaks between glued sentences. */
static void sanitize_weather_text(char * s, size_t maxlen) {
    if (!s || !*s || maxlen < 4) return;
    char * buf = (char *)malloc(maxlen + 512);
    if (!buf) return;
    size_t o = 0;
    const char * r = s;
    while (*r && o < maxlen - 4) {
        /* Fix missing space / paragraph break between sentence and next word:
         * e.g. "km/u.Vanochtend" -> "km/u.\n\nVanochtend" */
        if ((*r == '.' || *r == '!' || *r == '?') && (r[1] >= 'A' && r[1] <= 'Z')) {
            buf[o++] = *r++;
            buf[o++] = '\n';
            buf[o++] = '\n';
            continue;
        }

        /* HTML entities */
        if (*r == '&') {
            const char * semi = strchr(r, ';');
            if (semi && (semi - r) <= 12) {
                int len = (int)(semi - r + 1);
                char ent[16];
                memcpy(ent, r, len);
                ent[len] = '\0';

                char rep = 0;
                if (!strcasecmp(ent, "&nbsp;"))        rep = ' ';
                else if (!strcasecmp(ent, "&eacute;")) rep = 'e';
                else if (!strcasecmp(ent, "&egrave;")) rep = 'e';
                else if (!strcasecmp(ent, "&euml;"))   rep = 'e';
                else if (!strcasecmp(ent, "&ecirc;"))  rep = 'e';
                else if (!strcasecmp(ent, "&aacute;")) rep = 'a';
                else if (!strcasecmp(ent, "&agrave;")) rep = 'a';
                else if (!strcasecmp(ent, "&auml;"))   rep = 'a';
                else if (!strcasecmp(ent, "&acirc;"))  rep = 'a';
                else if (!strcasecmp(ent, "&oacute;")) rep = 'o';
                else if (!strcasecmp(ent, "&ograve;")) rep = 'o';
                else if (!strcasecmp(ent, "&ouml;"))   rep = 'o';
                else if (!strcasecmp(ent, "&ocirc;"))  rep = 'o';
                else if (!strcasecmp(ent, "&iacute;")) rep = 'i';
                else if (!strcasecmp(ent, "&igrave;")) rep = 'i';
                else if (!strcasecmp(ent, "&iuml;"))   rep = 'i';
                else if (!strcasecmp(ent, "&icirc;"))  rep = 'i';
                else if (!strcasecmp(ent, "&uacute;")) rep = 'u';
                else if (!strcasecmp(ent, "&ugrave;")) rep = 'u';
                else if (!strcasecmp(ent, "&uuml;"))   rep = 'u';
                else if (!strcasecmp(ent, "&ucirc;"))  rep = 'u';
                else if (!strcasecmp(ent, "&ccedil;")) rep = 'c';
                else if (!strcasecmp(ent, "&amp;"))    rep = '&';
                else if (!strcasecmp(ent, "&quot;"))   rep = '"';
                else if (!strcasecmp(ent, "&apos;"))   rep = '\'';
                else if (!strcasecmp(ent, "&lt;"))     rep = '<';
                else if (!strcasecmp(ent, "&gt;"))     rep = '>';
                else if (!strcasecmp(ent, "&deg;")) {
                    buf[o++] = (char)0xC2; buf[o++] = (char)0xB0; /* degree symbol */
                    r += len;
                    continue;
                } else if (ent[1] == '#') {
                    int val = atoi(ent + 2);
                    if (val > 0 && val < 128) rep = (char)val;
                }

                if (rep) {
                    if (r[1] >= 'A' && r[1] <= 'Z' && rep >= 'a' && rep <= 'z')
                        rep = rep - 'a' + 'A';
                    buf[o++] = rep;
                    r += len;
                    continue;
                } else {
                    /* Unknown entity: drop */
                    r += len;
                    continue;
                }
            }
        }

        /* HTML tags: <br>, <p>, etc. */
        if (*r == '<') {
            const char * endtag = strchr(r, '>');
            if (endtag && (endtag - r) <= 10) {
                int tlen = (int)(endtag - r + 1);
                if (!strncasecmp(r, "<br", 3) || !strncasecmp(r, "<p", 2)) {
                    buf[o++] = '\n';
                }
                r += tlen;
                continue;
            }
        }

        /* UTF-8 accented characters */
        unsigned char c0 = (unsigned char)r[0];
        unsigned char c1 = (unsigned char)r[1];
        if (c0 == 0xC3) {
            char rep = 0;
            switch (c1) {
                case 0xA0: case 0xA1: case 0xA2: case 0xA3: case 0xA4: case 0xA5: rep = 'a'; break;
                case 0x80: case 0x81: case 0x82: case 0x83: case 0x84: case 0x85: rep = 'A'; break;
                case 0xA8: case 0xA9: case 0xAA: case 0xAB: rep = 'e'; break;
                case 0x88: case 0x89: case 0x8A: case 0x8B: rep = 'E'; break;
                case 0xAC: case 0xAD: case 0xAE: case 0xAF: rep = 'i'; break;
                case 0x8C: case 0x8D: case 0x8E: case 0x8F: rep = 'I'; break;
                case 0xB2: case 0xB3: case 0xB4: case 0xB5: case 0xB6: rep = 'o'; break;
                case 0x92: case 0x93: case 0x94: case 0x95: case 0x96: rep = 'O'; break;
                case 0xB9: case 0xBA: case 0xBB: case 0xBC: rep = 'u'; break;
                case 0x99: case 0x9A: case 0x9B: case 0x9C: rep = 'U'; break;
                case 0xA7: rep = 'c'; break;
                case 0x87: rep = 'C'; break;
                default: break;
            }
            if (rep) {
                buf[o++] = rep;
                r += 2;
                continue;
            }
        } else if (c0 == 0xE2 && c1 == 0x80) {
            unsigned char c2 = (unsigned char)r[2];
            char rep = 0;
            if (c2 == 0x98 || c2 == 0x99) rep = '\'';
            else if (c2 == 0x9C || c2 == 0x9D) rep = '"';
            else if (c2 == 0x93 || c2 == 0x94) rep = '-';
            else if (c2 == 0xA6) {
                buf[o++] = '.'; buf[o++] = '.'; buf[o++] = '.';
                r += 3;
                continue;
            }
            if (rep) {
                buf[o++] = rep;
                r += 3;
                continue;
            }
        }

        buf[o++] = *r++;
    }
    buf[o] = '\0';
    strncpy(s, buf, maxlen - 1);
    s[maxlen - 1] = '\0';
    free(buf);
}

/* buienradar feed — used for the radar-map URL + the NL weather-report
 * narrative, plus the nearest station's temperature if the forecast fetch failed. */
static int parse_buienradar_extras(const char * body) {

    /* --- radar image URL (lives in "actual" object) --- */
    js_str(body, body + strlen(body), "actualradarurl",
           weather_state.radar_url, sizeof(weather_state.radar_url));

    /* If the forecast fetch failed, pick the closest KNMI station so live real + feel
     * temperatures stay fresh instead of freezing at an old reading. */
    if (!weather_state.connected) {
        const char * sm = ci_strstr(body, "\"stationmeasurements\":");
        if (sm) {
            double ref_lat = (g_cfg_lat != 0.0) ? g_cfg_lat : 52.1009;
            double ref_lon = (g_cfg_lon != 0.0) ? g_cfg_lon : 5.1783;
            double best_d2 = 1e9, best_t = 0.0, best_f = 0.0;
            int found = 0;
            const char * p = sm;
            while ((p = strchr(p, '{')) != NULL) {
                const char * e = strchr(p, '}');
                if (!e) break;
                double slat = js_num(p, e, "lat", 0.0);
                double slon = js_num(p, e, "lon", 0.0);
                double stmp = js_num(p, e, "temperature", -999.0);
                if (slat != 0.0 && stmp > -100.0) {
                    double dlat = slat - ref_lat;
                    double dlon = (slon - ref_lon) * 0.62;
                    double d2 = dlat * dlat + dlon * dlon;
                    if (d2 < best_d2) {
                        best_d2 = d2;
                        best_t  = stmp;
                        best_f  = js_num(p, e, "feeltemperature", stmp);
                        found   = 1;
                    }
                }
                p = e + 1;
                if (*p == ']') break;
            }
            if (found) {
                weather_state.current_temp = (float)best_t;
                weather_state.feel_temp    = (float)best_f;
                weather_state.connected    = 1;
            }
        }
    }

    /* --- weatherreport title + text --- */
    const char * wr = ci_strstr(body, "\"weatherreport\":");
    if (wr) {
        const char * wr_end = ci_strstr(wr, "\"shortterm\"");
        if (!wr_end) wr_end = wr + 4096;
        /* which report this is: the English translation must be of this one */
        js_str(wr, wr_end, "published", g_wr_published, sizeof g_wr_published);
        g_wr_translated = 0;
        js_str(wr, wr_end, "title", weather_state.weatherreport_title,
               sizeof(weather_state.weatherreport_title));
        js_str(wr, wr_end, "text", weather_state.weatherreport_text,
               sizeof(weather_state.weatherreport_text));
        sanitize_weather_text(weather_state.weatherreport_title, sizeof(weather_state.weatherreport_title));
        sanitize_weather_text(weather_state.weatherreport_text, sizeof(weather_state.weatherreport_text));
    }

    return 0;
}

/* In English mode: the translated report from the VM, when it is of the report
 * just parsed (called on the weather thread, after parse_buienradar_extras). */
static void report_english(void) {
    if (settings.language != LANG_EN || !g_wr_published[0]) return;
    static char buf[8192];                      /* weather thread only */
    if (http_fetch_to(WX_REPORT_EN_URL, buf, sizeof buf, 10) != 0) return;
    const char * end = buf + strlen(buf);
    char pub[40] = "", title[sizeof weather_state.weatherreport_title] = "";
    static char text[sizeof weather_state.weatherreport_text];
    text[0] = 0;
    js_str(buf, end, "published", pub, sizeof pub);
    js_str(buf, end, "title", title, sizeof title);
    js_str(buf, end, "text", text, sizeof text);
    weather_lock();
    if (pub[0] && !strcmp(pub, g_wr_published) && text[0]) {
        snprintf(weather_state.weatherreport_title, sizeof weather_state.weatherreport_title, "%s", title);
        snprintf(weather_state.weatherreport_text, sizeof weather_state.weatherreport_text, "%s", text);
        sanitize_weather_text(weather_state.weatherreport_title, sizeof weather_state.weatherreport_title);
        sanitize_weather_text(weather_state.weatherreport_text, sizeof weather_state.weatherreport_text);
        g_wr_translated = 1;
    }
    weather_unlock();
    fprintf(stderr, g_wr_translated ? "[wx] English report for %s (translated by Google on the VM)\n"
                                    : "[wx] no English report for %s yet: Dutch text stays\n", g_wr_published);
}

/* ---- Radar GIF, fetched on demand (weather.h) ------------------------------
   Fetched to disk via curl. We don't write our own libcurl binding — popen
   out, redirect to file, atomic rename. The rain screen, the home radar tile
   and the dim radar block read WEATHER_RADAR_FILE and convert its frames.

   Buienradar's animation API, rendered at exactly the size the rain screen
   shows it (RADAR_W x RADAR_H: 338 x 362 on a Toon 1, 428 x 444 on a Toon 2), so the frames
   need no scaling. history=2&forecast=18 (RADAR_HISTORY / RADAR_FORECAST):
   20 frames, 10 minutes apart, from 20 minutes back to 2 h 50 ahead. 18 is
   all the forecast Buienradar gives (more is cut; history is cut at 36;
   checked 7 Dec 2026). About 0.52 MB (Toon 1) / 0.7 MB (Toon 2) per fetch (measured 9 Dec 2026, 19 frames;
   0.74 MB on a Toon 1 on 10 Dec with rain about). With forecast=1 only the
   RADAR_HISTORY frames and the one for the current time come ("now", what a
   still picture shows): 3 frames, ~118 KB on a Toon 1 (10 Dec; forecast=0
   was 2 frames, ~80 KB, but its newest frame is 5-10 minutes old).

   Until 1.0.33 this ran every 5 minutes, day and night, whether anything
   showed the radar or not: ~150-200 MB a day per Toon (review of PR #47).
   Now only while a view is on show (weather_radar_want), and only the still
   GIF when no view wants it moving.
   The URL is built here from numbers only, so it needs no quoting. */
#define RADAR_URL_FMT "https://image.buienradar.nl/2.0/image/animation/RadarMapRainNL" \
    "?height=%d&width=%d&renderBackground=True&renderBranding=False&renderText=True" \
    "&history=%d&forecast=%d"
static volatile int g_radar_fetching = 0;   /* WEATHER_RADAR_PART is the fetch running now */
static volatile int g_radar_kick = 0;       /* a new wish: the weather thread looks at once */
int weather_radar_fetching(void) { return g_radar_fetching; }

static int fetch_radar_image(int full) {
    char cmd[640], url[256];
#ifdef SIM
    /* radar-demand-test: a copy of a fixture instead of Buienradar */
    const char * src = getenv(full ? "TOONUI_RADAR_SRC" : "TOONUI_RADAR_SRC_STILL");
    if (src) {
        snprintf(cmd, sizeof cmd, "cp '%s' " WEATHER_RADAR_PART " 2>/dev/null && mv "
                 WEATHER_RADAR_PART " " WEATHER_RADAR_FILE, src);
        return system(cmd) == 0 ? 0 : -1;
    }
#endif
    snprintf(url, sizeof url, RADAR_URL_FMT, RADAR_H, RADAR_W, RADAR_HISTORY,
             full ? RADAR_FORECAST : RADAR_STILL_FRAMES - RADAR_HISTORY);
    /* -f: an HTTP error leaves the GIF on disk as it was (no error page in its place) */
    snprintf(cmd, sizeof(cmd),
        "/usr/bin/curl -s -f " CURL_NOVERIFY "-L --max-time 90 -A 'toonui/1.0' "   /* up to ~0.75 MB: allow a busy Toon 1 time */
        "-o " WEATHER_RADAR_PART " '%s' && mv " WEATHER_RADAR_PART " " WEATHER_RADAR_FILE,
        url);
    /* what a failed fetch left behind must not pass for this one's first frame */
    unlink(WEATHER_RADAR_PART);
    g_radar_fetching = 1;
    int rc = bg_system(cmd);
    g_radar_fetching = 0;
    return (rc == 0) ? 0 : -1;
}

/* Number of frames in a GIF, from its block structure (nothing decoded):
 * the still picture needs to know which frame is "now", the fetch whether
 * the GIF on disk has every frame. 0: not readable. */
int weather_gif_frames(const char * path) {
    return rp_gif_frames(path);              /* radar_math.c: one counter, with a host test */
}

/* Monotonic seconds: the wishes and the back-off must not jump with the clock
 * (NTP at boot). The age of the GIF is wall-clock (its mtime), so it holds
 * across a toonui restart. */
static long mono_s(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long)ts.tv_sec;
}

/* Until when (monotonic s) a view shows the radar, and a moving one. Written
 * by the UI thread and the web server's threads, read by the weather thread:
 * a lost race only shortens one wish by a few seconds. */
static volatile long g_radar_want_until = 0, g_radar_full_until = 0;
static volatile long g_radar_user_until = 0;   /* the rain screen is open: no start-up grace */
static long g_radar_retry_at = 0;        /* weather thread: no try before this (after a failure) */

void weather_radar_want(int full, int ttl_s) {
    long now = mono_s(), until = now + ttl_s;
    /* a new wish (nothing wanted it, or not moving): wake the weather thread
     * now, instead of at its next look up to a second later */
    if (now >= g_radar_want_until || (full && now >= g_radar_full_until)) g_radar_kick = 1;
    if (until > g_radar_want_until) g_radar_want_until = until;
    if (full && until > g_radar_full_until) g_radar_full_until = until;
    if (full >= 2 && until > g_radar_user_until) g_radar_user_until = until;
}

int weather_radar_wanted(void) {
    long now = mono_s();
    return now < g_radar_want_until ? (now < g_radar_full_until ? 2 : 1) : 0;
}

long weather_radar_age(long mtime) {
    long a = (long)time(NULL) - mtime;
    return a < 0 ? 0 : a;
}

int weather_radar_due(long now, long want_until, long full_until, long retry_at,
                      long age, int file_full) {
    if (now >= want_until) return 0;                 /* nothing shows it */
    if (now < retry_at) return 0;                    /* the last try failed: wait */
    int full = now < full_until;
    if (age < 0 || age >= WEATHER_RADAR_REFRESH_S) return full ? 2 : 1;
    if (full && !file_full) return 2;                /* a still GIF, a moving map wanted */
    return 0;
}

/* Counters for the log: per day (local), and since the start. */
static int  g_radar_attempts = 0, g_radar_fetches = 0;
static int  g_radar_day = -1, g_radar_day_n = 0;
static long g_radar_day_bytes = 0;
static int  g_radar_logged_want = 0;
static long g_radar_t0;                 /* mono s of the first radar poll: this start */
#define RADAR_BOOT_GRACE_S 60

/* The GIF on disk: its age (-1: none) and whether it has every frame. The
 * frame count is read once per file. */
static long radar_file_state(int * full) {
    static ino_t ino; static time_t mt; static off_t sz; static int frames;
    struct stat st;
    *full = 0;
    if (stat(WEATHER_RADAR_FILE, &st) != 0) return -1;
    if (st.st_ino != ino || st.st_mtime != mt || st.st_size != sz) {
        ino = st.st_ino; mt = st.st_mtime; sz = st.st_size;
        frames = weather_gif_frames(WEATHER_RADAR_FILE);
    }
    *full = frames > RADAR_STILL_FRAMES;
    long now = (long)time(NULL);
    /* written "in the future": the clock went back (NTP at boot) — old */
    if ((long)st.st_mtime > now + 60) return WEATHER_RADAR_REFRESH_S;
    return now - (long)st.st_mtime;
}

/* One pass of the radar fetch (the weather thread, every second): fetch what
 * the views on show need. Returns 0 nothing, 1 still, 2 full, -1 failed. */
static int radar_poll(void) {
    long now = mono_s();
    if (!g_radar_t0) g_radar_t0 = now;
    long wu = g_radar_want_until, fu = g_radar_full_until;
    int wanted = now < wu ? (now < fu ? 2 : 1) : 0;
    if (wanted != g_radar_logged_want) {
        if (!wanted) fprintf(stderr, "[wx] radar: nothing shows it any more, no fetches\n");
        else fprintf(stderr, "[wx] radar on show (%s): fetching every %d min\n",
                     wanted == 2 ? "moving" : "still", WEATHER_RADAR_REFRESH_S / 60);
        g_radar_logged_want = wanted;
    }
    int file_full;
    long age = radar_file_state(&file_full);
    int what = weather_radar_due(now, wu, fu, g_radar_retry_at, age, file_full);
    if (!what) return 0;
    /* First minute of a start: at most the still picture. The moving map is
     * 700 KB and would fetch on top of weather, rain, calendar and waste. */
    /* Not for the rain screen: someone opened it to see the moving map, and
     * on a Toon 1 the full GIF takes ~18 s to fetch (19 Dec 2026). With the
     * grace a rain screen opened right after a start stayed at the 3 frames
     * of the still GIF for up to 80 s. */
    if (what == 2 && now - g_radar_t0 < RADAR_BOOT_GRACE_S && now >= g_radar_user_until) {
        if (age < 0 || age >= WEATHER_RADAR_REFRESH_S) what = 1;
        else return 0;
    }

    /* The rain screen is open: a person waits for this one. Not behind the
     * other background fetches (one at a time, bgjob.h): on a Toon 1 the
     * GIF took 11-14 s from the moment it was asked while curl alone takes
     * 2-3 s (19 Dec 2026). */
    int user = now < g_radar_user_until;
    if (user) bg_set_prio(BG_PRIO_USER);
    g_radar_attempts++;
    long t_fetch = mono_s();
    int ok = fetch_radar_image(what == 2) == 0;
    long took = mono_s() - t_fetch;
    if (user) bg_set_prio(BG_PRIO_WEATHER);
    struct stat st;
    int frames = 0;
    if (ok && stat(WEATHER_RADAR_FILE, &st) == 0) frames = weather_gif_frames(WEATHER_RADAR_FILE);
    else ok = 0;
    /* not what was asked (no GIF, or a full one without its forecast): a
     * failure — no new try for 5 minutes, as always */
    if (!ok || frames < 1 || (what == 2 && frames <= RADAR_STILL_FRAMES)) {
        g_radar_retry_at = mono_s() + WEATHER_RADAR_REFRESH_S;
        fprintf(stderr, "[wx] radar fetch failed (%s, %ld s; %d frames) — next try in %d min\n",
                what == 2 ? "full" : "still", took, frames, WEATHER_RADAR_REFRESH_S / 60);
        return -1;
    }
    g_radar_retry_at = 0;
    g_radar_fetches++;
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    if (tm.tm_yday != g_radar_day) {
        if (g_radar_day >= 0)
            fprintf(stderr, "[wx] radar day total: %d fetches, %ld KB\n",
                    g_radar_day_n, g_radar_day_bytes / 1024);
        g_radar_day = tm.tm_yday; g_radar_day_n = 0; g_radar_day_bytes = 0;
    }
    g_radar_day_n++;
    g_radar_day_bytes += (long)st.st_size;
    fprintf(stderr, "[wx] radar fetched: %s, %d frames, %ld KB in %ld s (today %d fetches, %ld KB)\n",
            what == 2 ? "full" : "still", frames, (long)st.st_size / 1024, took,
            g_radar_day_n, g_radar_day_bytes / 1024);
    return what;
}


/* ---- Place name -> Buienradar location id + coordinates --------------------
 * location.buienradar.nl/1.1/location/search?query=<name> returns
 *   [ {"id":2756429,"name":"Ede","countrycode":"NL",
 *      "location":{"lat":52.03333,"lon":5.65833}, …}, … ]
 * ranked Dutch-first, but worldwide (e.g. "Bergen" also has Norway), so a
 * Dutch match wins, then a Belgian one, then the first result. The id is the
 * GeoNames id the forecast endpoint takes. */
struct br_pick { int rank, id; double lat, lon; char cc[4]; };
static void pick_place(const char * ob, const char * oe, void * ctx) {
    struct br_pick * P = (struct br_pick *)ctx;
    if (P->rank == 0) return;                           /* already have a Dutch one */
    int id = (int)obj_num(ob, oe, "id", 0);
    if (id <= 0) return;
    char cc[4];
    obj_str(ob, oe, "countrycode", cc, sizeof cc);
    int rank = !strcasecmp(cc, "NL") ? 0 : !strcasecmp(cc, "BE") ? 1 : 2;
    if (rank >= P->rank) return;
    P->rank = rank; P->id = id; P->lat = P->lon = 0;
    snprintf(P->cc, sizeof P->cc, "%s", cc);
    const char * loc = obj_get(ob, oe, "location");
    if (loc && *loc == '{') {
        const char * le = json_skip(loc, oe);
        P->lat = obj_num(loc, le, "lat", 0);
        P->lon = obj_num(loc, le, "lon", 0);
    }
}

/* Looks the place up; returns its id (0 = not found / no answer) and its
 * coordinates in lat/lon. No side effects: runs on the UI thread (settings
 * save) as well as on wx_thread. The name is percent-encoded (http_fetch
 * rejects spaces/quotes), so "Sint Pancras" is looked up safely. */
static int br_find_place(const char * city, double * lat, double * lon) {
    *lat = *lon = 0;
    if (!city || !city[0]) return 0;
    char enc[160]; size_t o = 0;
    for (const char * p = city; *p && o + 4 < sizeof enc; p++) {
        unsigned char c = (unsigned char)*p;
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_') {
            enc[o++] = (char)c;
        } else {
            snprintf(enc + o, 4, "%%%02X", c);
            o += 3;
        }
    }
    enc[o] = 0;
    char url[256];
    snprintf(url, sizeof url, "https://location.buienradar.nl/1.1/location/search?query=%s", enc);
    char body[24 * 1024];
    /* 15 s, not 8: at start-up the Toon 1's CPU is busy and curl's TLS
       handshake alone can take most of 8 s. */
    if (http_fetch_to(url, body, sizeof body, 15) != 0) {
        fprintf(stderr, "[wx] place '%s': no response from location.buienradar.nl\n", city);
        return 0;
    }
    struct br_pick P = { .rank = 99 };
    const char * arr = strchr(body, '[');
    each_obj(arr, body + strlen(body), pick_place, &P);
    if (P.id <= 0) {
        fprintf(stderr, "[wx] place '%s': no match — check the spelling in "
                        "Settings > Weather\n", city);
        return 0;
    }
    *lat = P.lat; *lon = P.lon;
    fprintf(stderr, "[wx] place '%s' -> id %d (%.4f,%.4f, %s)\n",
            city, P.id, P.lat, P.lon, P.cc[0] ? P.cc : "?");
    return P.id;
}

int weather_geocode(const char * city) {
    double lat, lon;
    return br_find_place(city, &lat, &lon);
}

double weather_coord_atof(const char * s) { return coord_atof(s); }

/* The places the Buienradar location search finds for a name (Dutch first, then Belgian, then the rest). */
struct br_list { weather_place_t * out; int n, max; };
static void collect_place(const char * ob, const char * oe, void * ctx) {
    struct br_list * L = (struct br_list *)ctx;
    if (L->n >= L->max) return;
    int id = (int)obj_num(ob, oe, "id", 0);
    if (id <= 0) return;
    weather_place_t * p = &L->out[L->n++];
    memset(p, 0, sizeof *p);
    p->id = id;
    obj_str(ob, oe, "name", p->name, sizeof p->name);
    obj_str(ob, oe, "countrycode", p->cc, sizeof p->cc);
    const char * loc = obj_get(ob, oe, "location");
    if (loc && *loc == '{') {
        const char * le = json_skip(loc, oe);
        p->lat = obj_num(loc, le, "lat", 0);
        p->lon = obj_num(loc, le, "lon", 0);
    }
}
static int place_rank(const weather_place_t * p) { return !strcasecmp(p->cc, "NL") ? 0 : !strcasecmp(p->cc, "BE") ? 1 : 2; }
int weather_search(const char * query, weather_place_t * out, int max) {
    if (!query || !query[0] || !out || max < 1) return 0;
#ifdef SIM
    if (!strncasecmp(query, "utre", 4)) {            /* the sim has no network: three places to look at */
        static const weather_place_t fake[3] = {
            { 2745912, "Utrecht", "NL", 52.0907, 5.1214 }, { 2745913, "Utrechtse Heuvelrug", "NL", 52.0500, 5.3000 },
            { 2745914, "Utrecht-Overvecht", "NL", 52.1100, 5.1200 } };
        int n = max < 3 ? max : 3;
        memcpy(out, fake, (size_t)n * sizeof fake[0]);
        return n;
    }
    return 0;
#endif
    char enc[160]; size_t o = 0;
    for (const char * p = query; *p && o + 4 < sizeof enc; p++) {
        unsigned char c = (unsigned char)*p;
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_') enc[o++] = (char)c;
        else { snprintf(enc + o, 4, "%%%02X", c); o += 3; }
    }
    enc[o] = 0;
    char url[256];
    snprintf(url, sizeof url, "https://location.buienradar.nl/1.1/location/search?query=%s", enc);
    static char body[24 * 1024];
    if (http_fetch_to(url, body, sizeof body, 15) != 0) return 0;
    struct br_list L = { out, 0, max };
    const char * arr = strchr(body, '[');
    if (!arr) return 0;
    each_obj(arr, body + strlen(body), collect_place, &L);
    for (int i = 1; i < L.n; i++)                      /* a stable sort on the country: few results, insertion sort */
        for (int j = i; j > 0 && place_rank(&out[j]) < place_rank(&out[j - 1]); j--) {
            weather_place_t t = out[j]; out[j] = out[j - 1]; out[j - 1] = t;
        }
    return L.n;
}

/* Coordinate -> nearest place: location.buienradar.nl/1.1/location/geo
 * answers with a redirect (curl -L follows it) to one object
 *   {"id":2751073,"name":"Medemblik","countrycode":"NL","location":{…},…} */
int weather_geocode_coords(double lat, double lon, char * name, size_t namesz) {
    if (name && namesz) name[0] = 0;
    if (lat < -90 || lat > 90 || lon < -180 || lon > 180 || (lat == 0.0 && lon == 0.0)) return 0;
    char url[160];
    snprintf(url, sizeof url,
             "https://location.buienradar.nl/1.1/location/geo?lat=%.4f&lon=%.4f", lat, lon);
    char body[8 * 1024];
    if (http_fetch_to(url, body, sizeof body, 15) != 0) {
        fprintf(stderr, "[wx] coords %.4f,%.4f: no response from location.buienradar.nl\n", lat, lon);
        return 0;
    }
    const char * ob = strchr(body, '{');
    if (!ob) return 0;
    const char * oe = json_skip(ob, body + strlen(body));
    int id = (int)obj_num(ob, oe, "id", 0);
    if (id <= 0) {
        fprintf(stderr, "[wx] coords %.4f,%.4f: no place found\n", lat, lon);
        return 0;
    }
    char nm[64], cc[4];
    obj_str(ob, oe, "name", nm, sizeof nm);
    obj_str(ob, oe, "countrycode", cc, sizeof cc);
    if (name && namesz) snprintf(name, namesz, "%s", nm);
    fprintf(stderr, "[wx] coords %.4f,%.4f -> '%s' id %d (%s)\n", lat, lon, nm, id, cc[0] ? cc : "?");
    return id;
}

/* The location in use: Buienradar id for the forecast, coordinates for the
 * rain tile (manual Lat/Lon win over the place's own).
 *
 * Start-up uses the stored id straight away and checks the place name
 * afterwards: on a Toon 1 the name lookup, run while the UI is still starting,
 * timed out (curl exit 28 — the TLS handshake doesn't finish on the busy
 * 400 MHz CPU) although the same request takes 1.5 s later on. The check is
 * retried every minute (wx_thread) until it gets an answer; a name that
 * maps to a different id — e.g. one saved during the old geocoder's
 * "Ede = Nigeria" bug — switches the forecast to it. */
static int g_loc_id = 0;
static int g_loc_by_name = 0;      /* id confirmed by the name lookup */

static int manual_coords(double * lat, double * lon) {
    if (!settings.weather_lat[0] || !settings.weather_lon[0]) return 0;
    *lat = coord_atof(settings.weather_lat);
    *lon = coord_atof(settings.weather_lon);
    return (*lat != 0.0 || *lon != 0.0);
}

#define DEBILT_ID 2757783

/* Keep a resolved location: without saving it, every restart depended on the
 * start-up lookup again — the one that times out on a Toon 1. */
static void persist_location(int id, const char * name) {
    settings.weather_location_id = id;
    if (name && name[0])
        snprintf(settings.weather_location, sizeof settings.weather_location, "%s", name);
    settings_save();
}

/* Manual Lat/Lon decide the forecast place when no own Buienradar id is set
 * (none, or still the De Bilt default). Before, the coordinates only moved the
 * rain tile and the forecast stayed on De Bilt. */
static int coords_drive_location(double * lat, double * lon) {
    if (!manual_coords(lat, lon)) return 0;
    int id = settings.weather_location_id;
    if (id > 0 && id != DEBILT_ID) return 0;         /* the user's own id wins */
    double dlat = *lat - 52.10, dlon = *lon - 5.18;
    if (dlat > -0.03 && dlat < 0.03 && dlon > -0.05 && dlon < 0.05) return 0;   /* is De Bilt */
    return 1;
}

/* (Re)start on the configured location: Lat/Lon (see coords_drive_location),
 * else the stored id, else the name lookup now, else De Bilt. A lookup that
 * gets no answer (Toon 1 at start-up) is retried by weather_check_name. */
static void weather_locate(void) {
    double lat = 0, lon = 0, mlat, mlon;
    int id = settings.weather_location_id;
    g_loc_by_name = 0;
    if (coords_drive_location(&mlat, &mlon)) {
        char nm[sizeof settings.weather_location];
        int gid = weather_geocode_coords(mlat, mlon, nm, sizeof nm);
        if (gid > 0) {
            id = gid;
            g_loc_by_name = 1;
            persist_location(gid, nm);
        }
    } else if (id <= 0 && settings.weather_location[0]) {
        id = br_find_place(settings.weather_location, &lat, &lon);
        g_loc_by_name = (id > 0);
        if (id > 0) persist_location(id, NULL);
    }
    if (id <= 0) {
        id = 2757783;                        /* De Bilt */
        fprintf(stderr, "[wx] no location found — using De Bilt (%d)\n", id);
    } else if (!g_loc_by_name) {
        fprintf(stderr, "[wx] using location id %d from settings\n", id);
    }
    g_loc_id = id;
    if (manual_coords(&lat, &lon))
        fprintf(stderr, "[wx] using manual location (%.4f,%.4f) for the rain tile\n", lat, lon);
    g_cfg_lat = lat; g_cfg_lon = lon;        /* 0,0: filled from the forecast */
}

/* Confirms the place name (once per location). Returns 1 if it maps to a
 * different id than the one in use — the caller then refetches. */
static int weather_check_name(void) {
    if (g_loc_by_name) return 0;
    double clat, clon;
    if (coords_drive_location(&clat, &clon)) {
        char nm[sizeof settings.weather_location];
        int id = weather_geocode_coords(clat, clon, nm, sizeof nm);
        if (id <= 0) return 0;               /* no answer: try again later */
        g_loc_by_name = 1;
        persist_location(id, nm);
        if (id == g_loc_id) return 0;
        fprintf(stderr, "[wx] Lat/Lon is '%s' id %d, not %d — switching\n", nm, id, g_loc_id);
        g_loc_id = id;
        return 1;
    }
    if (!settings.weather_location[0]) return 0;
    /* If the user has explicitly configured a custom location ID (different from
     * the default De Bilt 2757783), honour it! Never let a default or mismatched
     * place name string overwrite the user's configured ID. */
    if (settings.weather_location_id > 0 && settings.weather_location_id != 2757783) {
        g_loc_by_name = 1;
        return 0;
    }
    double lat, lon;
    int id = br_find_place(settings.weather_location, &lat, &lon);
    if (id <= 0) return 0;                   /* no answer / not found: try again later */
    g_loc_by_name = 1;
    double mlat, mlon;
    if (!manual_coords(&mlat, &mlon) && (lat != 0.0 || lon != 0.0)) {
        g_cfg_lat = lat; g_cfg_lon = lon;    /* the place's own, finer than the forecast's */
    }
    if (id == g_loc_id) return 0;
    fprintf(stderr, "[wx] '%s' is id %d, not %d — switching\n",
            settings.weather_location, id, g_loc_id);
    g_loc_id = id;
    persist_location(id, NULL);
    return 1;
}

static void * wx_thread(void * arg) {
    (void)arg;
    bg_thread_begin(BG_PRIO_WEATHER);                   /* fetches one at a time, niced (bgjob.h) */
    static char body[64 * 1024];
    char ckey[96];
    weather_cache_key(ckey, sizeof ckey);
    /* A start of toonui (update, crash): show the saved answers at once. */
    if (fc_load("wxfc", ckey, g_fc_body, sizeof g_fc_body, WX_CACHE_FC_S, NULL) > 0) {
        double la = 0, lo = 0;
        weather_lock();
        int rc = parse_br_forecast(g_fc_body, &la, &lo);
        weather_unlock();
        if (rc == 0) {
            weather_state.connected = 1;
            fprintf(stderr, "[wx] forecast from the saved answer: %s %.1fC, %d-day %d-hour\n",
                    weather_state.current_desc, weather_state.current_temp,
                    weather_state.day_count, weather_state.hour_count);
        }
    }
    if (fc_load("wxfeed", ckey, body, sizeof body, WX_CACHE_FEED_S, NULL) > 0) {
        weather_lock();
        parse_buienradar_extras(body);
        weather_unlock();
    }
    sleep(5);                            /* initial settling delay for WiFi at boot */
    while (1) {
        /* Weather settings saved: start over on the new location now. Without
           this, a changed city or Lat/Lon only took effect after a UI restart. */
        if (g_wx_relocate) {
            g_wx_relocate = 0;
            g_loc_id = 0;
        }
        if (g_loc_id == 0) weather_locate();

        /* Current conditions + 5-day + hourly — Buienradar forecast for the place. */
        int fc_ok = (fetch_br_forecast(g_loc_id) == 0);
        if (fc_ok) {
            weather_state.connected = 1;
            fprintf(stderr, "[wx] %s %.1fC @ id %d, %d-day %d-hour\n",
                    weather_state.current_desc, weather_state.current_temp,
                    g_loc_id, weather_state.day_count, weather_state.hour_count);
        } else {
            weather_state.connected = 0;
            fprintf(stderr, "[wx] forecast fetch failed (id %d)\n", g_loc_id);
        }

        /* buienradar feed — radar-map URL + NL weather report, and the nearest
           station's temperature if the forecast fetch failed. */
        /* ~35 KB over https: on a Toon 1 the TLS handshake alone is ~4.5 s,
         * so give it 20 s. */
        if (http_fetch_to("https://data.buienradar.nl/2.0/feed/json",
                          body, sizeof(body), 20) == 0) {
            weather_lock();
            parse_buienradar_extras(body);
            weather_unlock();
            fc_save("wxfeed", ckey, body, strlen(body));
            report_english();
        } else {
            fprintf(stderr, "[wx] buienradar feed fetch failed (no weather report / radar URL this round)\n");
        }

        /* No forecast (e.g. WiFi still connecting on boot, or a busy first
         * minute after a restart): retry every 10 s rather than sleeping 15
         * minutes. Test the forecast itself, not weather_state.connected: the
         * station fallback above sets that, and then the 5-day / hourly strips
         * stayed empty for up to 15 minutes (seen on a Toon 1). */
        if (!fc_ok) {
            for (int s = 0; s < 10 && !g_wx_wake; s++)
                sleep(1);
            g_wx_wake = 0;
            continue;
        }

        /* 15 minutes to the next forecast, waking early on a wake-up
           (g_wx_wake). Meanwhile, every second: the radar GIF, when a view
           shows it (radar_poll: at once when it is missing or 5 minutes
           old, else nothing); and the place name, while its lookup is still
           pending (no answer at start-up, typical on a Toon 1): every minute. */
        int refetch = weather_check_name();
        long cycle_end = mono_s() + 15 * 60;
        for (int s = 1; !g_wx_wake && !refetch && mono_s() < cycle_end; s++) {
            radar_poll();
            /* a second, in tenths: a new wish (g_radar_kick) is looked at at once */
            for (int k = 0; k < 10 && !g_radar_kick && !g_wx_wake; k++) usleep(100000);
            g_radar_kick = 0;
            if (!g_loc_by_name && s % 60 == 0) refetch = weather_check_name();
        }
        g_wx_wake = 0;
    }
    return NULL;
}

void weather_relocate_async(void) {
    g_wx_relocate = 1;
    g_wx_wake = 1;
}

int weather_start(void) {
    pthread_t th;
    if (pthread_create(&th, NULL, wx_thread, NULL) != 0) return -1;
    pthread_detach(th);
    return 0;
}

#ifdef SIM
void weather_radar_test_reset(void) {
    g_radar_want_until = g_radar_full_until = g_radar_user_until = 0;
    g_radar_retry_at = 0;
    g_radar_t0 = mono_s() - RADAR_BOOT_GRACE_S - 1;   /* past the first-minute still-only rule */
}
int weather_radar_test_poll(void) { return radar_poll(); }
void weather_radar_test_fetching(int on) { g_radar_fetching = on; }
void weather_radar_test_counts(int * attempts, int * fetches) {
    if (attempts) *attempts = g_radar_attempts;
    if (fetches) *fetches = g_radar_fetches;
}

/* One synchronous lookup + forecast fetch, printing the result (sim `wxfetch`). */
int weather_fetch_now(void) {
    g_loc_id = 0;
    weather_locate();
    if (fetch_br_forecast(g_loc_id) != 0) { fprintf(stderr, "forecast fetch failed\n"); return -1; }
    if (weather_check_name() && fetch_br_forecast(g_loc_id) != 0) {
        fprintf(stderr, "forecast fetch failed\n"); return -1;
    }
    double lat, lon; weather_get_lat_lon(&lat, &lon);
    printf("id %d  rain-tile coords %.4f,%.4f\n", g_loc_id, lat, lon);
    printf("now: %.1fC (feel %.1fC) icon '%s' %s\n", weather_state.current_temp,
           weather_state.feel_temp, weather_state.current_icon, weather_state.current_desc);
    printf("strip:");
    for (int i = 0; i < weather_state.hour_count; i++)
        printf("  %s %.1fC %s %d%s", weather_state.hours[i].label, weather_state.hours[i].temperature,
               weather_state.hours[i].icon, weather_state.hours[i].wind_bft, weather_state.hours[i].wind_dir);
    printf("\n");
    for (int d = 0; d < weather_state.day_count; d++) {
        const weather_day_t * D = &weather_state.days[d];
        printf("%-8s %s %4.1f..%4.1f rain %3d%% bft %d %-3s icon %-2s %-22s %2d h",
               D->day, D->date_iso, D->min_temp, D->max_temp, D->rain_chance, D->wind_bft,
               D->wind_dir, D->icon, D->desc, D->hour_count);
        if (D->hour_count)
            printf(" [%s %.1fC/%.1fC %d%% %.1fmm %s .. %s]", D->hours[0].label, D->hours[0].temperature,
                   D->hours[0].feel_temp, D->hours[0].rain_chance, D->hours[0].rain_mm, D->hours[0].icon,
                   D->hours[D->hour_count - 1].label);
        printf("\n");
    }
    return 0;
}
#endif
