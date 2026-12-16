#ifndef BUIENRADAR_RAIN_H
#define BUIENRADAR_RAIN_H
/* Buienradar rain forecast for the weather location: the short-term radar forecast
 * (RainHistoryForecast, 5-minute bars) and the 24-hour forecast (Rain24Hour, hourly bars).
 * A background thread fetches both; the UI only reads a copy via
 * buienradar_rain_get_snapshot(), which takes the mutex. */

#include <stdint.h>
#include <time.h>

#define RAIN_MAX_POINTS_3H  48
#define RAIN_MAX_POINTS_24H 25      /* 24 hourly bars + one spare; statistics use the first 24 */

typedef struct {
    char time_str[8];   /* "HH:MM" */
    float mm;           /* precipitation in mm/h */
    int value;          /* 0..100 intensity scale */
} rain_point_t;

typedef struct {
    int count_3h;
    rain_point_t points_3h[RAIN_MAX_POINTS_3H];
    char summary_3h[64];
    int has_rain_3h;
    float max_mm_3h;

    int count_24h;
    rain_point_t points_24h[RAIN_MAX_POINTS_24H];
    char summary_24h[64];
    int has_rain_24h;
    float max_mm_24h;

    time_t last_updated;
    int is_valid;
} buienradar_rain_snapshot_t;

int  buienradar_rain_start(void);
void buienradar_rain_refresh_async(void);
void buienradar_rain_get_snapshot(buienradar_rain_snapshot_t * out);

#endif /* BUIENRADAR_RAIN_H */

