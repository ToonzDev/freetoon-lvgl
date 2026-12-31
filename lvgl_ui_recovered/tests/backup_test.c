/* Host test for backup.c: what a backup holds on ReToon and on Eneco, and the HTTP Basic check.
 *   make -C src test-backup */
#include "../src/backup.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

static char g_root[256];

static void mk(const char * rel, int dir) {
    char p[512], cmd[600];
    snprintf(p, sizeof p, "%s%s", g_root, rel);
    if (dir) { snprintf(cmd, sizeof cmd, "mkdir -p '%s'", p); if (system(cmd)) {} return; }
    char d[512]; snprintf(d, sizeof d, "%s", p);
    char * s = strrchr(d, '/'); if (s) { *s = 0; snprintf(cmd, sizeof cmd, "mkdir -p '%s'", d); if (system(cmd)) {} }
    FILE * f = fopen(p, "w"); if (f) { fputs("x", f); fclose(f); }
}

/* the list for this root, as one string with a line per path */
static void list(int retoon, char * out, size_t n, int * count) {
    char tmp[300];
    snprintf(tmp, sizeof tmp, "%s/list.txt", g_root);
    FILE * f = fopen(tmp, "w");
    *count = backup_write_list(f, g_root, retoon);
    fclose(f);
    f = fopen(tmp, "r");
    size_t r = fread(out, 1, n - 1, f);
    out[r] = 0;
    fclose(f);
}

static int has(const char * l, const char * line) {
    char want[300];
    snprintf(want, sizeof want, "%s\n", line);
    const char * p = l;
    while ((p = strstr(p, want)) != NULL) {
        if (p == l || p[-1] == '\n') return 1;
        p++;
    }
    return 0;
}

int main(void) {
    snprintf(g_root, sizeof g_root, "/tmp/backup_test_%d", (int)getpid());
    /* a Toon's /mnt/data with settings, history, programs and ReToon's files */
    mk("/mnt/data/toonui.cfg", 0);
    mk("/mnt/data/toonui_layout.cfg", 0);
    mk("/mnt/data/ha.cfg", 0);
    mk("/mnt/data/freetoon_msgs.json", 0);
    mk("/mnt/data/freetoon_airhist.bin", 0);
    mk("/mnt/data/toonui_prices.dat", 0);
    mk("/mnt/data/wastedates.ics", 0);
    mk("/mnt/data/integrations-catalog.ids", 0);
    mk("/mnt/data/ui_choice", 0);
    mk("/mnt/data/toonui_inbox.txt", 0);
    mk("/mnt/data/freetoon_hist/elec_flow.fth", 0);
    mk("/mnt/data/tsc/app.cfg", 0);
    mk("/mnt/data/freetoon_wall/own.jpg", 0);
    mk("/mnt/data/toonui", 0);                       /* programs: not in it */
    mk("/mnt/data/toonui.prev", 0);
    mk("/mnt/data/wastefetch", 0);
    mk("/mnt/data/switch_to_freetoon.log", 0);
    mk("/mnt/data/toon-os/config/thermostat.json", 0);
    mk("/mnt/data/toon-os/rootfs.squashfs", 0);
    mk("/mnt/data/system/etc", 1);
    mk("/mnt/data/qmf/config/config_happ_thermstat.xml", 0);
    mk("/mnt/data/qmf/var/hcb_rrd/elec_flow/x.rra", 0);
    mk("/mnt/data/qmf/log/big.log", 0);

    char l[8192];
    int n;
    list(1, l, sizeof l, &n);                        /* ReToon */
    CHECK(has(l, "mnt/data/toonui.cfg") && has(l, "mnt/data/toonui_layout.cfg") && has(l, "mnt/data/ha.cfg"));
    CHECK(has(l, "mnt/data/freetoon_msgs.json") && has(l, "mnt/data/freetoon_airhist.bin"));
    CHECK(has(l, "mnt/data/toonui_prices.dat") && has(l, "mnt/data/wastedates.ics") && has(l, "mnt/data/integrations-catalog.ids"));
    CHECK(has(l, "mnt/data/ui_choice") && has(l, "mnt/data/toonui_inbox.txt"));
    CHECK(has(l, "mnt/data/freetoon_hist") && has(l, "mnt/data/tsc"));
    CHECK(has(l, "mnt/data/freetoon_wall"));
    CHECK(has(l, "mnt/data/toon-os/config") && has(l, "mnt/data/system"));
    CHECK(has(l, "mnt/data/qmf/config") && has(l, "mnt/data/qmf/var"));
    CHECK(!strstr(l, "mnt/data/toonui\n") && !strstr(l, "toonui.prev") && !strstr(l, "wastefetch"));
    CHECK(!strstr(l, "rootfs.squashfs") && !strstr(l, "switch_to_freetoon.log") && !strstr(l, "qmf/log"));
    CHECK(!strstr(l, "/mnt/data") && l[0] != '/');   /* relative, for tar -C / */
    CHECK(n == 17);                                  /* 8 data files, 5 named ones, 4 of ReToon */

    list(0, l, sizeof l, &n);                        /* Eneco: hcb_rrd and the qmf config, not ReToon's */
    CHECK(has(l, "mnt/data/qmf/config") && has(l, "mnt/data/qmf/var/hcb_rrd"));
    CHECK(!has(l, "mnt/data/qmf/var") && !strstr(l, "toon-os") && !has(l, "mnt/data/system"));
    CHECK(has(l, "mnt/data/toonui.cfg") && has(l, "mnt/data/freetoon_hist"));

    /* nothing there: an empty list, no crash */
    char empty[300];
    snprintf(empty, sizeof empty, "%s/nothing", g_root);
    FILE * f = fopen("/dev/null", "w");
    CHECK(backup_write_list(f, empty, 1) == 0);
    fclose(f);

    /* HTTP Basic: "admin:geheim" is YWRtaW46Z2VoZWlt */
    CHECK(backup_basic_auth_ok("Basic YWRtaW46Z2VoZWlt", "admin", "geheim"));
    CHECK(backup_basic_auth_ok("basic  YWRtaW46Z2VoZWlt", "admin", "geheim"));
    CHECK(!backup_basic_auth_ok("Basic YWRtaW46Z2VoZWlt", "admin", "geheim2"));
    CHECK(!backup_basic_auth_ok("Basic YWRtaW46Z2VoZWlt", "root", "geheim"));
    CHECK(!backup_basic_auth_ok("Bearer YWRtaW46Z2VoZWlt", "admin", "geheim"));
    CHECK(!backup_basic_auth_ok("Basic !!!!", "admin", "geheim"));
    CHECK(!backup_basic_auth_ok("Basic YWRtaW4=", "admin", ""));     /* no password set: never */
    CHECK(!backup_basic_auth_ok(NULL, "admin", "geheim"));
    CHECK(backup_basic_auth_ok("Basic YWRtaW46OmdlOmhlaW0=", "admin", ":ge:heim"));   /* a ':' in the password */

    char cmd[300];
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", g_root);
    if (system(cmd)) {}
    printf("backup_test: %s (%d failures)\n", fails ? "FAILED" : "ALL OK", fails);
    return fails != 0;
}
