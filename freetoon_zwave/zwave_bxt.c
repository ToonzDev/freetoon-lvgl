/*
 * zwave_bxt.c - the BoxTalk side of freetoon_zwave: answers hcb_comm's
 * specific1 invokes addressed to "<hostname>:hdrv_zwave" (GetDevices, basicSet,
 * SetDeviceName, Include/ExcludeDevice, NodeNeighborUpdate) from the
 * controller's node table, as the stock hdrv_zwave would. Frames on the
 * hcb_comm socket are NUL-terminated XML strings.
 */
#define _GNU_SOURCE
#include "zwave_bxt.h"
#include "zwave_store.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

static int send_frame(int fd, const char *xml) {
    if (fd < 0 || !xml) return -1;
    size_t len = strlen(xml) + 1; /* include trailing NUL terminator */
    size_t off = 0;
    while (off < len) {
        ssize_t w = write(fd, xml + off, len - off);
        if (w <= 0) return -1;
        off += (size_t)w;
    }
    return 0;
}

static int xml_attr(const char *xml, const char *attr, char *out, size_t outsz) {
    /* " uuid=" with the space, so "uuid" does not match inside "destuuid=" */
    char pat[64];
    snprintf(pat, sizeof(pat), " %s=\"", attr);
    const char *p = strstr(xml, pat);
    if (!p) { if (out && outsz) out[0] = '\0'; return 0; }
    p += strlen(pat);
    const char *q = strchr(p, '"');
    if (!q) { if (out && outsz) out[0] = '\0'; return 0; }
    size_t n = (size_t)(q - p);
    if (n + 1 > outsz) n = outsz - 1;
    memcpy(out, p, n);
    out[n] = '\0';
    return 1;
}

static int xml_elem(const char *xml, const char *tag, char *out, size_t outsz) {
    char open[64], close[64];
    snprintf(open, sizeof(open), "<%s>", tag);
    snprintf(close, sizeof(close), "</%s>", tag);
    const char *p = strstr(xml, open);
    if (!p) { if (out && outsz) out[0] = '\0'; return 0; }
    p += strlen(open);
    const char *q = strstr(p, close);
    if (!q) { if (out && outsz) out[0] = '\0'; return 0; }
    size_t n = (size_t)(q - p);
    if (n + 1 > outsz) n = outsz - 1;
    memcpy(out, p, n);
    out[n] = '\0';
    return 1;
}

static void xml_unescape(char *s) {
    static const struct { const char *e; char c; } ENT[] = {
        { "&amp;", '&' }, { "&lt;", '<' }, { "&gt;", '>' }, { "&quot;", '"' }, { "&apos;", '\'' } };
    char *o = s;
    while (*s) {
        size_t k = 0;
        for (; k < sizeof ENT / sizeof ENT[0]; k++) {
            size_t l = strlen(ENT[k].e);
            if (!strncmp(s, ENT[k].e, l)) { *o++ = ENT[k].c; s += l; break; }
        }
        if (k == sizeof ENT / sizeof ENT[0]) *o++ = *s++;
    }
    *o = 0;
}

static void xml_escape(const char *in, char *out, size_t outsz) {
    size_t o = 0;
    for (; *in && o + 6 < outsz; in++) {
        if (*in == '&')      { memcpy(out + o, "&amp;",  5); o += 5; }
        else if (*in == '<') { memcpy(out + o, "&lt;",   4); o += 4; }
        else if (*in == '>') { memcpy(out + o, "&gt;",   4); o += 4; }
        else                 { out[o++] = *in; }
    }
    out[o] = '\0';
}

void zw_bxt_init(zw_bxt_t *bxt, zw_serial_t *ser, zw_controller_t *ctrl,
                 const char *store_path) {
    memset(bxt, 0, sizeof(*bxt));
    bxt->sock_fd    = -1;
    bxt->ser        = ser;
    bxt->ctrl       = ctrl;
    bxt->store_path = store_path;

    char hn[64] = "qb-000000000000-0000000000";
    if (gethostname(hn, sizeof(hn) - 1) == 0 && hn[0]) {
        hn[sizeof(hn) - 1] = '\0';
    }
    snprintf(bxt->our_uuid, sizeof(bxt->our_uuid), "%s:hdrv_zwave", hn);
}

int zw_bxt_announce(zw_bxt_t *bxt) {
    if (!bxt || bxt->sock_fd < 0) return -1;
    char buf[1024];
    snprintf(buf, sizeof(buf),
        "<discovery nts=\"ssdp:connect\" uuid=\"%s\" "
        "pid=\"%d\" time=\"%ld\" version=\"v\" "
        "xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\">"
        "<service type=\"specific1\" version=\"1\"/>"
        "</discovery>",
        bxt->our_uuid, (int)getpid(), (long)time(NULL));
    if (send_frame(bxt->sock_fd, buf) < 0) return -1;

    snprintf(buf, sizeof(buf),
        "<discovery nts=\"ssdp:alive\" uuid=\"%s\" "
        "type=\"urn:schemas-hcb-hae-com:device:hdrv_zwave\" version=\"v\" "
        "xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\">"
        "<service type=\"specific1\" version=\"1\"/>"
        "</discovery>",
        bxt->our_uuid);
    return send_frame(bxt->sock_fd, buf);
}

int zw_bxt_attach_fd(zw_bxt_t *bxt, int fd) {
    bxt->sock_fd = fd;
    bxt->rx_len  = 0;
    return zw_bxt_announce(bxt);
}

int zw_bxt_connect(zw_bxt_t *bxt, const char *host, int port) {
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return -1;
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port   = htons((uint16_t)port);
    if (inet_aton(host, &sa.sin_addr) == 0) { close(s); return -1; }
    if (connect(s, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
        close(s);
        return -1;
    }
    return zw_bxt_attach_fd(bxt, s);
}

void zw_bxt_close(zw_bxt_t *bxt) {
    if (bxt && bxt->sock_fd >= 0) {
        close(bxt->sock_fd);
        bxt->sock_fd = -1;
    }
}

static zw_node_t *find_node_by_uuid(zw_controller_t *ctrl, const char *uuid) {
    if (!ctrl || !uuid || !uuid[0]) return NULL;
    for (int i = 1; i <= ZW_MAX_NODES; i++) {
        if (ctrl->nodes[i].present && strcmp(ctrl->nodes[i].uuid, uuid) == 0) {
            return &ctrl->nodes[i];
        }
    }
    return NULL;
}

static void send_specific1_resp(zw_bxt_t *bxt, const char *caller,
                                const char *req_id, const char *verb,
                                const char *inner_xml) {
    char buf[16384];
    snprintf(buf, sizeof(buf),
        "<action class=\"response\" uuid=\"%s\" destuuid=\"%s\" "
        "serviceid=\"urn:hcb-hae-com:serviceId:specific1\" requestid=\"%s\">"
        "<u:%sResponse xmlns:u=\"urn:hcb-hae-com:service:specific1:1\">"
        "%s"
        "</u:%sResponse></action>",
        bxt->our_uuid, caller, req_id, verb, inner_xml ? inner_xml : "", verb);
    (void)send_frame(bxt->sock_fd, buf);
}

static void handle_get_devices(zw_bxt_t *bxt, const char *caller, const char *req_id) {
    char devs[14336];
    size_t pos = 0;
    pos += (size_t)snprintf(devs + pos, sizeof(devs) - pos, "<devices>");

    for (int i = 1; i <= ZW_MAX_NODES && pos + 512 < sizeof(devs); i++) {
        const zw_node_t *nd = &bxt->ctrl->nodes[i];
        if (!nd->present) continue;
        char ename[128], euuid[80];
        xml_escape(nd->name, ename, sizeof(ename));
        xml_escape(nd->uuid, euuid, sizeof(euuid));
        /* Generic device class 0x10 = binary switch, 0x11 = multilevel switch: a
         * plug or switch. Command classes as hex: 20 Basic, 25 Switch Binary,
         * 32 Meter, 72 Manufacturer Specific, 86 Version. */
        const char *type_str = (nd->generic_type == 0x10 || nd->generic_type == 0x11)
                               ? "HAE_SWITCH" : "ZWAVE_DEVICE";
        const char *cc_str   = (nd->generic_type == 0x10 || nd->generic_type == 0x11)
                               ? "20 25 32 72 86" : "20 72 86";

        pos += (size_t)snprintf(devs + pos, sizeof(devs) - pos,
            "<device>"
            "<uuid>%s</uuid>"
            "<name>%s</name>"
            "<type>%s</type>"
            "<nodeId>%u</nodeId>"
            "<ccList>%s</ccList>"
            "<CurrentState>%d</CurrentState>"
            "</device>",
            euuid, ename, type_str, nd->node_id, cc_str, nd->state);
    }
    snprintf(devs + pos, sizeof(devs) - pos, "</devices>");
    send_specific1_resp(bxt, caller, req_id, "GetDevices", devs);
}

static void dispatch_frame(zw_bxt_t *bxt, const char *xml) {
    if (!strstr(xml, "<action") || !strstr(xml, "class=\"invoke\"")) return;

    char dest[96], caller[96], req_id[64];
    if (!xml_attr(xml, "destuuid", dest, sizeof(dest))) return;
    if (strcmp(dest, bxt->our_uuid) != 0) return;

    xml_attr(xml, "uuid", caller, sizeof(caller));
    xml_attr(xml, "requestid", req_id, sizeof(req_id));

    if (strstr(xml, "<u:GetDevices")) {
        handle_get_devices(bxt, caller, req_id);
    } else if (strstr(xml, "<u:basicSet")) {
        char uuid[64], st[16];
        if (xml_elem(xml, "uuid", uuid, sizeof(uuid)) &&
            xml_elem(xml, "state", st, sizeof(st))) {
            zw_node_t *nd = find_node_by_uuid(bxt->ctrl, uuid);
            if (nd) {
                zw_send_basic_set(bxt->ser, bxt->ctrl, nd->node_id, atoi(st) ? 1 : 0);
            }
        }
        send_specific1_resp(bxt, caller, req_id, "basicSet", "");
    } else if (strstr(xml, "<u:SetDeviceName")) {
        char uuid[64], name[64];
        if (xml_elem(xml, "uuid", uuid, sizeof(uuid)) &&
            xml_elem(xml, "deviceName", name, sizeof(name))) {
            zw_node_t *nd = find_node_by_uuid(bxt->ctrl, uuid);
            if (nd) {
                xml_unescape(name);   /* stored plain, escaped once on output */
                snprintf(nd->name, sizeof(nd->name), "%s", name);
                if (bxt->store_path) zw_store_save(bxt->store_path, bxt->ctrl);
            }
        }
        send_specific1_resp(bxt, caller, req_id, "SetDeviceName", "");
    } else if (strstr(xml, "<u:IncludeDevice")) {
        char ev[24];
        if (xml_elem(xml, "event", ev, sizeof(ev)) && strcmp(ev, "add") == 0) {
            zw_start_include(bxt->ser, bxt->ctrl, 0);
        } else {
            zw_stop_include(bxt->ser, bxt->ctrl);
        }
        send_specific1_resp(bxt, caller, req_id, "IncludeDevice", "");
    } else if (strstr(xml, "<u:ExcludeDevice")) {
        char ev[24];
        if (xml_elem(xml, "event", ev, sizeof(ev)) && strcmp(ev, "delete") == 0) {
            zw_start_exclude(bxt->ser, bxt->ctrl, 0);
        } else {
            zw_stop_exclude(bxt->ser, bxt->ctrl);
        }
        send_specific1_resp(bxt, caller, req_id, "ExcludeDevice", "");
    } else if (strstr(xml, "<u:NodeNeighborUpdate")) {
        zw_heal_network(bxt->ser, bxt->ctrl);
        send_specific1_resp(bxt, caller, req_id, "NodeNeighborUpdate", "");
    }
}

int zw_bxt_poll(zw_bxt_t *bxt, int timeout_ms) {
    if (!bxt || bxt->sock_fd < 0) return -1;
    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(bxt->sock_fd, &rfds);
    struct timeval tv = { .tv_sec = timeout_ms / 1000, .tv_usec = (timeout_ms % 1000) * 1000 };
    int r = select(bxt->sock_fd + 1, &rfds, NULL, NULL, &tv);
    if (r <= 0) return r;

    size_t space = sizeof(bxt->rx_buf) - 1 - bxt->rx_len;
    /* A full buffer without a NUL holds no complete frame we can use: drop it. */
    if (space == 0) { bxt->rx_len = 0; space = sizeof(bxt->rx_buf) - 1; }
    ssize_t n = read(bxt->sock_fd, bxt->rx_buf + bxt->rx_len, space);
    if (n <= 0) return -1;
    bxt->rx_len += (size_t)n;

    size_t start = 0;
    for (size_t i = 0; i < bxt->rx_len; i++) {
        if (bxt->rx_buf[i] == '\0') {
            dispatch_frame(bxt, bxt->rx_buf + start);
            start = i + 1;
        }
    }
    if (start > 0) {
        size_t rem = bxt->rx_len - start;
        if (rem > 0) memmove(bxt->rx_buf, bxt->rx_buf + start, rem);
        bxt->rx_len = rem;
    }
    return 1;
}
