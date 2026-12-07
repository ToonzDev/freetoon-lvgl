#ifndef TOON_MSGSTORE_H
#define TOON_MSGSTORE_H
/*
 * msgstore.h: where the Toon's messages (the Inbox) are kept (backlog #121
 * step A). The rest of FreeToon uses notify.h (raise / clear a message) and
 * inbox.h (the list, read state, delete); only the store's own transport
 * lives behind this interface. The first implementation is msg_eneco.c on
 * Eneco's happ_usermsg over BoxTalk; without Eneco, FreeToon would keep the
 * messages itself as a second one.
 *
 * The store hands its complete list to inbox_set_all() (inbox.h) whenever
 * it changes.
 */

/* Raise or refresh a message; type + subType are its key. 0 = sent. */
int msgstore_create(const char * type, const char * sub_type, const char * text);
/* Remove a message by its key; uuid (may be NULL) names one message. */
int msgstore_delete(const char * type, const char * sub_type, const char * uuid);

/* msg_eneco.c: happ_usermsg's notifications dataset (an UpdateDataSet
 * payload) arrived; boxtalk.c calls this. */
void msg_eneco_dataset(const char * xml);

#endif
