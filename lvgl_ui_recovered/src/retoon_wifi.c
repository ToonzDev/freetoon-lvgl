/* WiFi on ReToon OS: ReToon's /usr/bin/toon-wifi instead of hcb_netcon.
 *
 *   toon-wifi scan                 lines "signal secure ssid", strongest first
 *   toon-wifi link                 ssid=<network>, signal=<dBm>
 *   toon-wifi connect SSID [PASS]  save + connect (it remounts /mnt/data for
 *                                  that itself); exit 0 ok, 1 failed, 2 bad
 *                                  password length
 *
 * The answers are written to netcon_response_buf in the XML the WiFi screens
 * already parse from hcb_netcon (GetWirelessNetworksResponse /
 * GetWirelessNetworkInformationResponse), so the screens need no ReToon
 * code. Every call runs in a worker thread (a scan takes seconds, a connect
 * up to half a minute). There is no "disconnect" in toon-wifi.
 * Tests: RETOON_WIFI_CMD = another program with the same interface. */
#include "boxtalk.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static volatile int g_busy;

static const char * wifi_cmd(void) {
    const char * c = getenv("RETOON_WIFI_CMD");
    return (c && *c) ? c : "/usr/bin/toon-wifi";
}

/* Run toon-wifi with argv (no shell: SSID and password go through as they
 * are) and collect its output. Returns the exit status, -1 on error. */
static int run(char * const argv[], char * out, size_t n) {
    int pfd[2];
    if (pipe(pfd) != 0) return -1;
    pid_t pid = fork();
    if (pid < 0) { close(pfd[0]); close(pfd[1]); return -1; }
    if (pid == 0) {
        dup2(pfd[1], 1);
        close(pfd[0]); close(pfd[1]);
        execv(argv[0], argv);
        _exit(127);
    }
    close(pfd[1]);
    size_t o = 0;
    if (out && n) out[0] = 0;
    for (;;) {
        char tmp[512];
        ssize_t k = read(pfd[0], tmp, sizeof tmp);
        if (k <= 0) break;
        if (out && o + 1 < n) {
            size_t c = (size_t)k < n - 1 - o ? (size_t)k : n - 1 - o;
            memcpy(out + o, tmp, c);
            o += c;
            out[o] = 0;
        }
    }
    close(pfd[0]);
    int st;
    if (waitpid(pid, &st, 0) != pid) return -1;
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

/* text without the characters the screens' simple XML reading would trip on */
static void xml_safe(char * dst, size_t n, const char * s) {
    size_t o = 0;
    for (; *s && o + 1 < n; s++)
        if (*s != '<' && *s != '>' && *s != '&' && (unsigned char)*s >= 0x20) dst[o++] = *s;
    dst[o] = 0;
}

static int quality_of(int dbm) {           /* -100 dBm = 0 %, -50 dBm = 100 % */
    int q = 2 * (dbm + 100);
    return q < 0 ? 0 : q > 100 ? 100 : q;
}

static void deliver(const char * xml) {
    pthread_mutex_lock(&g_mu);
    if (strstr(xml, "GetWirelessNetworksResponse")) {   /* scans have their own slot (wifi_eneco.c) */
        snprintf(netcon_scan_buf, sizeof netcon_scan_buf, "%s", xml);
        netcon_scan_ready = 1;
    } else {
        snprintf(netcon_response_buf, sizeof netcon_response_buf, "%s", xml);
        netcon_response_ready = 1;
    }
    pthread_mutex_unlock(&g_mu);
}

static void status_now(void) {
    char out[512], ssid[96] = "", ip[32] = "";
    int dbm = -100;
    char * argv[] = { (char *)wifi_cmd(), "link", NULL };
    run(argv, out, sizeof out);
    for (char * l = strtok(out, "\n"); l; l = strtok(NULL, "\n")) {
        if (!strncmp(l, "ssid=", 5)) xml_safe(ssid, sizeof ssid, l + 5);
        else if (!strncmp(l, "signal=", 7)) dbm = atoi(l + 7);
    }
    FILE * p = popen("ifconfig wlan0 2>/dev/null", "r");       /* fixed command, no input */
    if (p) {
        char line[160];
        while (fgets(line, sizeof line, p)) {
            char * a = strstr(line, "inet addr:");
            if (a) { sscanf(a + 10, "%31s", ip); break; }
        }
        pclose(p);
    }
    char xml[512];
    snprintf(xml, sizeof xml,
        "<GetWirelessNetworkInformationResponse><SSID>%s</SSID>"
        "<Link_Quality>%d/100</Link_Quality><ipAddress>%s</ipAddress>"
        "</GetWirelessNetworkInformationResponse>",
        ssid, ssid[0] ? quality_of(dbm) : 0, ssid[0] ? ip : "");
    deliver(xml);
}

static void scan_now(void) {
    static char out[8192], xml[12288];
    char * argv[] = { (char *)wifi_cmd(), "scan", NULL };
    run(argv, out, sizeof out);
    size_t o = (size_t)snprintf(xml, sizeof xml, "<GetWirelessNetworksResponse>");
    for (char * l = strtok(out, "\n"); l && o + 300 < sizeof xml; l = strtok(NULL, "\n")) {
        int dbm, secure, k = 0;
        if (sscanf(l, "%d %d %n", &dbm, &secure, &k) < 2 || !l[k]) continue;
        char ssid[96];
        xml_safe(ssid, sizeof ssid, l + k);
        if (!ssid[0]) continue;
        o += (size_t)snprintf(xml + o, sizeof xml - o,
            "<WirelessNetwork><ESSID>%s</ESSID><Quality>%d/100</Quality>"
            "<Signal>%d dBm</Signal><Auth>%s</Auth></WirelessNetwork>",
            ssid, quality_of(dbm), dbm, secure ? "WPA2PSK" : "OPEN");
    }
    snprintf(xml + o, sizeof xml - o, "</GetWirelessNetworksResponse>");
    deliver(xml);
}

typedef struct { int what; char ssid[96]; char key[96]; } job_t;   /* 0 status, 1 scan, 2 connect */

static void * worker(void * arg) {
    job_t * j = arg;
    if (j->what == 1) scan_now();
    else if (j->what == 2) {
        char * argv[] = { (char *)wifi_cmd(), "connect", j->ssid, j->key[0] ? j->key : NULL, NULL };
        int rc = run(argv, NULL, 0);
        fprintf(stderr, "[retoon] WiFi connect: %s\n",
                rc == 0 ? "connected" : rc == 2 ? "bad password length" : "failed, previous network kept");
        status_now();
    } else status_now();
    memset(j->key, 0, sizeof j->key);       /* don't leave the WiFi password in freed heap */
    free(j);
    g_busy = 0;
    return NULL;
}

static int start(int what, const char * ssid, const char * key) {
    if (g_busy) return -1;                  /* one toon-wifi at a time */
    job_t * j = calloc(1, sizeof *j);
    if (!j) return -1;
    j->what = what;
    if (ssid) snprintf(j->ssid, sizeof j->ssid, "%s", ssid);
    if (key)  snprintf(j->key, sizeof j->key, "%s", key);
    g_busy = 1;
    pthread_t t;
    if (pthread_create(&t, NULL, worker, j) != 0) { g_busy = 0; free(j); return -1; }
    pthread_detach(t);
    return 0;
}

int retoon_wifi_get_status(void) { return start(0, NULL, NULL); }
int retoon_wifi_scan(void)       { return start(1, NULL, NULL); }
int retoon_wifi_connect(const char * ssid, const char * key) {
    if (!ssid || !*ssid) return -1;
    return start(2, ssid, key);
}
