/*
 * msg_local.c: msgstore.h without Eneco (backlog #121): on ReToon there is no
 * happ_usermsg, so FreeToon keeps its messages itself, in one small file
 *
 *   /mnt/data/freetoon_msgs.json  ($TOONUI_DATA_DIR in the sim and tests)
 *   {"v":1,"msgs":[{"uuid":"ft-..","type":"..","subType":"..",
 *                   "text":"..","created":1765270000}, ...]}
 *
 * newest first, at most INBOX_MAX messages (the oldest goes when full), each
 * text at most INBOX_TEXT_LEN - 1 bytes, so the file stays below ~50 KB even
 * when every character needs escaping. It is written to a .tmp file, synced
 * and renamed over the old one, so a power cut leaves the old or the new
 * list, never half of one. When it cannot be written the list lives on in
 * memory (logged once).
 *
 * As happ_usermsg, type + subType are a message's key: raising it again
 * replaces it. Only when the text changed does it get a new uuid and move to
 * the top, so it shows as unread again; the same text again changes nothing.
 * Read state stays in inbox.c (keyed by uuid), as for the Eneco store.
 * Every change hands the whole list to inbox_set_all().
 */
#include "msgstore.h"
#include "inbox.h"
#include "minijson.h"
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define MSG_LOCAL_NAME  "freetoon_msgs.json"
#define MSG_LOCAL_MAXF  (128 * 1024)       /* refuse to read a larger file */

static pthread_mutex_t g_mtx = PTHREAD_MUTEX_INITIALIZER;
static inbox_msg_t     g_msgs[INBOX_MAX];  /* newest first */
static int             g_n = 0;
static int             g_loaded = 0;
static int             g_save_failed = 0;  /* logged once until a save works */
static unsigned        g_seq = 0;

static const char * file_path(void) {
    static char buf[256];
    const char * d = getenv("TOONUI_DATA_DIR");
    if (d && *d) { snprintf(buf, sizeof buf, "%s/" MSG_LOCAL_NAME, d); return buf; }
    return "/mnt/data/" MSG_LOCAL_NAME;
}

/* Copy src into dst (size n), cut at a UTF-8 character boundary. */
static void copy_utf8(char * dst, size_t n, const char * src) {
    size_t len = strlen(src);
    if (len >= n) {
        len = n - 1;
        while (len > 0 && ((unsigned char)src[len] & 0xC0) == 0x80) len--;   /* inside a character */
    }
    memcpy(dst, src, len);
    dst[len] = 0;
}

/* A uuid no earlier run has used: the time, a counter and a random part. */
static void new_uuid(char * out, size_t n) {
    static unsigned rnd = 0;
    if (!rnd) {
        int fd = open("/dev/urandom", O_RDONLY);
        if (fd >= 0) { if (read(fd, &rnd, sizeof rnd) != (ssize_t)sizeof rnd) rnd = 0; close(fd); }
        if (!rnd) rnd = (unsigned)time(NULL) ^ ((unsigned)getpid() << 16);
        rnd &= 0xffffff;
        if (!rnd) rnd = 1;
    }
    snprintf(out, n, "ft-%lx-%06x-%x", (unsigned long)time(NULL), rnd, ++g_seq);
}

/* ---- the file ---- */

static void json_str(FILE * f, const char * s) {
    fputc('"', f);
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') { fputc('\\', f); fputc(c, f); }
        else if (c == '\n') fputs("\\n", f);
        else if (c == '\t') fputs("\\t", f);
        else if (c == '\r') fputs("\\r", f);
        else if (c < 0x20) fprintf(f, "\\u%04x", c);
        else fputc(c, f);
    }
    fputc('"', f);
}

/* Caller holds g_mtx. 0 = written. */
static int save_locked(void) {
    const char * path = file_path();
    char tmp[300];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE * f = fopen(tmp, "w");
    int ok = f != NULL;
    if (f) {
        fputs("{\"v\":1,\"msgs\":[", f);
        for (int i = 0; i < g_n; i++) {
            const inbox_msg_t * m = &g_msgs[i];
            fputs(i ? ",\n{\"uuid\":" : "\n{\"uuid\":", f);
            json_str(f, m->uuid);
            fputs(",\"type\":", f);    json_str(f, m->type);
            fputs(",\"subType\":", f); json_str(f, m->sub_type);
            fputs(",\"text\":", f);    json_str(f, m->text);
            fprintf(f, ",\"created\":%ld}", m->creation_date);
        }
        fputs("\n]}\n", f);
        if (fflush(f) != 0 || fsync(fileno(f)) != 0) ok = 0;
        if (fclose(f) != 0) ok = 0;
        if (ok && rename(tmp, path) != 0) ok = 0;
        if (!ok) unlink(tmp);
    }
    if (!ok && !g_save_failed)
        fprintf(stderr, "[msg] cannot write %s: messages kept in memory only\n", path);
    if (ok && g_save_failed)
        fprintf(stderr, "[msg] %s written again\n", path);
    g_save_failed = !ok;
    return ok ? 0 : -1;
}

/* Caller holds g_mtx. Missing or broken file = no messages. */
static void load_locked(void) {
    g_loaded = 1;
    g_n = 0;
    const char * path = file_path();
    FILE * f = fopen(path, "r");
    if (!f) return;
    char * buf = malloc(MSG_LOCAL_MAXF + 1);
    size_t len = buf ? fread(buf, 1, MSG_LOCAL_MAXF + 1, f) : 0;
    fclose(f);
    if (!buf) return;
    if (len > MSG_LOCAL_MAXF) {
        fprintf(stderr, "[msg] %s larger than %d KB: ignored\n", path, MSG_LOCAL_MAXF / 1024);
        free(buf);
        return;
    }
    buf[len] = 0;
    int skipped = 0;
    for (int i = 0; g_n < INBOX_MAX; i++) {
        char key[24];   /* "msgs[" + an int + "]" */
        snprintf(key, sizeof key, "msgs[%d]", i);
        const char * e = mj_find(buf, key, NULL);
        if (!e) break;
        inbox_msg_t * m = &g_msgs[g_n];
        memset(m, 0, sizeof *m);
        char text[INBOX_TEXT_LEN * 2];
        double created = 0;
        if (!mj_str(e, "type", m->type, sizeof m->type) || !m->type[0] ||
            !mj_str(e, "subType", m->sub_type, sizeof m->sub_type) || !m->sub_type[0]) {
            skipped++;
            continue;
        }
        if (!mj_str(e, "text", text, sizeof text)) text[0] = 0;
        copy_utf8(m->text, sizeof m->text, text);
        if (!mj_str(e, "uuid", m->uuid, sizeof m->uuid) || !m->uuid[0])
            new_uuid(m->uuid, sizeof m->uuid);
        if (mj_num(e, "created", &created)) m->creation_date = (long)created;
        g_n++;
    }
    free(buf);
    fprintf(stderr, "[msg] %d message(s) from %s%s\n", g_n, path, skipped ? " (some entries unreadable)" : "");
}

/* Caller holds g_mtx: the list to the inbox. (Lock order: this store, then
 * the inbox's own lock; inbox.c never calls into the store while holding it.) */
static void publish_locked(void) {
    inbox_set_all(g_msgs, g_n);
}

static int find_key(const char * type, const char * sub_type) {
    for (int i = 0; i < g_n; i++)
        if (!strcmp(g_msgs[i].type, type) && !strcmp(g_msgs[i].sub_type, sub_type)) return i;
    return -1;
}

static void remove_at(int i) {
    memmove(&g_msgs[i], &g_msgs[i + 1], (size_t)(g_n - i - 1) * sizeof g_msgs[0]);
    g_n--;
}

/* ---- msgstore.h, local half (msgstore.c picks this one on ReToon) ---- */

void msg_local_start(void) {
    pthread_mutex_lock(&g_mtx);
    if (!g_loaded) load_locked();
    publish_locked();            /* also with none: the inbox knows the list is complete */
    pthread_mutex_unlock(&g_mtx);
}

int msg_local_create(const char * type, const char * sub_type, const char * text) {
    if (!type || !sub_type || !text || !type[0] || !sub_type[0]) return -1;
    inbox_msg_t m;
    memset(&m, 0, sizeof m);
    copy_utf8(m.type, sizeof m.type, type);
    copy_utf8(m.sub_type, sizeof m.sub_type, sub_type);
    copy_utf8(m.text, sizeof m.text, text);

    pthread_mutex_lock(&g_mtx);
    if (!g_loaded) load_locked();
    int i = find_key(m.type, m.sub_type);
    if (i >= 0 && !strcmp(g_msgs[i].text, m.text)) {    /* the same message again */
        pthread_mutex_unlock(&g_mtx);
        return 0;
    }
    if (i >= 0) remove_at(i);
    else if (g_n == INBOX_MAX) remove_at(g_n - 1);       /* full: the oldest goes */
    new_uuid(m.uuid, sizeof m.uuid);
    m.creation_date = (long)time(NULL);
    memmove(&g_msgs[1], &g_msgs[0], (size_t)g_n * sizeof g_msgs[0]);
    g_msgs[0] = m;
    g_n++;
    save_locked();
    publish_locked();
    pthread_mutex_unlock(&g_mtx);
    fprintf(stderr, "[msg] raised %s/%s\n", m.type, m.sub_type);
    return 0;
}

int msg_local_delete(const char * type, const char * sub_type, const char * uuid) {
    if (!type || !sub_type) return -1;
    pthread_mutex_lock(&g_mtx);
    if (!g_loaded) load_locked();
    int removed = 0;
    for (int i = g_n - 1; i >= 0; i--) {
        int hit = (uuid && uuid[0]) ? !strcmp(g_msgs[i].uuid, uuid)
                                    : !strcmp(g_msgs[i].type, type) && !strcmp(g_msgs[i].sub_type, sub_type);
        if (hit) { remove_at(i); removed++; }
    }
    if (removed) {
        save_locked();
        publish_locked();
    }
    pthread_mutex_unlock(&g_mtx);
    if (removed) fprintf(stderr, "[msg] removed %s/%s\n", type, sub_type);
    return 0;
}
