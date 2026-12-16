/*
 * domoticz.c — Domoticz client (lights + blinds).
 *
 * Changes are signalled over Domoticz's WebSocket at ws://host/json
 * (subprotocol "domoticz") — NO HTTP polling for the lights. We fetch the
 * device list over HTTP once, open the socket, then re-fetch the list whenever
 * the server pushes a change notification.
 * That keeps us event-driven (a push wakes us) without depending on the exact
 * shape of Domoticz's push payload: any inbound notification simply triggers a
 * fresh getdevices over HTTP (see dz_thread). Connection retry + ping keepalive
 * are connection management, not polling. The one exception: Integratie tiles
 * bound to a Domoticz device are read every minute, for sensors Domoticz does
 * not push.
 *
 * Control (switch/dim/blind) is a fire-and-forget HTTP GET on a detached
 * thread — simple, and the resulting state change comes straight back over the
 * WebSocket as a push.
 */
#define _GNU_SOURCE
#include "domoticz.h"
#include "strutil.h"
#include "tile_ext.h"
#include "http.h"
#include "settings.h"
#include "minijson.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <stdint.h>
#include <unistd.h>
#include <pthread.h>
#include <time.h>
#include <sys/time.h>       /* struct timeval (not implied on Emscripten) */
#include <errno.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>

domoticz_state_t domoticz_state = {0};

/* --------------------------------------------------------------- MD5 (RFC1321)
 * Self-contained, used only to hash the Domoticz login password for the
 * session-login handshake (Domoticz's logincheck expects password=md5(plain)).
 * Verified against the standard test vectors on the host before shipping. */
static void md5_transform(uint32_t st[4], const unsigned char b[64]) {
    static const uint32_t K[64] = {
        0xd76aa478,0xe8c7b756,0x242070db,0xc1bdceee,0xf57c0faf,0x4787c62a,0xa8304613,0xfd469501,
        0x698098d8,0x8b44f7af,0xffff5bb1,0x895cd7be,0x6b901122,0xfd987193,0xa679438e,0x49b40821,
        0xf61e2562,0xc040b340,0x265e5a51,0xe9b6c7aa,0xd62f105d,0x02441453,0xd8a1e681,0xe7d3fbc8,
        0x21e1cde6,0xc33707d6,0xf4d50d87,0x455a14ed,0xa9e3e905,0xfcefa3f8,0x676f02d9,0x8d2a4c8a,
        0xfffa3942,0x8771f681,0x6d9d6122,0xfde5380c,0xa4beea44,0x4bdecfa9,0xf6bb4b60,0xbebfbc70,
        0x289b7ec6,0xeaa127fa,0xd4ef3085,0x04881d05,0xd9d4d039,0xe6db99e5,0x1fa27cf8,0xc4ac5665,
        0xf4292244,0x432aff97,0xab9423a7,0xfc93a039,0x655b59c3,0x8f0ccc92,0xffeff47d,0x85845dd1,
        0x6fa87e4f,0xfe2ce6e0,0xa3014314,0x4e0811a1,0xf7537e82,0xbd3af235,0x2ad7d2bb,0xeb86d391 };
    static const unsigned char S[64] = {
        7,12,17,22,7,12,17,22,7,12,17,22,7,12,17,22, 5,9,14,20,5,9,14,20,5,9,14,20,5,9,14,20,
        4,11,16,23,4,11,16,23,4,11,16,23,4,11,16,23, 6,10,15,21,6,10,15,21,6,10,15,21,6,10,15,21 };
    uint32_t M[16];
    for (int i = 0; i < 16; i++)
        M[i] = (uint32_t)b[i*4] | ((uint32_t)b[i*4+1] << 8) |
               ((uint32_t)b[i*4+2] << 16) | ((uint32_t)b[i*4+3] << 24);
    uint32_t A = st[0], B = st[1], C = st[2], D = st[3];
    for (int i = 0; i < 64; i++) {
        uint32_t F; int g;
        if (i < 16)      { F = (B & C) | (~B & D);        g = i; }
        else if (i < 32) { F = (D & B) | (~D & C);        g = (5*i + 1) & 15; }
        else if (i < 48) { F = B ^ C ^ D;                 g = (3*i + 5) & 15; }
        else             { F = C ^ (B | ~D);              g = (7*i) & 15; }
        F = F + A + K[i] + M[g]; A = D; D = C; C = B;
        B = B + ((F << S[i]) | (F >> (32 - S[i])));
    }
    st[0] += A; st[1] += B; st[2] += C; st[3] += D;
}
static void md5_hex(const char * data, char out[33]) {
    uint32_t st[4] = { 0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476 };
    size_t len = strlen(data), i = 0; uint64_t bitlen = (uint64_t)len * 8;
    unsigned char block[64];
    while (len - i >= 64) { memcpy(block, data + i, 64); md5_transform(st, block); i += 64; }
    size_t rem = len - i; unsigned char tail[128]; memset(tail, 0, sizeof tail);
    memcpy(tail, data + i, rem); tail[rem] = 0x80;
    size_t padlen = (rem < 56) ? 64 : 128;
    for (int j = 0; j < 8; j++) tail[padlen - 8 + j] = (unsigned char)((bitlen >> (8*j)) & 0xff);
    for (size_t off = 0; off < padlen; off += 64) md5_transform(st, tail + off);
    for (int j = 0; j < 4; j++) for (int k = 0; k < 4; k++)
        sprintf(out + (j*4 + k) * 2, "%02x", (st[j] >> (8*k)) & 0xff);
    out[32] = 0;
}

/* --------------------------------------------------------------- session auth
 * Modern Domoticz (2026.x and the default "Login Page" auth mode) ignores HTTP
 * Basic and authenticates via a DMZSID session cookie obtained from logincheck.
 * We keep a curl cookie jar; g_dmzsid mirrors its DMZSID for the WS handshake
 * (the WS upgrade is a raw socket, not curl). HTTP Basic is still sent too, so
 * a Domoticz set to "Basic Authentication" mode keeps working unchanged. */
static pthread_mutex_t g_sess_lock = PTHREAD_MUTEX_INITIALIZER;
static char g_jar[96];      /* curl cookie-jar file path (one fixed file; old per-process jars are removed) */
static char g_dmzsid[96];   /* current DMZSID value, "" if none */

static void session_jar_path(void) {
    if (!g_jar[0]) {
        snprintf(g_jar, sizeof g_jar, "/var/volatile/tmp/.dz_cookies");
        system("rm -f /var/volatile/tmp/.dz_cookies_* 2>/dev/null");
    }
}

/* Percent-encode the base64 reserved chars so the username survives the query
 * string intact (+ would otherwise be read as a space by the server). */
static void url_pct(const char * in, char * out, size_t osz) {
    size_t o = 0;
    for (const char * p = in; *p && o + 3 < osz; p++) {
        if (*p == '+')      { out[o++]='%'; out[o++]='2'; out[o++]='B'; }
        else if (*p == '/') { out[o++]='%'; out[o++]='2'; out[o++]='F'; }
        else if (*p == '=') { out[o++]='%'; out[o++]='3'; out[o++]='D'; }
        else out[o++] = *p;
    }
    out[o] = 0;
}

/* Percent-encode everything but unreserved chars (user / password in a URL). */
static void url_userinfo(const char * in, char * out, size_t osz) {
    size_t o = 0;
    for (const unsigned char * p = (const unsigned char *)in; *p && o + 4 < osz; p++) {
        if (isalnum(*p) || *p == '-' || *p == '.' || *p == '_' || *p == '~') out[o++] = (char)*p;
        else o += (size_t)snprintf(out + o, osz - o, "%%%02X", *p);
    }
    out[o] = 0;
}

/* Build "http://[user:pass@]host/<path>" for the control GETs. host may include
 * a scheme; we normalise to bare host:port. */
static void build_url(char * out, size_t osz, const char * path) {
    const char * host = settings.domoticz_host;
    if (strncmp(host, "http://", 7) == 0)  host += 7;
    else if (strncmp(host, "https://", 8) == 0) host += 8;
    if (settings.domoticz_user[0]) {
        char u[100], pw[200];
        url_userinfo(settings.domoticz_user, u, sizeof u);
        url_userinfo(settings.domoticz_pass, pw, sizeof pw);
        str_printf(out, osz, "http://%s:%s@%s/%s", u, pw, host, path);
    } else
        str_printf(out, osz, "http://%s/%s", host, path);
}

/* With a user set, ask with HTTP Basic first. Domoticz applies Basic as that
 * user even for a client in its "Trusted/Local Networks", while a logincheck
 * from such a client gets no session cookie at all - so the cookie route ran
 * as admin and a Domoticz user limited to a few devices had no effect (seen
 * on Domoticz 2025.2). Remembered per session: a Domoticz that refuses Basic
 * costs one extra request, then the cookie ladder below is used. */
static void parse_host(char * host, size_t hsz, char * port, size_t psz);
static int g_basic = 0;     /* 0 = untried, 1 = works, -1 = refused / not needed */
static int dz_basic(const char * path, char * body, size_t n) {
    if (!settings.domoticz_user[0] || g_basic < 0) return 0;
    /* Domoticz logs every Basic request as a new "Login successful" (Basic
     * gets no session cookie), so use Basic only where it is needed. First a
     * request without any login (not logged by Domoticz): refused means the
     * Toon is not in Domoticz's trusted networks, so the session login below
     * runs as the user and logs in once. Accepted means trusted: a session
     * would run as admin (seen on Domoticz 2025.2: logincheck OK, no cookie),
     * so only Basic makes a limited user work - and each request is logged. */
    if (g_basic == 0) {
        char host[80], port[8], plain[400], st[8] = "";
        parse_host(host, sizeof host, port, sizeof port);
        snprintf(plain, sizeof plain, "http://%s:%s/%s", host, port, path);
        int open = http_fetch(plain, body, n) == 0 && mj_str(body, "status", st, sizeof st) &&
                   strcmp(st, "OK") == 0;
        if (!open) {
            g_basic = -1;
            fprintf(stderr, "[domoticz] login needed: session login as '%s' (Domoticz logs it once)\n",
                    settings.domoticz_user);
            return 0;
        }
        fprintf(stderr, "[domoticz] Toon is in Domoticz's trusted networks: HTTP Basic as '%s' "
                "(Domoticz logs each request as a login)\n", settings.domoticz_user);
    }
    char url[600], st[8] = "";
    build_url(url, sizeof url, path);
    int ok = http_fetch(url, body, n) == 0 && mj_str(body, "status", st, sizeof st) &&
             strcmp(st, "OK") == 0;
    if (g_basic == 0) {
        g_basic = ok ? 1 : -1;
        fprintf(stderr, "[domoticz] HTTP Basic as '%s': %s\n", settings.domoticz_user,
                ok ? "ok" : "refused, using session login");
    }
    return ok;
}

/* Copy the string value of "key" : "value" from a JSON object slice. */
static int jstr(const char * p, const char * end, const char * key, char * out, size_t osz) {
    char needle[40];
    snprintf(needle, sizeof needle, "\"%s\"", key);
    const char * k = strstr(p, needle);
    if (!k || k >= end) { if (osz) out[0] = 0; return 0; }
    k = strchr(k + strlen(needle), ':');
    if (!k || k >= end) { if (osz) out[0] = 0; return 0; }
    k++;
    while (*k == ' ' || *k == '\t') k++;
    if (*k == '"') {
        k++;
        const char * e = strchr(k, '"');
        if (!e || e > end) { if (osz) out[0] = 0; return 0; }
        size_t n = (size_t)(e - k); if (n >= osz) n = osz - 1;
        memcpy(out, k, n); out[n] = 0;
        return 1;
    }
    /* numeric / bool */
    size_t n = 0;
    while (k < end && *k != ',' && *k != '}' && *k != '\r' && *k != '\n' && n + 1 < osz)
        out[n++] = *k++;
    out[n] = 0;
    return n > 0;
}

/* The device objects of a getdevices answer, one at a time: start with
 * dz_first(body), then dz_next() until it returns NULL. Each object comes
 * with its real end (one past its '}'), skipping strings and nested values
 * - a device whose Data or Description holds a '{' or '}' (a text sensor
 * with JSON, common with MQTT) used to throw the old strchr('}') walk off,
 * so later devices went missing from the lists. */
static const char * dz_first(const char * body) {
    const char * a = body ? mj_find(body, "result", NULL) : NULL;
    return (a && *a == '[') ? a + 1 : NULL;
}
static const char * dz_next(const char ** cur, const char ** oend) {
    const char * p = *cur;
    if (!p) return NULL;
    while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t' || *p == ',') p++;
    if (*p != '{') return NULL;                       /* ']' = done, or a cut-off answer */
    int len = 0;
    const char * o = mj_find(p, "", &len);
    if (!o || len <= 0) return NULL;
    *oend = o + len;
    *cur = o + len;
    return o;
}

/* Hidden devices (Instellingen > Domoticz): Domoticz hides a device whose
 * name starts with '$' from its lists, and getdevices leaves them out unless
 * asked with displayhidden=1. They are shown without the '$'. */
/* A setting that changes the list (show hidden): fetch it again at the next
 * wake-up of the poll loop (within 5 s), as after a push. */
static volatile int g_dz_refresh_req = 0;
void domoticz_refresh_soon(void) { g_dz_refresh_req = 1; }

static const char * dz_hidden_q(void) {
    return settings.domoticz_show_hidden ? "&displayhidden=1" : "";
}
static void dz_unhide_name(char * name) {
    if (name[0] == '$') memmove(name, name + 1, strlen(name));
}

static int parse_devices(const char * body) {
    int n = 0;
    if (!strstr(body, "\"result\"")) return -1;
    const char * cur = dz_first(body), * p, * end;
    while (n < DOMOTICZ_MAX_DEV && (p = dz_next(&cur, &end)) != NULL) {
        char idx[16] = "", name[40] = "", stype[32] = "", status[40] = "", level[8] = "";
        jstr(p, end, "idx", idx, sizeof idx);
        jstr(p, end, "Name", name, sizeof name);
        int hidden = name[0] == '$';
        dz_unhide_name(name);
        jstr(p, end, "SwitchType", stype, sizeof stype);
        jstr(p, end, "Status", status, sizeof status);
        jstr(p, end, "Level", level, sizeof level);
        if (idx[0] && name[0]) {
            domoticz_dev_t * d = &domoticz_state.dev[n];
            d->idx = atoi(idx);
            snprintf(d->name, sizeof d->name, "%s", name);
            if (strstr(stype, "Blind"))      d->kind = DZ_BLIND;
            else if (strstr(stype, "Dimmer")) d->kind = DZ_DIMMER;
            else                              d->kind = DZ_SWITCH;
            d->on = !(strcmp(status, "Off") == 0 || strcmp(status, "Closed") == 0 ||
                      strcmp(status, "Stopped") == 0);
            d->level = (d->kind == DZ_SWITCH) ? -1 : atoi(level);
            d->hidden = hidden;
            n++;
        }
    }
    domoticz_state.count = n;
    return 0;
}

/* ---------------------------------------------------------------- WebSocket */

static const char B64[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static void b64enc(const unsigned char * in, int n, char * out) {
    int o = 0;
    for (int i = 0; i < n; i += 3) {
        int v = in[i] << 16;
        if (i + 1 < n) v |= in[i + 1] << 8;
        if (i + 2 < n) v |= in[i + 2];
        out[o++] = B64[(v >> 18) & 63];
        out[o++] = B64[(v >> 12) & 63];
        out[o++] = (i + 1 < n) ? B64[(v >> 6) & 63] : '=';
        out[o++] = (i + 2 < n) ? B64[v & 63] : '=';
    }
    out[o] = 0;
}

/* host[:port] from settings (default Domoticz port 8080). */
static void parse_host(char * host, size_t hsz, char * port, size_t psz) {
    const char * h = settings.domoticz_host;
    if (strncmp(h, "http://", 7) == 0) h += 7;
    else if (strncmp(h, "https://", 8) == 0) h += 8;
    str_copy(host, hsz, h);
    char * slash = strchr(host, '/'); if (slash) *slash = 0;
    char * colon = strrchr(host, ':');
    if (colon) { *colon = 0; snprintf(port, psz, "%s", colon + 1); }
    else snprintf(port, psz, "8080");
}

static int write_n(int fd, const void * buf, size_t n) {
    const char * p = buf; size_t left = n;
    while (left) {
        ssize_t w = send(fd, p, left, MSG_NOSIGNAL);
        if (w <= 0) { if (errno == EINTR) continue; return -1; }
        p += w; left -= (size_t)w;
    }
    return 0;
}
static int read_n(int fd, void * buf, size_t n) {
    char * p = buf; size_t left = n;
    while (left) {
        ssize_t r = recv(fd, p, left, 0);
        if (r == 0) return -1;
        if (r < 0) { if (errno == EINTR) continue; return -1; }
        p += r; left -= (size_t)r;
    }
    return 0;
}

/* Send one masked WebSocket frame (opcode 1=text, 9=ping, 10=pong). */
static int ws_send(int fd, int opcode, const unsigned char * data, size_t len) {
    unsigned char hdr[8]; int h = 0;
    hdr[h++] = (unsigned char)(0x80 | opcode);     /* FIN + opcode */
    if (len < 126) hdr[h++] = (unsigned char)(0x80 | len);
    else if (len < 65536) {
        hdr[h++] = 0x80 | 126;
        hdr[h++] = (unsigned char)((len >> 8) & 0xff);
        hdr[h++] = (unsigned char)(len & 0xff);
    } else return -1;                              /* our frames are tiny */
    unsigned char mask[4];
    for (int i = 0; i < 4; i++) mask[i] = (unsigned char)(rand() & 0xff);
    if (write_n(fd, hdr, h) < 0) return -1;
    if (write_n(fd, mask, 4) < 0) return -1;
    unsigned char tmp[512];
    for (size_t i = 0; i < len; ) {
        size_t chunk = len - i; if (chunk > sizeof tmp) chunk = sizeof tmp;
        for (size_t j = 0; j < chunk; j++) tmp[j] = data[i + j] ^ mask[(i + j) & 3];
        if (write_n(fd, tmp, chunk) < 0) return -1;
        i += chunk;
    }
    return 0;
}

/* Receive one (possibly fragmented) message into buf. Returns payload length,
 * or -1 on error. Replies to pings, ignores pongs, breaks on close. */
static int ws_recv_msg(int fd, char * buf, size_t bufsz) {
    size_t total = 0;
    for (;;) {
        unsigned char h2[2];
        if (read_n(fd, h2, 2) < 0) return -1;
        int fin = h2[0] & 0x80;
        int opcode = h2[0] & 0x0f;
        unsigned long len = h2[1] & 0x7f;          /* server frames are unmasked */
        if (len == 126) {
            unsigned char e[2]; if (read_n(fd, e, 2) < 0) return -1;
            len = ((unsigned long)e[0] << 8) | e[1];
        } else if (len == 127) {
            unsigned char e[8]; if (read_n(fd, e, 8) < 0) return -1;
            len = 0; for (int i = 4; i < 8; i++) len = (len << 8) | e[i];  /* low 32 bits */
        }
        /* read payload into buf (truncating to capacity, draining the rest) */
        size_t room = (total < bufsz - 1) ? bufsz - 1 - total : 0;
        size_t take = (len < room) ? (size_t)len : room;
        if (take && read_n(fd, buf + total, take) < 0) return -1;
        size_t drop = (size_t)len - take;
        while (drop) { char junk[512]; size_t d = drop > sizeof junk ? sizeof junk : drop;
                       if (read_n(fd, junk, d) < 0) return -1;
                       drop -= d; }
        if (opcode == 0x8) return -1;              /* close */
        if (opcode == 0x9) { ws_send(fd, 0xA, (unsigned char *)buf + total, take); continue; }
        if (opcode == 0xA) continue;               /* pong */
        /* text(1) / binary(2) / continuation(0) */
        total += take;
        if (fin) { buf[total] = 0; return (int)total; }
    }
}

/* Open the WS, perform the HTTP upgrade. Returns fd or -1. */
static int ws_connect(void) {
    char host[80], port[8];
    parse_host(host, sizeof host, port, sizeof port);

    struct addrinfo hints = {0}, * res = NULL;
    hints.ai_family = AF_INET; hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, port, &hints, &res) != 0 || !res) return -1;
    int fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (fd < 0) { freeaddrinfo(res); return -1; }
    /* 5 s for the connect and the upgrade handshake. Without it an unreachable
     * host held this thread for the kernel's TCP timeout (~2 min) before the
     * 15 s backoff. Linux applies SO_SNDTIMEO to connect() too. */
    struct timeval tmo = { .tv_sec = 5, .tv_usec = 0 };
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tmo, sizeof tmo);
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tmo, sizeof tmo);
    int rc = connect(fd, res->ai_addr, res->ai_addrlen);
    freeaddrinfo(res);
    if (rc < 0) { close(fd); return -1; }
    int one = 1; setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);

    unsigned char rnd[16];
    FILE * u = fopen("/dev/urandom", "rb");
    if (u) { if (fread(rnd, 1, sizeof rnd, u) != sizeof rnd) { /* fall back */ } fclose(u); }
    for (int i = 0; i < 16; i++) rnd[i] ^= (unsigned char)(rand() & 0xff);
    char key[28]; b64enc(rnd, 16, key);

    /* Auth for either Domoticz mode: the DMZSID session cookie (for the
     * default "Login Page" / 2026.x mode, which ignores Basic) when there is a
     * session, else HTTP Basic (for "Basic Authentication" mode). g_dmzsid is
     * seeded by the http_getdevices()→dz_login() that runs before we connect. */
    char auth[192] = "";   /* "Authorization: Basic " + base64 of up to 99 bytes + CRLF */
    /* Basic only without a session: Domoticz logs every Basic request as a
     * login, so with a cookie it would log one more per (re)connect. */
    if (settings.domoticz_user[0] && !g_dmzsid[0]) {
        char up[100]; snprintf(up, sizeof up, "%s:%s",
                               settings.domoticz_user, settings.domoticz_pass);
        char b[140]; b64enc((unsigned char *)up, (int)strlen(up), b);
        snprintf(auth, sizeof auth, "Authorization: Basic %s\r\n", b);
    }
    char cookie[160] = "";
    if (g_dmzsid[0]) snprintf(cookie, sizeof cookie, "Cookie: DMZSID=%s\r\n", g_dmzsid);
    char req[640];
    int rl = snprintf(req, sizeof req,
        "GET /json HTTP/1.1\r\n"
        "Host: %s:%s\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        "Sec-WebSocket-Key: %s\r\n"
        "Sec-WebSocket-Version: 13\r\n"
        "Sec-WebSocket-Protocol: domoticz\r\n"
        /* Domoticz's cWebem rejects the WS upgrade with 400 unless BOTH the
         * 'domoticz' subprotocol AND an Origin header are present (verified
         * live against Domoticz 2026.1). */
        "Origin: http://%s:%s\r\n"
        "%s%s\r\n", host, port, key, host, port, cookie, auth);
    if (write_n(fd, req, (size_t)rl) < 0) { close(fd); return -1; }

    /* Read response headers up to the blank line. */
    char resp[1024]; size_t got = 0;
    while (got < sizeof resp - 1) {
        ssize_t r = recv(fd, resp + got, 1, 0);
        if (r <= 0) { close(fd); return -1; }
        got += (size_t)r; resp[got] = 0;
        if (got >= 4 && strcmp(resp + got - 4, "\r\n\r\n") == 0) break;
    }
    if (!strstr(resp, " 101")) { close(fd); return -1; }
    /* The push loop waits with select(); its reads block as before. */
    struct timeval none = { 0, 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &none, sizeof none);
    return fd;
}


/* Read the DMZSID value out of the curl Netscape cookie jar into g_dmzsid. */
static void read_dmzsid(void) {
    g_dmzsid[0] = 0;
    FILE * f = fopen(g_jar, "r");
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof line, f)) {
        char * k = strstr(line, "DMZSID");
        if (!k) continue;
        k += 6;
        while (*k == '\t' || *k == ' ') k++;        /* skip to the value field */
        size_t n = 0;
        while (k[n] && k[n] != '\n' && k[n] != '\r' && k[n] != '\t'
               && n + 1 < sizeof g_dmzsid) { g_dmzsid[n] = k[n]; n++; }
        g_dmzsid[n] = 0;
    }
    fclose(f);
    if (strcmp(g_dmzsid, "none") == 0) g_dmzsid[0] = 0;
}

/* Establish a Domoticz session: logincheck with base64(user)+md5(pass) seeds a
 * DMZSID cookie in the jar. Returns 1 if a real session was obtained. No-op
 * (returns 0) when no credentials are configured. */
static int dz_login(void) {
    if (!settings.domoticz_user[0]) return 0;
    session_jar_path();
    char host[80], port[8];
    parse_host(host, sizeof host, port, sizeof port);
    char ub[160];
    b64enc((unsigned char *)settings.domoticz_user, (int)strlen(settings.domoticz_user), ub);
    char ube[256]; url_pct(ub, ube, sizeof ube);
    char pmd5[33]; md5_hex(settings.domoticz_pass, pmd5);
    char url[512];
    snprintf(url, sizeof url,
        "http://%s:%s/json.htm?type=command&param=logincheck&username=%s&password=%s",
        host, port, ube, pmd5);
    pthread_mutex_lock(&g_sess_lock);
    char body[2048];
    if (http_fetch_cookies(url, g_jar, body, sizeof body) == 0) read_dmzsid();
    int ok = g_dmzsid[0] != 0;
    pthread_mutex_unlock(&g_sess_lock);
    return ok;
}

/* With a user set, log in as that user BEFORE the first request. The ladder
 * used to try without a login first: when the Toon's address is in
 * Domoticz's "Local Networks" (no login needed) that already succeeds, as
 * admin, so a Domoticz user with only a few devices never took effect. */
static void dz_ensure_login(void) {
    if (settings.domoticz_user[0] && !g_dmzsid[0]) dz_login();
}

/* Settings changed (host / user / password): forget the session, so the
 * next request logs in again - with the new user, not the old cookie. */
void domoticz_reset_session(void) {
    session_jar_path();
    pthread_mutex_lock(&g_sess_lock);
    remove(g_jar);
    g_dmzsid[0] = 0;
    g_basic = 0;
    pthread_mutex_unlock(&g_sess_lock);
}

/* Fetch the light/blind list and parse it into domoticz_state. Returns 0 on
 * success. This is the DATA path; the WebSocket below is only a change-trigger.
 *
 * Auth is tried in the order that covers every Domoticz config: (0) with a
 * user set and the Toon in Domoticz's trusted networks, HTTP Basic (dz_basic);
 * (1) the session cookie jar, after a login when a user is set — also the
 * right path for an open (no-auth) instance; (2) on failure, (re)login and
 * retry once; (3) finally HTTP Basic embedded in the URL for a Domoticz
 * explicitly set to "Basic Authentication" mode. */
static int http_getdevices(void) {
    char QUERY[128];
    snprintf(QUERY, sizeof QUERY, "json.htm?type=command&param=getdevices&filter=light&used=true&order=Name%s",
             dz_hidden_q());
    char host[80], port[8];
    parse_host(host, sizeof host, port, sizeof port);
    static char body[64 * 1024];
    char url[400];

    if (dz_basic(QUERY, body, sizeof body)) return parse_devices(body);
    session_jar_path();
    dz_ensure_login();
    snprintf(url, sizeof url, "http://%s:%s/%s", host, port, QUERY);
    if (http_fetch_cookies(url, g_jar, body, sizeof body) == 0 && strstr(body, "\"result\""))
        return parse_devices(body);

    if (settings.domoticz_user[0] && dz_login() &&
        http_fetch_cookies(url, g_jar, body, sizeof body) == 0 && strstr(body, "\"result\""))
        return parse_devices(body);

    build_url(url, sizeof url, QUERY);              /* Basic-auth-mode fallback */
    if (http_fetch(url, body, sizeof body) == 0 && strstr(body, "\"result\""))
        return parse_devices(body);
    return -1;
}

/* GET a json.htm query with the same auth ladder as http_getdevices. 0 = a
 * body with "result" or "status" came back. */
static int dz_get(const char * query, char * body, size_t n) {
    char host[80], port[8], url[400];
    parse_host(host, sizeof host, port, sizeof port);
    if (dz_basic(query, body, n)) return 0;
    session_jar_path();
    dz_ensure_login();
    snprintf(url, sizeof url, "http://%s:%s/%s", host, port, query);
    if (http_fetch_cookies(url, g_jar, body, n) == 0 && strstr(body, "\"status\"")) return 0;
    if (settings.domoticz_user[0] && dz_login() &&
        http_fetch_cookies(url, g_jar, body, n) == 0 && strstr(body, "\"status\"")) return 0;
    build_url(url, sizeof url, query);
    if (http_fetch(url, body, n) == 0 && strstr(body, "\"status\"")) return 0;
    return -1;
}

/* One device's getdevices answer (raw JSON), with FreeToon's own Domoticz
 * login - for the Omvormers app's Domoticz source, whose own request has no
 * login (it failed once Domoticz no longer trusted the Toon). Hidden
 * devices ($ name) are included: a solar meter is often hidden. 0 = body. */
int domoticz_get_device(int idx, char * body, size_t n) {
    if (idx <= 0 || !settings.domoticz_host[0]) return -1;
    char q[120];
    snprintf(q, sizeof q, "json.htm?type=command&param=getdevices&rid=%d&displayhidden=1", idx);
    if (dz_get(q, body, n) == 0 && strstr(body, "\"result\"")) return 0;
    snprintf(q, sizeof q, "json.htm?type=devices&rid=%d&displayhidden=1", idx);   /* Domoticz before 2023.2 */
    if (dz_get(q, body, n) == 0 && strstr(body, "\"result\"")) return 0;
    return -1;
}

static int g_dz_list_complete = 1;

/* Add the devices of one getdevices answer to out[] (skipping idx already
 * there). Returns 1 when the answer was complete (its array really ended). */
static int dz_collect(const char * body, dz_item_t * out, int * n, int max, int * seen) {
    const char * cur = dz_first(body), * p, * end;
    if (!cur) {
        /* Domoticz leaves "result" out when a filter matches no device (e.g.
         * no weather devices): {"status":"OK","title":"Devices"}. jsoncpp sorts
         * keys, so "status" comes after "result" - present without "result"
         * means a complete, empty answer, not a cut-off one. */
        char st[8] = "";
        return !mj_find(body, "result", NULL) && mj_str(body, "status", st, sizeof st) &&
               strcmp(st, "OK") == 0;
    }
    while (*n < max && (p = dz_next(&cur, &end)) != NULL) {
        char idx[16] = "";
        (*seen)++;
        if (!mj_str(p, "idx", idx, sizeof idx)) continue;
        int id = (int)strtol(idx, NULL, 10), dup = 0;
        for (int k = 0; k < *n && !dup; k++) dup = out[k].idx == id;
        if (dup) continue;                               /* in two filters (temp + weather) */
        dz_item_t * it = &out[*n];
        it->idx = id;
        if (!mj_str(p, "Name", it->name, sizeof it->name)) it->name[0] = 0;
        dz_unhide_name(it->name);
        if (!mj_str(p, "Type", it->type, sizeof it->type)) it->type[0] = 0;
        if (!mj_str(p, "Data", it->data, sizeof it->data)) it->data[0] = 0;
        if (it->name[0]) (*n)++;
    }
    if (*n >= max) return 1;
    while (cur && (*cur == ' ' || *cur == '\n' || *cur == '\r' || *cur == '\t' || *cur == ',')) cur++;
    return cur && *cur == ']';
}
static int dz_item_cmp(const void * a, const void * b) {
    return strcasecmp(((const dz_item_t *)a)->name, ((const dz_item_t *)b)->name);
}

/* Every used device, for the Integratie-tile picker. Asked per Domoticz
 * filter (lights / switches, temperature, weather, utility - CO2 and other
 * meters are "utility") instead of all at once: on a large installation the
 * single list took longer than curl's 8 s and came back cut off, so the
 * devices at the end were missing (user report: CO2 sensors). Merged and
 * sorted by name here. */
int domoticz_list_all(dz_item_t * out, int max) {
    if (!settings.domoticz_host[0]) return -1;
    static const char * const FILTERS[] = { "light", "temp", "weather", "utility" };
    size_t cap = 768 * 1024;
    char * body = malloc(cap);
    if (!body) return -1;
    int n = 0, seen = 0, answered = 0, complete = 1;
    for (size_t f = 0; f < sizeof FILTERS / sizeof FILTERS[0] && n < max; f++) {
        char q[120];
        snprintf(q, sizeof q, "json.htm?type=command&param=getdevices&filter=%s&used=true&order=Name%s",
                 FILTERS[f], dz_hidden_q());
        if (dz_get(q, body, cap) != 0) { complete = 0; continue; }
        answered++;
        int ok = dz_collect(body, out, &n, max, &seen);
        if (!ok) complete = 0;
        fprintf(stderr, "[domoticz] device list %s: %zu bytes%s\n", FILTERS[f], strlen(body),
                ok ? "" : " - INCOMPLETE (answer cut off)");
    }
    free(body);
    if (!answered) return -1;
    if (n > 1) qsort(out, (size_t)n, sizeof *out, dz_item_cmp);
    g_dz_list_complete = complete;
    fprintf(stderr, "[domoticz] device list: %d devices (%d objects)%s\n",
            n, seen, complete ? "" : " - INCOMPLETE");
    return n;
}
int domoticz_list_complete(void) { return g_dz_list_complete; }

/* Integratie tiles: read each bound device (getdevices&rid=<idx>). */
static pthread_mutex_t g_tile_mtx = PTHREAD_MUTEX_INITIALIZER;
static void dz_poll_tiles(int only_dirty) {
    if (!settings.domoticz_host[0]) return;
    pthread_mutex_lock(&g_tile_mtx);
    int it = 0;
    char id[96];
    while (tile_ext_next(TEXT_DZ, &it, id, sizeof id, only_dirty) >= 0) {
        int idx = (int)strtol(id, NULL, 10);
        static char body[16 * 1024];
        char q[96];
        snprintf(q, sizeof q, "json.htm?type=command&param=getdevices&rid=%d", idx);
        int ok = dz_get(q, body, sizeof body) == 0;
        const char * cur = ok ? dz_first(body) : NULL, * end = NULL;
        const char * o = dz_next(&cur, &end);
        tile_ext_apply_dz(idx, o, end, ok && o && end);
    }
    pthread_mutex_unlock(&g_tile_mtx);
}
static void * dz_tiles_thread(void * arg) { (void)arg; dz_poll_tiles(1); return NULL; }
void domoticz_tiles_refresh_async(void) {
    pthread_t t;
    if (pthread_create(&t, NULL, dz_tiles_thread, NULL) == 0) pthread_detach(t);
}

/* Settings "test connection": run the auth ladder once and report a granular
 * result. `reached` tracks whether any HTTP body came back at all, so we can
 * tell "wrong credentials" (got the server's 401 page) from "host unreachable"
 * (curl returned nothing). */
int domoticz_probe(void) {
    if (!settings.domoticz_host[0]) return DZ_PROBE_NOCONN;
    static const char QUERY[] =
        "json.htm?type=command&param=getdevices&filter=light&used=true&order=Name";
    char host[80], port[8];
    parse_host(host, sizeof host, port, sizeof port);
    static char body[64 * 1024];
    char url[400];
    int reached = 0;

    if (dz_basic(QUERY, body, sizeof body)) { parse_devices(body); return domoticz_state.count; }
    session_jar_path();
    dz_ensure_login();
    snprintf(url, sizeof url, "http://%s:%s/%s", host, port, QUERY);
    if (http_fetch_cookies(url, g_jar, body, sizeof body) == 0) {
        reached = 1;
        if (strstr(body, "\"result\"")) { parse_devices(body); return domoticz_state.count; }
    }
    if (settings.domoticz_user[0] && dz_login() &&
        http_fetch_cookies(url, g_jar, body, sizeof body) == 0) {
        reached = 1;
        if (strstr(body, "\"result\"")) { parse_devices(body); return domoticz_state.count; }
    }
    build_url(url, sizeof url, QUERY);
    if (http_fetch(url, body, sizeof body) == 0) {
        reached = 1;
        if (strstr(body, "\"result\"")) { parse_devices(body); return domoticz_state.count; }
    }
    return reached ? DZ_PROBE_AUTH : DZ_PROBE_NOCONN;
}

static void * dz_thread(void * arg) {
    (void)arg;
    srand((unsigned)time(NULL) ^ (unsigned)getpid());
    static char msg[64 * 1024];
    for (;;) {
        if (!settings.enable_domoticz || !settings.domoticz_host[0]) {
            domoticz_state.connected = 0;
            sleep(5);
            continue;
        }
        /* Seed the device list over HTTP — reliable, and shows devices even if
         * the WebSocket can't connect. */
        if (http_getdevices() == 0) domoticz_state.connected = 1;
        dz_poll_tiles(0);                              /* Integratie tiles */

        /* The WebSocket is purely a push channel: Domoticz broadcasts a frame to
         * all connected clients whenever a device changes. We don't request data
         * over it (Domoticz's WS request/response shape is unreliable) — any
         * inbound frame just triggers a fresh HTTP getdevices. Not a timer poll:
         * we only re-fetch on a push (or on reconnect). */
        int fd = ws_connect();
        if (fd < 0) {
            /* No WS — keep the seeded list; reconnect after a backoff (which
             * re-seeds), so the list still refreshes without a busy poll. */
            domoticz_state.connected = (domoticz_state.count > 0);
            sleep(15);
            continue;
        }
        time_t last_ping = time(NULL), last_fetch = time(NULL), last_tiles = time(NULL);
        /* A push asks for a refresh; refreshes are at most DZ_REFRESH_GAP s
         * apart, and a push inside that gap is remembered, not dropped, so
         * the last change of a burst still shows. (Every refresh is a few
         * requests, and with a user in Domoticz's trusted networks each one
         * is logged there as a login.) */
        enum { DZ_REFRESH_GAP = 5 };
        int pending = 0;
        for (;;) {
            if (g_dz_refresh_req) { g_dz_refresh_req = 0; pending = 1; }   /* a setting changed */
            if (pending && time(NULL) - last_fetch >= DZ_REFRESH_GAP) {
                if (http_getdevices() == 0) domoticz_state.connected = 1;
                dz_poll_tiles(0);
                last_fetch = last_tiles = time(NULL);
                pending = 0;
            }
            fd_set rs; FD_ZERO(&rs); FD_SET(fd, &rs);
            /* 5 s wake-ups: a tile bound just now gets its first value soon;
             * 1 s while a refresh is waiting for its turn */
            struct timeval tv = { .tv_sec = pending ? 1 : 5, .tv_usec = 0 };
            int s = select(fd + 1, &rs, NULL, NULL, &tv);
            if (s < 0) { if (errno == EINTR) continue; break; }
            if (s == 0) {
                if (time(NULL) - last_ping >= 30) {    /* idle → keepalive ping */
                    if (ws_send(fd, 0x9, NULL, 0) < 0) break;
                    last_ping = time(NULL);
                }
                /* tiles: new ones now, all of them every minute (sensors that
                 * Domoticz does not push) */
                int all = time(NULL) - last_tiles >= 60;
                dz_poll_tiles(!all);
                if (all) last_tiles = time(NULL);
                continue;
            }
            int n = ws_recv_msg(fd, msg, sizeof msg);
            if (n < 0) break;
            /* Any push = a Domoticz change → refresh over HTTP (at the top of
             * the loop, at most every DZ_REFRESH_GAP s). */
            pending = 1;
            if (time(NULL) - last_ping > 45) {
                if (ws_send(fd, 0x9, NULL, 0) < 0) break;
                last_ping = time(NULL);
            }
        }
        close(fd);
        sleep(3);                                      /* brief backoff, then reconnect */
    }
    return NULL;
}

/* Once: at boot and from Settings (enable switch / "Save + connect"). dz_thread
 * re-reads the enable flag and host every round, so a second thread is never
 * needed — before this guard every Save added another poller. */
int domoticz_start(void) {
    static volatile int started = 0;
    if (!__sync_bool_compare_and_swap(&started, 0, 1)) return 0;
    pthread_t t;
    if (pthread_create(&t, NULL, dz_thread, NULL) != 0) { started = 0; return -1; }
    pthread_detach(t);
    return 0;
}

/* ---- control (async, HTTP) ---- */
typedef struct { int idx; char cmd[16]; int level; } dz_action_t;

static void * action_thread(void * arg) {
    dz_action_t * a = arg;
    char path[160];
    if (a->cmd[0])
        snprintf(path, sizeof path,
                 "json.htm?type=command&param=switchlight&idx=%d&switchcmd=%s", a->idx, a->cmd);
    else
        snprintf(path, sizeof path,
                 "json.htm?type=command&param=switchlight&idx=%d&switchcmd=Set%%20Level&level=%d",
                 a->idx, a->level);
    char body[1024], url[400];

    /* Same auth ladder as http_getdevices: HTTP Basic when the Toon is in
     * Domoticz's trusted networks, else the session cookie (re-login once on
     * failure), HTTP Basic in the URL as the last resort. */
    char host[80], port[8];
    parse_host(host, sizeof host, port, sizeof port);
    if (dz_basic(path, body, sizeof body)) { free(a); return NULL; }
    session_jar_path();
    dz_ensure_login();
    snprintf(url, sizeof url, "http://%s:%s/%s", host, port, path);
    int ok = http_fetch_cookies(url, g_jar, body, sizeof body) == 0 &&
             strstr(body, "\"status\"");
    if (!ok && settings.domoticz_user[0] && dz_login())
        ok = http_fetch_cookies(url, g_jar, body, sizeof body) == 0 &&
             strstr(body, "\"status\"");
    if (!ok) { build_url(url, sizeof url, path); http_fetch(url, body, sizeof body); }
    free(a);
    return NULL;
}

static void fire(int idx, const char * cmd, int level) {
    dz_action_t * a = calloc(1, sizeof *a);
    if (!a) return;
    a->idx = idx; a->level = level;
    if (cmd) snprintf(a->cmd, sizeof a->cmd, "%s", cmd);
    pthread_t t;
    if (pthread_create(&t, NULL, action_thread, a) == 0) pthread_detach(t);
    else free(a);
}

void domoticz_switch_async(int idx, const char * cmd) { fire(idx, cmd, 0); }
void domoticz_set_selector_async(int idx, int level) { fire(idx, NULL, level < 0 ? 0 : level); }

void domoticz_set_level_async(int idx, int pct) {
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    for (int i = 0; i < domoticz_state.count && i < DOMOTICZ_MAX_DEV; i++)
        if (domoticz_state.dev[i].idx == idx) {
            domoticz_state.dev[i].level = pct;
            domoticz_state.dev[i].on = pct > 0;
        }
    fire(idx, NULL, pct);
}
