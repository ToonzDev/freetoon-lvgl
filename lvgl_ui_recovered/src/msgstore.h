#ifndef TOON_MSGSTORE_H
#define TOON_MSGSTORE_H
/*
 * msgstore.h: where the Toon's messages (the Inbox) are kept (backlog #121
 * step A). The rest of FreeToon uses notify.h (raise / clear a message) and
 * inbox.h (the list, read state, delete); only the store's own transport
 * lives behind this interface. Two implementations, chosen in msgstore.c:
 *
 *   msg_eneco.c  stock software: Eneco's happ_usermsg over BoxTalk
 *   msg_local.c  ReToon (platform_is_retoon): FreeToon keeps the messages
 *                itself in /mnt/data/freetoon_msgs.json
 *
 * The store hands its complete list to inbox_set_all() (inbox.h) whenever
 * it changes.
 */

/* Raise or refresh a message; type + subType are its key. 0 = sent. */
int msgstore_create(const char * type, const char * sub_type, const char * text);
/* The same for a message made while toonui starts: on the original software the inbox is reached over BoxTalk, which is not
 * connected yet then. Tried again for five minutes, in a thread of its own. */
void msgstore_create_later(const char * type, const char * sub_type, const char * text);
/* Remove a message by its key; uuid (may be NULL) names one message. */
int msgstore_delete(const char * type, const char * sub_type, const char * uuid);
/* At start-up (main.c, sim.c): the local store loads its file and hands the
 * list to the inbox. The Eneco store has nothing to do here: its list comes
 * with the BoxTalk subscription. */
void msgstore_start(void);

/* msg_eneco.c: happ_usermsg's notifications dataset (an UpdateDataSet
 * payload) arrived; boxtalk.c calls this. */
void msg_eneco_dataset(const char * xml);
int  msg_eneco_create(const char * type, const char * sub_type, const char * text);
int  msg_eneco_delete(const char * type, const char * sub_type, const char * uuid);

/* msg_local.c */
void msg_local_start(void);
int  msg_local_create(const char * type, const char * sub_type, const char * text);
int  msg_local_delete(const char * type, const char * sub_type, const char * uuid);

#endif
