/*
 * settings_mqtt.c - Settings window "MQTT" (broker, test, topic discovery and the topics to
 * subscribe). Moved out of screen_settings.c (#104); the shared window helpers are in
 * settings_internal.h.
 */
#include "screens.h"
#include "strutil.h"
#include "shell_util.h"
#include "boiler_remote.h"
#include "platform.h"
#include "ui_lazy.h"
#include "display.h"
#include "settings.h"
#include "energy.h"   /* water_meter_m3 */
#include "notify_ext.h"
#include "theme.h"
#include "i18n.h"
#include "domoticz.h"
#include "homey.h"
#include "otgw.h"
#include "ventilation.h"
#include "ha_mqtt.h"
#include "video.h"
#include "hue.h"
#include "homeassistant.h"
#include "calendar.h"
#include "weather.h"
#include "backlight.h"
#include "boxtalk.h"
#include "thermostat.h"
#include "wifi.h"
#include "icons.h"
#include "wxicon.h"
#include "tile_slots.h"
#include "tile_ext.h"
#include "tile_wifiqr.h"
#include "pin_modal.h"      /* pin_gate */
#include "homey_parse.h"   /* hy_fold_text */
#include "news.h"
#include "wastecollection.h"
#include "update_check.h"
#include "update_modal.h"
#include "app_updates.h"
#include "homewizard.h"
#include "rrd_repair.h"
#include "anim_overlay.h"
#include "clock_studio.h"
#include "telegram.h"
#include "pwa_server.h"
#include "retoon_bridge.h"   /* retoon_hvac */
#include "retoon_hvac_ui.h"
#include "sound.h"           /* Geluid (ReToon) */
#include "blesens.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <unistd.h>
#include <pthread.h>
#include "client_link.h"   /* client_link_check_master */
#include <sys/stat.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <net/if.h>
#include <stdlib.h>
#include "settings_internal.h"

/* ===================================================================== */
/* MQTT modal: broker creds + Test + Discover + topic-checklist + Apply  */
/* ===================================================================== */
#include "mqtt_client.h"

static lv_obj_t * ta_mqtt_host;
static lv_obj_t * ta_mqtt_port;
static lv_obj_t * ta_mqtt_user;
static lv_obj_t * ta_mqtt_pass;
static lv_obj_t * lbl_mqtt_result;

/* Up to 32 discovered topics; first 16 rendered as checkboxes in the modal.
 * Worker thread fills these; LVGL tick pulls them out and (re-)builds the
 * checkbox column on change. */
#define MQTT_DISC_CAP 32
static char     g_disc_topics[MQTT_DISC_CAP][96];
static int      g_disc_count = 0;
static volatile int g_disc_dirty = 0;
static volatile int g_disc_running = 0;
static volatile int g_test_done = 0;
static char     g_test_result[160] = "";
static pthread_mutex_t g_disc_mtx = PTHREAD_MUTEX_INITIALIZER;

/* Checkboxes for the discovered topics — rebuilt by the tick when dirty. */
static lv_obj_t * cb_topics[16] = {NULL};
static lv_obj_t * lbl_topics[16] = {NULL};
static int        cb_count = 0;
static lv_obj_t * topics_container = NULL;

static int topic_is_subscribed(const char * t) {
    for (int i = 0; i < settings.mqtt_topic_count; i++)
        if (!strcmp(settings.mqtt_topics[i], t)) return 1;
    return 0;
}

typedef struct {
    char host[64];
    char user[32];
    char pass[64];
    int port;
} mqtt_thread_params_t;

static void * mqtt_test_thread(void * arg) {
    mqtt_thread_params_t * p = (mqtt_thread_params_t *)arg;
    char err[128] = "";
    int rc = mqtt_test_connection(p->host, p->port, p->user, p->pass, err, sizeof(err));
    free(p);
    pthread_mutex_lock(&g_disc_mtx);
    snprintf(g_test_result, sizeof(g_test_result), "%s: %s",
             rc == 0 ? "OK" : tr("FOUT", "FAIL"), err);
    g_test_done = 1;
    pthread_mutex_unlock(&g_disc_mtx);
    return NULL;
}

static void on_mqtt_test_click(lv_event_t * e) {
    (void)e;
    lv_label_set_text(lbl_mqtt_result, tr("Verbinding testen...", "Testing connection..."));
    mqtt_thread_params_t * p = malloc(sizeof(*p));
    if (!p) return;
    snprintf(p->host, sizeof(p->host), "%s", lv_textarea_get_text(ta_mqtt_host));
    snprintf(p->user, sizeof(p->user), "%s", lv_textarea_get_text(ta_mqtt_user));
    snprintf(p->pass, sizeof(p->pass), "%s", lv_textarea_get_text(ta_mqtt_pass));
    p->port = atoi(lv_textarea_get_text(ta_mqtt_port));
    pthread_t t;
    if (pthread_create(&t, NULL, mqtt_test_thread, p) == 0) {
        pthread_detach(t);
    } else {
        free(p);
    }
}

static void on_disc_topic(const char * topic, void * arg) {
    (void)arg;
    pthread_mutex_lock(&g_disc_mtx);
    for (int i = 0; i < g_disc_count; i++)
        if (!strcmp(g_disc_topics[i], topic)) { pthread_mutex_unlock(&g_disc_mtx); return; }
    if (g_disc_count < MQTT_DISC_CAP) {
        snprintf(g_disc_topics[g_disc_count], sizeof(g_disc_topics[0]), "%s", topic);
        g_disc_count++;
        g_disc_dirty = 1;
    }
    pthread_mutex_unlock(&g_disc_mtx);
}

static void * mqtt_discover_thread(void * arg) {
    mqtt_thread_params_t * p = (mqtt_thread_params_t *)arg;
    pthread_mutex_lock(&g_disc_mtx);
    g_disc_count = 0; g_disc_dirty = 1;
    pthread_mutex_unlock(&g_disc_mtx);
    /* 5 second scan of "#" is enough to catch retained + a couple of
     * ticks of live traffic on a normal home broker. */
    int n = mqtt_discover_topics(p->host, p->port, p->user, p->pass, "#", 5000,
                                 on_disc_topic, NULL);
    free(p);
    pthread_mutex_lock(&g_disc_mtx);
    snprintf(g_test_result, sizeof(g_test_result),
             n < 0 ? tr("Ontdekken mislukt (controleer inlog/host)", "Discovery failed (check creds/host)")
                   : tr("Ontdekken klaar: %d topic%s gezien", "Discovery done: %d topic%s seen"),
             n, n == 1 ? "" : "s");
    g_test_done = 1;
    g_disc_running = 0;
    pthread_mutex_unlock(&g_disc_mtx);
    return NULL;
}

static void on_mqtt_discover_click(lv_event_t * e) {
    (void)e;
    pthread_mutex_lock(&g_disc_mtx);
    if (g_disc_running) { pthread_mutex_unlock(&g_disc_mtx); return; }
    g_disc_running = 1;
    pthread_mutex_unlock(&g_disc_mtx);
    lv_label_set_text(lbl_mqtt_result, tr("5s op # abonneren...", "Subscribing to # for 5s..."));
    mqtt_thread_params_t * p = malloc(sizeof(*p));
    if (!p) {
        pthread_mutex_lock(&g_disc_mtx);
        g_disc_running = 0;
        pthread_mutex_unlock(&g_disc_mtx);
        return;
    }
    snprintf(p->host, sizeof(p->host), "%s", lv_textarea_get_text(ta_mqtt_host));
    snprintf(p->user, sizeof(p->user), "%s", lv_textarea_get_text(ta_mqtt_user));
    snprintf(p->pass, sizeof(p->pass), "%s", lv_textarea_get_text(ta_mqtt_pass));
    p->port = atoi(lv_textarea_get_text(ta_mqtt_port));
    pthread_t t;
    if (pthread_create(&t, NULL, mqtt_discover_thread, p) == 0) {
        pthread_detach(t);
    } else {
        free(p);
        pthread_mutex_lock(&g_disc_mtx);
        g_disc_running = 0;
        pthread_mutex_unlock(&g_disc_mtx);
    }
}

static void rebuild_topic_checkboxes(void) {
    if (!topics_container) return;
    /* Wipe existing children. */
    lv_obj_clean(topics_container);
    cb_count = 0;
    int n;
    pthread_mutex_lock(&g_disc_mtx);
    n = g_disc_count;
    if (n > 16) n = 16;
    /* Snapshot to a local array so we hold the mutex briefly. */
    char snap[16][96];
    for (int i = 0; i < n; i++)
        snprintf(snap[i], sizeof(snap[0]), "%.*s", (int)sizeof(snap[0]) - 1, g_disc_topics[i]);
    pthread_mutex_unlock(&g_disc_mtx);

    int y = 0;
    for (int i = 0; i < n; i++) {
        lv_obj_t * row = lv_obj_create(topics_container);
        lv_obj_set_size(row, SX(760), SY(36));
        lv_obj_align(row, LV_ALIGN_TOP_LEFT, 0, y);
        lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(row, 0, 0);
        lv_obj_set_style_pad_all(row, 0, 0);
        lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

        cb_topics[i] = lv_checkbox_create(row);
        lv_checkbox_set_text(cb_topics[i], "");
        lv_obj_align(cb_topics[i], LV_ALIGN_LEFT_MID, 0, 0);
        if (topic_is_subscribed(snap[i]))
            lv_obj_add_state(cb_topics[i], LV_STATE_CHECKED);

        lbl_topics[i] = lv_label_create(row);
        lv_obj_set_style_text_color(lbl_topics[i], lv_color_hex(THEME_TEXT_HI), 0);
        lv_obj_set_style_text_font(lbl_topics[i], SF(18), 0);
        lv_label_set_text(lbl_topics[i], snap[i]);
        lv_obj_align(lbl_topics[i], LV_ALIGN_LEFT_MID, SX(36), 0);

        y += 38;
    }
    cb_count = n;
}

static void mqtt_tick(void) {
    if (g_disc_dirty) {
        g_disc_dirty = 0;
        rebuild_topic_checkboxes();
    }
    if (g_test_done) {
        g_test_done = 0;
        char buf[200];
        pthread_mutex_lock(&g_disc_mtx);
        snprintf(buf, sizeof(buf), "%s", g_test_result);
        pthread_mutex_unlock(&g_disc_mtx);
        if (lbl_mqtt_result) lv_label_set_text(lbl_mqtt_result, buf);
    }
}

static void on_mqtt_apply_click(lv_event_t * e) {
    (void)e;
    snprintf(settings.mqtt_host, sizeof(settings.mqtt_host),
             "%s", lv_textarea_get_text(ta_mqtt_host));
    settings.mqtt_port = atoi(lv_textarea_get_text(ta_mqtt_port));
    if (settings.mqtt_port == 0) settings.mqtt_port = 1883;
    snprintf(settings.mqtt_user, sizeof(settings.mqtt_user),
             "%s", lv_textarea_get_text(ta_mqtt_user));
    snprintf(settings.mqtt_pass, sizeof(settings.mqtt_pass),
             "%s", lv_textarea_get_text(ta_mqtt_pass));
    /* Topic list = the currently-checked checkboxes from the discovered
     * list (at most 8: settings.mqtt_topics). If discovery wasn't run,
     * preserve the existing topics so the user doesn't accidentally wipe
     * their config by clicking Apply. */
    if (cb_count > 0) {
        settings.mqtt_topic_count = 0;
        for (int i = 0; i < cb_count && settings.mqtt_topic_count < 8; i++) {
            if (lv_obj_has_state(cb_topics[i], LV_STATE_CHECKED)) {
                snprintf(settings.mqtt_topics[settings.mqtt_topic_count],
                         sizeof(settings.mqtt_topics[0]),
                         "%s", lv_label_get_text(lbl_topics[i]));
                settings.mqtt_topic_count++;
            }
        }
    }
    settings_save();
    /* Also mirror to /mnt/data/mqtt.cfg: the Itho status subscriber
     * (ventilation.c) and the HA discovery push (ha_mqtt.c) read that file.
     * Its format stays "host:user:pass" (older readers take anything after
     * the second ':' as the password, so no port field); both readers take
     * the port from settings.mqtt_port when the host matches. A ':' in the
     * user name would split the line wrongly. */
    FILE * f = fopen("/mnt/data/mqtt.cfg", "w");
    if (f) {
        fprintf(f, "%s:%s:%s\n", settings.mqtt_host, settings.mqtt_user,
                settings.mqtt_pass);
        fclose(f); chmod("/mnt/data/mqtt.cfg", 0600);
    }
    mqtt_client_restart();
    vent_mqtt_reload();        /* reconnect both with the new broker */
    ha_mqtt_reload();
    lv_label_set_text(lbl_mqtt_result,
        tr("Toegepast - abonnee verbindt opnieuw met de nieuwe instellingen.",
           "Applied - subscriber reconnecting with new settings."));
}

static void on_mqtt_enabled_change(lv_event_t * e) {
    settings.mqtt_enabled = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings_save();
    mqtt_client_restart();     /* switching off drops the live session at once */
    vent_mqtt_reload();        /* the Itho status and HA discovery follow the switch too */
    ha_mqtt_reload();
}


void open_mqtt_modal(lv_event_t * e) {
    (void)e;
    lv_obj_t * p = modal_open("MQTT", 760);
    lv_obj_add_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(p, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(p, LV_SCROLLBAR_MODE_AUTO);
    int y = 70;

    /* Enable switch in the header: turns MQTT off entirely (the broker subscriber otherwise always
     * runs whenever a host is configured) and dims the rest of the window. */
    modal_add_enable(tr("Inschakelen", "Enable"), settings.mqtt_enabled, on_mqtt_enabled_change, NULL);

    /* Two blocks side by side (STYLEGUIDE section 9, grouped form): BROKER (host, port) and LOGIN
     * (user, password). Label above each field; the "do it" button is the right-most of its row. */
    const int cw = 382, cg = 12, card_h = 200;
    lv_obj_t * card[2];
    for (int k = 0; k < 2; k++) {
        card[k] = lv_obj_create(p);
        lv_obj_set_size(card[k], SX(cw), SY(card_h));
        lv_obj_align(card[k], LV_ALIGN_TOP_LEFT, SX(4 + k * (cw + cg)), SY(y));
        lv_obj_set_style_bg_color(card[k], lv_color_hex(THEME_ROW_BG), 0);
        lv_obj_set_style_border_width(card[k], 0, 0);
        lv_obj_set_style_radius(card[k], 12, 0);
        lv_obj_set_style_pad_all(card[k], 0, 0);
        lv_obj_clear_flag(card[k], LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_t * hd = lv_label_create(card[k]);
        lv_obj_set_style_text_color(hd, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_obj_set_style_text_font(hd, SF(14), 0);
        lv_label_set_text(hd, k == 0 ? tr("BROKER", "BROKER") : tr("INLOGGEN (OPTIONEEL)", "LOGIN (OPTIONAL)"));
        lv_obj_align(hd, LV_ALIGN_TOP_LEFT, SX(14), SY(10));
    }
    /* label (small, dim) above a text area, both inside a card */
    #define MQ_FIELD(card_, lbl_text, ta_var, ypos, wpx) do {                                         \
        lv_obj_t * lb_ = lv_label_create(card_);                                                      \
        lv_obj_set_style_text_color(lb_, lv_color_hex(THEME_TEXT_DIM), 0);                            \
        lv_obj_set_style_text_font(lb_, SF(14), 0);                                                   \
        lv_label_set_text(lb_, lbl_text);                                                             \
        lv_obj_align(lb_, LV_ALIGN_TOP_LEFT, SX(14), SY(ypos));                                       \
        ta_var = lv_textarea_create(card_);                                                           \
        lv_obj_set_size(ta_var, SX(wpx), SY(44));                                                     \
        lv_obj_align(ta_var, LV_ALIGN_TOP_LEFT, SX(14), SY((ypos) + 26));                             \
        lv_textarea_set_one_line(ta_var, true);                                                       \
    } while (0)
    MQ_FIELD(card[0], tr("Host", "Host"), ta_mqtt_host, 36, cw - 28);
    ta_make_numeric(ta_mqtt_host);
    lv_textarea_set_text(ta_mqtt_host, settings.mqtt_host);
    MQ_FIELD(card[0], tr("Poort", "Port"), ta_mqtt_port, 114, 120);
    ta_make_numeric(ta_mqtt_port);
    char portbuf[8]; snprintf(portbuf, sizeof(portbuf), "%d",
                              settings.mqtt_port ? settings.mqtt_port : 1883);
    lv_textarea_set_text(ta_mqtt_port, portbuf);
    MQ_FIELD(card[1], tr("Gebruiker", "User"), ta_mqtt_user, 36, cw - 28);
    lv_textarea_set_text(ta_mqtt_user, settings.mqtt_user);
    MQ_FIELD(card[1], tr("Wachtwoord", "Password"), ta_mqtt_pass, 114, cw - 28);
    lv_textarea_set_password_mode(ta_mqtt_pass, true);
    lv_textarea_set_text(ta_mqtt_pass, settings.mqtt_pass);
    #undef MQ_FIELD
    y += card_h + 14;

    /* Test / Discover on the left, Apply (the "do it" button) at the right edge */
    lv_obj_t * b_test = lv_btn_create(p);
    lv_obj_set_size(b_test, SX(200), SY(50));
    lv_obj_align(b_test, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    lv_obj_set_style_bg_color(b_test, lv_color_hex(0x2a4060), 0);
    lv_obj_add_event_cb(b_test, on_mqtt_test_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t * bl1 = lv_label_create(b_test);
    lv_label_set_text(bl1, tr("Verbinding testen", "Test connection")); lv_obj_center(bl1);

    lv_obj_t * b_disc = lv_btn_create(p);
    lv_obj_set_size(b_disc, SX(240), SY(50));
    lv_obj_align(b_disc, LV_ALIGN_TOP_LEFT, SX(216), SY(y));
    lv_obj_set_style_bg_color(b_disc, lv_color_hex(0x2a4060), 0);
    lv_obj_add_event_cb(b_disc, on_mqtt_discover_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t * bl2 = lv_label_create(b_disc);
    lv_label_set_text(bl2, tr("Topics ontdekken (5s)", "Discover topics (5s)")); lv_obj_center(bl2);

    lv_obj_t * b_apply = lv_btn_create(p);
    lv_obj_set_size(b_apply, SX(230), SY(50));
    lv_obj_align(b_apply, LV_ALIGN_TOP_LEFT, SX(4 + 2 * cw + cg - 230), SY(y));
    lv_obj_set_style_bg_color(b_apply, lv_color_hex(0xc06030), 0);
    lv_obj_add_event_cb(b_apply, on_mqtt_apply_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t * bl3 = lv_label_create(b_apply);
    lv_label_set_text(bl3, tr("Toepassen + herstart", "Apply + restart")); lv_obj_center(bl3);
    y += 60;

    /* Result line */
    lbl_mqtt_result = lv_label_create(p);
    lv_obj_set_style_text_color(lbl_mqtt_result, lv_color_hex(0xa8c4dc), 0);
    lv_obj_set_style_text_font(lbl_mqtt_result, SF(18), 0);
    lv_obj_set_width(lbl_mqtt_result, SX(770));
    lv_label_set_long_mode(lbl_mqtt_result, LV_LABEL_LONG_WRAP);
    lv_obj_align(lbl_mqtt_result, LV_ALIGN_TOP_LEFT, SX(4), SY(y));   /* design y, as the blocks above */
    lv_label_set_text(lbl_mqtt_result, tr("Klaar. Test de broker of kies Ontdekken.", "Ready. Test the broker or hit Discover."));
    y += 40;

    /* Discovered-topic checklist container — scrollable column */
    topics_container = lv_obj_create(p);
    lv_obj_set_size(topics_container, SX(770), SY(280));
    lv_obj_align(topics_container, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    lv_obj_set_style_bg_opa(topics_container, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(topics_container, 0, 0);
    lv_obj_set_style_pad_all(topics_container, 0, 0);
    cb_count = 0;
    /* Pre-populate the checklist with the currently-subscribed topics so
     * the user sees them before clicking Discover. */
    pthread_mutex_lock(&g_disc_mtx);
    g_disc_count = 0;
    for (int i = 0; i < settings.mqtt_topic_count && i < MQTT_DISC_CAP; i++) {
        if (!settings.mqtt_topics[i][0]) continue;
        snprintf(g_disc_topics[g_disc_count++],
                 sizeof(g_disc_topics[0]), "%s", settings.mqtt_topics[i]);
    }
    g_disc_dirty = 1;
    pthread_mutex_unlock(&g_disc_mtx);

    /* Hook the 1s modal timer so we can pick up async worker results. */
    modal_tick_fn = mqtt_tick;
    modal_timer = lv_timer_create(modal_timer_cb, 500, NULL);
}
