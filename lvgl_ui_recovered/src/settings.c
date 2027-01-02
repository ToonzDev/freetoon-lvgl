/*
 * Tiny key=value config file at /mnt/data/toonui.cfg ($TOONUI_DATA_DIR/toonui.cfg
 * when set, else ./toonui.cfg when /mnt/data is not there, as in the sim).
 * No JSON parser dependency. Loads defaults if file missing.
 * New settings_t fields go at the end of the struct (plugin ABI, settings.h).
 */
#include "wallpaper.h"
#include "settings.h"
#include "tile_rot.h"
#include "theme.h"
#include "strutil.h"
#include "platform.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/stat.h>
#include <pthread.h>

#define CFG_PATH "/mnt/data/toonui.cfg"

static const char * cfg_path(void) {
    static char buf[256];
    const char * d = getenv("TOONUI_DATA_DIR");
    if (d && *d) {
        snprintf(buf, sizeof buf, "%s/toonui.cfg", d);
        return buf;
    }
    if (access("/mnt/data", W_OK) == 0 || access("/mnt/data/toonui.cfg", R_OK) == 0) {
        return "/mnt/data/toonui.cfg";
    }
    return "toonui.cfg";
}

int settings_legacy_layout = 0;
/* 1 once the "MQTT switch governs Itho / HA too" migration ran (see settings_load) */
static int s_mqtt_switch_v2 = 0;
/* 1 once the Toon went to the stable update channel (#190, see settings_load) */
static int s_update_channel_v2 = 0;

settings_t settings = {
    .auto_dim_enabled  = 1,
    .auto_dim_seconds  = 10,
    .vent_hy_low       = 1,     /* Laag = relay 1 */
    .vent_hy_high      = 2,     /* Hoog = relay 2 */
    .auto_home_enabled = 1,
    .auto_home_seconds = 60,
    .active_brightness = 800,
    .dim_brightness    = 80,
    .dim_sleep_away_black = 1,
    .show_dim_weather  = 1,
    .show_dim_waste    = 1,
    .show_dim_bars     = 1,
    .energy_tile_bars  = 1,         /* the Energy tile's hour bars: on, as before */
    .show_dim_metrics  = 1,
    .radar_tile_mode = 2,           /* radar tile: animated when rain is expected */
    .radar_dim_mode = 0,            /* radar dim block: still */
    .domoticz_show_hidden = 0,      /* Domoticz '$' devices: not listed */
    .doorbell_start = "",           /* Camera tile: no HA start entity */
    .calendar_colors = 0,           /* a bar per calendar (with 2+ calendars): off by default */
    .sound_enabled = 0,             /* ReToon sounds: off until switched on */
    .sound_messages = 1,
    .sound_notify = 1,
    .sound_doorbell = 1,
    .sound_volume = 35,           /* the Toon 2 buzzer is loud at 100 on ReToon 1.103 */
    .sound_quiet = 1,
    .sound_quiet_from = 23,
    .sound_quiet_to = 7,
    .sound_quiet_urgent = 1,
    .language          = 0,   /* LANG_NL */
    .dim_bars_vertical = 0,
    .dim_elec_max_kwh  = 15,
    .dim_gas_max_m3    = 5,
    .dim_power_full_w  = 0,
    .dim_waste_lead_days = 3,
    .dim_waste_hour      = 18,
    .vnc_enabled       = 0,
    .vnc_pass          = "",
    .vnc_pass_off      = -1,
    .ui_theme_before_stock = -1,
    .elec_max_w        = 0,
    .notify_quiet_on   = -1,
    .water_src         = -1,
    .dim_inbox_icon    = 1,
    .dim_wall_light    = 1,
    .dim_wall_every    = 60,
    .weather_location    = "De Bilt",
    .weather_lat         = "",
    .weather_lon         = "",
    /* GeoNames id understood by forecast.buienradar.nl/2.0/forecast/<id>.
     * 2757783 = De Bilt — central NL national fallback. The KNMI station
     * code 6249 happens to collide with an unrelated mid-east location
     * in buienradar's GeoNames mapping, so we default to De Bilt and let
     * the user paste their own id into /mnt/data/toonui.cfg if they want
     * Medemblik-specific hourly data (the URL bar on
     * https://www.buienradar.nl/weer/medemblik/nl/<ID> reveals it). */
    .weather_location_id = 2757783,
    .forecast_mode       = FORECAST_AUTO,
    /* OT *bridge* mode (off = "Direct" / wireless) — the quby_bridge/OTGW
     * bridge, NOT the keteladapter's OpenTherm link (that's boiler_type, read
     * from the Toon and unaffected by this). Default off: happ_thermstat drives
     * the keteladapter itself, like the stock Toon. */
    .ot_bridge_mode      = "off",
    .otgw_host           = "",            /* set per-device in Settings → OT Bridge */
    .otgw_user           = "",
    .otgw_pass           = "",
    /* MQTT is opt-in and unconfigured by default — no personal broker baked
     * into the public binary. Enable + fill host/user in Settings → MQTT. */
    .mqtt_enabled        = 0,
    .mqtt_host           = "",
    .mqtt_port           = 1883,
    .mqtt_user           = "",
    .mqtt_pass           = "",
    .mqtt_topics         = {"home/packages/banner", "home/packages/state"},
    .mqtt_topic_count    = 2,
    /* Integrations default OFF — see settings.h for the on-first-boot
     * auto-enable rule based on existing config files. */
    .enable_p1_elec      = 0,
    .enable_p1_water     = 0,
    .enable_vent         = 0,
    .enable_ha           = 0,
    .enable_domoticz     = 0,
    .domoticz_tile_idx1  = -1,
    .domoticz_tile_idx2  = -1,
    .enable_homey        = 0,
    .homey_host          = "",
    .tile_light1         = "auto",
    .tile_light2         = "auto",
    .boiler_remote_on    = 3000,
    .boiler_remote_off   = 600,
    .boiler_remote_enabled = -1,
    .boiler_remote_role  = -1,
    .hue_enabled         = 0,
    .hue_host            = "",
    .hue_user            = "",
    .telegram_enabled    = 0,
    .telegram_token      = "",
    .telegram_alerts     = 7,   /* TG_ALERT_DEFAULT */
    .sonos_enabled       = 0,
    .sonos_host          = "",
    .sonos_port          = 1400,
    .sonos_zone          = "",
    .news_enabled        = 0,
    .news_rss_url        = "https://feeds.nos.nl/nosnieuwsalgemeen",
    .news_scroll_speed   = 30,
    .calendar_enabled    = 0,
    .calendar_notify_enabled  = 0,
    .calendar_notify_lead_min = 15,
    .anim_enabled             = 1,
    .anim_birthday_enabled    = 1,
    .anim_seasonal_enabled    = 1,
    .anim_dim_enabled         = 0,
    .ui_theme                 = -1,  /* -1 = not in toonui.cfg yet: follows home_light_mode */
    .weather_anim_enabled     = 1,   /* also on Toon 1: no measurable CPU cost on .24 (2026-12-13) */
    .anim_duration_sec        = 25,
    .home_theme               = 0,
    .home_light_mode          = 0,
    .stock_tiles              = "",
    .stock_big_indoor         = 1,
    .calendar_ha_entity  = "",
    .calendar_ics_url    = "",
    .auto_update_enabled = 0,
    .auto_update_hour    = 2,
    .auto_update_apps    = 0,
    .ha_host             = "",
    .life360_a_entity    = "",
    .life360_a_name      = "",
    .life360_b_entity    = "",
    .life360_b_name      = "",
    .life360_c_entity    = "",
    .life360_c_name      = "",
    .curtain_entity      = "",
    .curtain_bat_a       = "",
    .curtain_bat_b       = "",
    .blinds_entity       = "",
    .blinds_bat_a        = "",
    .blinds_bat_b        = "",
    .doorbell_entity     = "",
    .doorbell_camera     = "",
    .doorbell_seconds    = 30,
    .doorbell_stream_url = "",
    .video_enabled       = 0,
    .video_size_pct      = 50,
    .video_src_w         = 640,
    .video_src_h         = 480,
    .video_x             = -1,
    .video_y             = -1,
    .video_rtp           = 0,
    .video_overlay       = 0,
    .p1_elec_host        = "",
    .p1_water_host       = "",
    .toonwater_host      = "",
    .vent_host           = "",
    .efanlamp_host       = "",
    .efanlamp_psk        = "",
    .opnsense_host       = "",
    .client_mode         = 0,
    .master_host         = "",
    .master_web_user     = "admin",
    .master_web_pass     = "",
    .boot_picker_enabled = 1,
    .hide_offline_tiles  = 0,
    .update_check_enabled = 1,
    .update_channel       = 0,   /* stable by default */
    .energy_source       = 0,   /* meteradapter (official) by default */
    .p1esp_host          = "",
    .ha_power_entity     = "",
    .ha_gas_entity       = "",
    .ha_solar_entity     = "",
    .ha_solar_total_entity = "",
    .ha_elec_t1_entity   = "",
    .ha_elec_t2_entity   = "",
    .tile_flows          = "auto",
    .rate_elec_kwh       = 0.30f,
    .night_check         = 1,
    .month_note          = 1,
    .setpoint_step       = 5,
    .dim_avg_mark        = 0,
    .update_banner       = 1,
    .cam_tile_secs       = { 10, 10, 10, 10 },
    .notify_quiet_from   = 23,
    .notify_quiet_to     = 7,
    .rate_gas_m3         = 1.35f,
    .stats_show_euro     = 0,
    .dyn_elec            = 0,
    .dyn_gas             = 0,
    .dyn_elec_surcharge  = 0.15f,
    .dyn_gas_surcharge   = 0.75f,

    /* Toon 1 panel mounting orientation — TSC2007 reports Y flipped vs the
     * framebuffer on EVERY Toon 1 (not a per-device tweak). Default this
     * to 1 in the TOON1 build so a fresh install lands with usable touch
     * on day one, without the customer SSH-editing the cfg. Toon 2's
     * capacitive panel needs no transform. */
#ifdef TOON1
    .touch_invert_y      = 1,
#endif

    /* Web login on by default; password starts empty → first visit to /
     * 302s to /set-password to force the user to mint one. */
    .pwa_login_enabled   = 1,
    .pwa_login_user      = "admin",
    .pwa_login_pass      = "",

    /* PIN off by default. */
    .pin_enabled         = 0,
    .pin_code            = "",
};


/* True if a /mnt/data/<name> file exists and is non-empty. */
static int file_has_content(const char * path) {
    FILE * f = fopen(path, "r");
    if (!f) return 0;
    int c = fgetc(f);
    fclose(f);
    return (c != EOF);
}

void settings_load(void) {
    /* Tracks which integration keys appeared in toonui.cfg. Anything still
     * 0 after the parse loop is filled in by the migration / autodetect
     * step below — keeps existing installs from suddenly losing pollers
     * after the upgrade. */
    int seen_p1_elec = 0, seen_p1_water = 0, seen_vent = 0, seen_ha = 0;
    int seen_domoticz = 0, seen_sonos = 0, seen_hue = 0;
    int cfg_existed = 0;
    s_update_channel_v2 = 0;               /* what the file says */
    tile_rot_reset();                      /* a reload starts clean */
    /* The old global auto-rotate keys (one list, for page 2 tile 1), read here and moved into
     * the per-tile fields once, after the loop. */
    int legacy_rot_on = 0, legacy_rot_secs = 10;
    char legacy_rot_members[256] = "";

    FILE * f = fopen(cfg_path(), "r");
    const char * own = getenv("TOONUI_DATA_DIR");   /* the sim and the tests: that directory only */
    if (!f && !(own && *own)) {
        f = fopen(CFG_PATH, "r");
        if (!f) f = fopen("toonui.cfg", "r");
    }
    if (!f) goto autodetect;
    cfg_existed = 1;
    char line[1200];
    while (fgets(line, sizeof(line), f)) {
        char k[64], v[1088];
        /* Value runs to end-of-line, not the first space: city names like
         * "Sint Pancras" must survive (%63s would truncate to "Sint").
         * v[] is 1088 (and line[] 1200) so multi-feed news_rss_url (640B)
         * and calendar_ics_url (1024B, tab-encoded) survive the load
         * round-trip instead of being truncated. */
        if (sscanf(line, "%63[^=]=%1087[^\n]", k, v) != 2) continue;
        /* Trim a trailing CR (CRLF cfg files) so values stay clean. */
        size_t vlen = strlen(v);
        if (vlen && v[vlen - 1] == '\r') v[vlen - 1] = 0;
        int iv = atoi(v);
        if      (strcmp(k, "auto_dim_enabled")  == 0) settings.auto_dim_enabled  = iv;
        else if (strcmp(k, "auto_dim_seconds")  == 0) settings.auto_dim_seconds  = iv;
        else if (strcmp(k, "auto_home_enabled") == 0) settings.auto_home_enabled = iv;
        else if (strcmp(k, "auto_home_seconds") == 0) settings.auto_home_seconds = iv;
        else if (strcmp(k, "active_brightness") == 0) settings.active_brightness = iv;
        else if (strcmp(k, "dim_brightness")    == 0) settings.dim_brightness    = iv;
        else if (strcmp(k, "dim_sleep_away_black") == 0) settings.dim_sleep_away_black = iv;
        else if (strcmp(k, "dim_home_black")       == 0) settings.dim_home_black = iv ? 1 : 0;
        else if (strcmp(k, "water_tile_mode")      == 0) settings.water_tile_mode = iv ? 1 : 0;
        else if (strcmp(k, "notify_enabled")       == 0) settings.notify_enabled = iv ? 1 : 0;
        else if (strcmp(k, "notify_quiet_from")    == 0) settings.notify_quiet_from = (iv >= 0 && iv <= 23) ? iv : 23;
        else if (strcmp(k, "notify_quiet_to")      == 0) settings.notify_quiet_to = (iv >= 0 && iv <= 23) ? iv : 7;
        else if (strcmp(k, "notify_token")         == 0) snprintf(settings.notify_token, sizeof settings.notify_token, "%s", v);
        else if (strcmp(k, "auto_brightness")   == 0) settings.auto_brightness   = iv;
        else if (strcmp(k, "touch_swap_xy")     == 0) settings.touch_swap_xy     = iv;
        else if (strcmp(k, "touch_invert_x")    == 0) settings.touch_invert_x    = iv;
        else if (strcmp(k, "touch_invert_y")    == 0) settings.touch_invert_y    = iv;
        else if (strcmp(k, "show_dim_weather")  == 0) settings.show_dim_weather  = iv;
        else if (strcmp(k, "show_dim_waste")    == 0) settings.show_dim_waste    = iv;
        else if (strcmp(k, "show_dim_bars")     == 0) settings.show_dim_bars     = iv;
        else if (strcmp(k, "show_dim_metrics")  == 0) settings.show_dim_metrics  = iv;
        else if (strcmp(k, "language")          == 0) settings.language          = iv;
        else if (strcmp(k, "dim_custom_enabled") == 0) { }   /* old key (fixed dim screen, removed in 1.0.37): ignored, no longer saved */
        else if (strcmp(k, "dim_bars_vertical") == 0) settings.dim_bars_vertical = iv;
        else if (strcmp(k, "dim_elec_max_kwh")  == 0) settings.dim_elec_max_kwh  = (iv < 5 ? 5 : (iv > 100 ? 100 : iv));
        else if (strcmp(k, "dim_gas_max_m3")    == 0) settings.dim_gas_max_m3    = (iv < 1 ? 1 : (iv > 100 ? 100 : iv));
        else if (strcmp(k, "dim_power_full_w")  == 0) settings.dim_power_full_w  = (iv < 1000 ? 0 : (iv > 60000 ? 60000 : iv));
        else if (strcmp(k, "dim_thin_font")     == 0) settings.dim_thin_font     = iv ? 1 : 0;
        else if (strcmp(k, "dim_fc_min")        == 0) settings.dim_fc_min        = iv ? 1 : 0;
        else if (strcmp(k, "energy_nilm_label") == 0) settings.energy_nilm_label = iv ? 1 : 0;
        else if (strcmp(k, "energy_tile_bars")  == 0) settings.energy_tile_bars  = iv ? 1 : 0;
        else if (strcmp(k, "energy_tile_totals") == 0) settings.energy_tile_totals = iv ? 1 : 0;
        else if (strcmp(k, "vent_homey")        == 0) settings.vent_homey        = iv ? 1 : 0;
        else if (strcmp(k, "vent_hy_low")       == 0) settings.vent_hy_low       = iv & 3;
        else if (strcmp(k, "vent_hy_high")      == 0) settings.vent_hy_high      = iv & 3;
        else if (strcmp(k, "vent_hy_r1")        == 0) snprintf(settings.vent_hy_r1, sizeof settings.vent_hy_r1, "%s", v);
        else if (strcmp(k, "vent_hy_r2")        == 0) snprintf(settings.vent_hy_r2, sizeof settings.vent_hy_r2, "%s", v);
        else if (strcmp(k, "vent_hy_c1")        == 0) snprintf(settings.vent_hy_c1, sizeof settings.vent_hy_c1, "%s", v);
        else if (strcmp(k, "wifiqr_mode")       == 0) settings.wifiqr_mode = iv ? 1 : 0;
        else if (strcmp(k, "wifiqr_ssid")       == 0) snprintf(settings.wifiqr_ssid, sizeof settings.wifiqr_ssid, "%s", v);
        else if (strcmp(k, "wifiqr_pass")       == 0) snprintf(settings.wifiqr_pass, sizeof settings.wifiqr_pass, "%s", v);
        else if (strcmp(k, "wifiqr_sec")        == 0) settings.wifiqr_sec = (iv >= 0 && iv <= 2) ? iv : 0;
        else if (strcmp(k, "wifiqr_hidden")     == 0) settings.wifiqr_hidden = iv ? 1 : 0;
        else if (strcmp(k, "vent_hy_c2")        == 0) snprintf(settings.vent_hy_c2, sizeof settings.vent_hy_c2, "%s", v);
        else if (strcmp(k, "boiler_remote_host") == 0)
            snprintf(settings.boiler_remote_host, sizeof settings.boiler_remote_host, "%s", v);
        else if (strcmp(k, "boiler_remote_on")  == 0) { if (iv >= 600 && iv <= 3000) settings.boiler_remote_on = iv; }
        else if (strcmp(k, "boiler_remote_off") == 0) { if (iv >= 600 && iv <= 3000) settings.boiler_remote_off = iv; }
        else if (strcmp(k, "boiler_remote_sender") == 0)
            snprintf(settings.boiler_remote_sender, sizeof settings.boiler_remote_sender, "%s", v);
        else if (strcmp(k, "boiler_remote_enabled") == 0) settings.boiler_remote_enabled = (iv == 0 || iv == 1) ? iv : -1;
        else if (strcmp(k, "boiler_remote_role") == 0) settings.boiler_remote_role = (iv == 0 || iv == 1) ? iv : -1;
        else if (strcmp(k, "dyn_tariff")        == 0) settings.dyn_elec = settings.dyn_gas = iv ? 1 : 0; /* legacy: both */
        else if (strcmp(k, "dyn_elec")          == 0) settings.dyn_elec          = iv ? 1 : 0;
        else if (strcmp(k, "dyn_gas")           == 0) settings.dyn_gas           = iv ? 1 : 0;
        else if (strcmp(k, "dyn_elec_surcharge") == 0) settings.dyn_elec_surcharge = strtof(v, NULL);
        else if (strcmp(k, "dyn_gas_surcharge")  == 0) settings.dyn_gas_surcharge  = strtof(v, NULL);
        else if (strcmp(k, "dim_waste_lead_days") == 0) settings.dim_waste_lead_days = iv;
        else if (strcmp(k, "dim_waste_hour") == 0)      settings.dim_waste_hour = iv < 0 ? 0 : (iv > 23 ? 23 : iv);
        else if (strcmp(k, "waste_postcode")    == 0)
            snprintf(settings.waste_postcode, sizeof settings.waste_postcode, "%s", v);
        else if (strcmp(k, "waste_housenr")     == 0)
            snprintf(settings.waste_housenr, sizeof settings.waste_housenr, "%s", v);
        else if (strcmp(k, "waste_provider")    == 0) settings.waste_provider = iv;
        else if (strcmp(k, "waste_ics_url")     == 0)
            snprintf(settings.waste_ics_url, sizeof settings.waste_ics_url, "%s", v);
        else if (strcmp(k, "waste_plugin")      == 0)
            snprintf(settings.waste_plugin, sizeof settings.waste_plugin, "%s", v);
        else if (strcmp(k, "waste_icsid")       == 0)
            snprintf(settings.waste_icsid, sizeof settings.waste_icsid, "%s", v);
        else if (strcmp(k, "waste_street")      == 0)
            snprintf(settings.waste_street, sizeof settings.waste_street, "%s", v);
        else if (strcmp(k, "waste_city")        == 0)
            snprintf(settings.waste_city, sizeof settings.waste_city, "%s", v);
        else if (strcmp(k, "waste_hidden")      == 0)
            snprintf(settings.waste_hidden, sizeof settings.waste_hidden, "%s", v);
        else if (strcmp(k, "show_dim_weather")  == 0) settings.show_dim_weather  = iv;
        else if (strcmp(k, "weather_location_id") == 0) settings.weather_location_id = iv;
        else if (strcmp(k, "forecast_mode")     == 0) settings.forecast_mode       = iv;
        else if (strcmp(k, "weather_use_feel")  == 0) settings.weather_use_feel    = iv;
        else if (strcmp(k, "show_dim_place")    == 0) settings.show_dim_place      = iv;
        else if (strcmp(k, "radar_tile_mode")   == 0) settings.radar_tile_mode     = iv;
        else if (strcmp(k, "radar_dim_mode")    == 0) settings.radar_dim_mode      = iv;
        else if (strcmp(k, "domoticz_show_hidden") == 0) settings.domoticz_show_hidden = iv ? 1 : 0;
        else if (strcmp(k, "doorbell_start") == 0)
            snprintf(settings.doorbell_start, sizeof settings.doorbell_start, "%s", v);
        else if (strcmp(k, "boost_until")        == 0) settings.boost_until        = iv > 0 ? iv : 0;
        else if (strcmp(k, "boost_target_centi") == 0) settings.boost_target_centi = iv;
        else if (strcmp(k, "boost_prev_centi")   == 0) settings.boost_prev_centi   = iv;
        else if (strcmp(k, "boost_prev_mode")    == 0) settings.boost_prev_mode    = iv;
        else if (strcmp(k, "boost_prev_preset")  == 0) settings.boost_prev_preset  = iv;
        else if (strcmp(k, "holiday_until")      == 0) settings.holiday_until      = iv > 0 ? iv : 0;
        else if (strcmp(k, "dayas_from")        == 0) settings.dayas_from        = iv > 0 ? iv : 0;
        else if (strcmp(k, "dayas_until")       == 0) settings.dayas_until       = iv > 0 ? iv : 0;
        else if (strcmp(k, "dayas_day")         == 0) settings.dayas_day         = (iv >= 0 && iv <= 6) ? iv : 0;
        else if (strcmp(k, "holiday_prev_mode")  == 0) settings.holiday_prev_mode  = iv;
        else if (strcmp(k, "holiday_prev_centi") == 0) settings.holiday_prev_centi = iv;
        else if (strcmp(k, "dim_center_width")   == 0) settings.dim_center_width   = iv ? 1 : 0;
        else if (strcmp(k, "calendar_colors")    == 0) settings.calendar_colors    = iv ? 1 : 0;
        else if (strcmp(k, "calendar_feed_style") == 0) {
            snprintf(settings.calendar_feed_style, sizeof settings.calendar_feed_style, "%s", v);
            settings_sanitize_str(settings.calendar_feed_style);
        }
        else if (strcmp(k, "sound_enabled")      == 0) settings.sound_enabled      = iv ? 1 : 0;
        else if (strcmp(k, "sound_messages")     == 0) settings.sound_messages     = iv ? 1 : 0;
        else if (strcmp(k, "sound_notify")       == 0) settings.sound_notify       = iv ? 1 : 0;
        else if (strcmp(k, "sound_doorbell")     == 0) settings.sound_doorbell     = iv ? 1 : 0;
        else if (strcmp(k, "sound_volume")       == 0) settings.sound_volume       = iv < 0 ? 0 : iv > 100 ? 100 : iv;
        else if (strcmp(k, "sound_quiet")        == 0) settings.sound_quiet        = iv ? 1 : 0;
        else if (strcmp(k, "sound_quiet_from")   == 0) settings.sound_quiet_from   = (iv >= 0 && iv <= 23) ? iv : 23;
        else if (strcmp(k, "sound_quiet_to")     == 0) settings.sound_quiet_to     = (iv >= 0 && iv <= 23) ? iv : 7;
        else if (strcmp(k, "sound_quiet_urgent") == 0) settings.sound_quiet_urgent = iv ? 1 : 0;
        else if (strcmp(k, "ble_enabled")        == 0) settings.ble_enabled        = iv ? 1 : 0;
        else if (strcmp(k, "ble_sensors")        == 0) {
            snprintf(settings.ble_sensors, sizeof settings.ble_sensors, "%s", v);
            settings_sanitize_str(settings.ble_sensors);
        }
        else if (strcmp(k, "weather_location")  == 0)
            snprintf(settings.weather_location,
                     sizeof settings.weather_location, "%s", v);
        else if (strcmp(k, "weather_lat") == 0)
            snprintf(settings.weather_lat, sizeof settings.weather_lat, "%s", v);
        else if (strcmp(k, "weather_lon") == 0)
            snprintf(settings.weather_lon, sizeof settings.weather_lon, "%s", v);
        else if (strcmp(k, "ot_bridge_mode")    == 0) {
            /* Only "off" (Direct) and "wireless" remain. The proxy mode is
             * gone: it sat between happ_thermstat and the boiler module and
             * broke OpenTherm ("ketelmodule niet gevonden"); boiler flow/return
             * temps come from the patched happ_thermstat. Old "proxy" and
             * legacy "keteladapter" become Direct; legacy "otgw" = wireless. */
            const char *m = v;
            if      (strcmp(v, "otgw")     == 0) m = "wireless";
            else if (strcmp(v, "wireless") != 0) m = "off";
            snprintf(settings.ot_bridge_mode,
                     sizeof settings.ot_bridge_mode, "%s", m);
        }
        else if (strcmp(k, "otgw_host")         == 0)
            snprintf(settings.otgw_host,
                     sizeof settings.otgw_host, "%s", v);
        else if (strcmp(k, "otgw_user")         == 0)
            snprintf(settings.otgw_user,
                     sizeof settings.otgw_user, "%s", v);
        else if (strcmp(k, "otgw_pass")         == 0)
            snprintf(settings.otgw_pass,
                     sizeof settings.otgw_pass, "%s", v);
        else if (strcmp(k, "mqtt_enabled")      == 0) settings.mqtt_enabled = iv;
        else if (strcmp(k, "mqtt_switch_v2")    == 0) s_mqtt_switch_v2 = iv ? 1 : 0;
        else if (strcmp(k, "mqtt_host")         == 0)
            snprintf(settings.mqtt_host, sizeof settings.mqtt_host, "%s", v);
        else if (strcmp(k, "mqtt_port")         == 0) settings.mqtt_port = iv;
        else if (strcmp(k, "mqtt_user")         == 0)
            snprintf(settings.mqtt_user, sizeof settings.mqtt_user, "%s", v);
        else if (strcmp(k, "mqtt_pass")         == 0)
            snprintf(settings.mqtt_pass, sizeof settings.mqtt_pass, "%s", v);
        else if (strcmp(k, "mqtt_topic_count")  == 0) {
            settings.mqtt_topic_count = iv;
            if (settings.mqtt_topic_count > 8) settings.mqtt_topic_count = 8;
            if (settings.mqtt_topic_count < 0) settings.mqtt_topic_count = 0;
        }
        else if (strncmp(k, "mqtt_topic_", 11)  == 0) {
            int idx = atoi(k + 11);
            if (idx >= 0 && idx < 8)
                snprintf(settings.mqtt_topics[idx],
                         sizeof settings.mqtt_topics[0], "%s", v);
        }
        else if (strcmp(k, "enable_p1_elec")  == 0) { settings.enable_p1_elec  = iv; seen_p1_elec  = 1; }
        else if (strcmp(k, "enable_p1_water") == 0) { settings.enable_p1_water = iv; seen_p1_water = 1; }
        else if (strcmp(k, "enable_vent")     == 0) { settings.enable_vent     = iv; seen_vent     = 1; }
        else if (strcmp(k, "enable_ha")       == 0) { settings.enable_ha       = iv; seen_ha       = 1; }
        else if (strcmp(k, "enable_domoticz") == 0) { settings.enable_domoticz = iv; seen_domoticz = 1; }
        else if (strcmp(k, "domoticz_host")   == 0)
            snprintf(settings.domoticz_host, sizeof settings.domoticz_host, "%s", v);
        else if (strcmp(k, "domoticz_tile_idx1") == 0) settings.domoticz_tile_idx1 = iv;
        else if (strcmp(k, "domoticz_tile_idx2") == 0) settings.domoticz_tile_idx2 = iv;
        else if (strcmp(k, "enable_homey")    == 0) settings.enable_homey = iv;
        else if (strcmp(k, "homey_host")      == 0)
            snprintf(settings.homey_host, sizeof settings.homey_host, "%s", v);
        else if (strcmp(k, "tile_light1")     == 0)
            snprintf(settings.tile_light1, sizeof settings.tile_light1, "%s", v);
        else if (strcmp(k, "tile_light2")     == 0)
            snprintf(settings.tile_light2, sizeof settings.tile_light2, "%s", v);
        else if (strcmp(k, "tile_light3")     == 0)
            snprintf(settings.tile_light3, sizeof settings.tile_light3, "%s", v);
        else if (strcmp(k, "tile_light4")     == 0)
            snprintf(settings.tile_light4, sizeof settings.tile_light4, "%s", v);
        else if (strcmp(k, "tile_light5")     == 0)
            snprintf(settings.tile_light5, sizeof settings.tile_light5, "%s", v);
        else if (strcmp(k, "tile_light6")     == 0)
            snprintf(settings.tile_light6, sizeof settings.tile_light6, "%s", v);
        else if (strcmp(k, "tile_light7")     == 0)
            snprintf(settings.tile_light7, sizeof settings.tile_light7, "%s", v);
        else if (strcmp(k, "tile_light8")     == 0)
            snprintf(settings.tile_light8, sizeof settings.tile_light8, "%s", v);
        else if (strcmp(k, "hue_enabled")     == 0) { settings.hue_enabled = iv; seen_hue = 1; }
        else if (strcmp(k, "hue_host")        == 0) snprintf(settings.hue_host, sizeof settings.hue_host, "%s", v);
        else if (strcmp(k, "hue_user")        == 0) snprintf(settings.hue_user, sizeof settings.hue_user, "%s", v);
        else if (strcmp(k, "hue_tile_group")  == 0) snprintf(settings.hue_tile_group, sizeof settings.hue_tile_group, "%s", v);
        else if (strcmp(k, "telegram_enabled") == 0) settings.telegram_enabled = iv ? 1 : 0;
        else if (strcmp(k, "telegram_token")  == 0) snprintf(settings.telegram_token, sizeof settings.telegram_token, "%s", v);
        else if (strcmp(k, "telegram_alerts") == 0) settings.telegram_alerts = iv & 7;
        else if (strcmp(k, "sonos_enabled")   == 0) { settings.sonos_enabled = iv; seen_sonos = 1; }
        else if (strcmp(k, "sonos_host")      == 0) snprintf(settings.sonos_host, sizeof settings.sonos_host, "%s", v);
        else if (strcmp(k, "sonos_port")      == 0) settings.sonos_port = iv;
        else if (strcmp(k, "sonos_zone")      == 0) snprintf(settings.sonos_zone, sizeof settings.sonos_zone, "%s", v);
        else if (strcmp(k, "client_mode")     == 0) settings.client_mode = iv;
        else if (strcmp(k, "master_host")     == 0)
            snprintf(settings.master_host, sizeof settings.master_host, "%s", v);
        else if (strcmp(k, "master_web_user") == 0)
            snprintf(settings.master_web_user, sizeof settings.master_web_user, "%s", v);
        else if (strcmp(k, "master_web_pass") == 0)
            snprintf(settings.master_web_pass, sizeof settings.master_web_pass, "%s", v);
        else if (strcmp(k, "rate_elec_kwh")   == 0) settings.rate_elec_kwh = strtof(v, NULL);
        else if (strcmp(k, "rate_gas_m3")     == 0) settings.rate_gas_m3   = strtof(v, NULL);
        else if (strcmp(k, "water_offset_m3") == 0) settings.water_offset_m3 = strtod(v, NULL);
        else if (strcmp(k, "stats_show_euro") == 0) settings.stats_show_euro = iv;
        else if (strncmp(k, "tile_slot_home_", 15) == 0) {
            int n = atoi(k + 15);                  /* tile_slot_home_0 .. _3 */
            if (n >= 0 && n < 4) snprintf(settings.tile_slot_home[n], 48, "%s", v);
        }
        else if (strcmp(k, "tile_slot_dim") == 0)
            snprintf(settings.tile_slot_dim, sizeof settings.tile_slot_dim, "%s", v);
        else if (strncmp(k, "tile_slot_ext_", 14) == 0) {
            int n = atoi(k + 14);                  /* tile_slot_ext_0 .. _32, and _33 .. _35: dim blocks 2..4 */
            if (n >= 0 && n < 33) snprintf(settings.tile_slot_ext[n], 96, "%s", v);
            else if (n >= 33 && n < 36) snprintf(settings.tile_slot_ext_more[n - 33], 96, "%s", v);
            else if (n >= 36 && n < 60) snprintf(settings.tile_slot_ext_p45[n - 36], 96, "%s", v);   /* pages 4 and 5 */
        }
        else if (strncmp(k, "tile_slot_dim_", 14) == 0) {
            int n = atoi(k + 14);                  /* tile_slot_dim_2 .. _4: the dim screen's Integratie blocks 2..4 */
            if (n >= 2 && n <= 4) snprintf(settings.tile_slot_dim_more[n - 2], 48, "%s", v);
        }
        else if (strncmp(k, "dim_integ_only_on_", 18) == 0) {
            int n = atoi(k + 18);                  /* dim_integ_only_on_2 .. _4 */
            if (n >= 2 && n <= 4) settings.dim_integ_only_on_more[n - 2] = iv ? 1 : 0;
        }
        else if (strcmp(k, "tile_ext_color_dim") == 0)
            snprintf(settings.tile_ext_color_dim, sizeof settings.tile_ext_color_dim, "%s", v);
        else if (strncmp(k, "tile_slot_p3_", 13) == 0) {
            int n = atoi(k + 13);                  /* tile_slot_p3_0 .. _11 */
            if (n >= 0 && n < 12) snprintf(settings.tile_slot_page3[n], 48, "%s", v);
        }
        else if (strncmp(k, "tile_slot_p4_", 13) == 0) {
            int n = atoi(k + 13);                  /* tile_slot_p4_0 .. _11 */
            if (n >= 0 && n < 12) snprintf(settings.tile_slot_page45[n], 48, "%s", v);
        }
        else if (strncmp(k, "tile_slot_p5_", 13) == 0) {
            int n = atoi(k + 13);                  /* tile_slot_p5_0 .. _11 */
            if (n >= 0 && n < 12) snprintf(settings.tile_slot_page45[12 + n], 48, "%s", v);
        }
        else if (strcmp(k, "tile_ext_color_p45") == 0)
            snprintf(settings.tile_ext_color_p45, sizeof settings.tile_ext_color_p45, "%s", v);
        else if (strncmp(k, "tile_slot_p1_", 13) == 0) {
            int n = atoi(k + 13);                  /* tile_slot_p1_0 .. _11 */
            if (n >= 0 && n < 12) snprintf(settings.tile_slot_page1[n], 48, "%s", v);
        }
        else if (strncmp(k, "tile_rot_", 9) == 0) tile_rot_kv(k + 9, v);      /* tile_rot.c owns this format */
        /* The old single global list; migrated to page 2, tile 1 after the loop. */
        else if (strcmp(k, "tile_rotate_enabled") == 0) legacy_rot_on = iv ? 1 : 0;
        else if (strcmp(k, "tile_rotate_seconds") == 0) legacy_rot_secs = iv < 3 ? 3 : (iv > 120 ? 120 : iv);
        else if (strcmp(k, "tile_rotate_members") == 0)
            snprintf(legacy_rot_members, sizeof legacy_rot_members, "%s", v);
        else if (strcmp(k, "news_enabled")    == 0) settings.news_enabled = iv;
        else if (strcmp(k, "news_rss_url")    == 0) {
            snprintf(settings.news_rss_url, sizeof settings.news_rss_url, "%s", v);
            /* Feeds are newline-separated in memory but tab-separated on disk
             * (a literal '\n' would split this key=value across two lines and
             * drop every feed after the first). Decode tabs back to newlines. */
            for (char * p = settings.news_rss_url; *p; p++) if (*p == '\t') *p = '\n';
        }
        else if (strcmp(k, "news_scroll_speed") == 0) settings.news_scroll_speed = (iv > 0 && iv < 30) ? 30 : (iv > 150 ? 150 : iv);
        else if (strcmp(k, "calendar_enabled")   == 0) settings.calendar_enabled = iv;
        else if (strcmp(k, "calendar_notify_enabled")  == 0) settings.calendar_notify_enabled = iv;
        else if (strcmp(k, "calendar_notify_lead_min") == 0) settings.calendar_notify_lead_min = iv;
        else if (strcmp(k, "anim_enabled")          == 0) settings.anim_enabled = iv;
        else if (strcmp(k, "anim_birthday_enabled") == 0) settings.anim_birthday_enabled = iv;
        else if (strcmp(k, "anim_seasonal_enabled") == 0) settings.anim_seasonal_enabled = iv;
        else if (strcmp(k, "anim_dim_enabled")      == 0) settings.anim_dim_enabled = iv;
        else if (strcmp(k, "weather_anim_enabled")  == 0) settings.weather_anim_enabled = iv;
        else if (strcmp(k, "ui_theme")              == 0) settings.ui_theme = iv;
        else if (strcmp(k, "dim_theme")             == 0) settings.dim_theme = iv ? 1 : 0;
        else if (strcmp(k, "stats_line")            == 0) settings.stats_line = iv ? 1 : 0;
        else if (strcmp(k, "stock_api")             == 0) settings.stock_api = iv ? 1 : 0;
        else if (strcmp(k, "eflow_ev")              == 0) snprintf(settings.eflow_ev, sizeof settings.eflow_ev, "%s", v);
        else if (strcmp(k, "eflow_bat")             == 0) snprintf(settings.eflow_bat, sizeof settings.eflow_bat, "%s", v);
        else if (strcmp(k, "eflow_soc")             == 0) snprintf(settings.eflow_soc, sizeof settings.eflow_soc, "%s", v);
        else if (strcmp(k, "eflow_bat_inv")         == 0) settings.eflow_bat_inv = atoi(v) ? 1 : 0;
        else if (strcmp(k, "vnc_pass_off")          == 0) settings.vnc_pass_off = iv ? 1 : 0;
        else if (strcmp(k, "ui_theme_before_stock") == 0) settings.ui_theme_before_stock = iv;
        else if (strcmp(k, "elec_max_w")        == 0) settings.elec_max_w = (iv >= 1000 && iv <= 100000) ? iv : 0;
        else if (strcmp(k, "water_src")             == 0) settings.water_src = (iv >= 0 && iv <= 2) ? iv : -1;
        else if (strcmp(k, "night_check")           == 0) settings.night_check = iv ? 1 : 0;
        else if (strcmp(k, "update_banner")         == 0) settings.update_banner = iv ? 1 : 0;
        else if (strcmp(k, "night_told_day")        == 0) settings.night_told_day = iv > 0 ? iv : 0;
        else if (strcmp(k, "night_told_w")          == 0) settings.night_told_w = iv > 0 ? iv : 0;
        /* the cameras, cam_name_1 .. cam_tile_start_4; camera 1's address is doorbell_* */
        else if (!strncmp(k, "cam_name_", 9))        { int c = atoi(k + 9);  if (c >= 1 && c <= 4) snprintf(settings.cam_name[c - 1], sizeof settings.cam_name[0], "%s", v); }
        else if (!strncmp(k, "cam_entity_", 11))     { int c = atoi(k + 11); if (c >= 2 && c <= 4) snprintf(settings.cam_entity[c - 2], sizeof settings.cam_entity[0], "%s", v); }
        else if (!strncmp(k, "cam_url_", 8))         { int c = atoi(k + 8);  if (c >= 2 && c <= 4) snprintf(settings.cam_url[c - 2], sizeof settings.cam_url[0], "%s", v); }
        else if (!strncmp(k, "cam_start_", 10))      { int c = atoi(k + 10); if (c >= 2 && c <= 4) snprintf(settings.cam_start[c - 2], sizeof settings.cam_start[0], "%s", v); }
        else if (!strncmp(k, "cam_tile_secs_", 14))  { int c = atoi(k + 14); if (c >= 1 && c <= 4) settings.cam_tile_secs[c - 1] = iv <= 0 ? 0 : iv < 5 ? 5 : iv > 3600 ? 3600 : iv; }
        else if (!strncmp(k, "cam_tile_start_", 15)) { int c = atoi(k + 15); if (c >= 1 && c <= 4) settings.cam_tile_start[c - 1] = iv ? 1 : 0; }
        else if (strcmp(k, "solar_off")             == 0) settings.solar_off = iv > 0 ? (iv & 0x3f) : 0;
        else if (strcmp(k, "dev_cpu")               == 0) settings.dev_cpu = iv ? 1 : 0;
        else if (strcmp(k, "dev_mem")               == 0) settings.dev_mem = iv ? 1 : 0;
        else if (strcmp(k, "dev_fps")               == 0) settings.dev_fps = iv ? 1 : 0;
        else if (strcmp(k, "dev_touch")             == 0) settings.dev_touch = iv ? 1 : 0;
        else if (strcmp(k, "dev_enabled")           == 0) settings.dev_enabled = iv ? 1 : 0;
        else if (strcmp(k, "month_note")            == 0) settings.month_note = iv ? 1 : 0;
        else if (strcmp(k, "month_told")            == 0) settings.month_told = iv > 0 ? iv : 0;
        else if (strcmp(k, "setpoint_step")         == 0) settings.setpoint_step = iv == 1 || iv == 10 ? iv : 5;
        else if (strcmp(k, "dim_avg_mark")          == 0) settings.dim_avg_mark = iv ? 1 : 0;
        else if (strcmp(k, "energy_switch_at")      == 0) settings.energy_switch_at = strtol(v, NULL, 10);
        else if (strcmp(k, "temp_color")            == 0) settings.temp_color = v[0] ? (int)(0x1000000 | (strtol(v, NULL, 16) & 0xffffff)) : 0;
        else if (strcmp(k, "wx_temp_color")         == 0) settings.wx_temp_color = v[0] ? (int)(0x1000000 | (strtol(v, NULL, 16) & 0xffffff)) : 0;
        else if (strcmp(k, "notify_quiet_on")       == 0) settings.notify_quiet_on = iv ? 1 : 0;
        else if (strcmp(k, "dim_inbox_icon")        == 0) settings.dim_inbox_icon = iv ? 1 : 0;
        else if (strcmp(k, "dim_wall")              == 0) snprintf(settings.dim_wall, sizeof settings.dim_wall, "%s", wallpaper_id_ok(v) ? v : "");
        else if (strcmp(k, "dim_wall_name")         == 0) snprintf(settings.dim_wall_name, sizeof settings.dim_wall_name, "%s", v);
        else if (strcmp(k, "dim_wall_rot")          == 0) settings.dim_wall_rot[0] = iv != 0;
        else if (strcmp(k, "dim_wall_rot_eve")      == 0) settings.dim_wall_rot[1] = iv != 0;
        else if (strcmp(k, "dim_wall_list")         == 0) snprintf(settings.dim_wall_list[0], sizeof settings.dim_wall_list[0], "%s", wallpaper_list_ok(v) ? v : "");
        else if (strcmp(k, "dim_wall_list_eve")     == 0) snprintf(settings.dim_wall_list[1], sizeof settings.dim_wall_list[1], "%s", wallpaper_list_ok(v) ? v : "");
        else if (strcmp(k, "dim_wall_every")        == 0) settings.dim_wall_every = iv == 15 || iv == 1440 ? iv : 60;
        else if (strcmp(k, "dim_wall_eve_on")       == 0) settings.dim_wall_eve_on = iv != 0;
        else if (strcmp(k, "dim_wall_eve")          == 0) snprintf(settings.dim_wall_eve, sizeof settings.dim_wall_eve, "%s", wallpaper_id_ok(v) ? v : "");
        else if (strcmp(k, "dim_wall_eve_name")     == 0) snprintf(settings.dim_wall_eve_name, sizeof settings.dim_wall_eve_name, "%s", v);
        else if (strcmp(k, "dim_wall_light")        == 0) settings.dim_wall_light = iv < 0 || iv > 2 ? 1 : iv;
        else if (strcmp(k, "tile_ext_color") == 0) snprintf(settings.tile_ext_color, sizeof settings.tile_ext_color, "%s", v);
        else if (strcmp(k, "dim_integ_only_on") == 0) settings.dim_integ_only_on = iv ? 1 : 0;
        else if (strcmp(k, "anim_duration_sec")     == 0) settings.anim_duration_sec = iv;
        else if (strcmp(k, "home_theme")         == 0) settings.home_theme = iv;
        else if (strcmp(k, "home_light_mode")    == 0) settings.home_light_mode = iv;
        else if (strcmp(k, "stock_tiles")        == 0) snprintf(settings.stock_tiles, sizeof settings.stock_tiles, "%s", v);
        else if (strcmp(k, "stock_big_indoor")   == 0) settings.stock_big_indoor = iv;
        else if (strcmp(k, "calendar_ha_entity") == 0) snprintf(settings.calendar_ha_entity, sizeof settings.calendar_ha_entity, "%s", v);
        else if (strcmp(k, "calendar_ics_url")   == 0) {
            snprintf(settings.calendar_ics_url, sizeof settings.calendar_ics_url, "%s", v);
            for (char * p = settings.calendar_ics_url; *p; p++) if (*p == '\t') *p = '\n';
            /* Self-heal configs where sanitize_all_strings() previously stripped
             * '\n' separators, concatenating URLs like "...basic.icshttps://...". */
            for (char * p = settings.calendar_ics_url + 1; *p; p++) {
                if ((strncmp(p, "http://", 7) == 0 || strncmp(p, "https://", 8) == 0) &&
                    p[-1] != '\n' && p[-1] != '=' && p[-1] != '?') {
                    size_t cur_len = strlen(settings.calendar_ics_url);
                    if (cur_len + 1 < sizeof settings.calendar_ics_url) {
                        memmove(p + 1, p, strlen(p) + 1);
                        *p = '\n';
                        p++;
                    }
                }
            }
        }
        else if (strcmp(k, "custom_layout_enabled") == 0) {   /* read once: old fixed layout -> migrate */
#ifndef TOON1
            if (iv == 0) settings_legacy_layout = 1;
#endif
        }
        else if (strcmp(k, "active_layout")       == 0) snprintf(settings.active_layout, sizeof settings.active_layout, "%s", v);
        else if (strcmp(k, "auto_update_enabled") == 0) settings.auto_update_enabled = iv;
        else if (strcmp(k, "auto_update_hour")    == 0) settings.auto_update_hour = (iv < 0 || iv > 23) ? 2 : iv;
        else if (strcmp(k, "auto_update_apps")    == 0) settings.auto_update_apps = !!iv;
        else if (strcmp(k, "update_skipped_version") == 0) snprintf(settings.update_skipped_version, sizeof settings.update_skipped_version, "%s", v);
        else if (strcmp(k, "hw_kwh_host")         == 0) snprintf(settings.hw_kwh_host, sizeof settings.hw_kwh_host, "%s", v);
        else if (strcmp(k, "hw_kwh2_host")        == 0) snprintf(settings.hw_kwh2_host, sizeof settings.hw_kwh2_host, "%s", v);
        else if (strncmp(k, "hw_socket_name_", 15) == 0 || strncmp(k, "hw_socket_host_", 15) == 0) {
            int idx = atoi(k + 15);
            if (idx >= 0 && idx < HW_SOCKET_MAX) {
                if (k[10] == 'n') snprintf(settings.hw_socket_name[idx], sizeof settings.hw_socket_name[idx], "%s", v);
                else              snprintf(settings.hw_socket_host[idx], sizeof settings.hw_socket_host[idx], "%s", v);
            }
        }
        else if (strcmp(k, "ha_host")          == 0) snprintf(settings.ha_host, sizeof settings.ha_host, "%s", v);
        else if (strcmp(k, "life360_a_entity") == 0) snprintf(settings.life360_a_entity, sizeof settings.life360_a_entity, "%s", v);
        else if (strcmp(k, "life360_a_name")   == 0) snprintf(settings.life360_a_name, sizeof settings.life360_a_name, "%s", v);
        else if (strcmp(k, "life360_b_entity") == 0) snprintf(settings.life360_b_entity, sizeof settings.life360_b_entity, "%s", v);
        else if (strcmp(k, "life360_b_name")   == 0) snprintf(settings.life360_b_name, sizeof settings.life360_b_name, "%s", v);
        else if (strcmp(k, "life360_c_entity") == 0) snprintf(settings.life360_c_entity, sizeof settings.life360_c_entity, "%s", v);
        else if (strcmp(k, "life360_c_name")   == 0) snprintf(settings.life360_c_name, sizeof settings.life360_c_name, "%s", v);
        else if (strcmp(k, "curtain_entity")   == 0) snprintf(settings.curtain_entity, sizeof settings.curtain_entity, "%s", v);
        else if (strcmp(k, "curtain_bat_a")    == 0) snprintf(settings.curtain_bat_a, sizeof settings.curtain_bat_a, "%s", v);
        else if (strcmp(k, "curtain_bat_b")    == 0) snprintf(settings.curtain_bat_b, sizeof settings.curtain_bat_b, "%s", v);
        else if (strcmp(k, "blinds_entity")    == 0) snprintf(settings.blinds_entity, sizeof settings.blinds_entity, "%s", v);
        else if (strcmp(k, "blinds_bat_a")     == 0) snprintf(settings.blinds_bat_a, sizeof settings.blinds_bat_a, "%s", v);
        else if (strcmp(k, "blinds_bat_b")     == 0) snprintf(settings.blinds_bat_b, sizeof settings.blinds_bat_b, "%s", v);
        else if (strcmp(k, "doorbell_entity")  == 0) snprintf(settings.doorbell_entity, sizeof settings.doorbell_entity, "%s", v);
        else if (strcmp(k, "doorbell_camera")  == 0) snprintf(settings.doorbell_camera, sizeof settings.doorbell_camera, "%s", v);
        else if (strcmp(k, "doorbell_seconds") == 0) settings.doorbell_seconds = (iv < 3 || iv > 300) ? 30 : iv;
        else if (strcmp(k, "video_enabled")    == 0 || strcmp(k, "camera_enabled")  == 0) settings.video_enabled = (iv ? 1 : 0);
        else if (strcmp(k, "video_size_pct")   == 0 || strcmp(k, "camera_size_pct") == 0) settings.video_size_pct = (iv < 25 || iv > 125) ? 100 : iv;
        else if (strcmp(k, "video_src_w")      == 0 || strcmp(k, "camera_src_w")    == 0) settings.video_src_w = (iv < 64 || iv > 1920) ? 640 : iv;
        else if (strcmp(k, "video_src_h")      == 0 || strcmp(k, "camera_src_h")    == 0) settings.video_src_h = (iv < 64 || iv > 1080) ? 480 : iv;
        else if (strcmp(k, "video_x")          == 0 || strcmp(k, "camera_x")        == 0) settings.video_x = iv;
        else if (strcmp(k, "video_y")          == 0 || strcmp(k, "camera_y")        == 0) settings.video_y = iv;
        else if (strcmp(k, "video_rtp")        == 0 || strcmp(k, "camera_rtp")      == 0) settings.video_rtp = (iv < 0 || iv > 65535) ? 0 : iv;
        else if (strcmp(k, "video_overlay")    == 0 || strcmp(k, "camera_overlay")  == 0) settings.video_overlay = (iv ? 1 : 0);
        else if (strcmp(k, "doorbell_stream_url") == 0) snprintf(settings.doorbell_stream_url, sizeof settings.doorbell_stream_url, "%s", v);
        else if (strcmp(k, "p1_elec_host")     == 0) snprintf(settings.p1_elec_host, sizeof settings.p1_elec_host, "%s", v);
        else if (strcmp(k, "p1_water_host")    == 0) snprintf(settings.p1_water_host, sizeof settings.p1_water_host, "%s", v);
        else if (strcmp(k, "toonwater_host")   == 0) snprintf(settings.toonwater_host, sizeof settings.toonwater_host, "%s", v);
        else if (strcmp(k, "vent_host")        == 0) snprintf(settings.vent_host, sizeof settings.vent_host, "%s", v);
        else if (strcmp(k, "efanlamp_host")    == 0) snprintf(settings.efanlamp_host, sizeof settings.efanlamp_host, "%s", v);
        else if (strcmp(k, "efanlamp_psk")     == 0) snprintf(settings.efanlamp_psk, sizeof settings.efanlamp_psk, "%s", v);
        else if (strcmp(k, "opnsense_host")    == 0) snprintf(settings.opnsense_host, sizeof settings.opnsense_host, "%s", v);
        else if (strcmp(k, "domoticz_user")   == 0)
            snprintf(settings.domoticz_user, sizeof settings.domoticz_user, "%s", v);
        else if (strcmp(k, "domoticz_pass")   == 0)
            snprintf(settings.domoticz_pass, sizeof settings.domoticz_pass, "%s", v);
        else if (strcmp(k, "enable_zwave")    == 0) settings.enable_zwave = iv;
        else if (strcmp(k, "energy_source")   == 0) settings.energy_source = iv;
        else if (strcmp(k, "src_power")       == 0) settings.src_power = (iv < 0 || iv > 4) ? 0 : iv;
        else if (strcmp(k, "src_elec")        == 0) settings.src_elec  = (iv < 0 || iv > 4) ? 0 : iv;
        else if (strcmp(k, "src_gas")         == 0) settings.src_gas   = (iv < 0 || iv > 4) ? 0 : iv;
        else if (strcmp(k, "p1esp_host")      == 0) snprintf(settings.p1esp_host, sizeof settings.p1esp_host, "%s", v);
        else if (strcmp(k, "ha_power_entity") == 0) snprintf(settings.ha_power_entity, sizeof settings.ha_power_entity, "%s", v);
        else if (strcmp(k, "ha_gas_entity")   == 0) snprintf(settings.ha_gas_entity, sizeof settings.ha_gas_entity, "%s", v);
        else if (strcmp(k, "ha_solar_entity") == 0) snprintf(settings.ha_solar_entity, sizeof settings.ha_solar_entity, "%s", v);
        else if (strcmp(k, "tile_flows") == 0) {
            /* flow ids are [A-Za-z0-9-]; anything else (a hand-edited cfg) resets to auto */
            int ok = v[0] != 0;
            for (const char * q = v; *q && ok; q++)
                ok = (*q >= '0' && *q <= '9') || (*q >= 'a' && *q <= 'z') || (*q >= 'A' && *q <= 'Z') ||
                     *q == '-' || *q == ',' || *q == '_';
            snprintf(settings.tile_flows, sizeof settings.tile_flows, "%s", ok ? v : "auto");
        }
        else if (strcmp(k, "ha_solar_total_entity") == 0)
            snprintf(settings.ha_solar_total_entity, sizeof settings.ha_solar_total_entity, "%s", v);
        else if (strcmp(k, "ha_elec_t1_entity") == 0)
            snprintf(settings.ha_elec_t1_entity, sizeof settings.ha_elec_t1_entity, "%s", v);
        else if (strcmp(k, "ha_elec_t2_entity") == 0)
            snprintf(settings.ha_elec_t2_entity, sizeof settings.ha_elec_t2_entity, "%s", v);
        else if (strcmp(k, "boot_picker_enabled") == 0) settings.boot_picker_enabled = iv;
        else if (strcmp(k, "update_check_enabled") == 0) settings.update_check_enabled = iv;
        else if (strcmp(k, "update_channel")       == 0) settings.update_channel = !!iv;
        else if (strcmp(k, "update_channel_v2")    == 0) s_update_channel_v2 = !!iv;
        else if (strcmp(k, "vnc_enabled")     == 0) settings.vnc_enabled = iv;
        else if (strcmp(k, "vnc_pass")        == 0)
            snprintf(settings.vnc_pass, sizeof settings.vnc_pass, "%s", v);
        else if (strcmp(k, "tile_slot_energy") == 0)
            snprintf(settings.tile_slot_energy, sizeof settings.tile_slot_energy, "%s", v);
        else if (strcmp(k, "tile_slot_family") == 0)
            snprintf(settings.tile_slot_family, sizeof settings.tile_slot_family, "%s", v);
        else if (strcmp(k, "tile_slot_vent") == 0)
            snprintf(settings.tile_slot_vent, sizeof settings.tile_slot_vent, "%s", v);
        else if (strcmp(k, "tile_slot_water") == 0)
            snprintf(settings.tile_slot_water, sizeof settings.tile_slot_water, "%s", v);
        else if (strcmp(k, "pwa_login_enabled") == 0) settings.pwa_login_enabled = iv;
        else if (strcmp(k, "pwa_login_user")    == 0)
            snprintf(settings.pwa_login_user, sizeof settings.pwa_login_user, "%s", v);
        else if (strcmp(k, "pwa_login_pass")    == 0)
            snprintf(settings.pwa_login_pass, sizeof settings.pwa_login_pass, "%s", v);
        else if (strcmp(k, "pin_enabled")       == 0) settings.pin_enabled = iv;
        else if (strcmp(k, "pin_code")          == 0)
            snprintf(settings.pin_code, sizeof settings.pin_code, "%s", v);
        else if (strcmp(k, "nilm_sig_count") == 0) {
            settings.nilm_sig_count = iv;
            if (settings.nilm_sig_count < 0) settings.nilm_sig_count = 0;
            if (settings.nilm_sig_count > NILM_CUSTOM_MAX) settings.nilm_sig_count = NILM_CUSTOM_MAX;
        }
        else if (strncmp(k, "nilm_sig_", 9) == 0) {
            /* Format: nilm_sig_N=Name,lo,hi */
            int idx = atoi(k + 9);
            if (idx >= 0 && idx < NILM_CUSTOM_MAX) {
                char namebuf[40]; float lo = 0, hi = 0;
                if (sscanf(v, "%39[^,],%f,%f", namebuf, &lo, &hi) == 3) {
                    snprintf(settings.nilm_sig_name[idx], 40, "%s", namebuf);
                    settings.nilm_sig_lo[idx] = lo;
                    settings.nilm_sig_hi[idx] = hi;
                    if (idx >= settings.nilm_sig_count)
                        settings.nilm_sig_count = idx + 1;
                }
            }
        }
    }
    fclose(f);

    /* Once: the old global auto-rotate list belonged to page 2, tile 1 (slot 4), and only ran
     * while that tile had no fixed content. Move it to that tile's own settings. A list that
     * was switched off, or a tile with fixed content (where it never ran), stays "Vast"; the
     * old list is still kept so choosing "Wisselen" shows the old choices again. */
    if (tile_rot_version() < 1) {
        if (legacy_rot_members[0] && !tile_rot_count(4)) {
            tile_rot_set_members_csv(4, legacy_rot_members);
            tile_rot_set_secs(4, legacy_rot_secs);
            tile_rot_set_on(4, legacy_rot_on && !settings.tile_slot_page1[0][0]);
        }
        tile_rot_set_version(1);
    }

autodetect:
    /* Two-mode autodetect:
     *
     *  Legacy upgrade (toonui.cfg already exists but is missing the new
     *  enable_* keys) — assume all integrations were enabled, because in
     *  the pre-toggle build they were unconditionally on. Anything the
     *  user actually doesn't want they can flip off in Settings →
     *  Integrations and that choice is persisted.
     *
     *  Fresh install (no toonui.cfg at all — basic-mode install) — fall
     *  back to file-presence on the companion configs. With everything
     *  blank this comes up with all integrations off, matching the
     *  "basic release" intent. When the user passes P1_TOKEN / VENT_*
     *  / HA_TOKEN to install.sh the matching file gets written and the
     *  corresponding integration auto-comes-up on first boot.
     *
     *  Either way the first settings_save() persists explicit 0/1 values,
     *  so this branch only runs once per install. */
    {
    int legacy = cfg_existed;
    if (!seen_p1_elec)
        settings.enable_p1_elec  = legacy ? 1 : file_has_content("/mnt/data/p1bridge.conf");
    if (!seen_p1_water)
        settings.enable_p1_water = legacy ? 1 : (settings.p1_water_host[0] != 0);
    if (!seen_vent)
        settings.enable_vent     = legacy ? 1 : file_has_content("/mnt/data/vent.conf");
    if (!seen_ha)
        settings.enable_ha       = legacy ? 1 : file_has_content("/mnt/data/ha.cfg");
    if (!seen_domoticz)
        settings.enable_domoticz = (settings.domoticz_host[0] != 0);
    if (!seen_hue)
        settings.hue_enabled     = (settings.hue_host[0] != 0);
    if (!seen_sonos)
        settings.sonos_enabled   = (settings.sonos_host[0] != 0);
    }

    /* Colour theme (theme.h): an older toonui.cfg only has home_light_mode. Keep the
     * two in step either way: home_light_mode is 1 exactly for Licht. */
    if (settings.ui_theme < 0 || settings.ui_theme >= UI_THEME_COUNT)
        settings.ui_theme = settings.home_light_mode ? UI_THEME_LIGHT : UI_THEME_BLUE;
    settings.home_light_mode = (settings.ui_theme == UI_THEME_LIGHT);
    if (settings.vnc_pass_off < 0) settings.vnc_pass_off = settings.vnc_pass[0] ? 0 : 1;
    if (settings.ui_theme_before_stock >= UI_THEME_COUNT) settings.ui_theme_before_stock = -1;

    /* Migration (once): "MQTT inschakelen" used to switch only the package banner
     * subscriber; the Itho status and HA discovery ran from /mnt/data/mqtt.cfg
     * alone. Now the switch governs all three, so a Toon with a broker in
     * mqtt.cfg gets the switch on, or an update would stop its ventilation tile
     * and HA push. mqtt_switch_v2=1 in toonui.cfg: done (later choices stay). */
    if (!s_mqtt_switch_v2) {
        FILE * mf = fopen("/mnt/data/mqtt.cfg", "r");
        if (mf) {
            char line[256];
            if (fgets(line, sizeof line, mf) && line[0] && line[0] != ':' && line[0] != '\n' && line[0] != '\r')
                settings.mqtt_enabled = 1;
            fclose(mf);
        }
        s_mqtt_switch_v2 = 1;
    }

    /* Migration (once, #190): Beta was the default up to 1.0.55 and every settings file holds it, so
     * update_channel=1 does not say that the user chose it. Without update_channel_v2=1 the Toon goes to
     * Stable; the key is written with the next save, together with what the user chooses after that. */
    if (!s_update_channel_v2) {
        if (settings.update_channel) fprintf(stderr, "[settings] update channel: now Stable (Beta was the old default)\n");
        settings.update_channel = 0;
        s_update_channel_v2 = 1;
    }

    /* Migration: if mqtt_pass is still empty, try to read /mnt/data/mqtt.cfg
     * (host:user:pass format from the legacy single-line tooling). Lets the
     * new settings-driven subscriber connect on first boot without the user
     * having to retype the broker password. */
    if (!settings.mqtt_pass[0]) {
        FILE * mf = fopen("/mnt/data/mqtt.cfg", "r");
        if (mf) {
            char line[256];
            if (fgets(line, sizeof(line), mf)) {
                char * nl = strchr(line, '\n'); if (nl) *nl = 0;
                /* host:user:pass */
                char * p1 = strchr(line, ':');
                char * p2 = p1 ? strchr(p1 + 1, ':') : NULL;
                if (p1 && p2) {
                    *p1 = 0; *p2 = 0;
                    if (!settings.mqtt_host[0])
                        str_copy(settings.mqtt_host, sizeof(settings.mqtt_host), line);
                    if (!settings.mqtt_user[0])
                        snprintf(settings.mqtt_user, sizeof(settings.mqtt_user),
                                 "%s", p1 + 1);
                    snprintf(settings.mqtt_pass, sizeof(settings.mqtt_pass),
                             "%s", p2 + 1);
                }
            }
            fclose(mf);
        }
    }

    if (settings.sonos_port <= 0 || settings.sonos_port == 5005) settings.sonos_port = 1400;
    /* Auto-seed Sonos from legacy QML app settings if present and not yet configured */
    if (!settings.sonos_host[0] && !settings.sonos_zone[0]) {
        FILE * sf = fopen("/mnt/data/tsc/sonos.userSettings.json", "r");
        if (sf) {
            char sbuf[2048];
            size_t n = fread(sbuf, 1, sizeof(sbuf) - 1, sf);
            fclose(sf);
            if (n > 0) {
                sbuf[n] = 0;
                char * p = strstr(sbuf, "\"path\"");
                if (p) {
                    p = strchr(p, ':');
                    if (p) {
                        p = strchr(p, '"');
                        if (p) {
                            p++;
                            char * q = strchr(p, '"');
                            if (q) {
                                char path[64];
                                size_t len = q - p;
                                if (len >= sizeof(path)) len = sizeof(path) - 1;
                                memcpy(path, p, len);
                                path[len] = 0;
                                char * hp = path;
                                if (strncmp(hp, "http://", 7) == 0) hp += 7;
                                else if (strncmp(hp, "https://", 8) == 0) hp += 8;
                                size_t hplen = strlen(hp);
                                while (hplen > 0 && hp[hplen - 1] == '/') hp[--hplen] = 0;
                                char * col = strchr(hp, ':');
                                if (col) {
                                    *col = 0;
                                    int port = atoi(col + 1);
                                    if (port > 0) settings.sonos_port = port;
                                }
                                if (hp[0]) snprintf(settings.sonos_host, sizeof(settings.sonos_host), "%s", hp);
                            }
                        }
                    }
                }
                char * zn = strstr(sbuf, "\"sonosName\"");
                if (zn) {
                    zn = strchr(zn, ':');
                    if (zn) {
                        zn = strchr(zn, '"');
                        if (zn) {
                            zn++;
                            char * q = strchr(zn, '"');
                            if (q) {
                                size_t len = q - zn;
                                if (len >= sizeof(settings.sonos_zone)) len = sizeof(settings.sonos_zone) - 1;
                                memcpy(settings.sonos_zone, zn, len);
                                settings.sonos_zone[len] = 0;
                            }
                        }
                    }
                }
                if (settings.sonos_host[0]) settings.sonos_enabled = 1;
            }
        }
    }

    /* Auto-seed Philips Hue from legacy Eneco QMF config if present and not yet configured.
     * Only reads a file: on ReToon /mnt/data is the same data partition, so the
     * Eneco Hue config is still there (/qmf/config is not); no hdrv_hue needed. */
    if (!settings.hue_host[0]) {
        const char * hpaths[] = {
            "/mnt/data/qmf/config/config_hdrv_hue.xml",
            "/qmf/config/config_hdrv_hue.xml",
            NULL
        };
        for (int i = 0; hpaths[i]; i++) {
            FILE * hf = fopen(hpaths[i], "r");
            if (hf) {
                char xbuf[2048];
                size_t xn = fread(xbuf, 1, sizeof(xbuf) - 1, hf);
                fclose(hf);
                if (xn > 0) {
                    xbuf[xn] = 0;
                    char * ip_s = strstr(xbuf, "<ipAddress>");
                    if (!ip_s) ip_s = strstr(xbuf, "<ip>");
                    char * ip_e = ip_s ? (strstr(ip_s, "</ipAddress>") ? strstr(ip_s, "</ipAddress>") : strstr(ip_s, "</ip>")) : NULL;
                    char * u_s = strstr(xbuf, "<userName>");
                    if (!u_s) u_s = strstr(xbuf, "<username>");
                    char * u_e = u_s ? (strstr(u_s, "</userName>") ? strstr(u_s, "</userName>") : strstr(u_s, "</username>")) : NULL;

                    if (ip_s && ip_e) {
                        ip_s = strchr(ip_s, '>') + 1;
                        size_t len = ip_e - ip_s;
                        if (len >= sizeof(settings.hue_host)) len = sizeof(settings.hue_host) - 1;
                        memcpy(settings.hue_host, ip_s, len);
                        settings.hue_host[len] = 0;
                    }
                    if (u_s && u_e) {
                        u_s = strchr(u_s, '>') + 1;
                        size_t len = u_e - u_s;
                        if (len >= sizeof(settings.hue_user)) len = sizeof(settings.hue_user) - 1;
                        memcpy(settings.hue_user, u_s, len);
                        settings.hue_user[len] = 0;
                    }
                    if (settings.hue_host[0]) {
                        settings.hue_enabled = 1;
                        fprintf(stderr, "[settings] auto-seeded Hue config from %s: host=%s user=%s\n",
                                hpaths[i], settings.hue_host, settings.hue_user);
                        break;
                    }
                }
            }
        }
    }

    /* Auto-seed Calendar URLs from legacy QML calendar settings if present and not yet configured */
    if (!settings.calendar_ics_url[0]) {
        FILE * cf = fopen("/mnt/data/tsc/calendar.userSettings.json", "r");
        if (cf) {
            char cbuf[8192];
            size_t n = fread(cbuf, 1, sizeof(cbuf) - 1, cf);
            fclose(cf);
            if (n > 0) {
                cbuf[n] = 0;
                const char * cu = strstr(cbuf, "\"Calendar_URL\"");
                if (cu) {
                    const char * p = strchr(cu, '[');
                    if (p) {
                        p++;
                        while (*p && *p != ']') {
                            while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == ',') p++;
                            if (*p == '"') {
                                p++;
                                const char * q = strchr(p, '"');
                                if (!q) break;
                                size_t ulen = (size_t)(q - p);
                                char u[300];
                                if (ulen >= sizeof(u)) ulen = sizeof(u) - 1;
                                memcpy(u, p, ulen);
                                u[ulen] = 0;
                                if (strncmp(u, "http://", 7) == 0 || strncmp(u, "https://", 8) == 0) {
                                    if (settings.calendar_ics_url[0])
                                        strncat(settings.calendar_ics_url, "\n", sizeof(settings.calendar_ics_url) - strlen(settings.calendar_ics_url) - 1);
                                    strncat(settings.calendar_ics_url, u, sizeof(settings.calendar_ics_url) - strlen(settings.calendar_ics_url) - 1);
                                }
                                p = q + 1;
                            } else {
                                p++;
                            }
                        }
                        if (settings.calendar_ics_url[0]) {
                            settings.calendar_enabled = 1;
                        }
                    }
                }
            }
        }
    }

    /* Auto-seed Buienradar lat/lon from TSC buienradar userSettings if not yet configured */
    if (!settings.weather_lat[0] || !settings.weather_lon[0]) {
        const char * paths[] = {
            "/mnt/data/tsc/buienradar.userSettings.json",
            "/mnt/data/tsc/buienradarUsersettings.json",
            NULL
        };
        for (int pi = 0; paths[pi]; pi++) {
            FILE * bf = fopen(paths[pi], "r");
            if (bf) {
                char bbuf[2048];
                size_t n = fread(bbuf, 1, sizeof(bbuf) - 1, bf);
                fclose(bf);
                if (n > 0) {
                    bbuf[n] = 0;
                    if (!settings.weather_lat[0]) {
                        char * p = strstr(bbuf, "\"selectedLatitude\"");
                        if (p) {
                            p = strchr(p, ':');
                            if (p) {
                                p = strchr(p, '"');
                                if (p) {
                                    p++;
                                    char * q = strchr(p, '"');
                                    if (q) {
                                        size_t len = q - p;
                                        if (len >= sizeof(settings.weather_lat)) len = sizeof(settings.weather_lat) - 1;
                                        memcpy(settings.weather_lat, p, len);
                                        settings.weather_lat[len] = 0;
                                    }
                                }
                            }
                        }
                    }
                    if (!settings.weather_lon[0]) {
                        char * p = strstr(bbuf, "\"selectedLongitude\"");
                        if (p) {
                            p = strchr(p, ':');
                            if (p) {
                                p = strchr(p, '"');
                                if (p) {
                                    p++;
                                    char * q = strchr(p, '"');
                                    if (q) {
                                        size_t len = q - p;
                                        if (len >= sizeof(settings.weather_lon)) len = sizeof(settings.weather_lon) - 1;
                                        memcpy(settings.weather_lon, p, len);
                                        settings.weather_lon[len] = 0;
                                    }
                                }
                            }
                        }
                    }
                    if (settings.weather_lat[0] && settings.weather_lon[0]) break;
                }
            }
        }
    }

    /* Lat/Lon entered the wrong way round (user report: weather_lat=4.14,
     * weather_lon=51.84 — a point off Somalia, so the rain graph stayed
     * empty). Many sites list longitude first. Swap them back. */
    if (settings_coords_unswap(settings.weather_lat, sizeof settings.weather_lat,
                               settings.weather_lon, sizeof settings.weather_lon)) {
        fprintf(stderr, "[settings] weather_lat/lon were swapped — corrected to lat %s, lon %s\n",
                settings.weather_lat, settings.weather_lon);
        settings_save();
    }

    /* First boot: write the cfg now so users have an editable file even
     * before they ever open Settings. Especially important on Toon 1 —
     * if the resistive panel is mis-mapped, the GUI is unreachable and
     * the only fix is to set touch_invert_y / touch_swap_xy in the cfg
     * over SSH. With no file there, the user has to invent the key names
     * from memory. autodetect + mqtt migration run before this so the
     * persisted values reflect the right post-detect defaults. */
    if (settings.rate_elec_kwh <= 0.0001f) settings.rate_elec_kwh = 0.30f;
    if (settings.rate_gas_m3 <= 0.0001f)   settings.rate_gas_m3   = 1.35f;
    if (!settings.waste_plugin[0]) {
        snprintf(settings.waste_plugin, sizeof(settings.waste_plugin), "33");
    }
    if (!cfg_existed) {
        settings_save();
    }
}

/* "51.83" or "51,83" -> 51.83 (Dutch decimal comma). */
static double coord_val(const char * s) {
    char b[24]; size_t i = 0;
    for (; s && s[i] && i < sizeof b - 1; i++) b[i] = (s[i] == ',') ? '.' : s[i];
    b[i] = 0;
    return atof(b);
}

/* A latitude that looks like a Benelux longitude together with a longitude
 * that looks like a Benelux latitude: swapped. Swaps the strings, returns 1. */
int settings_coords_unswap(char * lat, size_t latsz, char * lon, size_t lonsz) {
    if (!lat || !lon || !lat[0] || !lon[0]) return 0;
    double a = coord_val(lat), o = coord_val(lon);
    if (!(a >= 2.0 && a <= 8.0 && o >= 49.0 && o <= 56.0)) return 0;
    char t[32];
    snprintf(t, sizeof t, "%s", lat);
    snprintf(lat, latsz, "%s", lon);
    snprintf(lon, lonsz, "%s", t);
    return 1;
}

/* Strip control characters (< 0x20: newline, CR, tab, etc.) in place. Keeps
 * every string value on a single, well-formed cfg line — a raw newline in a
 * value would otherwise split the key=value line and corrupt the config (the
 * bug that dropped news feeds). Safe for hosts/URLs/names/entities; none of
 * them legitimately contain control characters. */
void settings_sanitize_str(char * s) {
    if (!s) return;
    char * w = s;
    for (char * r = s; *r; r++)
        if ((unsigned char)*r >= 0x20) *w++ = *r;
    *w = 0;
}

/* Sanitize every free-text setting before persisting, regardless of whether it
 * came from the LVGL textareas, the PWA, or a client-mode mirror. news_rss_url
 * and calendar_ics_url are excluded — they are newline-separated in memory and
 * tab-encoded on write. */
static void sanitize_all_strings(void) {
    char * fields[] = {
        settings.waste_postcode, settings.waste_housenr, settings.waste_ics_url,
        settings.waste_plugin, settings.waste_icsid, settings.waste_street,
        settings.waste_city, settings.waste_hidden, settings.vnc_pass, settings.weather_location,
        settings.weather_lat, settings.weather_lon,
        settings.ot_bridge_mode, settings.otgw_host, settings.otgw_user,
        settings.otgw_pass, settings.mqtt_host, settings.mqtt_user,
        settings.mqtt_pass, settings.domoticz_host, settings.homey_host,
        settings.tile_light1, settings.tile_light2, settings.tile_light3,
        settings.tile_light4, settings.tile_light5, settings.tile_light6,
        settings.tile_light7, settings.tile_light8, settings.master_host, settings.boiler_remote_host, settings.boiler_remote_sender,
        settings.tile_flows,
        settings.tile_slot_home[0], settings.tile_slot_home[1], settings.tile_slot_home[2],
        settings.tile_slot_home[3], settings.tile_slot_dim,
        settings.master_web_user, settings.master_web_pass,
        settings.toonwater_host,
        settings.calendar_ha_entity,
        settings.ha_host, settings.curtain_entity,
        settings.curtain_bat_a, settings.curtain_bat_b, settings.blinds_entity,
        settings.blinds_bat_a, settings.blinds_bat_b, settings.doorbell_entity,
        settings.doorbell_camera, settings.doorbell_stream_url, settings.vent_host,
        settings.efanlamp_host, settings.efanlamp_psk,
        settings.opnsense_host, settings.domoticz_user, settings.domoticz_pass,
        settings.sonos_host, settings.sonos_zone,
        settings.tile_slot_energy, settings.tile_slot_family, settings.tile_slot_vent,
        settings.tile_slot_water, settings.life360_a_entity, settings.life360_a_name,
        settings.life360_b_entity, settings.life360_b_name,
        settings.life360_c_entity, settings.life360_c_name,
    };
    for (size_t i = 0; i < sizeof fields / sizeof fields[0]; i++)
        settings_sanitize_str(fields[i]);
    settings_sanitize_str(settings.hw_kwh_host);
    for (int i = 0; i < 12; i++) settings_sanitize_str(settings.tile_slot_page3[i]);
    for (int i = 0; i < 33; i++) settings_sanitize_str(settings.tile_slot_ext[i]);
    for (int i = 0; i < 24; i++) { settings_sanitize_str(settings.tile_slot_page45[i]); settings_sanitize_str(settings.tile_slot_ext_p45[i]); }
    for (int i = 0; i < 3; i++) { settings_sanitize_str(settings.tile_slot_ext_more[i]); settings_sanitize_str(settings.tile_slot_dim_more[i]); }
    for (int i = 0; i < 4; i++) {
        settings_sanitize_str(settings.cam_name[i]);
        if (i == 3) break;
        settings_sanitize_str(settings.cam_entity[i]);
        settings_sanitize_str(settings.cam_url[i]);
        settings_sanitize_str(settings.cam_start[i]);
    }
    settings_sanitize_str(settings.eflow_ev);
    settings_sanitize_str(settings.eflow_bat);
    settings_sanitize_str(settings.eflow_soc);
    settings_sanitize_str(settings.wifiqr_ssid);
    settings_sanitize_str(settings.wifiqr_pass);
    settings_sanitize_str(settings.hw_kwh2_host);
    for (int i = 0; i < HW_SOCKET_MAX; i++) {
        settings_sanitize_str(settings.hw_socket_name[i]);
        settings_sanitize_str(settings.hw_socket_host[i]);
    }
}

/* settings_save() is called from the LVGL thread and from worker threads
 * (PWA server, integrations); two writers must not interleave in one file. */
static pthread_mutex_t s_save_mtx = PTHREAD_MUTEX_INITIALIZER;
static void settings_write_file(void);

void settings_save(void) {
    pthread_mutex_lock(&s_save_mtx);
    sanitize_all_strings();
    settings_write_file();
    pthread_mutex_unlock(&s_save_mtx);
}

/* Write toonui.cfg crash-safely: everything goes to toonui.cfg.tmp, which is
 * flushed and fsync'ed before it is renamed over the real file. UBIFS does
 * not order data before a rename, so without the fsync a power cut right
 * after a save could leave an empty toonui.cfg (all settings lost). Any
 * write error leaves the previous file untouched. */
static void settings_write_file(void) {
    char path[256], tmp[272];
    snprintf(path, sizeof path, "%s", cfg_path());
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE * f = fopen(tmp, "w");
    if (!f) {
        snprintf(path, sizeof path, "toonui.cfg");
        snprintf(tmp, sizeof tmp, "toonui.cfg.tmp");
        f = fopen(tmp, "w");
    }
    if (!f) {
        fprintf(stderr, "[settings] save failed: cannot create %s\n", tmp);
        return;
    }
    /* Holds the PWA/MQTT/VNC passwords and the PIN; only root reads it. */
    fchmod(fileno(f), 0600);
    fprintf(f, "auto_dim_enabled=%d\n",  settings.auto_dim_enabled);
    fprintf(f, "auto_dim_seconds=%d\n",  settings.auto_dim_seconds);
    fprintf(f, "auto_home_enabled=%d\n", settings.auto_home_enabled);
    fprintf(f, "auto_home_seconds=%d\n", settings.auto_home_seconds);
    fprintf(f, "active_brightness=%d\n", settings.active_brightness);
    fprintf(f, "dim_brightness=%d\n",    settings.dim_brightness);
    fprintf(f, "dim_sleep_away_black=%d\n", settings.dim_sleep_away_black);
    fprintf(f, "dim_home_black=%d\n", settings.dim_home_black);
    fprintf(f, "water_tile_mode=%d\n", settings.water_tile_mode);
    fprintf(f, "water_offset_m3=%.4f\n", settings.water_offset_m3);
    fprintf(f, "notify_enabled=%d\n", settings.notify_enabled);
    fprintf(f, "notify_token=%s\n", settings.notify_token);
    fprintf(f, "notify_quiet_from=%d\n", settings.notify_quiet_from);
    fprintf(f, "notify_quiet_to=%d\n", settings.notify_quiet_to);
    fprintf(f, "auto_brightness=%d\n",   settings.auto_brightness);
    fprintf(f, "touch_swap_xy=%d\n",     settings.touch_swap_xy);
    fprintf(f, "touch_invert_x=%d\n",    settings.touch_invert_x);
    fprintf(f, "touch_invert_y=%d\n",    settings.touch_invert_y);
    fprintf(f, "show_dim_weather=%d\n",  settings.show_dim_weather);
    fprintf(f, "show_dim_waste=%d\n",    settings.show_dim_waste);
    fprintf(f, "show_dim_bars=%d\n",     settings.show_dim_bars);
    fprintf(f, "show_dim_metrics=%d\n",  settings.show_dim_metrics);
    fprintf(f, "language=%d\n",           settings.language);
    fprintf(f, "dim_bars_vertical=%d\n", settings.dim_bars_vertical);
    fprintf(f, "dim_thin_font=%d\n",     settings.dim_thin_font);
    fprintf(f, "dim_fc_min=%d\n",        settings.dim_fc_min);
    fprintf(f, "energy_nilm_label=%d\n", settings.energy_nilm_label);
    fprintf(f, "energy_tile_bars=%d\n",  settings.energy_tile_bars);
    fprintf(f, "energy_tile_totals=%d\n", settings.energy_tile_totals);
    fprintf(f, "vent_homey=%d\n",        settings.vent_homey);
    fprintf(f, "vent_hy_r1=%s\n",        settings.vent_hy_r1);
    fprintf(f, "vent_hy_r2=%s\n",        settings.vent_hy_r2);
    fprintf(f, "vent_hy_c1=%s\n",        settings.vent_hy_c1);
    fprintf(f, "vent_hy_c2=%s\n",        settings.vent_hy_c2);
    fprintf(f, "wifiqr_mode=%d\n",       settings.wifiqr_mode);
    fprintf(f, "wifiqr_ssid=%s\n",       settings.wifiqr_ssid);
    fprintf(f, "wifiqr_pass=%s\n",       settings.wifiqr_pass);
    fprintf(f, "wifiqr_sec=%d\n",        settings.wifiqr_sec);
    fprintf(f, "wifiqr_hidden=%d\n",     settings.wifiqr_hidden);
    fprintf(f, "vent_hy_low=%d\n",       settings.vent_hy_low);
    fprintf(f, "vent_hy_high=%d\n",      settings.vent_hy_high);
    fprintf(f, "boiler_remote_host=%s\n", settings.boiler_remote_host);
    fprintf(f, "boiler_remote_on=%d\n",  settings.boiler_remote_on);
    fprintf(f, "boiler_remote_off=%d\n", settings.boiler_remote_off);
    fprintf(f, "boiler_remote_sender=%s\n", settings.boiler_remote_sender);
    fprintf(f, "boiler_remote_enabled=%d\n", settings.boiler_remote_enabled);
    fprintf(f, "boiler_remote_role=%d\n", settings.boiler_remote_role);
    fprintf(f, "dim_elec_max_kwh=%d\n",  settings.dim_elec_max_kwh);
    fprintf(f, "dim_gas_max_m3=%d\n",    settings.dim_gas_max_m3);
    fprintf(f, "dim_power_full_w=%d\n",  settings.dim_power_full_w);
    fprintf(f, "dim_waste_lead_days=%d\n", settings.dim_waste_lead_days);
    fprintf(f, "dim_waste_hour=%d\n",      settings.dim_waste_hour);
    fprintf(f, "waste_postcode=%s\n",      settings.waste_postcode);
    fprintf(f, "waste_housenr=%s\n",       settings.waste_housenr);
    fprintf(f, "waste_provider=%d\n",      settings.waste_provider);
    fprintf(f, "waste_ics_url=%s\n",       settings.waste_ics_url);
    fprintf(f, "waste_plugin=%s\n",        settings.waste_plugin);
    fprintf(f, "waste_icsid=%s\n",         settings.waste_icsid);
    fprintf(f, "waste_street=%s\n",        settings.waste_street);
    fprintf(f, "waste_city=%s\n",          settings.waste_city);
    fprintf(f, "waste_hidden=%s\n",        settings.waste_hidden);
    fprintf(f, "vnc_enabled=%d\n",       settings.vnc_enabled);
    fprintf(f, "vnc_pass=%s\n",          settings.vnc_pass);
    fprintf(f, "weather_location=%s\n",    settings.weather_location);
    fprintf(f, "weather_lat=%s\n",         settings.weather_lat);
    fprintf(f, "weather_lon=%s\n",         settings.weather_lon);
    fprintf(f, "weather_location_id=%d\n", settings.weather_location_id);
    fprintf(f, "forecast_mode=%d\n",       settings.forecast_mode);
    fprintf(f, "weather_use_feel=%d\n",    settings.weather_use_feel);
    fprintf(f, "show_dim_place=%d\n",      settings.show_dim_place);
    fprintf(f, "radar_tile_mode=%d\n",     settings.radar_tile_mode);
    fprintf(f, "radar_dim_mode=%d\n",      settings.radar_dim_mode);
    fprintf(f, "domoticz_show_hidden=%d\n", settings.domoticz_show_hidden);
    fprintf(f, "doorbell_start=%s\n",      settings.doorbell_start);
    fprintf(f, "boost_until=%d\n",         settings.boost_until);
    fprintf(f, "boost_target_centi=%d\n",  settings.boost_target_centi);
    fprintf(f, "boost_prev_centi=%d\n",    settings.boost_prev_centi);
    fprintf(f, "boost_prev_mode=%d\n",     settings.boost_prev_mode);
    fprintf(f, "boost_prev_preset=%d\n",   settings.boost_prev_preset);
    fprintf(f, "holiday_until=%d\n",       settings.holiday_until);
    fprintf(f, "dayas_from=%d\n",         settings.dayas_from);
    fprintf(f, "dayas_until=%d\n",        settings.dayas_until);
    fprintf(f, "dayas_day=%d\n",           settings.dayas_day);
    fprintf(f, "holiday_prev_mode=%d\n",   settings.holiday_prev_mode);
    fprintf(f, "holiday_prev_centi=%d\n",  settings.holiday_prev_centi);
    fprintf(f, "dim_center_width=%d\n",    settings.dim_center_width);
    fprintf(f, "calendar_colors=%d\n",     settings.calendar_colors);
    fprintf(f, "calendar_feed_style=%s\n", settings.calendar_feed_style);
    fprintf(f, "sound_enabled=%d\n",       settings.sound_enabled);
    fprintf(f, "sound_messages=%d\n",      settings.sound_messages);
    fprintf(f, "sound_notify=%d\n",        settings.sound_notify);
    fprintf(f, "sound_doorbell=%d\n",      settings.sound_doorbell);
    fprintf(f, "sound_volume=%d\n",        settings.sound_volume);
    fprintf(f, "sound_quiet=%d\n",         settings.sound_quiet);
    fprintf(f, "sound_quiet_from=%d\n",    settings.sound_quiet_from);
    fprintf(f, "sound_quiet_to=%d\n",      settings.sound_quiet_to);
    fprintf(f, "sound_quiet_urgent=%d\n",  settings.sound_quiet_urgent);
    fprintf(f, "ble_enabled=%d\n",         settings.ble_enabled);
    fprintf(f, "ble_sensors=%s\n",         settings.ble_sensors);
    fprintf(f, "ot_bridge_mode=%s\n",      settings.ot_bridge_mode);
    fprintf(f, "otgw_host=%s\n",           settings.otgw_host);
    fprintf(f, "otgw_user=%s\n",           settings.otgw_user);
    fprintf(f, "otgw_pass=%s\n",           settings.otgw_pass);
    fprintf(f, "mqtt_enabled=%d\n",        settings.mqtt_enabled);
    fprintf(f, "mqtt_switch_v2=%d\n",      s_mqtt_switch_v2);
    fprintf(f, "mqtt_host=%s\n",           settings.mqtt_host);
    fprintf(f, "mqtt_port=%d\n",           settings.mqtt_port);
    fprintf(f, "mqtt_user=%s\n",           settings.mqtt_user);
    fprintf(f, "mqtt_pass=%s\n",           settings.mqtt_pass);
    fprintf(f, "mqtt_topic_count=%d\n",    settings.mqtt_topic_count);
    for (int i = 0; i < settings.mqtt_topic_count && i < 8; i++)
        fprintf(f, "mqtt_topic_%d=%s\n", i, settings.mqtt_topics[i]);
    fprintf(f, "enable_p1_elec=%d\n",  settings.enable_p1_elec);
    fprintf(f, "enable_p1_water=%d\n", settings.enable_p1_water);
    fprintf(f, "enable_vent=%d\n",     settings.enable_vent);
    fprintf(f, "enable_ha=%d\n",       settings.enable_ha);
    fprintf(f, "enable_domoticz=%d\n", settings.enable_domoticz);
    fprintf(f, "domoticz_host=%s\n",   settings.domoticz_host);
    fprintf(f, "domoticz_tile_idx1=%d\n", settings.domoticz_tile_idx1);
    fprintf(f, "domoticz_tile_idx2=%d\n", settings.domoticz_tile_idx2);
    fprintf(f, "enable_homey=%d\n",    settings.enable_homey);
    fprintf(f, "homey_host=%s\n",      settings.homey_host);
    fprintf(f, "tile_light1=%s\n",     settings.tile_light1);
    fprintf(f, "tile_light2=%s\n",     settings.tile_light2);
    fprintf(f, "tile_light3=%s\n",     settings.tile_light3);
    fprintf(f, "tile_light4=%s\n",     settings.tile_light4);
    fprintf(f, "tile_light5=%s\n",     settings.tile_light5);
    fprintf(f, "tile_light6=%s\n",     settings.tile_light6);
    fprintf(f, "tile_light7=%s\n",     settings.tile_light7);
    fprintf(f, "tile_light8=%s\n",     settings.tile_light8);
    fprintf(f, "hue_enabled=%d\n",     settings.hue_enabled);
    fprintf(f, "hue_host=%s\n",        settings.hue_host);
    fprintf(f, "hue_user=%s\n",        settings.hue_user);
    fprintf(f, "hue_tile_group=%s\n",  settings.hue_tile_group);
    fprintf(f, "telegram_enabled=%d\n", settings.telegram_enabled);
    fprintf(f, "telegram_token=%s\n",  settings.telegram_token);
    fprintf(f, "telegram_alerts=%d\n", settings.telegram_alerts);
    fprintf(f, "sonos_enabled=%d\n",   settings.sonos_enabled);
    fprintf(f, "sonos_host=%s\n",      settings.sonos_host);
    fprintf(f, "sonos_port=%d\n",      settings.sonos_port);
    fprintf(f, "sonos_zone=%s\n",      settings.sonos_zone);
    fprintf(f, "client_mode=%d\n",     settings.client_mode || platform_client_mode_kept);   /* ReToon: platform.h */
    fprintf(f, "master_host=%s\n",     settings.master_host);
    fprintf(f, "master_web_user=%s\n", settings.master_web_user);
    fprintf(f, "master_web_pass=%s\n", settings.master_web_pass);
    fprintf(f, "rate_elec_kwh=%.4f\n", settings.rate_elec_kwh);
    fprintf(f, "rate_gas_m3=%.4f\n",   settings.rate_gas_m3);
    fprintf(f, "stats_show_euro=%d\n", settings.stats_show_euro);
    fprintf(f, "dyn_elec=%d\n",        settings.dyn_elec);
    fprintf(f, "dyn_gas=%d\n",         settings.dyn_gas);
    fprintf(f, "dyn_elec_surcharge=%.4f\n", settings.dyn_elec_surcharge);
    fprintf(f, "dyn_gas_surcharge=%.4f\n",  settings.dyn_gas_surcharge);
    for (int i = 0; i < 12; i++)
        fprintf(f, "tile_slot_p1_%d=%s\n", i, settings.tile_slot_page1[i]);
    for (int i = 0; i < 4; i++)
        fprintf(f, "tile_slot_home_%d=%s\n", i, settings.tile_slot_home[i]);
    for (int i = 0; i < 12; i++)
        fprintf(f, "tile_slot_p3_%d=%s\n", i, settings.tile_slot_page3[i]);
    for (int i = 0; i < 33; i++)
        if (settings.tile_slot_ext[i][0]) fprintf(f, "tile_slot_ext_%d=%s\n", i, settings.tile_slot_ext[i]);
    fprintf(f, "tile_slot_dim=%s\n", settings.tile_slot_dim);
    for (int i = 0; i < 3; i++) {                  /* the dim screen's Integratie blocks 2..4 */
        if (settings.tile_slot_dim_more[i][0]) fprintf(f, "tile_slot_dim_%d=%s\n", i + 2, settings.tile_slot_dim_more[i]);
        if (settings.tile_slot_ext_more[i][0]) fprintf(f, "tile_slot_ext_%d=%s\n", i + 33, settings.tile_slot_ext_more[i]);
        fprintf(f, "dim_integ_only_on_%d=%d\n", i + 2, settings.dim_integ_only_on_more[i]);
    }
    for (int i = 0; i < 12; i++) {                 /* pages 4 and 5: only what is used */
        if (settings.tile_slot_page45[i][0])      fprintf(f, "tile_slot_p4_%d=%s\n", i, settings.tile_slot_page45[i]);
        if (settings.tile_slot_page45[12 + i][0]) fprintf(f, "tile_slot_p5_%d=%s\n", i, settings.tile_slot_page45[12 + i]);
    }
    for (int i = 0; i < 24; i++)
        if (settings.tile_slot_ext_p45[i][0]) fprintf(f, "tile_slot_ext_%d=%s\n", i + 36, settings.tile_slot_ext_p45[i]);
    if (settings.tile_ext_color_p45[0]) fprintf(f, "tile_ext_color_p45=%s\n", settings.tile_ext_color_p45);
    if (settings.tile_ext_color_dim[0]) fprintf(f, "tile_ext_color_dim=%s\n", settings.tile_ext_color_dim);
    tile_rot_write(f);
    /* The old keys, for a downgrade: they described page 2 tile 1 (slot 4). */
    fprintf(f, "tile_rotate_enabled=%d\n", tile_rot_is_on_flag(4));
    fprintf(f, "tile_rotate_seconds=%d\n", tile_rot_secs(4));
    {
        char legacy[256];
        tile_rot_members_csv(4, legacy, sizeof legacy);
        fprintf(f, "tile_rotate_members=%s\n", legacy);
    }
    fprintf(f, "news_enabled=%d\n", settings.news_enabled);
    /* Encode the newline-separated feed list as tabs so the whole list stays on
     * one key=value line (a raw '\n' would split it and drop later feeds).
     * Decoded back to newlines on load. URLs never contain tabs. */
    {
        char news_enc[sizeof settings.news_rss_url];
        snprintf(news_enc, sizeof news_enc, "%s", settings.news_rss_url);
        for (char * p = news_enc; *p; p++) if (*p == '\n') *p = '\t';
        fprintf(f, "news_rss_url=%s\n", news_enc);
    }
    fprintf(f, "calendar_enabled=%d\n", settings.calendar_enabled);
    fprintf(f, "calendar_notify_enabled=%d\n", settings.calendar_notify_enabled);
    fprintf(f, "anim_enabled=%d\n", settings.anim_enabled);
    fprintf(f, "anim_birthday_enabled=%d\n", settings.anim_birthday_enabled);
    fprintf(f, "anim_seasonal_enabled=%d\n", settings.anim_seasonal_enabled);
    fprintf(f, "anim_dim_enabled=%d\n", settings.anim_dim_enabled);
    fprintf(f, "weather_anim_enabled=%d\n", settings.weather_anim_enabled);
    fprintf(f, "ui_theme=%d\n", settings.ui_theme);
    fprintf(f, "dim_theme=%d\n", settings.dim_theme);
    fprintf(f, "stats_line=%d\n", settings.stats_line);
    fprintf(f, "stock_api=%d\n", settings.stock_api);
    fprintf(f, "eflow_ev=%s\n", settings.eflow_ev);
    fprintf(f, "eflow_bat=%s\n", settings.eflow_bat);
    fprintf(f, "eflow_soc=%s\n", settings.eflow_soc);
    fprintf(f, "eflow_bat_inv=%d\n", settings.eflow_bat_inv);
    fprintf(f, "vnc_pass_off=%d\n", settings.vnc_pass_off < 0 ? (settings.vnc_pass[0] ? 0 : 1) : settings.vnc_pass_off);
    if (settings.ui_theme_before_stock >= 0) fprintf(f, "ui_theme_before_stock=%d\n", settings.ui_theme_before_stock);
    fprintf(f, "elec_max_w=%d\n", settings.elec_max_w);
    fprintf(f, "water_src=%d\n", settings.water_src);
    fprintf(f, "energy_switch_at=%ld\n", settings.energy_switch_at);
    fprintf(f, "night_check=%d\n", settings.night_check);
    fprintf(f, "update_banner=%d\n", settings.update_banner);
    fprintf(f, "night_told_day=%d\n", settings.night_told_day);
    fprintf(f, "night_told_w=%d\n", settings.night_told_w);
    for (int c = 0; c < 4; c++) {               /* the cameras; camera 1's address is doorbell_* */
        if (settings.cam_name[c][0]) fprintf(f, "cam_name_%d=%s\n", c + 1, settings.cam_name[c]);
        fprintf(f, "cam_tile_secs_%d=%d\n", c + 1, settings.cam_tile_secs[c]);
        fprintf(f, "cam_tile_start_%d=%d\n", c + 1, settings.cam_tile_start[c]);
        if (c == 0) continue;
        if (settings.cam_entity[c - 1][0]) fprintf(f, "cam_entity_%d=%s\n", c + 1, settings.cam_entity[c - 1]);
        if (settings.cam_url[c - 1][0])    fprintf(f, "cam_url_%d=%s\n", c + 1, settings.cam_url[c - 1]);
        if (settings.cam_start[c - 1][0])  fprintf(f, "cam_start_%d=%s\n", c + 1, settings.cam_start[c - 1]);
    }
    fprintf(f, "solar_off=%d\n", settings.solar_off);
    fprintf(f, "dev_cpu=%d\n", settings.dev_cpu);
    fprintf(f, "dev_mem=%d\n", settings.dev_mem);
    fprintf(f, "dev_fps=%d\n", settings.dev_fps);
    fprintf(f, "dev_touch=%d\n", settings.dev_touch);
    fprintf(f, "dev_enabled=%d\n", settings.dev_enabled);
    fprintf(f, "month_note=%d\n", settings.month_note);
    fprintf(f, "month_told=%d\n", settings.month_told);
    fprintf(f, "setpoint_step=%d\n", settings.setpoint_step);
    fprintf(f, "dim_avg_mark=%d\n", settings.dim_avg_mark);
    if (settings.temp_color)    fprintf(f, "temp_color=%06x\n", settings.temp_color & 0xffffff);
    else                        fprintf(f, "temp_color=\n");
    if (settings.wx_temp_color) fprintf(f, "wx_temp_color=%06x\n", settings.wx_temp_color & 0xffffff);
    else                        fprintf(f, "wx_temp_color=\n");
    fprintf(f, "notify_quiet_on=%d\n", settings.notify_quiet_on < 0 ? (settings.notify_quiet_from != settings.notify_quiet_to) : settings.notify_quiet_on);
    fprintf(f, "dim_inbox_icon=%d\n", settings.dim_inbox_icon);
    fprintf(f, "dim_wall=%s\n", settings.dim_wall);
    fprintf(f, "dim_wall_name=%s\n", settings.dim_wall_name);
    fprintf(f, "dim_wall_light=%d\n", settings.dim_wall_light);
    fprintf(f, "dim_wall_rot=%d\n", settings.dim_wall_rot[0]);
    fprintf(f, "dim_wall_rot_eve=%d\n", settings.dim_wall_rot[1]);
    fprintf(f, "dim_wall_list=%s\n", settings.dim_wall_list[0]);
    fprintf(f, "dim_wall_list_eve=%s\n", settings.dim_wall_list[1]);
    fprintf(f, "dim_wall_every=%d\n", settings.dim_wall_every);
    fprintf(f, "dim_wall_eve_on=%d\n", settings.dim_wall_eve_on);
    fprintf(f, "dim_wall_eve=%s\n", settings.dim_wall_eve);
    fprintf(f, "dim_wall_eve_name=%s\n", settings.dim_wall_eve_name);
    if (settings.tile_ext_color[0]) fprintf(f, "tile_ext_color=%s\n", settings.tile_ext_color);
    fprintf(f, "dim_integ_only_on=%d\n", settings.dim_integ_only_on);
    fprintf(f, "anim_duration_sec=%d\n", settings.anim_duration_sec);
    fprintf(f, "home_theme=%d\n", settings.home_theme);
    fprintf(f, "home_light_mode=%d\n", settings.home_light_mode);
    if (settings.stock_tiles[0]) fprintf(f, "stock_tiles=%s\n", settings.stock_tiles);
    fprintf(f, "stock_big_indoor=%d\n", settings.stock_big_indoor);
    fprintf(f, "calendar_notify_lead_min=%d\n", settings.calendar_notify_lead_min);
    fprintf(f, "calendar_ha_entity=%s\n", settings.calendar_ha_entity);
    {
        char cal_enc[sizeof settings.calendar_ics_url];
        snprintf(cal_enc, sizeof cal_enc, "%s", settings.calendar_ics_url);
        for (char * p = cal_enc; *p; p++) if (*p == '\n') *p = '\t';
        fprintf(f, "calendar_ics_url=%s\n", cal_enc);
    }
    fprintf(f, "active_layout=%s\n", settings.active_layout);
    fprintf(f, "news_scroll_speed=%d\n", settings.news_scroll_speed);
    fprintf(f, "auto_update_enabled=%d\n", settings.auto_update_enabled);
    fprintf(f, "auto_update_hour=%d\n", settings.auto_update_hour);
    fprintf(f, "auto_update_apps=%d\n", settings.auto_update_apps);
    fprintf(f, "update_skipped_version=%s\n", settings.update_skipped_version);
    fprintf(f, "hw_kwh_host=%s\n", settings.hw_kwh_host);
    fprintf(f, "hw_kwh2_host=%s\n", settings.hw_kwh2_host);
    for (int i = 0; i < HW_SOCKET_MAX; i++) {
        fprintf(f, "hw_socket_name_%d=%s\n", i, settings.hw_socket_name[i]);
        fprintf(f, "hw_socket_host_%d=%s\n", i, settings.hw_socket_host[i]);
    }
    fprintf(f, "ha_host=%s\n", settings.ha_host);
    fprintf(f, "life360_a_entity=%s\n", settings.life360_a_entity);
    fprintf(f, "life360_a_name=%s\n", settings.life360_a_name);
    fprintf(f, "life360_b_entity=%s\n", settings.life360_b_entity);
    fprintf(f, "life360_b_name=%s\n", settings.life360_b_name);
    fprintf(f, "life360_c_entity=%s\n", settings.life360_c_entity);
    fprintf(f, "life360_c_name=%s\n", settings.life360_c_name);
    fprintf(f, "curtain_entity=%s\n", settings.curtain_entity);
    fprintf(f, "curtain_bat_a=%s\n", settings.curtain_bat_a);
    fprintf(f, "curtain_bat_b=%s\n", settings.curtain_bat_b);
    fprintf(f, "blinds_entity=%s\n", settings.blinds_entity);
    fprintf(f, "blinds_bat_a=%s\n",  settings.blinds_bat_a);
    fprintf(f, "blinds_bat_b=%s\n",  settings.blinds_bat_b);
    fprintf(f, "doorbell_entity=%s\n", settings.doorbell_entity);
    fprintf(f, "doorbell_camera=%s\n", settings.doorbell_camera);
    fprintf(f, "doorbell_seconds=%d\n", settings.doorbell_seconds);
    fprintf(f, "video_enabled=%d\n",   settings.video_enabled);
    fprintf(f, "video_size_pct=%d\n",  settings.video_size_pct);
    fprintf(f, "video_src_w=%d\n",     settings.video_src_w);
    fprintf(f, "video_src_h=%d\n",     settings.video_src_h);
    fprintf(f, "video_x=%d\n",         settings.video_x);
    fprintf(f, "video_y=%d\n",         settings.video_y);
    fprintf(f, "video_rtp=%d\n",       settings.video_rtp);
    fprintf(f, "video_overlay=%d\n",   settings.video_overlay);
    fprintf(f, "doorbell_stream_url=%s\n", settings.doorbell_stream_url);
    fprintf(f, "p1_elec_host=%s\n", settings.p1_elec_host);
    fprintf(f, "p1_water_host=%s\n", settings.p1_water_host);
    fprintf(f, "toonwater_host=%s\n", settings.toonwater_host);
    fprintf(f, "vent_host=%s\n", settings.vent_host);
    fprintf(f, "efanlamp_host=%s\n", settings.efanlamp_host);
    fprintf(f, "efanlamp_psk=%s\n", settings.efanlamp_psk);
    fprintf(f, "opnsense_host=%s\n", settings.opnsense_host);
    fprintf(f, "domoticz_user=%s\n",   settings.domoticz_user);
    fprintf(f, "domoticz_pass=%s\n",   settings.domoticz_pass);
    fprintf(f, "enable_zwave=%d\n",    settings.enable_zwave);
    fprintf(f, "energy_source=%d\n",   settings.energy_source);
    fprintf(f, "src_power=%d\n",       settings.src_power);
    fprintf(f, "src_elec=%d\n",        settings.src_elec);
    fprintf(f, "src_gas=%d\n",         settings.src_gas);
    if (settings.p1esp_host[0])      fprintf(f, "p1esp_host=%s\n", settings.p1esp_host);
    if (settings.ha_power_entity[0]) fprintf(f, "ha_power_entity=%s\n", settings.ha_power_entity);
    if (settings.ha_gas_entity[0])   fprintf(f, "ha_gas_entity=%s\n", settings.ha_gas_entity);
    if (settings.ha_solar_entity[0]) fprintf(f, "ha_solar_entity=%s\n", settings.ha_solar_entity);
    if (settings.ha_solar_total_entity[0]) fprintf(f, "ha_solar_total_entity=%s\n", settings.ha_solar_total_entity);
    if (settings.ha_elec_t1_entity[0]) fprintf(f, "ha_elec_t1_entity=%s\n", settings.ha_elec_t1_entity);
    if (settings.ha_elec_t2_entity[0]) fprintf(f, "ha_elec_t2_entity=%s\n", settings.ha_elec_t2_entity);
    fprintf(f, "tile_flows=%s\n", settings.tile_flows);
    fprintf(f, "boot_picker_enabled=%d\n", settings.boot_picker_enabled);
    fprintf(f, "update_check_enabled=%d\n", settings.update_check_enabled);
    fprintf(f, "update_channel=%d\n", settings.update_channel);
    fprintf(f, "update_channel_v2=%d\n", s_update_channel_v2);
    if (settings.tile_slot_energy[0]) fprintf(f, "tile_slot_energy=%s\n", settings.tile_slot_energy);
    if (settings.tile_slot_family[0]) fprintf(f, "tile_slot_family=%s\n", settings.tile_slot_family);
    if (settings.tile_slot_vent  [0]) fprintf(f, "tile_slot_vent=%s\n",   settings.tile_slot_vent);
    if (settings.tile_slot_water [0]) fprintf(f, "tile_slot_water=%s\n",  settings.tile_slot_water);
    fprintf(f, "pwa_login_enabled=%d\n", settings.pwa_login_enabled);
    fprintf(f, "pwa_login_user=%s\n",    settings.pwa_login_user);
    fprintf(f, "pwa_login_pass=%s\n",    settings.pwa_login_pass);
    fprintf(f, "pin_enabled=%d\n",       settings.pin_enabled);
    fprintf(f, "pin_code=%s\n",          settings.pin_code);
    fprintf(f, "nilm_sig_count=%d\n",    settings.nilm_sig_count);
    for (int i = 0; i < settings.nilm_sig_count && i < NILM_CUSTOM_MAX; i++)
        fprintf(f, "nilm_sig_%d=%s,%.1f,%.1f\n", i,
                settings.nilm_sig_name[i],
                (double)settings.nilm_sig_lo[i],
                (double)settings.nilm_sig_hi[i]);
    int ok = !ferror(f) && fflush(f) == 0 && fsync(fileno(f)) == 0;
    if (fclose(f) != 0) ok = 0;
    if (!ok || rename(tmp, path) != 0) {
        unlink(tmp);
        fprintf(stderr, "[settings] save failed writing %s; previous file kept\n", path);
    }
}

void vnc_apply_state(int enabled) {
#ifndef __arm__
    (void)enabled;
    return;
#else
    if (enabled) {
        if (settings.vnc_pass[0] && !settings.vnc_pass_off) {
            FILE * pf = fopen("/mnt/data/toonvnc.plain", "w");
            if (pf) {
                fprintf(pf, "%s\n", settings.vnc_pass);
                fclose(pf);
            }
        } else {
            unlink("/mnt/data/toonvnc.plain");
        }
        if (access("/mnt/data/toonvnc.sh", X_OK) == 0) {
            system("/mnt/data/toonvnc.sh enable >/dev/null 2>&1 &");
        }
    } else {
        if (access("/mnt/data/toonvnc.sh", X_OK) == 0) {
            system("/mnt/data/toonvnc.sh disable >/dev/null 2>&1 &");
        }
    }
#endif
}
