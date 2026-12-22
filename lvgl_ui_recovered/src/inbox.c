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

/* Client mode: the master's list as client_link.c last handed it over (inbox_set_master). */
static inbox_msg_t     g_master[INBOX_MAX];
static int             g_master_n = 0;
static int             g_master_valid = 0;

/* On a client, which of its own messages join the master's list: the ones FreeToon raises
 * itself (notify_show), not the stock software's own notices about the client's hardware
 * (a client has no boiler; those were never shown on a client). */
static int client_own_type(const inbox_msg_t * m) {
    static const char * const own[] = { "extern", "system", "calendar", "package", "telegram",
                                        "integration", "update" };
    for (size_t i = 0; i < sizeof own / sizeof own[0]; i++) if (!strcmp(m->type, own[i])) return 1;
    return 0;
}
/* the same message as one of the master's: the same uuid, or type + subtype + text (an update
 * notice that both Toons raise) */
static int same_msg(const inbox_msg_t * a, const inbox_msg_t * b) {
    if (a->uuid[0] && !strcmp(a->uuid, b->uuid)) return 1;
    return !strcmp(a->type, b->type) && !strcmp(a->sub_type, b->sub_type) && !strcmp(a->text, b->text);
}

static int newest_first(const void * a, const void * b) {
    long x = ((const inbox_msg_t *)a)->creation_date, y = ((const inbox_msg_t *)b)->creation_date;
    return x < y ? 1 : x > y ? -1 : 0;
}

/* Build inbox_msgs[] from g_all[] (this Toon's store) and, on a client, the master's list:
 * both, newest first. They used to overwrite each other: a notification sent to the client
 * itself was in the Inbox for one sync (~5 s) and then gone. Caller holds g_mtx. */
static void apply_locked(void) {
    static inbox_msg_t tmp[INBOX_MAX * 2];          /* under g_mtx */
    long now = (long)time(NULL);
    int down = healthcheck_internet_down();
    int client = settings.client_mode && g_master_valid;
    int n = 0, unread = 0, held = 0;
    if (client) {
        for (int i = 0; i < g_master_n; i++) {
            tmp[n] = g_master[i];
            tmp[n].read = g_master[i].read || is_in_read_list(g_master[i].uuid);   /* read here: stays read */
            n++;
        }
    }
    int n_master = n;
    for (int i = 0; i < g_all_n; i++) {
        if (is_netcon_msg(&g_all[i]) &&
            !(down && now - g_all_seen[i] >= INBOX_NETCON_HOLD_S)) {
            held++;
            continue;
        }
        if (client && !client_own_type(&g_all[i])) continue;   /* not a FreeToon message */
        int dup = 0;
        for (int k = 0; k < n_master && !dup; k++) dup = same_msg(&tmp[k], &g_all[i]);
        if (dup) continue;
        tmp[n] = g_all[i];
        tmp[n].read = is_in_read_list(tmp[n].uuid);
        n++;
    }
    if (client && n > 1) qsort(tmp, (size_t)n, sizeof tmp[0], newest_first);   /* two lists: one order */
    if (n > INBOX_MAX) n = INBOX_MAX;
    for (int i = 0; i < n; i++) if (!tmp[i].read) unread++;
    memcpy(inbox_msgs, tmp, sizeof(inbox_msg_t) * (size_t)n);
    inbox_count = n;
    inbox_unread = unread;
    /* a client's master messages sound from client_link.c; its own notifications have the popup */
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
    pthread_mutex_lock(&g_mtx);
    if (g_all_valid || g_master_valid) apply_locked();
    pthread_mutex_unlock(&g_mtx);
}

void inbox_set_master(const inbox_msg_t * msgs, int n) {
    if (n < 0) n = 0;
    if (n > INBOX_MAX) n = INBOX_MAX;
    pthread_mutex_lock(&g_mtx);
    memcpy(g_master, msgs, sizeof(inbox_msg_t) * (size_t)n);
    g_master_n = n;
    g_master_valid = 1;
    apply_locked();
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

    /* a client shows its master's list and its own messages: a master's one is deleted there
     * (#121 step 9), its own one in its own store */
    int own = 0;
    pthread_mutex_lock(&g_mtx);
    for (int i = 0; i < g_all_n && !own; i++) own = !strcmp(g_all[i].uuid, uuid);
    pthread_mutex_unlock(&g_mtx);
    if (settings.client_mode && !own) client_link_inbox_delete(uuid, type, st);
    else                              msgstore_delete(type, st, uuid);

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
    for (int j = 0; j < g_master_n; j++) {             /* a master's one: gone before its next sync too */
        if (strcmp(g_master[j].uuid, uuid) == 0) {
            memmove(&g_master[j], &g_master[j + 1], (size_t)(g_master_n - j - 1) * sizeof(inbox_msg_t));
            g_master_n--;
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
