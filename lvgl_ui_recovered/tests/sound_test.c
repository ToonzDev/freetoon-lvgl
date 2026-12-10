/* Host test for sound.c (ReToon notification sounds): the rules (master and
 * kind switches, volume, never the same key twice, rate limit, quiet hours
 * and the urgent / doorbell exception), the queue of one, new-message
 * detection in the inbox list (start-up list, read, old, cards, two
 * sources), and the toon-sound runner against a fake toon-sound: the
 * arguments, and a hanging one killed within its time limit.
 * make test-sound (in src/) */
#include "../src/sound.c"   /* the module itself, for its state */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

settings_t settings;
int platform_is_retoon(void) { return 1; }

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

static char dir[256], logf[300], hangf[300];

/* The hour of day the sound rules see (sound.c's local_hour hook): fixed, so
 * the result does not depend on when the test runs. Noon unless a check sets it. */
static int g_hour = 12;
static int test_hour(void) { return g_hour; }

static void defaults(void) {
    memset(&settings, 0, sizeof settings);
    settings.sound_enabled = 1;
    settings.sound_messages = settings.sound_notify = settings.sound_doorbell = 1;
    settings.sound_volume = 80;
    settings.sound_quiet = 1;
    settings.sound_quiet_from = 23;
    settings.sound_quiet_to = 7;
    settings.sound_quiet_urgent = 1;
    memset(g_last, 0, sizeof g_last);
    memset(g_keys, 0, sizeof g_keys);
    g_keys_i = 0;
}

static const char * pol(sound_kind_t k, const char * key, long now, int hour) {
    pthread_mutex_lock(&g_mtx);
    const char * r = policy_locked(k, key, now, hour);
    pthread_mutex_unlock(&g_mtx);
    return r;
}

static int log_lines(void) {
    FILE * f = fopen(logf, "r");
    if (!f) return 0;
    int n = 0, c;
    while ((c = fgetc(f)) != EOF) if (c == '\n') n++;
    fclose(f);
    return n;
}

/* wait until the worker is idle (nothing pending and the log is still) */
static void settle(void) {
    for (int i = 0; i < 300; i++) {
        int before = log_lines();
        usleep(100 * 1000);
        pthread_mutex_lock(&g_mtx);
        int idle = g_pending < 0 && !g_playing;
        pthread_mutex_unlock(&g_mtx);
        if (idle && log_lines() == before && i > 3) return;
    }
}

static inbox_msg_t msg(const char * uuid, const char * type, long created, int read) {
    inbox_msg_t m;
    memset(&m, 0, sizeof m);
    snprintf(m.uuid, sizeof m.uuid, "%s", uuid);
    snprintf(m.type, sizeof m.type, "%s", type);
    snprintf(m.sub_type, sizeof m.sub_type, "x");
    snprintf(m.text, sizeof m.text, "tekst");
    m.creation_date = created;
    m.read = read;
    return m;
}

int main(void) {
    snprintf(dir, sizeof dir, "/tmp/sound_test.%d", (int)getpid());
    mkdir(dir, 0700);
    snprintf(logf, sizeof logf, "%s/calls.log", dir);
    snprintf(hangf, sizeof hangf, "%s/hang", dir);
    char fake[300];
    snprintf(fake, sizeof fake, "%s/toon-sound", dir);
    FILE * f = fopen(fake, "w");
    fprintf(f, "#!/bin/sh\necho \"$@\" >> '%s'\nif [ -e '%s' ]; then exec sleep 30; fi\nexit 0\n", logf, hangf);
    fclose(f);
    chmod(fake, 0755);
    setenv("SOUND_CMD", fake, 1);
    local_hour = test_hour;

    defaults();
    CHECK(sound_available() == 1);

    /* ---- the rules ---- */
    long t = 1000;
    CHECK(pol(SOUND_MESSAGE, "a", t, 12) == NULL);
    CHECK(pol(SOUND_MESSAGE, "a", t + 100, 12) != NULL);            /* same key: never twice */
    CHECK(pol(SOUND_MESSAGE, "b", t + 5, 12) != NULL);              /* same kind within 10 s */
    CHECK(pol(SOUND_MESSAGE, "c", t + 11, 12) == NULL);             /* after 10 s */
    CHECK(pol(SOUND_DOORBELL, "1", t + 11, 12) == NULL);            /* another kind: its own limit */
    CHECK(pol(SOUND_MESSAGE, NULL, t + 30, 12) == NULL);            /* no key: only the rate limit */
    CHECK(pol(SOUND_MESSAGE, NULL, t + 50, 12) == NULL);

    defaults();
    settings.sound_enabled = 0;
    CHECK(pol(SOUND_DOORBELL, "1", t, 12) != NULL);                 /* master off */
    defaults();
    settings.sound_messages = 0;
    CHECK(pol(SOUND_MESSAGE, "1", t, 12) != NULL);                  /* kind off */
    CHECK(pol(SOUND_NOTIFY_NORMAL, "1", t, 12) == NULL);
    defaults();
    settings.sound_notify = 0;
    CHECK(pol(SOUND_NOTIFY_URGENT, "1", t, 12) != NULL);
    CHECK(pol(SOUND_NOTIFY_INFO, "2", t, 12) != NULL);
    defaults();
    settings.sound_volume = 0;
    CHECK(pol(SOUND_DOORBELL, "1", t, 12) != NULL);                 /* volume 0 */
    defaults();
    CHECK(pol(SOUND_TEST, NULL, t, 12) != NULL);                    /* test only via sound_test() */

    /* quiet hours 23..7 */
    defaults();
    CHECK(pol(SOUND_MESSAGE, "q1", t, 23) != NULL);
    CHECK(pol(SOUND_MESSAGE, "q2", t, 3) != NULL);
    CHECK(pol(SOUND_MESSAGE, "q3", t, 6) != NULL);
    CHECK(pol(SOUND_MESSAGE, "q4", t, 7) == NULL);                  /* 07:00 is over */
    CHECK(pol(SOUND_NOTIFY_NORMAL, "q5", t, 2) != NULL);
    CHECK(pol(SOUND_NOTIFY_URGENT, "q6", t, 2) == NULL);            /* urgent breaks the quiet */
    CHECK(pol(SOUND_DOORBELL, "q7", t, 2) == NULL);                 /* so does the doorbell */
    defaults();
    settings.sound_quiet_urgent = 0;
    CHECK(pol(SOUND_NOTIFY_URGENT, "q8", t, 2) != NULL);
    CHECK(pol(SOUND_DOORBELL, "q9", t, 2) != NULL);
    CHECK(pol(SOUND_DOORBELL, "q9", t + 100, 12) != NULL);          /* a ring kept quiet does not come later */
    defaults();
    settings.sound_quiet = 0;
    CHECK(pol(SOUND_MESSAGE, "q10", t, 2) == NULL);                 /* quiet hours off */
    defaults();
    settings.sound_quiet_from = settings.sound_quiet_to = 8;
    CHECK(pol(SOUND_MESSAGE, "q11", t, 8) == NULL);                 /* from == to: none */
    defaults();
    settings.sound_quiet_from = 9;
    settings.sound_quiet_to = 17;                                   /* within one day */
    CHECK(pol(SOUND_MESSAGE, "q12", t, 12) != NULL);
    CHECK(pol(SOUND_MESSAGE, "q13", t, 17) == NULL);

    /* the key ring forgets after SOUND_KEYS others */
    defaults();
    pol(SOUND_MESSAGE, "old", t, 12);
    for (int i = 0; i < SOUND_KEYS; i++) { char k[8]; snprintf(k, sizeof k, "k%d", i); pol(SOUND_MESSAGE, k, t + 100 + 20 * i, 12); }
    CHECK(pol(SOUND_MESSAGE, "old", t + 5000, 12) == NULL);

    /* ---- the queue of one (no worker: g_worker set by hand) ---- */
    defaults();
    pthread_mutex_lock(&g_mtx);
    g_worker = 1;
    CHECK(enqueue_locked(SOUND_MESSAGE) == 1 && g_pending == SOUND_MESSAGE);
    CHECK(enqueue_locked(SOUND_NOTIFY_INFO) == 0 && g_pending == SOUND_MESSAGE);    /* less important: dropped */
    CHECK(enqueue_locked(SOUND_DOORBELL) == 1 && g_pending == SOUND_DOORBELL);      /* more important: replaces */
    CHECK(enqueue_locked(SOUND_NOTIFY_URGENT) == 0 && g_pending == SOUND_DOORBELL);
    g_pending = -1;
    g_worker = 0;
    pthread_mutex_unlock(&g_mtx);

    /* ---- the runner ---- */
    unlink(logf);
    CHECK(run_tone(2637, 100, 55) == 0);
    {
        char line[200] = "";
        FILE * l = fopen(logf, "r");
        if (l) { if (!fgets(line, sizeof line, l)) line[0] = 0; fclose(l); }
        CHECK(!strcmp(line, "-v 55 tone 2637 100\n"));
    }
    fclose(fopen(hangf, "w"));                                       /* a toon-sound that hangs */
    long t0 = mono_ms();
    CHECK(run_tone(1000, 100, 50) == 2);
    long took = mono_ms() - t0;
    printf("hung toon-sound stopped after %ld ms\n", took);
    CHECK(took >= 100 + TONE_SLACK_MS - 50 && took < 100 + TONE_SLACK_MS + 1500);
    unlink(hangf);

    /* ---- whole sounds through the worker ---- */
    defaults();
    unlink(logf);
    CHECK(sound_play(SOUND_DOORBELL, "ring1") == 1);
    settle();
    CHECK(log_lines() == 2);                                         /* ding, dong */
    CHECK(sound_play(SOUND_DOORBELL, "ring1") == 0);                 /* the same ring */
    unlink(logf);
    CHECK(sound_play(SOUND_NOTIFY_URGENT, "u1") == 1);
    settle();
    CHECK(log_lines() == 12);                                        /* 4 tones, three times */
    unlink(logf);
    CHECK(sound_test() == 1);                                        /* past every rule */
    settle();
    CHECK(log_lines() == 2 + 2 + 4 + 2);                             /* message, normal, urgent once, doorbell */

    /* ---- new messages in the inbox list ---- */
    defaults();
    unlink(logf);
    long now = (long)time(NULL);
    inbox_msg_t l1[3] = { msg("m1", "calendar", now - 5, 0), msg("m2", "system", now - 50000, 0), msg("m3", "update", now, 1) };
    sound_inbox_list(0, l1, 3);                                      /* the start-up list: quiet */
    settle();
    CHECK(log_lines() == 0);
    sound_inbox_list(0, l1, 3);                                      /* the same again (a sync): quiet */
    settle();
    CHECK(log_lines() == 0);
    inbox_msg_t l2[6] = { msg("m4", "calendar", now, 0), msg("m5", "telegram", now, 0),
                          l1[0], l1[1], l1[2], msg("m6", "extern", now, 0) };
    sound_inbox_list(0, l2, 6);                                      /* two new: one sound */
    settle();
    CHECK(log_lines() == 2);
    memset(g_last, 0, sizeof g_last);
    unlink(logf);
    sound_inbox_list(0, l2, 6);                                      /* nothing new */
    inbox_msg_t l3[3] = { msg("m7", "x", now - SOUND_MSG_NEW_S - 60, 0),   /* new uuid but old */
                          msg("m8", "x", now, 1),                           /* already read */
                          msg("m9", "extern", now, 0) };                    /* a card: sounds as a card */
    sound_inbox_list(0, l3, 3);
    settle();
    CHECK(log_lines() == 0);
    inbox_msg_t l4[1] = { msg("m10", "x", 0, 0) };                   /* no date: counts as new */
    sound_inbox_list(0, l4, 1);
    settle();
    CHECK(log_lines() == 2);
    /* the master's list on a client: its own start */
    memset(g_last, 0, sizeof g_last);
    unlink(logf);
    inbox_msg_t c1[2] = { msg("m4", "calendar", now, 0), msg("c1", "x", now, 0) };
    sound_inbox_list(1, c1, 2);                                      /* first list of the master: quiet */
    settle();
    CHECK(log_lines() == 0);
    inbox_msg_t c2[3] = { msg("c2", "x", now, 0), c1[0], c1[1] };
    sound_inbox_list(1, c2, 3);
    settle();
    CHECK(log_lines() == 2);
    /* sound off: lists are still followed, so switching on later does not
     * sound what arrived meanwhile */
    settings.sound_enabled = 0;
    memset(g_last, 0, sizeof g_last);
    unlink(logf);
    inbox_msg_t c3[1] = { msg("c3", "x", now, 0) };
    sound_inbox_list(1, c3, 1);
    settings.sound_enabled = 1;
    sound_inbox_list(1, c3, 1);
    settle();
    CHECK(log_lines() == 0);

    /* ---- quiet hours through the worker (23:00 - 07:00), at a set hour ---- */
    for (int hi = 0; hi < 6; hi++) {
        static const int hours[] = { 0, 6, 7, 12, 22, 23 };           /* both edges of 23..7 */
        int h = hours[hi];
        g_hour = h;
        int quiet = h >= 23 || h < 7;
        defaults();
        unlink(logf);
        char key[16];
        snprintf(key, sizeof key, "q%d", h);
        inbox_msg_t q[1] = { msg(key, "x", now, 0) };
        sound_inbox_list(0, l1, 3);                                  /* the start-up list */
        inbox_msg_t ql[4] = { q[0], l1[0], l1[1], l1[2] };
        sound_inbox_list(0, ql, 4);                                  /* one new message */
        settle();
        if (log_lines() != (quiet ? 0 : 2)) { printf("FAIL hour %d: message %d lines\n", h, log_lines()); fails++; }
        unlink(logf);
        CHECK(sound_play(SOUND_DOORBELL, key) == 1);                 /* the doorbell may break quiet hours */
        settle();
        if (log_lines() != 2) { printf("FAIL hour %d: doorbell %d lines\n", h, log_lines()); fails++; }
    }
    g_hour = 23;                                                     /* exception off: the doorbell waits too */
    defaults();
    settings.sound_quiet_urgent = 0;
    unlink(logf);
    sound_play(SOUND_DOORBELL, "night");
    settle();
    CHECK(log_lines() == 0);
    g_hour = 12;

    { char c[300]; snprintf(c, sizeof c, "rm -rf %s", dir); if (system(c)) {} }
    if (fails) { printf("%d check(s) failed\n", fails); return 1; }
    printf("sound_test: all checks passed\n");
    return 0;
}
