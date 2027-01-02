#ifndef TOON_INBOX_H
#define TOON_INBOX_H

/* In-memory mirror of the message store's list (msgstore.h; today
   happ_usermsg's notifications dataset). Read-state is local (the store
   has no read flag) and persisted to /mnt/data/toonui_inbox.txt. */

#define INBOX_MAX           32
#define INBOX_UUID_LEN      40
#define INBOX_TYPE_LEN      32
#define INBOX_TEXT_LEN      256

typedef struct {
    char  uuid[INBOX_UUID_LEN];
    char  type[INBOX_TYPE_LEN];
    char  sub_type[INBOX_TYPE_LEN];
    char  text[INBOX_TEXT_LEN];
    long  creation_date;        /* unix timestamp */
    int   read;                 /* 0 unread, 1 read */
} inbox_msg_t;

extern inbox_msg_t       inbox_msgs[INBOX_MAX];
extern volatile int      inbox_count;
extern volatile int      inbox_unread;

/* The store's complete list (msgstore.h implementations call this). */
void inbox_set_all(const inbox_msg_t * msgs, int n);

/* Client mode: the master's list (client_link.c). The Inbox then shows it together with this
   Toon's own messages (inbox_set_all: e.g. a notification sent to the client itself), newest
   first, and counts the unread ones over both. A master's message is read when the master
   says so or when it was read here. */
void inbox_set_master(const inbox_msg_t * msgs, int n);

void inbox_mark_read(const char * uuid);
void inbox_delete(const char * uuid);   /* removes locally + deletes it in the store (msgstore_delete) */

void inbox_persist(void);

/* Re-evaluate held messages (the stock hcb_netcon "not connected to the
 * internet / router" notices): shown only when they have been there for
 * INBOX_NETCON_HOLD_S and FreeToon's own internet check also fails.
 * Called by the healthcheck thread every round. */
#define INBOX_NETCON_HOLD_S 1800     /* as FreeToon's own message: HC_NET_HOLD_S */
void inbox_reapply(void);

#endif
