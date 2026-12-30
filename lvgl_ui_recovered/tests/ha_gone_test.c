/* Home Assistant goes away, or a sensor becomes "unavailable" (BACKLOG 172): the real client (homeassistant.c, with
 * short times) against a small Home Assistant here. The last watts must not stay for ever; a sensor that does not
 * change must stay; the counters keep their reading. Four scenarios at the same time, a process each.
 * Run: make test-ha-gone in src/. */
#define HA_POLL_S   1
#define HA_PING_S   1
#define HA_SILENT_S 2
#define HA_IO_S     2
#define HA_GONE_S   6
#include "../src/homeassistant.c"
#include <arpa/inet.h>
#include <signal.h>

/* ---- what homeassistant.c uses of the rest of FreeToon ---- */
settings_t settings;
static volatile int t_day = 1;
int is_daytime_now(void) { return t_day; }
void tile_ext_apply_ha(const char * entity_id, const char * json, int ok) { }
int tile_ext_next(int kind, int * it, char * id, size_t n, int only_dirty) { return -1; }
int tile_ext_wants_ha(const char * entity_id) { return 0; }
void camera_ring(void) { }
void camera_worker_start(void) { }
int sound_play(sound_kind_t kind, const char * key) { return 0; }
int notify_show(const char * type, const char * subType, const char * text) { return 0; }
int notify_clear(const char * type, const char * subType) { return 0; }

/* ---- a small Home Assistant ---- */
static int t_port;
static volatile int s_silent;              /* 1 = takes everything, answers nothing (the machine is gone) */
static volatile int s_lfd = -1, s_ws = -1; /* listening socket; the WebSocket after "subscribe" */
static char s_power[24] = "300", s_solar[24] = "800";

/* one frame at a time: an answer to a ping between the two parts of an event would garble it (GitHub, 30 Dec) */
static pthread_mutex_t s_tx = PTHREAD_MUTEX_INITIALIZER;
static void ws_text(int fd, const char * t) {
    unsigned char h[4]; size_t n = strlen(t); int k = 0;
    h[k++] = 0x81;
    if (n < 126) h[k++] = (unsigned char)n; else { h[k++] = 126; h[k++] = n >> 8; h[k++] = n & 255; }
    pthread_mutex_lock(&s_tx);
    if (send(fd, h, k, MSG_NOSIGNAL) < 0 || send(fd, t, n, MSG_NOSIGNAL) < 0) {}
    pthread_mutex_unlock(&s_tx);
}
static int rd(int fd, void * b, size_t n) {
    char * p = b;
    while (n) { ssize_t r = recv(fd, p, n, 0); if (r <= 0) return -1; p += r; n -= (size_t)r; }
    return 0;
}
static const char * state_of(const char * e) {
    return !strcmp(e, "sensor.power") ? s_power : !strcmp(e, "sensor.solar") ? s_solar :
           !strcmp(e, "sensor.gas") ? "1284.5" : NULL;
}
static void * serve(void * a) {
    int fd = (int)(long)a;
    char rq[2048]; size_t n = 0;
    while (n < sizeof rq - 1 && recv(fd, rq + n, 1, 0) == 1) { rq[++n] = 0; if (n > 4 && !strcmp(rq + n - 4, "\r\n\r\n")) break; }
    rq[n] = 0;
    if (s_silent) { sleep(60); close(fd); return NULL; }
    if (strstr(rq, "GET /api/websocket")) {
        const char * up = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\n\r\n";
        if (send(fd, up, strlen(up), MSG_NOSIGNAL) < 0) {}
        ws_text(fd, "{\"type\":\"auth_required\"}");
        for (int m = 0;;) {
            unsigned char h[2], e[2], mask[4]; char b[1024];
            if (rd(fd, h, 2)) break;
            size_t len = h[1] & 0x7f;
            if (len == 126) { if (rd(fd, e, 2)) break; len = e[0] << 8 | e[1]; }
            if (rd(fd, mask, 4) || len > sizeof b || rd(fd, b, len)) break;
            if (s_silent) continue;
            if ((h[0] & 15) == 9) {
                unsigned char pong[2] = { 0x8a, 0 };
                pthread_mutex_lock(&s_tx);
                if (send(fd, pong, 2, MSG_NOSIGNAL) < 0) {}
                pthread_mutex_unlock(&s_tx);
            }
            else if ((h[0] & 15) == 1 && ++m == 1) ws_text(fd, "{\"type\":\"auth_ok\"}");
            else if (m == 2) s_ws = fd;
        }
        if (s_ws == fd) s_ws = -1;
        close(fd);
        return NULL;
    }
    char body[256] = "{\"message\":\"API running.\"}", out[512], ent[64];
    if (sscanf(rq, "GET /api/states/%63s", ent) == 1) {
        const char * s = state_of(ent);
        if (s) snprintf(body, sizeof body, "{\"entity_id\":\"%s\",\"state\":\"%s\",\"attributes\":{}}", ent, s);
        else snprintf(body, sizeof body, "{\"message\":\"Entity not found.\"}");
    }
    snprintf(out, sizeof out, "HTTP/1.1 200 OK\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n%s", strlen(body), body);
    if (send(fd, out, strlen(out), MSG_NOSIGNAL) < 0) {}
    close(fd);
    return NULL;
}
static void * accept_loop(void * a) {
    int l = (int)(long)a;
    for (;;) {
        int fd = accept(l, NULL, NULL);
        if (fd < 0) return NULL;
        pthread_t t;
        if (pthread_create(&t, NULL, serve, (void *)(long)fd) == 0) pthread_detach(t);
    }
}
static void ha_on(void) {
    struct sockaddr_in sa = { .sin_family = AF_INET, .sin_port = htons((unsigned short)t_port) };
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int l = socket(AF_INET, SOCK_STREAM, 0), one = 1;
    setsockopt(l, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    if (bind(l, (struct sockaddr *)&sa, sizeof sa) || listen(l, 16)) { perror("listen"); _exit(3); }
    socklen_t sl = sizeof sa;
    getsockname(l, (struct sockaddr *)&sa, &sl);
    t_port = ntohs(sa.sin_port);
    s_lfd = l;
    pthread_t t;
    if (pthread_create(&t, NULL, accept_loop, (void *)(long)l) == 0) pthread_detach(t);
}
static void ha_off(void) {                 /* stopped: the connection is closed, nothing listens */
    shutdown(s_lfd, SHUT_RDWR); close(s_lfd);
    int w = s_ws; if (w >= 0) shutdown(w, SHUT_RDWR);
}
static void event(const char * ent, char * var, const char * v) {
    char b[512];
    snprintf(var, 24, "%s", v);
    snprintf(b, sizeof b, "{\"type\":\"event\",\"event\":{\"event_type\":\"state_changed\",\"data\":{\"entity_id\":\"%s\","
             "\"old_state\":{\"state\":\"1\"},\"new_state\":{\"entity_id\":\"%s\",\"state\":\"%s\"}}}}", ent, ent, v);
    if (s_ws >= 0) ws_text(s_ws, b);
}
#define POWER(v) event("sensor.power", s_power, v)
#define SOLAR(v) event("sensor.solar", s_solar, v)

/* ---- checks ---- */
static int t_n, t_bad;
static const char * t_name;
static void check(int ok, const char * what) {
    t_n++;
    if (!ok) { t_bad++; printf("FAIL %s: %s (power %d %.0f, solar %d %.0f, gas %d, connected %d)\n", t_name, what, ha_state.have_power,
                      ha_state.energy_power_w, ha_state.have_solar, ha_state.solar_w, ha_state.have_gas, ha_state.connected); }
}
#define UNTIL(cond, s) ({ int _i = 0; while (!(cond) && _i++ < (s) * 10) usleep(100000); (cond); })
/* cond holds the whole time */
#define HOLDS(cond, s) ({ int _i = 0; while ((cond) && _i++ < (s) * 10) usleep(100000); (cond); })
#define HP ha_state.have_power
#define HS ha_state.have_solar
#define W  ha_state.energy_power_w

static void sc_same(void) {                /* a sensor that does not change; a restart of HA; HA stopped */
    check(HOLDS(HP && W == 300 && HS && ha_state.connected, 9), "a power that does not change stays");
    ha_off();
    check(HOLDS(HP && HS, 3), "a short dip: the value stays");
    ha_on();
    check(UNTIL(s_ws >= 0, 8), "connected again");
    check(HP && HS, "still there after a short dip");
    ha_off();
    check(UNTIL(!HP && !HS, 10), "HA stopped: no value");
    check(ha_state.have_gas && ha_state.energy_gas_m3 > 1284, "the gas reading stays");
    snprintf(s_power, sizeof s_power, "455");
    ha_on();
    check(UNTIL(HP && W == 455 && HS, 8), "HA is back: the new value");
}
static void sc_unavailable(void) {
    POWER("412");
    check(UNTIL(W == 412, 2), "an event");
    POWER("unavailable");
    check(HOLDS(HP && W == 412, 4), "unavailable for a moment: stays");
    POWER("500");
    check(UNTIL(W == 500, 2), "a number again");
    check(HOLDS(HP, 7), "and it stays");
    POWER("unknown");
    check(UNTIL(!HP, 9), "unavailable for long: no value");
    check(HS && ha_state.connected, "the other sensor stays");
    POWER("0");
    check(UNTIL(HP && W == 0, 2), "0 W is a value");
}
static void sc_silent(void) {              /* the machine is gone without closing the connection */
    s_silent = 1;
    check(UNTIL(!ha_state.connected, 7), "a silent connection is noticed");
    check(UNTIL(!HP && !HS, 8), "silent: no value");
    check(ha_state.have_gas, "the gas reading stays");
    s_silent = 0;
    check(UNTIL(HP && HS && ha_state.connected, 12), "answers again: the value is back");
}
static void sc_night(void) {
    SOLAR("unavailable");
    check(UNTIL(!HS, 9), "by day an inverter without a value: no value");
    t_day = 0;
    check(UNTIL(HS && ha_state.solar_w == 0, 4), "at night it is 0 W");
    check(HOLDS(HS, 8), "all night");
    SOLAR("35");
    check(UNTIL(ha_state.solar_w == 35, 2), "in the morning the inverter's own value");
    ha_off();
    check(UNTIL(!HS, 11), "HA away at night: no value");
}

int main(void) {
    static const struct { const char * name; void (*fn)(void); } sc[] = {
        { "same", sc_same }, { "unavailable", sc_unavailable }, { "silent", sc_silent }, { "night", sc_night } };
    int bad = 0;
    signal(SIGPIPE, SIG_IGN);
    for (int i = 0; i < 4; i++) {
        fflush(stdout);
        if (fork()) continue;
        t_name = sc[i].name;
        if (!freopen("/dev/null", "w", stderr)) {}
        setenv("HA_SIM_TOKEN", "abc.def", 1);
        ha_on();
        settings.enable_ha = 1;
        snprintf(settings.ha_host, sizeof settings.ha_host, "127.0.0.1:%d", t_port);
        snprintf(settings.ha_power_entity, sizeof settings.ha_power_entity, "sensor.power");
        snprintf(settings.ha_solar_entity, sizeof settings.ha_solar_entity, "sensor.solar");
        snprintf(settings.ha_gas_entity, sizeof settings.ha_gas_entity, "sensor.gas");
        load_token();
        pthread_t t;
        if (pthread_create(&t, NULL, ha_thread, NULL)) _exit(3);
        check(UNTIL(HP && HS && ha_state.have_gas && s_ws >= 0 && ha_state.connected, 8), "the first values");
        if (!t_bad) sc[i].fn();
        printf("%s: %d checks, %d failed\n", t_name, t_n, t_bad);
        fflush(stdout);
        _exit(t_bad ? 1 : 0);
    }
    for (int i = 0, st; i < 4; i++) if (wait(&st) < 0 || !WIFEXITED(st) || WEXITSTATUS(st)) bad = 1;
    printf("ha_gone_test: %s\n", bad ? "FAILED" : "all ok");
    return bad;
}
