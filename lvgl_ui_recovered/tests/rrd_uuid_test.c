/* rrd_push.c: rrd_logger_uuid(), the name of the history files, and pointing a logger at a device.  make test-rrd-uuid */
#define _GNU_SOURCE
#include "../src/rrd_push.c"

static char sent[8192];
settings_t settings;
int hist_own_only(void) { return 0; }
int boxtalk_set_object_config(const char * x) { snprintf(sent, sizeof sent, "%s", x); return 0; }

static int fails, n;
static void check(int ok, const char * what) { n++; if (!ok) { fails++; printf("FAIL %s\n", what); } }
static void logger(FILE * f, const char * name, const char * uuid, const char * dev) {
    fprintf(f, "<rrdLogger>\n <package>hcb_rrd</package>\n <uuid>%s</uuid>\n <name>%s</name>\n <internalAddress>%s</internalAddress>\n"
               " <deviceUuid>%s</deviceUuid>\n</rrdLogger>\n", uuid, name, name, dev);
}
int main(void) {
    FILE * f = fopen(RRD_CFG_PATH, "w");
    if (!f) return 2;
    fprintf(f, "<Config>\n");
    logger(f, "gas_quantity", "d228a9db-0ba6-40e6-8bcc-894ee93b5feb", "0a6b1125-a96d-4549-a2da-9deb977a780f");
    logger(f, "elec_quantity_nt", "eneco-001-123456:hcb_config_6154C701849", "o-001-123456:hdrv_zwave_61AB");
    logger(f, "bad1", "x'; reboot; '", "a b");
    logger(f, "bad2", "../../etc/x", "a");
    logger(f, "bad3", "", "a");
    logger(f, "bad4", "$(reboot)", "a");
    logger(f, "bad5", "0123456789012345678901234567890123456789012345678901234567890123456789", "a");
    fprintf(f, "</Config>\n");
    fclose(f);
    char u[64] = "";
    check(rrd_logger_uuid("gas_quantity", u, sizeof u) == 0 && !strcmp(u, "d228a9db-0ba6-40e6-8bcc-894ee93b5feb"), "a uuid");
    check(rrd_logger_uuid("elec_quantity_nt", u, sizeof u) == 0 && !strcmp(u, "eneco-001-123456:hcb_config_6154C701849"), "the id of an older Toon 1");
    const char * bad[] = { "bad1", "bad2", "bad3", "bad4", "bad5", "not_there" };
    for (int i = 0; i < 6; i++) check(rrd_logger_uuid(bad[i], u, sizeof u) != 0, bad[i]);
    check(rrd_logger_set_device("elec_quantity_nt", "placeholder") == 0 && strstr(sent, "<deviceUuid>placeholder</deviceUuid>") &&
          strstr(sent, "<uuid>eneco-001-123456:hcb_config_6154C701849</uuid>"), "switched off, with its own id");
    check(rrd_logger_set_device("elec_quantity_nt", "o-001-123456:hdrv_zwave_61AB") == 0, "and back to a device with such an id");
    sent[0] = 0;
    check(rrd_logger_set_device("gas_quantity", "a<b") != 0 && rrd_logger_set_device("gas_quantity", "") != 0 && !sent[0], "no XML in a device");
    unlink(RRD_CFG_PATH);
    printf("rrd_uuid_test: %d checks, %d failed\n", n, fails);
    return fails != 0;
}
