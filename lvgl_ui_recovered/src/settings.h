#ifndef TOON_SETTINGS_H
#define TOON_SETTINGS_H

typedef struct {
    int auto_dim_enabled;     /* 0/1 — switch to ambient screen after idle */
    int auto_dim_seconds;     /* 5..300 — idle timeout in seconds */
    int auto_home_enabled;    /* 0/1 — return to the home screen after idle */
    int auto_home_seconds;    /* 5..600 — idle timeout before auto-returning home */
    int active_brightness;    /* 0..1000 backlight when active */
    int dim_brightness;       /* 0..1000 backlight while dimmed */
    int dim_sleep_away_black; /* 0/1 — completely black screen when Slapen or Weg */
    int auto_brightness;      /* 0/1 — follow the LTR-303 ambient sensor (Toon 2) */

    /* Toon 1 TSC2007 touch panel alignment. Resistive panels are mounted any-
     * which-way; these three booleans cover all 8 orientations. Tweak in
     * /mnt/data/toonui.cfg and restart toonui. Ignored on Toon 2 (eGalax cap
     * touch is already pixel-aligned). */
    int touch_swap_xy;        /* 0/1 — swap the X and Y axes (90/270° rotation) */
    int touch_invert_x;       /* 0/1 — mirror horizontally */
    int touch_invert_y;       /* 0/1 — mirror vertically */
    int _reserved_temp_offset;/* ABI padding: preserves struct layout for marketplace plugins (was temp_offset_centi) */
    int show_dim_weather;     /* 0/1 — show today's weather icon on the dim screen */
    int show_dim_waste;       /* 0/1 — show next-pickup on the dim screen */
    int show_dim_bars;        /* 0/1 — usage bars (energy now / gas hourly) flanking the dim clock */
    int show_dim_metrics;     /* 0/1 — TVOC/eCO2/CH-pressure row on the dim screen */
    int reserved_dim_custom_enabled; /* was dim_custom_enabled; kept so the fields after it do not move (plugin ABI) */
    int language;             /* 0=NL, 1=EN */
    int reserved_dim_bars_swap; /* was dim_bars_swap; kept so the fields after it do not move (plugin ABI) */
    int dim_bars_vertical;    /* 0 = horizontal (default); 1 = vertical segmented (classic Toon style) */
    /* (dim_elec_max_kwh lives at the END of this struct — see there.) */
    int dim_waste_lead_days;  /* 0..7 — only show if pickup is within this many days
                                 (0 disables; 1 = only on pickup day; 2 = day before + day of) */
    int dim_waste_hour;       /* 0..23 — alert window start/end hour (default 18 = 18:00) */
    char waste_postcode[12];  /* e.g. "1671AD" — overrides the TSC waste config when set */
    char waste_housenr[8];    /* house number, e.g. "14" */
    int  waste_provider;      /* 0 = HVC (postcode), 1 = generic ICS calendar URL */
    char waste_ics_url[256];  /* full .ics calendar URL for provider 1 (prezero/cyclus/dar/…) */
    /* ToonSoftwareCollective provider plugin (run by the wastefetch helper) — the
       full stock-app mimic. "" = none (use ics_url / legacy). */
    char waste_plugin[8];     /* provider id from plugin_index.json, e.g. "6", "33" */
    char waste_icsid[48];     /* calendar number for ICSId-based providers (HVC etc.) */
    char waste_street[48];    /* for street-based providers */
    char waste_city[48];
    int  vnc_enabled;         /* 0/1 — run the x11vnc remote-control server */
    char vnc_pass[16];        /* VNC password (plaintext, max 8 effective chars;
                                 empty = no password). No spaces. */
    char weather_location[32];   /* Free-text location name shown in the UI
                                    (default "De Bilt"). Cosmetic for now. */
    char weather_lat[16];        /* Latitude (e.g. "52.01") */
    char weather_lon[16];        /* Longitude (e.g. "4.55") */
    int  weather_location_id;    /* Buienradar (GeoNames) location id for the
                                    hourly-forecast fetch — default 2757783
                                    = De Bilt (see settings.c for why not
                                    6249). 0 disables the hourly fetch. */
    int  forecast_mode;          /* 0 = auto (hourly if available, else daily)
                                    1 = force hourly
                                    2 = force daily */
    int  weather_use_feel;       /* 0 = real temperature (default), 1 = feel temperature */
    /* OT bridge / OTGW configuration, matching ot_mode_switch.sh:
         "off"      — "Direct" in the UI: happ_thermstat drives the
                      keteladapter on /dev/ttymxc0 itself, no bridge.
                      Original Toon behaviour. Default.
         "wireless" — quby_bridge in active mode + OTGW GW=2: bridge
                      fakes Quby responses to happ and forwards CS/CH/
                      etc to OTGW via port 25238. Keteladapter not in
                      loop. Use as fallback if keteladapter dies.
       The former "proxy" mode was removed (it broke OpenTherm for some
       boiler modules); "proxy"/"keteladapter" load as "off", legacy
       "otgw" as "wireless". */
    char ot_bridge_mode[16];     /* "off" | "wireless" — default off */
    char otgw_host[64];          /* "192.168.99.21" — IP or hostname (no scheme) */
    char otgw_user[32];          /* HTTP Basic-Auth user, empty = no auth */
    char otgw_pass[64];          /* HTTP Basic-Auth pass */

    /* MQTT broker for the banner subscriber. Empty host disables subscriber.
     * Topics: filter strings the subscriber listens on; each new PUBLISH
     * triggers a banner with topic+payload. Cap of 8 keeps the settings
     * file small and the topic-select UI digestible. */
    int  mqtt_enabled;           /* 0/1 — MQTT on: the banner subscriber, the Itho status and HA discovery */
    char mqtt_host[64];
    int  mqtt_port;              /* 1883 default */
    char mqtt_user[32];
    char mqtt_pass[64];
    char mqtt_topics[8][96];
    int  mqtt_topic_count;

    /* Integration toggles — runtime on/off for optional add-ons.
     * Default is 0 ("basic" install). On first boot (no toonui.cfg key),
     * settings_load() auto-enables a flag if its config file is present:
     *   enable_p1_elec   ← /mnt/data/p1bridge.conf exists
     *   enable_p1_water  ← p1_water_host is set
     *   enable_vent      ← /mnt/data/vent.conf exists (non-empty)
     *   enable_ha        ← /mnt/data/ha.cfg exists (non-empty)
     * A toonui.cfg from before these keys existed turns the first four on
     * (they used to be always on); Domoticz, Hue and Sonos follow whether
     * their host is set. After first save the cfg keys are authoritative —
     * user flips in Settings → Integrations and toonui restarts to apply. */
    int enable_p1_elec;
    int enable_p1_water;
    int enable_vent;
    int enable_ha;

    /* Domoticz — alternative to HA for lights + blinds (for users who run
     * Domoticz). Talks to its JSON API at domoticz_host ("ip:port"); optional
     * basic-auth user/pass. */
    int  enable_domoticz;
    char domoticz_host[64];
    char domoticz_user[32];
    char domoticz_pass[48];
    int  domoticz_tile_idx1;   /* device idx pinned to tile switch 1 (-1 = none) */
    int  domoticz_tile_idx2;   /* device idx pinned to tile switch 2 (-1 = none) */
    int  reserved_clock_moon;  /* unused (was clock_moon_phase); kept for the plugin ABI */

    /* Philips Hue Bridge (REST API on LAN, port 80) */
    int  hue_enabled;
    char hue_host[64];
    char hue_user[64];

    /* Sonos HTTP API integration (node-sonos-http-api) */
    int  sonos_enabled;
    char sonos_host[64];
    int  sonos_port;
    char sonos_zone[48];

    /* Z-Wave control — gates the Settings → Z-Wave management screen's
     * write actions (include/exclude/on-off/rename). Default 0. A pure toonui
     * setting: it does not touch the stock supportControl flag nor restart
     * hdrv_zwave; reads work either way (screen_zwave.c, zwave.h). */
    int enable_zwave;

    /* Energy data source for the Energy tile.
     *   0 = meteradapter — the Toon's own built-in smart-meter reading via
     *       happ_pwrusage (the official/stock path). Default.
     *   1 = p1 — HomeWizard P1 over the LAN (the homewizard.c poller).
     *   2 = p1esp — ESPHome P1 reader, e.g. a Zuidwijk SlimmeLezer (p1esphome.c).
     *   3 = ha — Home Assistant sensor entities (energy_* below).
     * Per-device: a Toon with a working meteradapter uses 0; a setup that
     * reads the meter via a HomeWizard P1 instead picks 1. */
    int energy_source;
    char p1esp_host[64];        /* ESPHome P1 reader — ip, host or host:port */

    /* HA sensor entities for energy_source == 3. Power is watts, gas m³. */
    char ha_power_entity[64];
    char ha_gas_entity[64];
    /* Solar production. This is deliberately NOT part of energy_source: a P1
     * meter can only see what crosses the meter (i.e. net export), never gross
     * panel production — the house consumes some of its own solar directly. So
     * the solar tile always reads an HA inverter/production sensor (watts), and
     * shows "--" when it isn't configured, rather than quietly mislabelling
     * export as yield. */
    char ha_solar_entity[64];

    /* Energy statistics rates and display mode */
    float rate_elec_kwh;         /* Electricity rate in € per kWh (default 0.30) */
    float rate_gas_m3;           /* Gas rate in € per m3 (default 1.35) */
    int   stats_show_euro;       /* 0 = physical UoM (W, kWh, m3), 1 = Euro (€) */

    /* Boot-picker — when 1, the launcher-spawned `toonui --bootpick`
     * shows a 10 s "freetoon vs stock qt-gui" picker before dispatching.
     * When 0 the picker short-circuits and the launcher boots straight
     * into whatever /mnt/data/ui_choice selects. Default ON so a new
     * user can always escape to the stock UI by tapping a button. */
    int boot_picker_enabled;

    /* Update check — poll GitHub Releases once a day, banner on the
     * home tile when a newer freetoon-lvgl release is available.
     * Default 1; flip to 0 in toonui.cfg to disable the background
     * fetch entirely (no network call, no banner). */
    int update_check_enabled;
    /* Update channel: 0 = stable/official only (/releases/latest, skips prereleases; the
     * default since 1.0.56), 1 = beta/dev (newest release incl. prereleases). */
    int update_channel;

    /* Hide offline tiles on the home screen. Default 0 → tiles for
     * disabled / disconnected integrations stay visible with an
     * "offline" placeholder ("P1 offline" / "HA offline" / "Itho
     * offline"). 1 → those tiles get LV_OBJ_FLAG_HIDDEN so the home
     * screen drops the corresponding rectangles entirely. The user
     * picks one or the other in Settings → Integrations. */
    int hide_offline_tiles;          /* unused since 1.0.37 (only worked on the old fixed layout);
                                      * kept so the fields after it keep their offsets (plugin ABI) */

    /* Tile-reassignment slots (Phase 2 of marketplace). Each holds the id
     * of an installed integration whose tile should replace the matching
     * right-column home tile. Empty = built-in behaviour. See
     * tile_slots.h for the dispatch model. 48 chars matches INTEG_ID_MAX. */
    char tile_slot_energy[48];
    char tile_slot_family[48];
    char tile_slot_vent[48];
    char tile_slot_water[48];
    /* Page-2 (swipe) tile slots — 12 independent assignable positions that
     * render whatever marketplace integration you bind to them. Empty = the
     * "tap to assign" placeholder. */
    char tile_slot_page1[12][48];   /* page-2 slot bindings; must match TILE_SLOT_P1_N */

    /* Auto-rotate, the old single list (page 2, tile 1). No longer used: kept only so the
     * fields after it stay where plugins expect them (see plugin_loader.c). The rotation
     * of every tile is in tile_rot.c, outside this struct; the old config keys are migrated. */
    int  tile_rotate_enabled;
    int  tile_rotate_seconds;
    char tile_rotate_members[256];

    /* Home Assistant — host:port (no scheme), empty = HA disabled. The two
     * presence entities + display names drive the Family tile (e.g. Life360
     * device_trackers). All empty by default so nothing personal ships. */
    char ha_host[64];
    char life360_a_entity[64];
    char life360_a_name[24];
    char life360_b_entity[64];
    char life360_b_name[24];
    char life360_c_entity[64];
    char life360_c_name[24];
    /* Curtain tile — HA cover entity + two optional battery sensors. Empty
     * curtain_entity disables the curtain tile. All empty by default so no
     * personal entity ids ship in the binary. */
    char curtain_entity[64];
    char curtain_bat_a[64];
    char curtain_bat_b[64];
    /* Blinds — second HA cover entity with optional battery sensors. Same
     * shape as the curtain fields above. Empty = blinds tile hidden. */
    char blinds_entity[64];
    char blinds_bat_a[64];
    char blinds_bat_b[64];
    /* Doorbell snapshot — when the HA trigger entity (binary_sensor / input_
     * boolean / event) goes "on", fetch a snapshot of doorbell_camera and show
     * it fullscreen on the Toon for doorbell_seconds. All empty/0 = disabled. */
    char doorbell_entity[64];   /* HA entity that turns "on" when pressed */
    char doorbell_camera[64];   /* HA camera.* entity to snapshot */
    int  doorbell_seconds;      /* how long the snapshot stays up (default 30) */
    /* Optional MJPEG stream for live footage (server-transcoded, e.g. a
     * Frigate/go2rtc resized MJPEG). When set, the overlay plays this stream
     * frame-by-frame instead of a single snapshot. Empty = still snapshot. */
    char doorbell_stream_url[256];

    /* Live video tile (Toon 1 only): hardware MPEG-4/H.264 decode on the
     * i.MX27 VPU via /root/vpu/vpu_stream, shown either direct-to-fb0 (with
     * an LVGL cutout) or as an fb1 graphic-window hardware overlay. Distinct
     * from the doorbell_* snapshot feature above. Cfg keys are video_* with
     * camera_* accepted as aliases (older configs). */
    int  video_enabled;        /* 0/1 — install the Video tile + warm pipeline */
    int  video_size_pct;       /* 25..125 % of video_src_w x video_src_h */
    int  video_src_w;          /* what the sender pushes (default 640) */
    int  video_src_h;          /* (default 480) */
    int  video_x;              /* panel px, or -1 to centre */
    int  video_y;              /* panel px, or -1 to centre */
    int  video_rtp;            /* UDP RTP port for vpu_stream; 0 = legacy TCP 5000 */
    int  video_overlay;        /* 0 = fb0 + cutout; 1 = fb1 FG hardware overlay */

    /* LAN hosts for the optional integrations + healthcheck probes. All
     * empty by default so no personal network topology ships in the binary;
     * a probe/poller is simply skipped when its host is empty. "ip" or
     * "ip:port" / hostname, no scheme. */
    char p1_elec_host[64];     /* HomeWizard P1 electricity meter */
    char p1_water_host[64];    /* HomeWizard P1 water meter */
    char vent_host[64];        /* Itho NRG-WiFi ventilation unit */
    char efanlamp_host[64];    /* ESPHome BLE fan+lamp (ld2411-ble-fanlamp), native API */
    char efanlamp_psk[64];     /* base64-encoded 32-byte Noise PSK for ESPHome native API */
    char opnsense_host[64];    /* router, for the "router offline" healthcheck */

    /* Auto-update — when on, the update checker installs a newer release
     * automatically around auto_update_hour (local), with a Toon banner. */
    int  auto_update_enabled;
    int  auto_update_hour;     /* 0..23, default 2 (≈02:00) */

    /* Newsreader — built-in RSS ticker above the forecast on the home screen.
     * Tapping a headline shows a QR to open the article on your phone. */
    int  news_enabled;
    char news_rss_url[640];    /* one or more RSS feed URLs, newline-separated */
    int  news_scroll_speed;   /* ticker scroll speed, px/sec (0 → default 30) */

    /* Calendar — upcoming-events agenda. Two optional sources, merged + sorted:
     *  - calendar_ha_entity: a Home Assistant calendar.* entity (REST, Bearer)
     *  - calendar_ics_url:   a public/private .ics URL (CalDAV/Google/etc.)
     * Either or both; empty disables that source. */
    int  calendar_enabled;
    char calendar_ha_entity[64];
    char calendar_ics_url[1024];  /* one or more ICS URLs, newline-separated */
    int  calendar_notify_enabled;    /* 0/1 — pop a notification before a timed event starts */
    int  calendar_notify_lead_min;   /* minutes before the start to notify (default 15) */

    /* Animation Overlay Engine (Oepi-Loepi style animations) */
    int  anim_enabled;               /* 1 = animation engine enabled (default 1) */
    int  anim_birthday_enabled;      /* 1 = celebrate birthdays from Agenda with balloons (default 1) */
    int  anim_seasonal_enabled;      /* 1 = auto seasonal triggers: Sint, New Year, snow (default 1) */
    int  anim_dim_enabled;           /* 1 = allow animations to remain visible in dim mode (default 0) */
    int  anim_duration_sec;          /* animation display duration in seconds (default 25) */
    int  home_theme;                 /* 0 = freetoon dark dashboard, 1 = stock light tile-carousel */
    int  home_light_mode;            /* 0 = dark tiles (default), 1 = light tiles for freetoon dashboard */
    char stock_tiles[200];           /* stock-theme carousel layout: comma-sep tile keys per slot */
    int  stock_big_indoor;           /* stock theme: 1 = big readout is indoor temp, 0 = setpoint */


    /* Active layout preset name (empty = the default toonui_layout.cfg). Named
     * presets live at <data>/toonui_layout_<name>.cfg; switching writes the name
     * here so it's restored on the next boot. */
    char active_layout[24];

    /* Client mode — this Toon is a "slave" that mirrors a master Toon over
     * its PWA HTTP API instead of talking to local HCB daemons. When 1, all
     * local integrations (BoxTalk, P1, meteradapter, weather, waste, vent,
     * HA, Domoticz, MQTT) are skipped; client_link.c streams the master's
     * /api/state/stream into toon_state and routes setpoint/program/curtain
     * control back to the master. The slave connects ONLY to master_host. */
    int  client_mode;
    char master_host[64];   /* master Toon IP/host, no scheme (PWA port 10081) */

    /* PWA web-interface login (browser-facing).
     *
     * Enabled by default — a freshly-installed Toon shouldn't expose the full
     * thermostat + curtain + schedule UI on the LAN with no gate. First visit
     * after enable is redirected to /set-password to mint a password; until
     * that's done the rest of the routes return 302 → /set-password (no
     * silent "anyone in" window).
     *
     * pwa_login_pass is plaintext to match the rest of the cfg (mqtt_pass,
     * vnc_pass). The threat model is "stop the neighbour or kid from poking
     * the UI", not "an attacker reading /mnt/data/toonui.cfg" — root on the
     * Toon already gives them everything. */
    int  pwa_login_enabled;   /* 0/1 — gate the web UI behind login (default 1) */
    char pwa_login_user[32];  /* default "admin" */
    char pwa_login_pass[32];  /* default "" — empty forces /set-password */

    /* On-device PIN — gates anything the user might tap by accident or that
     * a household member shouldn't change unsupervised:
     *  - Opening Settings (any setting change)
     *  - Comfort/Home/Sleep/Away preset taps (home + dim screens)
     *  - Temperature +/- setpoint adjustments
     *  - Schedule mode toggle (auto ↔ manual)
     *
     * Default OFF — opt-in. When pin_enabled but pin_code is empty, the
     * gate behaves as if disabled (no point asking for a PIN nobody set).
     * Stored plaintext (UI PIN, not a security boundary). */
    int  pin_enabled;
    char pin_code[8];         /* 4-6 numeric chars; empty = effectively off */

    /* Custom NILM appliance signatures — user-named step-change patterns.
     * Each entry covers a watt-delta range [lo, hi) and a display name.
     * Stored as nilm_sig_N=Name,lo,hi in toonui.cfg (N = 0-based index). */
#define NILM_CUSTOM_MAX 12
    char  nilm_sig_name[NILM_CUSTOM_MAX][40];
    float nilm_sig_lo  [NILM_CUSTOM_MAX];
    float nilm_sig_hi  [NILM_CUSTOM_MAX];
    int   nilm_sig_count;

    /* Philips Hue room/zone controlled by the home "Hue" tile (bridge group
     * id; "" = all lamps). Appended at the end: plugins read settings_t by
     * declared offsets, so new fields go here (see plugin_abi.h). */
    char  hue_tile_group[16];

    /* Built-in Telegram bot (telegram.c) — ToonBot replacement. Approved
     * chats live in <data>/toonui_telegram_chats.txt, not here. */
    int   telegram_enabled;      /* 0/1 — long-poll the Bot API */
    char  telegram_token[64];    /* BotFather token "123456:ABC-..." */
    int   telegram_alerts;       /* TG_ALERT_* bitmask (default all) */

    /* Client mode: the master's web login (Settings > Webtoegang on the
     * master), used when the master has one. */
    char  master_web_user[32];
    char  master_web_pass[32];

    /* oepi-loepi's ToonWater ESP sensor ("ip" or "ip:port", serves
     * /water.html). When set, the water meter (enable_p1_water) reads it
     * instead of the HomeWizard HWE-WTR. */
    char  toonwater_host[64];

    /* Opt-in: install marketplace app updates at auto_update_hour (needs
     * update_check_enabled; app_updates.c). */
    int   auto_update_apps;
    /* The release the user skipped on the Update screen ("6.3.0"); empty = none. It only
     * hides that exact release: a newer one is offered again (update_modal.c). */
    char  update_skipped_version[32];

    /* HomeWizard kWh meter (HWE-KWH1/3, SDM230/630-wifi), IPv4 address. Meant
     * for the PV inverter: when set it feeds the Solar tile (energy.c). */
    char  hw_kwh_host[24];
    /* Second kWh meter, for a second PV system (e.g. east + west on separate
     * inverters). Its production is added to the first one. */
    char  hw_kwh2_host[24];
    /* HomeWizard Energy Sockets (HWE-SKT): name + IPv4 each, shown with
     * on/off + watts on the Devices screen. Empty host = slot unused. */
#define HW_SOCKET_MAX 4
    char  hw_socket_name[HW_SOCKET_MAX][24];
    char  hw_socket_host[HW_SOCKET_MAX][24];

    /* NEW FIELDS GO HERE, AT THE END. Marketplace plugins (.so) read this
     * struct directly; a field inserted in the middle moves every field after
     * it and the loader then refuses those plugins ("app is not compatible").
     * 1.0.12 did exactly that with dim_elec_max_kwh (Sonos, Stocks refused).
     * plugin_loader.c checks the exported offsets at compile time. */
    int dim_elec_max_kwh;     /* 5..100 kWh — full scale for electricity day total bar (default 15) */
    int dim_thin_font;        /* 1 = dim clock + indoor/outdoor temp in the original thin
                                 Montserrat Regular (same size); 0 = Bold (default) */
    int   dyn_elec;           /* 1 = dynamic electricity contract: hourly EnergyZero day-ahead prices (#44)
                                 (was dyn_tariff, which covered both; same slot) */
    float dyn_elec_surcharge; /* EUR per kWh incl. VAT on top of market x 1.21 (mark-up + energy tax) */
    float dyn_gas_surcharge;  /* EUR per m3 incl. VAT on top of market x 1.21 */
    int   dyn_gas;            /* 1 = dynamic gas contract: EnergyZero gas-day prices */
    /* Athom Homey Pro (2023) local Web API (BACKLOG #28). The API key lives
     * in /mnt/data/homey.key (0600), not here. */
    int  enable_homey;
    char homey_host[64];      /* "ip[:port]" or http(s)://... */
    /* The two switches on the Verlichting home tile: "dz:<idx>",
     * "ha:<entity_id>", "hy:<homey id>", "zw:<uuid>", "" (empty) or "auto"
     * (default: the old Domoticz T1/T2 + HA Home + Z-Wave rule). See
     * tile_lights.h. */
    char tile_light1[72];
    char tile_light2[72];
    /* Places 3..8 of the Verlichting tile (shown when the tile is big
     * enough): same refs, "" = empty, never "auto". */
    char tile_light3[72];
    char tile_light4[72];
    char tile_light5[72];
    char tile_light6[72];
    char tile_light7[72];
    char tile_light8[72];
    int  dim_fc_min;          /* 1 = dim forecast shows day and night temperature ("14°/6°") */
    /* Boiler on another Toon (boiler_remote.c): this Toon decides when to
     * heat, the Toon at host (wired to the boiler) is set to boiler_remote_on
     * or _off (centi-degrees, 3000 / 600 like Thermostat+'s Local mode). */
    char boiler_remote_host[64];
    int  boiler_remote_on;
    int  boiler_remote_off;
    /* HA lifetime solar production sensor (kWh / Wh / MWh). When set, the
     * Zon statistics count its increase instead of integrating the watts of
     * ha_solar_entity (no energy lost over gaps); the W sensor stays for the
     * live tiles. */
    char ha_solar_total_entity[64];
    /* Homey flows tile (tile_flows.h): "auto" or one flow id per place,
     * comma-separated (8 places x 39 chars + commas). */
    char tile_flows[336];
    /* Integratie tiles on the home page and the dim Integratie block
     * (tile_slots.h TILE_SLOT_HOME_0.. / TILE_SLOT_DIM): integration ids. */
    char tile_slot_home[4][48];
    char tile_slot_dim[48];
    /* Energie tile: show the NILM step label ("~120 W ON") for 10 s after a
     * jump in power. Off by default: unlabelled it reads as a mystery value. */
    int  energy_nilm_label;
    /* Ventilation tile via Homey (vent_homey.c): a plain fan switched by two
     * relays (e.g. a Shelly Plus 2PM in switch mode) that Homey knows. */
    int  vent_homey;          /* 1 = the ventilation tile drives these relays */
    char vent_hy_r1[40];      /* Homey device id of relay 1 ("" = none) */
    char vent_hy_r2[40];      /* Homey device id of relay 2 */
    int  vent_hy_low;         /* relays on for "Laag": bit 0 = relay 1, bit 1 = relay 2 */
    int  vent_hy_high;        /* relays on for "Hoog" */
    /* Page 3 of the home screen (custom layout): integration ids of its
     * slot tiles (tile_slots.h TILE_SLOT_P3_0..); must match TILE_SLOT_P3_N. */
    char tile_slot_page3[12][48];
    /* Integratie tiles bound to "local:ext" (tile_ext.c): per slot
     * "ha:<entity_id>" or "dz:<idx>"; must match TILE_SLOT_COUNT. */
    char tile_slot_ext[33][96];
    /* Ventilation via Homey: the on/off capability of relay 1 / 2 ("" =
     * "onoff"; "onoff.1" etc. for one channel of a multi-channel device). */
    char vent_hy_c1[24];
    char vent_hy_c2[24];
    /* WiFi QR tile (tile_wifiqr.c): mode 0 = the Toon's own network
     * (/qmf/config/config_hcb_netcon.xml), 1 = the network below (a guest
     * network). sec: 0 WPA/WPA2/WPA3, 1 WEP, 2 none. */
    int  wifiqr_mode;
    char wifiqr_ssid[64];
    char wifiqr_pass[64];
    int  wifiqr_sec;
    int  wifiqr_hidden;
    /* "Dim scherm altijd uit": dimming always switches the screen off
     * (black, backlight 0) - never the dim screen, in every program. The
     * name is from 1.0.24, when it meant "also in Thuis"; kept for the cfg
     * key, the web API and the plugin ABI. dim_sleep_away_black does the
     * same for Slapen / Weg only. */
    int  dim_home_black;
    /* Water tile: 0 = meter reading (m3), 1 = today's usage (litres). */
    int    water_tile_mode;
    /* Added to the water meter's total wherever the reading is shown, so it
     * matches the physical meter. Set by typing the meter reading in
     * Instellingen; display only (hcb_rrd keeps the raw counter). m3. */
    double water_offset_m3;
    /* Notifications from outside (#102, notify_ext.c): on/off, the token
     * POST /api/notify needs, and quiet hours (from == to: none) in which
     * only "urgent" wakes a dark screen. */
    int  notify_enabled;
    char notify_token[40];
    int  notify_quiet_from;
    int  notify_quiet_to;
    /* the weather place (weather_location) on the dim screen, 0/1 */
    int  show_dim_place;
    /* Radar map (radar_view.c) on the home tile (LT_RADAR) and the dim block
     * (DB_RADAR): 0 = still (the "now" frame), 1 = animated, 2 = animated
     * only when rain is expected within 2 hours. */
    int  radar_tile_mode;
    int  radar_dim_mode;
    /* Domoticz: also list hidden devices (a name starting with '$', hidden
     * in Domoticz's own lists but used on a room plan), shown without the
     * '$'. 0/1, default 0. */
    int  domoticz_show_hidden;
    /* Camera 1: opens the doorbell overlay by hand (its tile, LT_CAMERA). First
     * this HA entity is run to start the camera's stream (a Eufy doorbell
     * only streams when asked): automation.* is triggered, script.* /
     * scene.* turned on, button.* pressed. "" = only open the overlay. */
    char doorbell_start[64];

    /* Quick thermostat actions (thermo_quick.c). Unix times, 0 = not active;
     * kept here so a UI restart still ends them on time. */
    int   boost_until;              /* Boost +1 °C ends */
    int   boost_target_centi;       /* the setpoint the boost set */
    int   boost_prev_centi;         /* the setpoint before the boost */
    int   boost_prev_mode;          /* program_state before: PROG_MANUAL / PROG_LOCKEDBASE / ... */
    int   boost_prev_preset;        /* active_state before (the held preset) */
    int   holiday_until;            /* holiday (Away, held) ends, programme resumes */
    int   holiday_prev_mode;        /* program_state before: PROG_MANUAL = manual Away,
                                     * then back to holiday_prev_centi */
    int   holiday_prev_centi;

    /* Dim screen clock and room temperature: 0 = the colon / decimal point
     * stays in the middle (no sideways shift when digits change), 1 = the
     * ink of the digits is centred, the "°" hangs outside it (user request). */
    int   dim_center_width;

    /* Agenda: a coloured bar per calendar (only shown with 2+ calendars),
     * and per calendar a colour / name from the /agenda page:
     * "<feed>=<RRGGBB>|<name>;..." (feed 0 = HA, 1..8 = the iCal links). */
    int   calendar_colors;
    char  calendar_feed_style[256];

    /* Notification sounds (sound.h), ReToon only: Instellingen > Geluid is
     * shown only when sound_available(). Master switch default off. Per kind
     * on/off (inbox messages, notification cards, doorbell), volume 0..100
     * (toon-sound -v), quiet hours from..to in whole hours (from == to: none)
     * and whether urgent cards and the doorbell sound in the quiet hours. */
    int   sound_enabled;
    int   sound_messages;
    int   sound_notify;
    int   sound_doorbell;
    int   sound_volume;
    int   sound_quiet;
    int   sound_quiet_from;
    int   sound_quiet_to;
    int   sound_quiet_urgent;
    /* Bluetooth LE sensors (blesens.h; ReToon on a Toon 2): listen on/off
     * (off by default), and the picked sensors:
     * "<AABBCCDDEEFF>,<name>,<press>,<double>,<long>;..." */
    int   ble_enabled;
    char  ble_sensors[512];
    /* Ketel via Toon, boiler side (boiler_remote.c): the IPv4 address of the room Toon whose
     * heartbeats may drive this Toon's boiler. Required on ReToon; on stock only checked when
     * set. Empty = none. */
    char  boiler_remote_sender[64];
    /* Ketel via Toon, the Inschakelen switch of its window. -1 = never saved from the window (an old setup:
     * on when an IP is set), 0 off, 1 on. Off keeps the IPs and setpoints. */
    int   boiler_remote_enabled;
    /* The role chosen in the window: -1 not chosen yet (taken from the IPs), 0 room Toon, 1 boiler Toon. */
    int   boiler_remote_role;
    /* Weather icons move a little (wxicon.c): rain falls, the sun turns (default 1). */
    int   weather_anim_enabled;
    /* Colour theme for all screens (theme.h): 0 = Blauw (the classic dark blue),
     * 1 = Licht, 2 = Donker (graphite), 3 = Kleurrijk (deep purple, coloured tiles).
     * home_light_mode stays 1 for Licht and 0 for the other three, so plugins and
     * code that only know light/dark keep working. */
    int   ui_theme;
    /* 1 = the dim screen in the theme's colours too (background, and each block on a
     * tile as on the home screen; Kleurrijk: each in its own colour). 0 = black (default).
     * Not for Licht: the dim screen's text is light. */
    int   dim_theme;
    /* Statistieken, Uren view of Elektriciteit / Zon: 1 = the 24 hours as
     * 5-minute power in a filled curve (stats_curve.c), 0 = the 24 hourly
     * bars (default). The Lijn button sets it. */
    int   stats_line;
    /* 1 = answer the original software's HTTP calls on :10081 (/happ_thermstat,
     * /hcb_config, /hdrv_zwave, /hcb_rrd; stock_api.c) without login, for LAN
     * callers only, so tools such as the Domoticz Toon plugin keep working on
     * ReToon. 0 = off (default). Instellingen > Webtoegang. */
    int   stock_api;
    /* The Energiestroom tile's EV charger (tile_eflow.c): "ha:<entity_id>" or "dz:<idx>",
     * "" = none. Chosen on its full page (the HA / Domoticz picker, tile_ext entry
     * TILE_EXT_EFLOW). */
    char  eflow_ev[96];
    /* The Energiestroom tile's home battery: its power and (optional) charge level in %, both
     * "ha:<entity_id>" / "dz:<idx>" like eflow_ev ("" = none; tile_ext TILE_EXT_EBAT / _ESOC).
     * eflow_bat_inv: 0 = a positive power is discharging (to the house), 1 = charging. */
    char  eflow_bat[96];
    char  eflow_soc[96];
    int   eflow_bat_inv;
    /* VNC (Instellingen > Systeem > VNC): 1 = "Vereis wachtwoord" is off, x11vnc runs without a password;
     * the stored vnc_pass is kept. -1 = not in toonui.cfg yet: follows vnc_pass (empty = off). */
    int   vnc_pass_off;
    /* Colour theme (ui_theme) from before the home screen was switched to the old Toon style, which
     * needs Licht; put back when the user switches back to the tile style. -1 = nothing to put back. */
    int   ui_theme_before_stock;
    /* Size of the electricity connection as the most it can deliver, in watts (phases x 230 V x amps:
     * 5750 .. 55200). Full scale of the power bars and gauges (energy_full_w()). 0 = not chosen yet:
     * counts as 1x35 A (8050 W) and shows nothing selected until a button is tapped. */
    int   elec_max_w;
    /* Quiet hours of the notifications from outside on or off, with the times kept while it is off.
     * -1 = not set yet: on when notify_quiet_from differs from notify_quiet_to (the old meaning). */
    int   notify_quiet_on;
    /* The dim screen shows the inbox envelope (top right, with the unread count) while there is
     * something unread; a tap wakes the Toon and opens the inbox. 1 = on (default). */
    int   dim_inbox_icon;
    /* HA electricity import counters for energy_source == 3 (kWh / Wh / MWh,
     * like ha_solar_total_entity): t1 = low (dal), t2 = normal. When set,
     * energy_rrd.c writes elec_quantity_lt / _nt history from them. Appended
     * at the end: plugins rely on the offsets of the fields above. */
    char ha_elec_t1_entity[64];
    char ha_elec_t2_entity[64];
    /* Integratie tiles (tile_ext): a colour by the on/off state of the device, one character per
     * tile slot (0..32): 0 = none, 1 = on is red / off is green (a garage door that is open),
     * 2 = on is green / off is red. "" = none anywhere. */
    char tile_ext_color[36];
    /* The dim screen's Integratie block shows the device only while it is on (a door that is
     * open); empty otherwise. 0 = always (default). */
    int  dim_integ_only_on;
    /* The gas day total at a full bar (dim screen, Scherm > Schalen), in m³: 3..30 (default 5).
     * Appended at the end: plugins rely on the offsets of the fields above. */
    int  dim_gas_max_m3;
    /* The power at a full "stroom nu" bar (dim screen, Energie tile bars), in watts: 2000..6000, or
     * 0 = the connection (elec_max_w), the default. A lower value makes ordinary use show: a 2200 W
     * fryer on 3000 W turns the bar orange. energy_bar_full_w(). Appended at the end (plugin ABI). */
    int  dim_power_full_w;
    /* The dim screen's Integratie blocks 2..4 (tile slots TILE_SLOT_DIM2.., tile_slots.h), as block 1 has
     * tile_slot_dim, tile_slot_ext[TILE_SLOT_DIM], its digit in tile_ext_color and dim_integ_only_on.
     * Index 0 = block 2. Keys tile_slot_dim_2..4, tile_slot_ext_33..35, tile_ext_color_dim (a digit per
     * block), dim_integ_only_on_2..4. Appended at the end: plugins rely on the offsets above. */
    char tile_slot_dim_more[3][48];
    char tile_slot_ext_more[3][96];
    char tile_ext_color_dim[4];
    int  dim_integ_only_on_more[3];
    /* The energy source per value (Settings > Stroom en gas, settings_meters.c): 0 = automatic, follow
     * energy_source; 1 + energy_source's number = always that source (1 meter adapter, 2 HomeWizard
     * P1, 3 ESPHome P1, 4 Home Assistant). Read through energy_loggers.h. Appended at the end. */
    int  src_power;             /* power now and elec_flow */
    int  src_elec;              /* the electricity counters and their history */
    int  src_gas;               /* the gas counter, gas_flow and their history */
    /* Settings > Water: which water meter is read. -1 = not chosen in the window yet: it follows the
     * older fields (a ToonWater host wins, then enable_p1_water with p1_water_host); 0 = automatic (the
     * meter adapter or Eneco when the Toon finds one); 1 = HomeWizard water meter; 2 = ToonWater sensor.
     * The IP of the source that is not chosen is kept. water_choice() in homewizard.c. Appended at the
     * end (plugin ABI). */
    int  water_src;
    /* Settings > Stroom en gas: when a counter (electricity or gas) last moved to another meter (time_t, 0 = never).
     * For some nights after it the Toon looks at the charts for a jump (energy_check.c). Appended at the end. */
    long energy_switch_at;
    /* Settings > Scherm > Uiterlijk > Kleur temperatuur: the colour of the big thermostat temperature
     * (home tile, dim block) and of the Weer nu temperature (home tile, dim block). 0 = the standard
     * colour (the theme's), else 0x1000000 | 0xRRGGBB. theme_pick() in theme.h. Appended at the end. */
    int  temp_color;
    int  wx_temp_color;
    /* Settings > Scherm > Verbruik > Energie-tegel: 1 = the hour bars of today behind the watts on the
     * home Energy tile (tile_energy.c), 0 = none. Appended at the end. */
    int  energy_tile_bars;
    /* Thermostaat > "Vandaag/morgen als..." (thermo_quick.c): from dayas_from to dayas_until (unix time,
     * local midnights or now) the program of dayas_day is held, preset by preset; 0 = off. Appended at the end. */
    int  dayas_from;
    int  dayas_until;
    /* Which day's program it follows: 0 = Monday .. 6 = Sunday (only meaningful while dayas_until is set). */
    int  dayas_day;
    /* Settings > Scherm > Verbruik > Energie-tegel: 1 = today's own use of the house and the solar production under
     * the watts on the home Energy tile (tile_energy.c, day_totals.h), 0 = not. Appended at the end. */
    int  energy_tile_totals;
    /* Settings > Meldingen > Sluipverbruik: 1 = a message in Berichten when the house starts to use more at night
     * (stats_night.c), 0 = not. night_told_day: the night of the last one (a day number, 0 = never); night_told_w: what
     * was normal then in W (0 = the message is gone). Appended at the end. */
    int  night_check;
    int  night_told_day;
    int  night_told_w;

    /* The cameras (camera.h, BACKLOG 154). Camera 1 is the doorbell's: doorbell_camera, doorbell_stream_url and
     * doorbell_start above; [k - 1] here is camera k + 1. cam_tile_*[k]: the picture on its home tile. */
    char cam_name[4][24];
    char cam_entity[3][64];
    char cam_url[3][256];
    char cam_start[3][64];
    int  cam_tile_secs[4];      /* a new picture every so many seconds while the tile is on show; 0 = only the icon */
    int  cam_tile_start[4];     /* 1 = also run the start entity for the tile (not for a camera on a battery) */

    /* A new version on the home screen (screen_home.c): 1 = the green bar, and the Update screen opens once by itself;
     * 0 = only a red number on the gear. */
    int  update_banner;

    /* Settings > Zon: the solar sources that do NOT count for the Zon tile (their switch 'Telt mee' is off), one bit per
     * source (SOLAR_SRC_* in energy.h). 0 = all count, as before. The source is still read; it is only left out of the
     * sum (energy_solar_w(), solar_rrd.c). Appended at the end. */
    int  solar_off;

    /* Settings > Apps > Waste, tab "Mijn bakken": the kinds of waste that are not shown, by their name in the calendar,
     * separated by '|' (waste_kinds.h). A kind that is not in here is shown, so a new one is never missed. */
    char waste_hidden[256];
    /* Settings > Weergave > Scherm > Dimscherm: the photo behind the dim screen (wallpaper.h): "" none, "own" the user's
     * own photo, else its id in the gallery. dim_wall_light: how light it stays, 0 dark, 1 normal, 2 light. */
    char dim_wall[32];
    char dim_wall_name[40];      /* its name, for the settings window */
    int  dim_wall_light;
    /* another photo from sunset to sunrise: the switch, and that photo (the same kinds of values; "" none: black) */
    int  dim_wall_eve_on;
    char dim_wall_eve[32];
    char dim_wall_eve_name[40];
    /* several photos in turn: [0] by day, [1] after sunset. The list holds at most 10 of the same ids, with commas;
     * dim_wall_every: minutes per photo (15, 60, 1440), for both. */
    int  dim_wall_rot[2];
    char dim_wall_list[2][340];
    int  dim_wall_every;
    /* Home pages 4 and 5: their Integratie tiles (tile slots 36..47 and 48..59, tile_slots.h
     * TILE_SLOT_P4_0 / _P5_0), as tile_slot_page3, tile_slot_ext and tile_ext_color have them for the
     * other pages. Keys tile_slot_p4_<n>, tile_slot_p5_<n>, tile_slot_ext_36..59, tile_ext_color_p45. */
    char tile_slot_page45[24][48];
    char tile_slot_ext_p45[24][96];
    char tile_ext_color_p45[28];
    /* Settings > Info > Ontwikkelaar (devoverlay.c): numbers and a touch dot on every screen. All 0 = as before.
     * Appended at the end (plugin ABI). */
    int  dev_cpu;       /* 1 = show the processor load */
    int  dev_mem;       /* 1 = show the memory in use */
    int  dev_fps;       /* 1 = show the drawn frames per second */
    int  dev_touch;     /* 1 = a dot where the screen is touched */
    /* The switch of the Ontwikkelaar window. 0 (the default): the options are hidden and none of them is in force;
     * switching it off switches them all off. */
    int  dev_enabled;
    /* A message in Berichten when a month is over and its report is ready (month_note.c): 1 = on (the default).
     * month_told: the month of the last one (yyyymm), 0 = none yet. Appended at the end (plugin ABI). */
    int  month_note;
    int  month_told;
    /* One change of the temperature by hand (-, + and the ring), in tenths of a degree: 1, 5 (the default) or 10.
     * Read it with thermostat_step(). Appended at the end (plugin ABI). */
    int  setpoint_step;
    /* The line for a normal day on the day bars of the dim screen (day_avg.h): 1 = show it, 0 = off (the default).
     * Appended at the end (plugin ABI). */
    int  dim_avg_mark;
} settings_t;

#define FORECAST_AUTO   0
#define FORECAST_HOURLY 1
#define FORECAST_DAILY  2


extern settings_t settings;

void settings_load(void);
void settings_save(void);
/* 1 when toonui.cfg still had custom_layout_enabled=0 (Toon 2 on the old fixed home layout,
 * removed in 1.0.37): the home screen migrates the layout once (layout_migrate_legacy) and
 * saves, which drops the old key. */
extern int settings_legacy_layout;
void vnc_apply_state(int enabled);

/* Strip control chars (<0x20) from a string in place — keeps user-entered
 * values from corrupting the cfg or injecting newlines. */
void settings_sanitize_str(char * s);
/* Weather Lat/Lon typed the wrong way round (lat ~2-8, lon ~49-56): swaps
 * the two strings back and returns 1, else 0. */
#include <stddef.h>
int settings_coords_unswap(char * lat, size_t latsz, char * lon, size_t lonsz);

#endif
