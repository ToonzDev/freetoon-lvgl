/* See sound.h. Notification sounds through ReToon's toon-sound. */
#include "sound.h"
#include "settings.h"
#include "platform.h"
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define SOUND_CMD_DEFAULT "/usr/bin/toon-sound"
#define SOUND_KEYS        32      /* keys remembered for "never twice" */
#define SOUND_SEEN        (INBOX_MAX * 2)   /* message uuids remembered per source */
#define TONE_SLACK_MS     2500    /* a tone process may take this much longer than the tone */
#define TIMEOUTS_TO_STOP  3       /* this many hung toon-sound runs in a row: sound off until restart */

/* ---- the sounds ----------------------------------------------------------
 * Tone sequences: {Hz, ms}, Hz 0 = a pause. A buzzer (Toon 2) is loudest
 * around 2-4 kHz; on .16 (ReToon 1.103, 2026-12-10) 2093 and 2637 Hz were the
 * loudest of 2093 / 2637 / 3136 / 4000, so only C7 (2093) and E7 (2637) are used. */
typedef struct { int hz; int ms; } step_t;
typedef struct { const step_t * s; int n; int repeat; int gap_ms; } seq_t;

static const step_t S_MESSAGE[] = { {2093, 110}, {0, 40}, {2637, 170} };          /* rising two-note "pling" */
static const step_t S_INFO[]    = { {2637, 100} };                                 /* one short beep */
static const step_t S_NORMAL[]  = { {2637, 140}, {0, 90}, {2637, 140} };           /* double beep */
static const step_t S_URGENT[]  = { {2637, 180}, {0, 80}, {2093, 180}, {0, 80},
                                    {2637, 180}, {0, 80}, {2093, 180} };           /* alarm, three times */
static const step_t S_DOOR[]    = { {2637, 350}, {0, 100}, {2093, 650} };          /* ding-dong (E7 C7) */

#define SEQ(a, rep, gap) { a, (int)(sizeof a / sizeof a[0]), rep, gap }
static const seq_t SEQS[SOUND_KINDS] = {
    [SOUND_MESSAGE]       = SEQ(S_MESSAGE, 1, 0),
    [SOUND_NOTIFY_INFO]   = SEQ(S_INFO,    1, 0),
    [SOUND_NOTIFY_NORMAL] = SEQ(S_NORMAL,  1, 0),
    [SOUND_NOTIFY_URGENT] = SEQ(S_URGENT,  3, 600),
    [SOUND_DOORBELL]      = SEQ(S_DOOR,    1, 0),
    [SOUND_TEST]          = { NULL, 0, 1, 0 },     /* message, normal, urgent once, doorbell */
};

/* Which one waits when two want the queue's one place: a new sound replaces
 * the waiting one unless that one's PRIO is higher (enqueue_locked). */
static const int PRIO[SOUND_KINDS] = {
    [SOUND_NOTIFY_INFO] = 0, [SOUND_MESSAGE] = 1, [SOUND_NOTIFY_NORMAL] = 2,
    [SOUND_TEST] = 3, [SOUND_NOTIFY_URGENT] = 4, [SOUND_DOORBELL] = 5,
};

static const char * const NAMES[SOUND_KINDS] = {
    "message", "notify_info", "notify_normal", "notify_urgent", "doorbell", "test",
};

const char * sound_kind_name(sound_kind_t k) {
    return (k >= 0 && k < SOUND_KINDS) ? NAMES[k] : "?";
}

/* ---- state ---- */
static pthread_mutex_t g_mtx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  g_cv  = PTHREAD_COND_INITIALIZER;
static int  g_worker = 0;            /* worker thread started */
static int  g_pending = -1;          /* kind waiting, -1 none */
static int  g_pending_vol = 0;
static int  g_playing = 0;           /* the worker is playing one */
static int  g_broken = 0;            /* toon-sound hung too often: off until restart */
static long g_last[SOUND_KINDS];     /* monotonic s of the last play per kind */
static char g_keys[SOUND_KEYS][64];  /* "kind:key" already played (ring) */
static int  g_keys_i = 0;

static const char * sound_cmd(void) {
    const char * c = getenv("SOUND_CMD");
    return (c && *c) ? c : SOUND_CMD_DEFAULT;
}

int sound_available(void) {
    static int cached = -1;
    if (cached < 0) {
#ifdef SIM
        const char * s = getenv("SIM_SOUND");
        cached = s && atoi(s) != 0;
#elif defined(TOON1)
        cached = 0;     /* a Toon 1 has no speaker on its board (ReToon's toon-sound is there anyway) */
#else
        cached = platform_is_retoon() && access(sound_cmd(), X_OK) == 0;
#endif
        if (cached) fprintf(stderr, "[sound] available (%s)\n", sound_cmd());
    }
    return cached;
}

static long mono_s(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long)ts.tv_sec;
}

static long mono_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long)ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

static int local_hour_real(void) {
    time_t now = time(NULL);
    struct tm lt;
    localtime_r(&now, &lt);
    return lt.tm_hour;
}
/* The hour the rules use. A pointer so tests/sound_test.c (which includes this
 * file) can set the hour of day for the whole path through the worker, quiet
 * hours included, without a fake system clock. The app never changes it. */
static int (*local_hour)(void) = local_hour_real;

/* 1 when `hour` lies in the quiet hours from..to (from == to: none). */
static int quiet_at(int hour) {
    if (!settings.sound_quiet) return 0;
    int f = settings.sound_quiet_from, t = settings.sound_quiet_to;
    if (f == t || f < 0 || f > 23 || t < 0 || t > 23) return 0;
    return f < t ? (hour >= f && hour < t) : (hour >= f || hour < t);
}

static int kind_on(sound_kind_t k) {
    switch (k) {
    case SOUND_MESSAGE:       return settings.sound_messages;
    case SOUND_NOTIFY_INFO:
    case SOUND_NOTIFY_NORMAL:
    case SOUND_NOTIFY_URGENT: return settings.sound_notify;
    case SOUND_DOORBELL:      return settings.sound_doorbell;
    default:                  return 1;
    }
}

/* Caller holds g_mtx. 1 = this key played before; else remembers it. */
static int key_seen_locked(sound_kind_t k, const char * key) {
    if (!key || !key[0]) return 0;
    char full[64];
    snprintf(full, sizeof full, "%d:%s", (int)k, key);
    for (int i = 0; i < SOUND_KEYS; i++)
        if (!strcmp(g_keys[i], full)) return 1;
    snprintf(g_keys[g_keys_i], sizeof g_keys[0], "%s", full);
    g_keys_i = (g_keys_i + 1) % SOUND_KEYS;
    return 0;
}

/* Caller holds g_mtx. The rules of sound.h for one event at monotonic
 * second `now` and local hour `hour`: NULL = play, else why not. */
static const char * policy_locked(sound_kind_t k, const char * key, long now, int hour) {
    if (k < 0 || k >= SOUND_KINDS || k == SOUND_TEST) return "bad kind";
    if (!settings.sound_enabled) return "sound off";
    if (!kind_on(k)) return "kind off";
    if (settings.sound_volume <= 0) return "volume 0";
    if (key_seen_locked(k, key)) return "played before";
    int may_break_quiet = settings.sound_quiet_urgent &&
                          (k == SOUND_NOTIFY_URGENT || k == SOUND_DOORBELL);
    if (quiet_at(hour) && !may_break_quiet) return "quiet hours";
    if (g_last[k] && now - g_last[k] < SOUND_RATE_S) return "too soon";
    g_last[k] = now;
    return NULL;
}

/* ---- playing (worker thread) ---- */

/* Run "toon-sound -v VOL tone HZ MS" with a hard time limit. No shell; the
 * child gets /dev/null for stdin/out/err and none of FreeToon's other
 * descriptors. 0 = done, 1 = toon-sound failed, 2 = it hung and was killed. */
static int run_tone(int hz, int ms, int vol) {
    char v[8], h[12], m[12];
    snprintf(v, sizeof v, "%d", vol);
    snprintf(h, sizeof h, "%d", hz);
    snprintf(m, sizeof m, "%d", ms);
    char * argv[] = { (char *)sound_cmd(), "-v", v, "tone", h, m, NULL };
    pid_t pid = fork();
    if (pid < 0) return 1;
    if (pid == 0) {
        /* only async-signal-safe calls between fork and exec */
        int nul = open("/dev/null", O_RDWR);
        if (nul >= 0) { dup2(nul, 0); dup2(nul, 1); dup2(nul, 2); }
        for (int fd = 3; fd < 1024; fd++) close(fd);
        execv(argv[0], argv);
        _exit(127);
    }
    long deadline = mono_ms() + ms + TONE_SLACK_MS;
    int st = 0;
    for (;;) {
        pid_t r = waitpid(pid, &st, WNOHANG);
        if (r == pid) return (WIFEXITED(st) && WEXITSTATUS(st) == 0) ? 0 : 1;
        if (r < 0 && errno != EINTR) return 1;
        if (mono_ms() >= deadline) break;
        usleep(20 * 1000);
    }
    /* hung: TERM, then KILL, then reap (give up after ~2 s: a zombie at worst) */
    kill(pid, SIGTERM);
    for (int i = 0; i < 15; i++) {
        usleep(20 * 1000);
        if (waitpid(pid, &st, WNOHANG) == pid) return 2;
    }
    kill(pid, SIGKILL);
    for (int i = 0; i < 100; i++) {
        if (waitpid(pid, &st, WNOHANG) == pid) return 2;
        usleep(20 * 1000);
    }
    fprintf(stderr, "[sound] toon-sound (pid %d) does not end, left behind\n", (int)pid);
    return 2;
}

/* Play one sequence; -1 when toon-sound hung (stop the rest). */
static int play_seq(const seq_t * q, int vol) {
    for (int r = 0; r < q->repeat; r++) {
        if (r && q->gap_ms) usleep((useconds_t)q->gap_ms * 1000);
        for (int i = 0; i < q->n; i++) {
            const step_t * s = &q->s[i];
            if (s->hz <= 0) { usleep((useconds_t)s->ms * 1000); continue; }
            long t0 = mono_ms();
            int rc = run_tone(s->hz, s->ms, vol);
            if (rc == 2) return -1;
            /* should toon-sound return before the tone is over, the next one
             * must not run into it */
            long left = s->ms - (mono_ms() - t0);
            if (left > 0) usleep((useconds_t)left * 1000);
        }
    }
    return 0;
}

static int play_kind(sound_kind_t k, int vol) {
    if (k != SOUND_TEST) return play_seq(&SEQS[k], vol);
    static const sound_kind_t demo[] = { SOUND_MESSAGE, SOUND_NOTIFY_NORMAL, SOUND_NOTIFY_URGENT, SOUND_DOORBELL };
    for (size_t i = 0; i < sizeof demo / sizeof demo[0]; i++) {
        if (i) usleep(800 * 1000);
        seq_t once = SEQS[demo[i]];
        once.repeat = 1;
        if (play_seq(&once, vol) < 0) return -1;
    }
    return 0;
}

static void * worker(void * arg) {
    (void)arg;
    int timeouts = 0;
    for (;;) {
        pthread_mutex_lock(&g_mtx);
        while (g_pending < 0) pthread_cond_wait(&g_cv, &g_mtx);
        sound_kind_t k = (sound_kind_t)g_pending;
        int vol = g_pending_vol;
        g_pending = -1;
        g_playing = 1;
        pthread_mutex_unlock(&g_mtx);

        fprintf(stderr, "[sound] play %s (volume %d)\n", sound_kind_name(k), vol);
        int hung = play_kind(k, vol) < 0;
        pthread_mutex_lock(&g_mtx);
        g_playing = 0;
        pthread_mutex_unlock(&g_mtx);
        if (hung) {
            timeouts++;
            fprintf(stderr, "[sound] toon-sound hung and was stopped (%d in a row)\n", timeouts);
            if (timeouts >= TIMEOUTS_TO_STOP) {
                pthread_mutex_lock(&g_mtx);
                g_broken = 1;
                g_pending = -1;
                pthread_mutex_unlock(&g_mtx);
                fprintf(stderr, "[sound] switched off until FreeToon restarts\n");
            }
        } else timeouts = 0;
    }
    return NULL;
}

#ifdef SIM
/* Describe a sound for the sim's log. */
static void describe(sound_kind_t k, char * out, size_t n) {
    size_t o = 0;
    out[0] = 0;
    if (k == SOUND_TEST) { snprintf(out, n, "message, notify_normal, notify_urgent, doorbell"); return; }
    const seq_t * q = &SEQS[k];
    for (int i = 0; i < q->n && o + 1 < n; i++) {
        if (q->s[i].hz) o += (size_t)snprintf(out + o, n - o, "%stone %d %d", i ? ", " : "", q->s[i].hz, q->s[i].ms);
        else            o += (size_t)snprintf(out + o, n - o, "%spause %d", i ? ", " : "", q->s[i].ms);
    }
    if (q->repeat > 1 && o + 1 < n) snprintf(out + o, n - o, " (x%d)", q->repeat);
}
#endif

/* Caller holds g_mtx. Queue it for the worker (start it the first time). */
static int enqueue_locked(sound_kind_t k) {
    int vol = settings.sound_volume;
    if (vol < 0) vol = 0;
    if (vol > 100) vol = 100;
#ifdef SIM
    (void)PRIO; (void)g_worker;
    char d[200];
    describe(k, d, sizeof d);
    fprintf(stderr, "[sound] would play %s: %s (toon-sound -v %d)\n", sound_kind_name(k), d, vol);
    return 1;
#else
    if (g_broken) return 0;
    if (!g_worker) {
        pthread_t th;
        if (pthread_create(&th, NULL, worker, NULL) != 0) {
            fprintf(stderr, "[sound] no worker thread\n");
            return 0;
        }
        pthread_detach(th);
        g_worker = 1;
    }
    if (g_pending >= 0 && PRIO[g_pending] > PRIO[k]) {
        fprintf(stderr, "[sound] %s dropped (%s waits)\n", sound_kind_name(k), sound_kind_name(g_pending));
        return 0;
    }
    g_pending = k;
    g_pending_vol = vol;
    pthread_cond_signal(&g_cv);
    return 1;
#endif
}

int sound_play(sound_kind_t kind, const char * key) {
    if (!sound_available()) return 0;
    pthread_mutex_lock(&g_mtx);
    const char * why = policy_locked(kind, key, mono_s(), local_hour());
    int rc = why ? 0 : enqueue_locked(kind);
    pthread_mutex_unlock(&g_mtx);
    if (why) fprintf(stderr, "[sound] %s not played: %s\n", sound_kind_name(kind), why);
    return rc;
}

int sound_test(void) {
    if (!sound_available()) return 0;
    pthread_mutex_lock(&g_mtx);
    g_broken = 0;                    /* the user asks: try again */
    int rc = enqueue_locked(SOUND_TEST);
    pthread_mutex_unlock(&g_mtx);
    return rc;
}

/* ---- new messages ---- */

typedef struct {
    int  started;                    /* first list taken as the starting point (no sound for what was already there) */
    char seen[SOUND_SEEN][INBOX_UUID_LEN];
    int  i;
} seen_t;
static seen_t g_seen[2];

static int seen_has(const seen_t * s, const char * uuid) {
    for (int i = 0; i < SOUND_SEEN; i++) if (!strcmp(s->seen[i], uuid)) return 1;
    return 0;
}
static void seen_add(seen_t * s, const char * uuid) {
    snprintf(s->seen[s->i], INBOX_UUID_LEN, "%s", uuid);
    s->i = (s->i + 1) % SOUND_SEEN;
}

void sound_inbox_list(int source, const inbox_msg_t * msgs, int n) {
    if (!sound_available() || source < 0 || source > 1 || !msgs) return;
    long now = (long)time(NULL);
    char first[INBOX_UUID_LEN] = "";
    pthread_mutex_lock(&g_mtx);
    seen_t * s = &g_seen[source];
    for (int i = 0; i < n; i++) {
        const inbox_msg_t * m = &msgs[i];
        if (!m->uuid[0] || seen_has(s, m->uuid)) continue;
        seen_add(s, m->uuid);
        if (!s->started || m->read || !strcmp(m->type, "extern")) continue;
        if (m->creation_date > 0 && now - m->creation_date > SOUND_MSG_NEW_S) continue;
        if (!first[0]) snprintf(first, sizeof first, "%s", m->uuid);
    }
    s->started = 1;
    pthread_mutex_unlock(&g_mtx);
    if (first[0]) sound_play(SOUND_MESSAGE, first);
}
