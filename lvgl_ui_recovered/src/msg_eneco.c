/*
 * msg_eneco.c: msgstore.h on Eneco's happ_usermsg (service Notification),
 * over BoxTalk:
 *   CreateNotification  type, subType, text   (as the stock Notifications.qml)
 *   DeleteNotification  type, subType[, uuid]
 *   notifications dataset (UpdateDataSet)  -> the whole list -> inbox_set_all()
 * The stock software's own notices FreeToon has no use for are dropped here.
 */
#include "msgstore.h"
#include "inbox.h"
#include "boxtalk.h"
#include "platform.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NOTIF_SVC "urn:hcb-hae-com:serviceId:Notification"
#define NOTIF_NS  "urn:hcb-hae-com:service:Notification:1"

/* & < > escaped; the text is short and single-line. Stops 6 bytes before the
 * end so the longest entity ("&amp;", 5) plus the NUL always fit; longer text
 * is cut. */
static void xml_escape(const char * in, char * out, size_t outsz) {
    size_t o = 0;
    for (; in && *in && o < outsz - 6; in++) {
        switch (*in) {
            case '&': memcpy(out + o, "&amp;", 5); o += 5; break;
            case '<': memcpy(out + o, "&lt;",  4); o += 4; break;
            case '>': memcpy(out + o, "&gt;",  4); o += 4; break;
            default:  out[o++] = *in;
        }
    }
    out[o] = 0;
}

int msg_eneco_create(const char * type, const char * sub_type, const char * text) {
    if (!type || !sub_type || !text) return -1;
    char esc[256];
    xml_escape(text, esc, sizeof esc);
    char xml[768];
    snprintf(xml, sizeof xml,
        "<action class=\"invoke\" uuid=\"%s\" "
        "destuuid=\"%s\" serviceid=\"" NOTIF_SVC "\">"
        "<u:CreateNotification xmlns:u=\"" NOTIF_NS "\">"
        /* <text>, as the stock Notifications.qml send() does. This used to be
         * <plainText>, an argument happ_usermsg doesn't know: every message
         * FreeToon raised showed up in the inbox with an empty body (#40). */
        "<type>%s</type><subType>%s</subType><text>%s</text>"
        "</u:CreateNotification></action>",
        boxtalk_our_uuid(), boxtalk_usermsg_uuid(), type, sub_type, esc);
    return boxtalk_send_raw_xml(xml);
}

int msg_eneco_delete(const char * type, const char * sub_type, const char * uuid) {
    if (!type || !sub_type) return -1;
    /* DeleteNotification takes type + subType (qt-gui's usage); newer
     * firmwares also take a uuid, so that goes along when known */
    char u[INBOX_UUID_LEN + 16] = "";
    if (uuid && uuid[0]) snprintf(u, sizeof u, "<uuid>%s</uuid>", uuid);
    char xml[640];
    snprintf(xml, sizeof xml,
        "<action class=\"invoke\" uuid=\"%s\" "
        "destuuid=\"%s\" serviceid=\"" NOTIF_SVC "\">"
        "<u:DeleteNotification xmlns:u=\"" NOTIF_NS "\">"
        "<type>%s</type><subType>%s</subType>%s"
        "</u:DeleteNotification></action>",
        boxtalk_our_uuid(), boxtalk_usermsg_uuid(), type, sub_type, u);
    return boxtalk_send_raw_xml(xml);
}

/* `<tag>VALUE</tag>` text between begin and end; 0 if not found */
static int xml_text(const char * begin, const char * end, const char * tag, char * out, size_t outsz) {
    char open[40], close[40];
    snprintf(open,  sizeof open,  "<%s>",  tag);
    snprintf(close, sizeof close, "</%s>", tag);
    if (outsz) out[0] = 0;
    const char * p = strstr(begin, open);
    if (!p || p >= end) return 0;
    p += strlen(open);
    const char * e = strstr(p, close);
    if (!e || e > end) return 0;
    size_t len = (size_t)(e - p);
    if (len >= outsz) len = outsz - 1;
    memcpy(out, p, len);
    out[len] = 0;
    return 1;
}

/* The stock software's notices FreeToon does not show. */
static int dropped(const inbox_msg_t * m) {
    /* FreeToon's own messages from before #40 reached happ_usermsg without
     * a body ("telegram / imported" with no text). Only FreeToon's own
     * types: stock ones (error, update, tsc, ...) may legitimately carry no
     * text and are worded by type. */
    int ours = !strcmp(m->type, "telegram") || !strcmp(m->type, "calendar") ||
               !strcmp(m->type, "integration") || !strcmp(m->type, "package") ||
               !strcmp(m->type, "system") ||
               (!strcmp(m->type, "update") && !strcmp(m->sub_type, "freetoon"));
    if (!m->text[0] && ours) return 1;
    /* CR2: the continuous Service Center connection notice */
    if (strstr(m->text, "Service Center") || strstr(m->text, "Service center") ||
        strstr(m->text, "service center") || strstr(m->text, "ServiceCenter") ||
        strstr(m->type, "ServiceCenter") || strstr(m->sub_type, "ServiceCenter")) return 1;
    /* the TSC "resource file update" notice: acted on in the stock UI's TSC
     * menu, which FreeToon doesn't have (#39) */
    if (strstr(m->text, "resource file") || strstr(m->text, "Resource file") ||
        strstr(m->text, "resourcefile") || strstr(m->text, "TSC menu")) return 1;
    /* TSC root certificates (FreeToon uses curl directly, needs no restart) */
    if ((strstr(m->text, "vertrouwde") && strstr(m->text, "certificaten")) ||
        strstr(m->text, "webserver certificaten") || strstr(m->text, "webcertificaten") ||
        (strcmp(m->type, "tsc") == 0 && strstr(m->text, "certificaten"))) return 1;
    return 0;
}

void msg_eneco_dataset(const char * xml) {
    /* ReToon: the list is msg_local.c's; a stock happ_usermsg that might
     * still run there (in a chroot) must not replace it */
    if (platform_is_retoon()) return;
    const char * ns = strstr(xml, "<notifications>");
    if (!ns) return;
    ns += strlen("<notifications>");
    const char * ne = strstr(ns, "</notifications>");
    if (!ne) return;

    static inbox_msg_t parsed[INBOX_MAX];
    int count = 0;
    for (const char * p = ns; p < ne && count < INBOX_MAX; ) {
        const char * start = strstr(p, "<notification>");
        if (!start || start >= ne) break;
        start += strlen("<notification>");
        const char * stop = strstr(start, "</notification>");
        if (!stop || stop > ne) break;
        p = stop + strlen("</notification>");

        inbox_msg_t * m = &parsed[count];
        memset(m, 0, sizeof *m);
        xml_text(start, stop, "uuid",    m->uuid,     sizeof m->uuid);
        xml_text(start, stop, "type",    m->type,     sizeof m->type);
        xml_text(start, stop, "subType", m->sub_type, sizeof m->sub_type);
        xml_text(start, stop, "text",    m->text,     sizeof m->text);
        if (!m->text[0])   /* sent as <plainText> by FreeToon before #40 */
            xml_text(start, stop, "plainText", m->text, sizeof m->text);
        if (dropped(m)) continue;
        char date_buf[24];
        if (xml_text(start, stop, "creationDate", date_buf, sizeof date_buf))
            m->creation_date = atol(date_buf);
        count++;
    }
    inbox_set_all(parsed, count);
}
