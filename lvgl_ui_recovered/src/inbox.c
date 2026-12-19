/*
 * Inbox model: the list of messages, read state (local, in
 * /mnt/data/toonui_inbox.txt, one UUID per line, as the store has no read
 * flag) and holding back the stock "no internet" notices. The messages
 * themselves come from the message store (msgstore.h: happ_usermsg in
 * msg_eneco.c, or on ReToon FreeToon's own file in msg_local.c), which hands
 * its whole list to inbox_set_all().
 */
#include "inbox.h"
#include "msgstore.h"
#include "healthcheck.h"
#include "settings.h"
#include "client_link.h"      /* a client deletes on its master */
#include "sound.h"            /* a new message: a sound (ReToon) */
#include <ctype.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>

inbox_msg_t     inbox_msgs[INBOX_MAX];
volatile int    inbox_count = 0;
volatile int    inbox_unread = 0;

#define READ_FILE "/mnt/data/toonui_inbox.txt"

/* Read-uuid persistence — small list of UUIDs marked as read.
   Loaded from the file on first use; when the user marks one read it is
   added and the whole file is rewritten (inbox_persist). When full, the
   oldest entry goes (its message is long gone). */
#define READ_LIST_MAX 64
static char read_list[READ_LIST_MAX][INBOX_UUID_LEN];
static int  read_list_n = 0;
static int read_list_loaded = 0;
static pthread_mutex_t read_list_mtx = PTHREAD_MUTEX_INITIALIZER;

static void read_list_append(const char * uuid) {
    if (read_list_n >= READ_LIST_MAX) {
        memmove(read_list[0], read_list[1], (READ_LIST_MAX - 1) * sizeof read_list[0]);
        read_list_n = READ_LIST_MAX - 1;
    }
    snprintf(read_list[read_list_n], INBOX_UUID_LEN, "%s", uuid);
    read_list_n++;
}
static void read_list_load(void) {
    FILE * f = fopen(READ_FILE, "r");
    if (!f) return;
    char line[80];
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (line[0]) read_list_append(line);
    }
    fclose(f);
}

/* read_list_mtx guards the whole list, not only the first load: the UI thread
 * adds to it (inbox_mark_read; a full list shifts every entry) while the store
 * thread reads it (apply_locked). Lock order: g_mtx, then read_list_mtx. */
static int in_read_list_locked(const char * uuid) {
    if (!read_list_loaded) { read_list_load(); read_list_loaded = 1; }   /* no pthread_once: not in the Toons' ABI baseline */
    for (int i = 0; i < read_list_n; i++)
        if (strcmp(read_list[i], uuid) == 0) return 1;
    return 0;
}
static int is_in_read_list(const char * uuid) {
    pthread_mutex_lock(&read_list_mtx);
    int r = in_read_list_locked(uuid);
    pthread_mutex_unlock(&read_list_mtx);
    return r;
}
static void add_to_read_list(const char * uuid) {
    pthread_mutex_lock(&read_list_mtx);
    if (!in_read_list_locked(uuid)) read_list_append(uuid);
    pthread_mutex_unlock(&read_list_mtx);
}

void inbox_persist(void) {
    pthread_mutex_lock(&read_list_mtx);
    FILE * f = fopen(READ_FILE, "w");
    if (f) {
        for (int i = 0; i < read_list_n; i++) fprintf(f, "%s\n", read_list[i]);
        fclose(f);
    }
    pthread_mutex_unlock(&read_list_mtx);
}

/* ---- held messages ---------------------------------------------------------
 * The stock network service hcb_netcon posts "<display> is niet verbonden met
 * internet / de router, bekijk hier de oplossingen" as soon as a few of its
 * own pings fail, and deletes it again when they work. Short hiccups thus put
 * a message in the Inbox that is gone (or wrong) by the time you look. So
 * those wait in g_all[] and only reach inbox_msgs[] once they have been there
 * INBOX_NETCON_HOLD_S and FreeToon's own internet check fails as well. */
static inbox_msg_t     g_all[INBOX_MAX];
static long            g_all_seen[INBOX_MAX];   /* when we first saw that uuid */
static int             g_all_n = 0;
static int             g_all_valid = 0;
static int             g_held_logged = -1;
static pthread_mutex_t g_mtx = PTHREAD_MUTEX_INITIALIZER;

/* Case-insensitive substring (ASCII). */
static int has_ci(const char * hay, const char * needle) {
    size_t nl = strlen(needle);
    for (; *hay; hay++) {
        size_t i = 0;
        while (i < nl && hay[i] && tolower((unsigned char)hay[i]) == tolower((unsigned char)needle[i])) i++;
        if (i == nl) return 1;
    }
    return 0;
}

/* hcb_netcon's "no connection to the internet / router" notice, in any of the
 * languages the firmware ships (nl, en, de, fr, es). */
static int is_netcon_msg(const inbox_msg_t * m) {
    static const char * const pat[] = {
        "niet verbonden met internet", "niet verbonden met de router",
        "not connected to the internet", "not connected to the router",
        "nicht mit dem internet verbunden", "nicht mit dem router verbunden",
        "pas connect", "no est\xc3\xa1 conectado",   /* font-ok: matched, not drawn. fr "n'est pas connecté", es (UTF-8 á) */
    };
    if (has_ci(m->type, "netcon") || has_ci(m->sub_type, "netcon")) return 1;
    for (size_t i = 0; i < sizeof pat / sizeof pat[0]; i++)
        if (has_ci(m->text, pat[i])) return 1;
    return 0;
}

/* Build inbox_msgs[] from g_all[]. Caller holds g_mtx. */
static void apply_locked(void) {
    long now = (long)time(NULL);
    int down = healthcheck_internet_down();
    int n = 0, unread = 0, held = 0;
    for (int i = 0; i < g_all_n && n < INBOX_MAX; i++) {
        if (is_netcon_msg(&g_all[i]) &&
            !(down && now - g_all_seen[i] >= INBOX_NETCON_HOLD_S)) {
            held++;
            continue;
        }
        inbox_msgs[n] = g_all[i];
        inbox_msgs[n].read = is_in_read_list(inbox_msgs[n].uuid);
        if (!inbox_msgs[n].read) unread++;
        n++;
    }
    inbox_count = n;
    inbox_unread = unread;
    /* a client's list is its master's (client_link.c feeds that one) */
    if (!settings.client_mode) sound_inbox_list(0, inbox_msgs, n);
    if (held != g_held_logged) {
        if (held || g_held_logged > 0)
            fprintf(stderr, "[inbox] %d network message(s) of the stock software held back "
                    "(shown after %d min if FreeToon also sees no internet; internet %s)\n",
                    held, INBOX_NETCON_HOLD_S / 60, down ? "down" : "ok");
        g_held_logged = held;
    }
}

void inbox_reapply(void) {
    if (settings.client_mode) return;    /* the master's list comes via client_link */
    pthread_mutex_lock(&g_mtx);
    if (g_all_valid) apply_locked();
    pthread_mutex_unlock(&g_mtx);
}

void inbox_set_all(const inbox_msg_t * parsed, int count) {
    if (count < 0) count = 0;
    if (count > INBOX_MAX) count = INBOX_MAX;
    pthread_mutex_lock(&g_mtx);
    long now = (long)time(NULL);
    static long seen[INBOX_MAX];    /* static: only used under g_mtx */
    for (int i = 0; i < count; i++) {
        seen[i] = now;
        for (int j = 0; j < g_all_n; j++)
            if (parsed[i].uuid[0] && !strcmp(parsed[i].uuid, g_all[j].uuid)) { seen[i] = g_all_seen[j]; break; }
    }
    memcpy(g_all, parsed, sizeof(inbox_msg_t) * (size_t)count);
    memcpy(g_all_seen, seen, sizeof(long) * (size_t)count);
    g_all_n = count;
    g_all_valid = 1;
    apply_locked();
    pthread_mutex_unlock(&g_mtx);
    fprintf(stderr, "[inbox] parsed %d messages, %d unread\n",
            inbox_count, inbox_unread);
}

void inbox_mark_read(const char * uuid) {
    if (!uuid) return;
    add_to_read_list(uuid);
    int unread = 0;
    for (int i = 0; i < inbox_count; i++) {
        if (strcmp(inbox_msgs[i].uuid, uuid) == 0) inbox_msgs[i].read = 1;
        if (!inbox_msgs[i].read) unread++;
    }
    inbox_unread = unread;
    inbox_persist();
}

/* Delete from the message store + drop from the local list at once (the
 * store's new list follows, but the screen should not wait for it). */
void inbox_delete(const char * uuid_in) {
    if (!uuid_in) return;
    /* A copy: callers pass inbox_msgs[i].uuid, which a store that answers at
     * once (msg_local.c) overwrites with the next message's uuid. */
    char uuid[INBOX_UUID_LEN];
    snprintf(uuid, sizeof uuid, "%s", uuid_in);
    /* find message to get its type/subType */
    char type[INBOX_TYPE_LEN] = "";
    char st[INBOX_TYPE_LEN] = "";
    int idx = -1;
    for (int i = 0; i < inbox_count; i++) {
        if (strcmp(inbox_msgs[i].uuid, uuid) == 0) {
            idx = i;
            snprintf(type, sizeof(type), "%s", inbox_msgs[i].type);
            snprintf(st,   sizeof(st),   "%s", inbox_msgs[i].sub_type);
            break;
        }
    }
    if (idx < 0) return;

    /* a client's Inbox is its master's list: delete it there (#121 step 9) */
    if (settings.client_mode) client_link_inbox_delete(uuid, type, st);
    else                      msgstore_delete(type, st, uuid);

    /* local removal now; the store's new list follows */
    pthread_mutex_lock(&g_mtx);
    for (int j = 0; j < g_all_n; j++) {
        if (strcmp(g_all[j].uuid, uuid) == 0) {
            memmove(&g_all[j], &g_all[j + 1], (size_t)(g_all_n - j - 1) * sizeof(inbox_msg_t));
            memmove(&g_all_seen[j], &g_all_seen[j + 1], (size_t)(g_all_n - j - 1) * sizeof(long));
            g_all_n--;
            break;
        }
    }
    pthread_mutex_unlock(&g_mtx);
    /* Find it again: a store that answers at once (msg_local.c) has already
     * handed over the new list, without this message. */
    idx = -1;
    for (int i = 0; i < inbox_count; i++)
        if (strcmp(inbox_msgs[i].uuid, uuid) == 0) { idx = i; break; }
    if (idx >= 0) {
        memmove(&inbox_msgs[idx], &inbox_msgs[idx + 1],
                (inbox_count - idx - 1) * sizeof(inbox_msg_t));
        inbox_count--;
    }
    int unread = 0;
    for (int i = 0; i < inbox_count; i++) if (!inbox_msgs[i].read) unread++;
    inbox_unread = unread;
}
