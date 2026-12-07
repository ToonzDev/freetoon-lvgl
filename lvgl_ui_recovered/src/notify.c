/* See notify.h for the why. The message store itself is msgstore.h. */
#include "notify.h"
#include "msgstore.h"
#include <stdio.h>

int notify_show(const char * type, const char * subType, const char * text) {
    if (!type || !subType || !text) return -1;
    int rc = msgstore_create(type, subType, text);
    if (rc != 0) fprintf(stderr, "[notify] show %s/%s failed rc=%d\n", type, subType, rc);
    return rc;
}

int notify_clear(const char * type, const char * subType) {
    if (!type || !subType) return -1;
    return msgstore_delete(type, subType, NULL);
}
