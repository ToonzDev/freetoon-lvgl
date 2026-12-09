/* Host test for msg_local.c (backlog #121: messages without happ_usermsg)
 * together with inbox.c and the msgstore.c dispatch, as on ReToon:
 * raise / refresh / remove, the key rule, the size bound, the file (atomic
 * write, reload, escaping, a broken file), inbox_delete with a store that
 * answers at once.  make test-msgs (in src/) */
#include "../src/msg_local.c"   /* the store itself, for its state */
#include "../src/inbox.h"
#include "../src/notify.h"
#include "../src/settings.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* stubs for what inbox.c / msgstore.c / msg_eneco.c need */
settings_t settings;
int healthcheck_internet_down(void) { return 0; }
int platform_is_retoon(void) { return 1; }
const char * boxtalk_our_uuid(void) { return "x"; }
const char * boxtalk_usermsg_uuid(void) { return "y"; }
/* client mode is off in this test (settings.client_mode = 0) */
int client_link_inbox_delete(const char * uuid, const char * type, const char * sub) {
    (void)uuid; (void)type; (void)sub; return -1;
}
static int eneco_sent = 0;
int boxtalk_send_raw_xml(const char * xml) { (void)xml; eneco_sent++; return 0; }

/* a restart: forget the list, load the file again */
static void msg_local_test_reload(void) { g_loaded = 0; msg_local_start(); }

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

static char dir[256], file[300];

static long fsize(const char * p) { struct stat st; return stat(p, &st) == 0 ? (long)st.st_size : -1; }
static void write_file(const char * s) { FILE * f = fopen(file, "w"); fputs(s, f); fclose(f); }
static int find(const char * type, const char * sub) {
    for (int i = 0; i < inbox_count; i++)
        if (!strcmp(inbox_msgs[i].type, type) && !strcmp(inbox_msgs[i].sub_type, sub)) return i;
    return -1;
}

int main(void) {
    snprintf(dir, sizeof dir, "/tmp/msg_local_test.%d", (int)getpid());
    { char c[300]; snprintf(c, sizeof c, "rm -rf %s", dir); if (system(c)) {} }   /* a left-over of an aborted run */
    mkdir(dir, 0700);
    setenv("TOONUI_DATA_DIR", dir, 1);
    snprintf(file, sizeof file, "%s/freetoon_msgs.json", dir);

    /* start without a file: an empty, valid list */
    msgstore_start();
    CHECK(inbox_count == 0);
    CHECK(fsize(file) == -1);              /* nothing written until there is something */

    /* raise two, through notify.h as FreeToon's code does */
    CHECK(notify_show("calendar", "today", "Tandarts om 14:00") == 0);
    CHECK(notify_show("telegram", "imported", "Bericht \"met\" quotes\\ en\nregel") == 0);
    CHECK(inbox_count == 2);
    CHECK(!strcmp(inbox_msgs[0].type, "telegram"));             /* newest first */
    CHECK(!strcmp(inbox_msgs[1].text, "Tandarts om 14:00"));
    CHECK(inbox_unread == 2);
    CHECK(eneco_sent == 0);                                      /* nothing to happ_usermsg */
    CHECK(fsize(file) > 0);
    CHECK(access(file, F_OK) == 0);
    char tmp[320]; snprintf(tmp, sizeof tmp, "%s.tmp", file);
    CHECK(access(tmp, F_OK) != 0);                               /* renamed, no leftovers */

    /* the same text again: no new uuid, stays read */
    char uuid_cal[INBOX_UUID_LEN];
    int i = find("calendar", "today");
    snprintf(uuid_cal, sizeof uuid_cal, "%s", inbox_msgs[i].uuid);
    inbox_mark_read(uuid_cal);
    CHECK(inbox_unread == 1);
    CHECK(notify_show("calendar", "today", "Tandarts om 14:00") == 0);
    i = find("calendar", "today");
    CHECK(i == 1 && !strcmp(inbox_msgs[i].uuid, uuid_cal) && inbox_msgs[i].read);
    CHECK(inbox_unread == 1);

    /* a new text under the same key: replaces it, new uuid, unread, on top */
    CHECK(notify_show("calendar", "today", "Tandarts om 15:00") == 0);
    CHECK(inbox_count == 2);
    i = find("calendar", "today");
    CHECK(i == 0 && strcmp(inbox_msgs[0].uuid, uuid_cal) != 0 && !inbox_msgs[0].read);
    CHECK(!strcmp(inbox_msgs[0].text, "Tandarts om 15:00"));
    CHECK(inbox_unread == 2);

    /* reload from the file (a restart): same list, escaping intact */
    char uuid_tg[INBOX_UUID_LEN];
    snprintf(uuid_tg, sizeof uuid_tg, "%s", inbox_msgs[find("telegram", "imported")].uuid);
    msg_local_test_reload();
    CHECK(inbox_count == 2);
    CHECK(find("telegram", "imported") == 1 && !strcmp(inbox_msgs[1].uuid, uuid_tg));
    CHECK(!strcmp(inbox_msgs[1].text, "Bericht \"met\" quotes\\ en\nregel"));
    {   /* the file itself */
        FILE * f = fopen(file, "r"); char buf[4096]; size_t n = fread(buf, 1, sizeof buf - 1, f); fclose(f); buf[n] = 0;
        CHECK(strstr(buf, "\\\"met\\\"") != NULL);
        CHECK(strstr(buf, "quotes\\\\ en\\nregel") != NULL);
        CHECK(strstr(buf, uuid_tg) != NULL);
    }

    /* notify_clear removes by key */
    CHECK(notify_clear("calendar", "today") == 0);
    CHECK(inbox_count == 1 && find("calendar", "today") < 0);
    CHECK(notify_clear("calendar", "today") == 0);               /* gone already: fine */

    /* inbox_delete (the Inbox screen): the store answers at once; exactly
     * that one goes, no second one with it */
    CHECK(notify_show("system", "a", "A") == 0);
    CHECK(notify_show("system", "b", "B") == 0);
    CHECK(inbox_count == 3);
    char uuid_a[INBOX_UUID_LEN];
    snprintf(uuid_a, sizeof uuid_a, "%s", inbox_msgs[find("system", "a")].uuid);
    inbox_delete(uuid_a);
    CHECK(inbox_count == 2);
    CHECK(find("system", "a") < 0 && find("system", "b") >= 0 && find("telegram", "imported") >= 0);
    /* as the Inbox screen calls it: with a pointer into inbox_msgs[] */
    inbox_delete(inbox_msgs[0].uuid);                            /* system/b, the newest */
    CHECK(inbox_count == 1);
    CHECK(find("system", "b") < 0 && find("telegram", "imported") == 0);

    /* bound: at most INBOX_MAX, the oldest goes */
    for (int k = 0; k < INBOX_MAX + 5; k++) {
        char sub[16], text[32];
        snprintf(sub, sizeof sub, "n%d", k);
        snprintf(text, sizeof text, "nummer %d", k);
        CHECK(notify_show("package", sub, text) == 0);
    }
    CHECK(inbox_count == INBOX_MAX);
    CHECK(find("package", "n0") < 0);                            /* oldest dropped */
    CHECK(find("package", "n36") == 0);
    CHECK(find("telegram", "imported") < 0);

    /* long text: cut below INBOX_TEXT_LEN, at a UTF-8 boundary */
    {
        char longt[700] = "";
        for (int k = 0; k < 150; k++) strcat(longt, "\xc3\xa9\xc3\xa9");   /* 600 bytes of 'é' */
        longt[599] = 0;
        CHECK(notify_show("system", "long", longt) == 0);
        i = find("system", "long");
        size_t L = strlen(inbox_msgs[i].text);
        CHECK(L < INBOX_TEXT_LEN && L % 2 == 0);
        CHECK(((unsigned char)inbox_msgs[i].text[L - 1] & 0xC0) == 0x80);   /* ends on a full char */
    }
    CHECK(fsize(file) < 64 * 1024);

    /* empty key refused */
    CHECK(msgstore_create("", "x", "t") != 0);
    CHECK(msgstore_create("x", "", "t") != 0);

    /* a broken / foreign file on start: no crash, entries without a key skipped */
    write_file("{\"v\":1,\"msgs\":[{\"type\":\"t\",\"subType\":\"s\",\"text\":\"ok\",\"created\":5},"
               "{\"text\":\"no key\"},{\"type\":\"t2\",\"subType\":\"s2\",\"text\":\"caf\\u00e9\"}]}");
    msg_local_test_reload();   /* a restart */
    CHECK(inbox_count == 2);
    CHECK(find("t", "s") >= 0 && inbox_msgs[find("t", "s")].creation_date == 5);
    CHECK(find("t2", "s2") >= 0 && !strcmp(inbox_msgs[find("t2", "s2")].text, "caf\xc3\xa9"));
    CHECK(inbox_msgs[find("t2", "s2")].uuid[0] != 0);           /* uuid made up when missing */

    write_file("not json at all");
    msg_local_test_reload();
    CHECK(inbox_count == 0);

    /* unwritable folder: kept in memory, still 0 */
    setenv("TOONUI_DATA_DIR", "/nonexistent-dir-for-test", 1);
    CHECK(notify_show("system", "ro", "alleen in geheugen") == 0);
    CHECK(find("system", "ro") >= 0);

    char cmd[300]; snprintf(cmd, sizeof cmd, "rm -rf %s", dir); if (system(cmd)) {}
    if (fails) { printf("msg_local_test: %d failure(s)\n", fails); return 1; }
    printf("msg_local_test: all OK\n");
    return 0;
}
