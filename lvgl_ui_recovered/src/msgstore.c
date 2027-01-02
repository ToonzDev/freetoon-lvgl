/* msgstore.c: picks the message store of this platform (see msgstore.h):
 * stock firmware keeps the Inbox in happ_usermsg, ReToon in FreeToon's own file. */
#include "msgstore.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include "platform.h"

int msgstore_create(const char * type, const char * sub_type, const char * text) {
    return platform_is_retoon() ? msg_local_create(type, sub_type, text)
                                : msg_eneco_create(type, sub_type, text);
}

int msgstore_delete(const char * type, const char * sub_type, const char * uuid) {
    return platform_is_retoon() ? msg_local_delete(type, sub_type, uuid)
                                : msg_eneco_delete(type, sub_type, uuid);
}

void msgstore_start(void) {
    if (platform_is_retoon()) msg_local_start();
}

typedef struct { char type[24], sub[24], text[400]; } later_t;
static void * later_job(void * arg) {
    later_t * m = arg;
    int ok = 0;
    for (int i = 0; i < 30 && !ok; i++) {
        if (i || !platform_is_retoon()) sleep(10);       /* connected, and the inbox has answered */
        ok = msgstore_create(m->type, m->sub, m->text) == 0;
    }
    fprintf(stderr, "[msgs] message of the start %s\n", ok ? "is in the inbox" : "could not be sent");
    free(m);
    return NULL;
}
void msgstore_create_later(const char * type, const char * sub_type, const char * text) {
    later_t * m = calloc(1, sizeof *m);
    pthread_t t;
    if (!m) return;
    snprintf(m->type, sizeof m->type, "%s", type);
    snprintf(m->sub, sizeof m->sub, "%s", sub_type);
    snprintf(m->text, sizeof m->text, "%s", text);
    if (pthread_create(&t, NULL, later_job, m) == 0) pthread_detach(t);
    else free(m);
}
