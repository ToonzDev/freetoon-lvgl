/* msgstore.c: picks the message store of this platform (see msgstore.h):
 * stock firmware keeps the Inbox in happ_usermsg, ReToon in FreeToon's own file. */
#include "msgstore.h"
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
