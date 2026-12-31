/* backup.c - see backup.h. */
#include "backup.h"
#include <dirent.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

static int exists(const char * root, const char * path) {
    char b[512];
    snprintf(b, sizeof b, "%s%s", root, path);
    return access(b, F_OK) == 0;
}

static void put(FILE * out, int * n, const char * path) {
    fprintf(out, "%s\n", path + 1);                  /* without the leading '/' */
    (*n)++;
}

static int put_if(FILE * out, int * n, const char * root, const char * path) {
    if (!exists(root, path)) return 0;
    put(out, n, path);
    return 1;
}

/* A file in /mnt/data that holds settings or data: by its extension. */
static int data_file(const char * name) {
    static const char * const EXT[] = { ".cfg", ".conf", ".json", ".ids", ".ics", ".dat", ".bin", ".map" };
    size_t l = strlen(name);
    for (unsigned i = 0; i < sizeof EXT / sizeof EXT[0]; i++) {
        size_t e = strlen(EXT[i]);
        if (l > e && !strcmp(name + l - e, EXT[i])) return 1;
    }
    return 0;
}

int backup_write_list(FILE * out, const char * root, int retoon) {
    int n = 0;
    if (!root) root = "";
    /* FreeToon and the ToonStore apps (both systems): settings, layouts, history, messages, schedules */
    char dir[512];
    snprintf(dir, sizeof dir, "%s/mnt/data", root);
    DIR * d = opendir(dir);
    if (d) {
        struct dirent * e;
        while ((e = readdir(d)) != NULL) {
            if (e->d_name[0] == '.' || !data_file(e->d_name)) continue;
            char p[300];
            snprintf(p, sizeof p, "/mnt/data/%s", e->d_name);
            put(out, &n, p);
        }
        closedir(d);
    }
    static const char * const MORE[] = {
        "/mnt/data/ui_choice", "/mnt/data/toonui_inbox.txt", "/mnt/data/toonui_telegram_chats.txt",
        "/mnt/data/toonui_app_updates_seen", "/mnt/data/freetoon_hist", "/mnt/data/integrations-data",
        "/mnt/data/tsc", "/mnt/data/freetoon_wall",
    };
    for (unsigned i = 0; i < sizeof MORE / sizeof MORE[0]; i++) put_if(out, &n, root, MORE[i]);
    if (retoon) {
        /* ReToon: its own settings (thermostat program, WiFi, Z-Wave keys, SSH and web keys), and the
         * Eneco data it took over */
        static const char * const RT[] = { "/mnt/data/toon-os/config", "/mnt/data/system",
                                           "/mnt/data/qmf/config", "/mnt/data/qmf/var" };
        for (unsigned i = 0; i < sizeof RT / sizeof RT[0]; i++) put_if(out, &n, root, RT[i]);
    } else {
        /* Eneco: the history (hcb_rrd) and Eneco's settings. /qmf/config and /qmf/var are links into
         * /mnt/data/qmf, and tar stores a link, not what it points at: the real place first. */
        if (!put_if(out, &n, root, "/mnt/data/qmf/config")) put_if(out, &n, root, "/qmf/config");
        if (!put_if(out, &n, root, "/mnt/data/qmf/var/hcb_rrd")) put_if(out, &n, root, "/qmf/var/hcb_rrd");
    }
    return n;
}

/* ---- HTTP Basic ---- */

static int b64v(int c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

/* base64 to bytes (NUL-terminated); -1 on bad input or no room */
static int b64_decode(const char * in, char * out, size_t n) {
    size_t o = 0;
    unsigned acc = 0;
    int bits = 0;
    for (; *in && *in != '='; in++) {
        int v = b64v((unsigned char)*in);
        if (v < 0) return -1;
        acc = (acc << 6) | (unsigned)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (o + 1 >= n) return -1;
            out[o++] = (char)((acc >> bits) & 0xff);
        }
    }
    out[o] = 0;
    return (int)o;
}

static int same(const char * a, const char * b) {    /* no early exit */
    size_t la = strlen(a), lb = strlen(b);
    unsigned d = (unsigned)(la ^ lb);
    for (size_t i = 0; i < la && i < lb; i++) d |= (unsigned)(a[i] ^ b[i]);
    return d == 0;
}

int backup_basic_auth_ok(const char * header_value, const char * user, const char * pass) {
    if (!header_value || !pass || !pass[0]) return 0;
    while (*header_value == ' ') header_value++;
    if (strncasecmp(header_value, "Basic ", 6)) return 0;
    header_value += 6;
    while (*header_value == ' ') header_value++;
    char dec[200];
    if (b64_decode(header_value, dec, sizeof dec) < 0) return 0;
    char * colon = strchr(dec, ':');
    if (!colon) return 0;
    *colon = 0;
    int ok_user = same(dec, user ? user : "");
    int ok_pass = same(colon + 1, pass);
    return ok_user & ok_pass;
}
