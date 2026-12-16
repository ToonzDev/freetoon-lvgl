/* See ble_decode.h. Every read is bounds-checked against the advertisement
 * length: the input comes over the air from anyone in range. */
#include "ble_decode.h"
#include <ctype.h>
#include <string.h>

/* ---------------------------------------------------------------- HCI */

static int parse_legacy(const uint8_t * p, size_t n, ble_adv_cb cb, void * ctx) {
    /* p = after the subevent byte: num_reports, then per report
     * evt_type, addr_type, addr[6] (little endian), len, data[len], rssi.
     * (Interleaved per report, as the kernel and every controller in
     * practice do; num_reports is nearly always 1.) */
    if (n < 1) return -1;
    int num = p[0];
    size_t o = 1;
    /* check the whole event first: report nothing from a malformed one */
    size_t chk = o;
    for (int i = 0; i < num; i++) {
        if (chk + 9 > n) return -1;
        size_t dl = p[chk + 8];
        if (dl > 31 || chk + 9 + dl + 1 > n) return -1;
        chk += 9 + dl + 1;
    }
    for (int i = 0; i < num; i++) {
        ble_adv_t a;
        a.evt_type  = p[o];
        a.addr_type = p[o + 1];
        for (int k = 0; k < 6; k++) a.addr[k] = p[o + 2 + 5 - k];   /* stored as printed: MSB first */
        a.len  = p[o + 8];
        a.data = p + o + 9;
        a.rssi = (int8_t)p[o + 9 + a.len];
        if (cb) cb(&a, ctx);
        o += 9 + (size_t)a.len + 1;
    }
    return num;
}

static int parse_extended(const uint8_t * p, size_t n, ble_adv_cb cb, void * ctx) {
    /* LE Extended Advertising Report: num_reports, then per report
     * evt_type(2) addr_type addr[6] phy1 phy2 sid txpower rssi
     * interval(2) direct_type direct_addr[6] len data[len]. Only seen when
     * someone else (bluetoothd, kernel) runs an extended scan. */
    if (n < 1) return -1;
    int num = p[0];
    size_t chk = 1;
    for (int i = 0; i < num; i++) {
        if (chk + 24 > n) return -1;
        size_t dl = p[chk + 23];
        if (chk + 24 + dl > n) return -1;
        chk += 24 + dl;
    }
    size_t o = 1;
    for (int i = 0; i < num; i++) {
        unsigned et = (unsigned)p[o] | ((unsigned)p[o + 1] << 8);
        ble_adv_t a;
        /* event-type bits (3 scan response, 0 connectable, 1 scannable) to the
         * legacy codes: 4 SCAN_RSP, 0 ADV_IND, 2 ADV_SCAN_IND, 3 ADV_NONCONN_IND */
        a.evt_type  = (et & 0x08) ? 4 : (et & 0x01) ? 0 : (et & 0x02) ? 2 : 3;
        a.addr_type = p[o + 2] & 1;
        for (int k = 0; k < 6; k++) a.addr[k] = p[o + 3 + 5 - k];
        a.rssi = (int8_t)p[o + 13];
        size_t dl = p[o + 23];
        a.len  = (uint8_t)(dl > 255 ? 255 : dl);
        a.data = p + o + 24;
        if (cb) cb(&a, ctx);
        o += 24 + dl;
    }
    return num;
}

int ble_hci_parse(const uint8_t * pkt, size_t n, ble_adv_cb cb, void * ctx) {
    if (!pkt || n < 5 || pkt[0] != 0x04 || pkt[1] != 0x3E) return 0;
    size_t plen = pkt[2];
    if (plen + 3 > n) return -1;              /* truncated read */
    const uint8_t * p = pkt + 3;
    if (p[0] == 0x02) return parse_legacy(p + 1, plen - 1, cb, ctx);
    if (p[0] == 0x0D) return parse_extended(p + 1, plen - 1, cb, ctx);
    return 0;
}

/* ---------------------------------------------------------------- helpers */

static inline unsigned u16le(const uint8_t * b) { return (unsigned)b[0] | ((unsigned)b[1] << 8); }
static inline int      s16le(const uint8_t * b) { return (int16_t)u16le(b); }
static inline unsigned u24le(const uint8_t * b) { return u16le(b) | ((unsigned)b[2] << 16); }
static inline unsigned u16be(const uint8_t * b) { return ((unsigned)b[0] << 8) | b[1]; }
static inline int      s16be(const uint8_t * b) { return (int16_t)u16be(b); }

const char * ble_kind_name(int kind) {
    switch (kind) {
    case BLE_K_BTHOME:     return "BTHome";
    case BLE_K_BTHOME_ENC: return "BTHome (versleuteld)";
    case BLE_K_ATC:        return "ATC";
    case BLE_K_PVVX:       return "PVVX";
    case BLE_K_GOVEE:      return "Govee";
    case BLE_K_SWITCHBOT:  return "SwitchBot";
    default:               return "";
    }
}

char * ble_addr_str(const uint8_t addr[6], char * buf) {
    static const char hx[] = "0123456789ABCDEF";
    for (int i = 0; i < 6; i++) {
        buf[i * 3]     = hx[addr[i] >> 4];
        buf[i * 3 + 1] = hx[addr[i] & 15];
        buf[i * 3 + 2] = i < 5 ? ':' : 0;
    }
    return buf;
}

static int hexval(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    c = tolower(c);
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

int ble_addr_parse(const char * s, uint8_t addr[6]) {
    if (!s) return -1;
    for (int i = 0; i < 6; i++) {
        int h = hexval((unsigned char)s[0]), l = h < 0 ? -1 : hexval((unsigned char)s[1]);
        if (h < 0 || l < 0) return -1;
        addr[i] = (uint8_t)(h << 4 | l);
        s += 2;
        if (i < 5 && *s == ':') s++;
    }
    return 0;
}

/* ---------------------------------------------------------------- BTHome v2 */

/* Data size of each BTHome v2 object id (bthome.io/format); 0 = unknown id:
 * parsing stops there (the size of what follows is not known). -1 = a
 * length byte follows (text, raw). */
static int bthome_size(int id) {
    if (id >= 0x00 && id <= 0x2F) {
        static const signed char s[0x30] = {
            1, 1, 2, 2, 3, 3, 2, 2, 2, 1, 3, 3, 2, 2, 2, 1,   /* 00..0F */
            1, 1, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,   /* 10..1F */
            1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,   /* 20..2F */
        };
        return s[id];
    }
    switch (id) {
    case 0x3A: return 1;               /* button event */
    case 0x3C: return 2;               /* dimmer event */
    case 0x3D: return 2;               /* count u16 */
    case 0x3E: return 4;               /* count u32 */
    case 0x3F: return 2;               /* rotation */
    case 0x40: case 0x41: return 2;    /* distance */
    case 0x42: return 3;               /* duration */
    case 0x43: case 0x44: case 0x45: return 2;   /* current, speed, temperature 0.1 */
    case 0x46: return 1;               /* UV index */
    case 0x47: case 0x48: case 0x49: case 0x4A: return 2;
    case 0x4B: return 3;
    case 0x4C: case 0x4D: case 0x4E: case 0x4F: case 0x50: return 4;
    case 0x51: case 0x52: return 2;
    case 0x3B: case 0x53: case 0x54: return -1;   /* command, text, raw: length byte */
    case 0x55: return 4;
    case 0x56: return 2;
    case 0x57: case 0x58: case 0x59: return 1;
    case 0x5A: return 2;
    case 0x5B: case 0x5C: return 4;
    case 0x5D: case 0x5E: case 0x5F: return 2;
    case 0x60: return 1;
    case 0x61: return 2;
    case 0xF0: return 2;
    case 0xF1: return 4;
    case 0xF2: return 3;
    default:   return 0;
    }
}

static int decode_bthome(const uint8_t * d, size_t n, ble_reading_t * r) {
    /* d = after the UUID: device info byte, then objects */
    if (n < 1) return BLE_K_NONE;
    int info = d[0];
    if ((info >> 5) != 2) return BLE_K_NONE;          /* v2 only */
    r->trigger = (info >> 2) & 1;
    if (info & 1) return BLE_K_BTHOME_ENC;
    int btn_idx = 0;
    size_t i = 1;
    while (i < n) {
        int id = d[i++];
        int sz = bthome_size(id);
        if (sz == 0) break;                           /* unknown id: stop */
        if (sz < 0) {
            if (i >= n) break;
            if (id == 0x3B) sz = 1 + (d[i++] & 0x1F);   /* command: opcode + args */
            else            sz = d[i++];               /* text, raw */
        }
        if (i + (size_t)sz > n) break;                /* truncated */
        const uint8_t * v = d + i;
        switch (id) {
        case 0x00: r->pid = v[0]; r->have |= BV_PID; break;
        case 0x01: if (!(r->have & BV_BATT)) { r->batt_pct = v[0]; r->have |= BV_BATT; } break;
        case 0x02: if (!(r->have & BV_TEMP)) { r->temp_c = s16le(v) / 100.0f; r->have |= BV_TEMP; } break;
        case 0x45: if (!(r->have & BV_TEMP)) { r->temp_c = s16le(v) / 10.0f;  r->have |= BV_TEMP; } break;
        case 0x57: if (!(r->have & BV_TEMP)) { r->temp_c = (int8_t)v[0];       r->have |= BV_TEMP; } break;
        case 0x58: if (!(r->have & BV_TEMP)) { r->temp_c = (int8_t)v[0] * 0.35f; r->have |= BV_TEMP; } break;
        case 0x03: if (!(r->have & BV_HUM)) { r->hum_pct = u16le(v) / 100.0f; r->have |= BV_HUM; } break;
        case 0x2E: if (!(r->have & BV_HUM)) { r->hum_pct = v[0];               r->have |= BV_HUM; } break;
        case 0x04: if (!(r->have & BV_PRESS)) { r->press_hpa = u24le(v) / 100.0f; r->have |= BV_PRESS; } break;
        case 0x05: if (!(r->have & BV_ILLUM)) { r->illum_lux = u24le(v) / 100.0f; r->have |= BV_ILLUM; } break;
        case 0x0C: if (!(r->have & BV_VOLT)) { r->volt_v = u16le(v) / 1000.0f; r->have |= BV_VOLT; } break;
        case 0x4A: if (!(r->have & BV_VOLT)) { r->volt_v = u16le(v) / 10.0f;   r->have |= BV_VOLT; } break;
        case 0x12: if (!(r->have & BV_CO2)) { r->co2_ppm = (int)u16le(v); r->have |= BV_CO2; } break;
        case 0x11: if (!(r->have & BV_OPENING)) { r->opening = v[0] ? 1 : 0; r->have |= BV_OPENING; } break;
        case 0x1A: if (!(r->have & BV_DOOR)) { r->door = v[0] ? 1 : 0; r->have |= BV_DOOR; } break;
        case 0x21: if (!(r->have & BV_MOTION)) { r->motion = v[0] ? 1 : 0; r->have |= BV_MOTION; } break;
        case 0x23: if (!(r->have & BV_OCCUPANCY)) { r->occupancy = v[0] ? 1 : 0; r->have |= BV_OCCUPANCY; } break;
        case 0x2D: if (!(r->have & BV_WINDOW)) { r->window = v[0] ? 1 : 0; r->have |= BV_WINDOW; } break;
        case 0x3A:
            /* one object per button, in order; 0 = nothing on that button */
            if (!(r->have & BV_BUTTON) && v[0] != BLE_BTN_NONE) {
                r->button = v[0]; r->button_idx = btn_idx; r->have |= BV_BUTTON;
            }
            if (btn_idx < BLE_MAX_BUTTONS) r->btn[btn_idx] = v[0];
            btn_idx++;
            r->nbtn = btn_idx;
            break;
        default: break;
        }
        i += (size_t)sz;
    }
    return BLE_K_BTHOME;
}

/* ---------------------------------------------------------------- 0x181A */

static int decode_181a(const ble_adv_t * a, const uint8_t * d, size_t n, ble_reading_t * r) {
    if (n == 13) {
        /* ATC1441: MAC (big endian) temp_be/10 hum% batt% mv_be counter */
        if (memcmp(d, a->addr, 6) != 0) return BLE_K_NONE;
        r->temp_c   = s16be(d + 6) / 10.0f;
        r->hum_pct  = d[8];
        r->batt_pct = d[9];
        r->volt_v   = u16be(d + 10) / 1000.0f;
        r->pid      = d[12];
        r->have = BV_TEMP | BV_HUM | BV_BATT | BV_VOLT | BV_COUNTER;
        if (r->hum_pct > 100 || r->batt_pct > 100) return BLE_K_NONE;
        return BLE_K_ATC;
    }
    if (n == 15) {
        /* PVVX custom: MAC (little endian) temp/100 hum/100 mv batt% counter flags */
        for (int k = 0; k < 6; k++) if (d[k] != a->addr[5 - k]) return BLE_K_NONE;
        r->temp_c   = s16le(d + 6) / 100.0f;
        r->hum_pct  = u16le(d + 8) / 100.0f;
        r->volt_v   = u16le(d + 10) / 1000.0f;
        r->batt_pct = d[12];
        r->pid      = d[13];
        r->have = BV_TEMP | BV_HUM | BV_BATT | BV_VOLT | BV_COUNTER;
        if (r->hum_pct > 100.5f || r->batt_pct > 100) return BLE_K_NONE;
        return BLE_K_PVVX;
    }
    return BLE_K_NONE;
}

/* ---------------------------------------------------------------- Govee */

static int decode_govee(const uint8_t * m, size_t n, ble_reading_t * r) {
    /* m = manufacturer data including the 2-byte company id */
    if (n == 8 && m[0] == 0x88 && m[1] == 0xEC) {
        /* H5075 & co: 88 EC 00 <3 bytes: temp*10000 + hum*10, bit 23 = minus> batt 00 */
        unsigned v = ((unsigned)m[3] << 16) | ((unsigned)m[4] << 8) | m[5];
        int neg = (v & 0x800000) != 0;
        v &= 0x7FFFFF;
        float t = (float)(v / 1000) / 10.0f;
        r->temp_c   = neg ? -t : t;
        r->hum_pct  = (float)(v % 1000) / 10.0f;
        r->batt_pct = m[6] & 0x7F;
        r->have = BV_TEMP | BV_HUM | BV_BATT;
        if (r->batt_pct > 100) return BLE_K_NONE;
        return BLE_K_GOVEE;
    }
    if (n == 11 && m[0] == 0x01 && m[1] == 0x88 && m[2] == 0xEC) {
        /* H5179: 01 88 EC 00 01 01 temp_le/100 hum_le/100 batt */
        r->temp_c   = s16le(m + 6) / 100.0f;
        r->hum_pct  = u16le(m + 8) / 100.0f;
        r->batt_pct = m[10];
        r->have = BV_TEMP | BV_HUM | BV_BATT;
        if (r->hum_pct > 100.5f || r->batt_pct > 100) return BLE_K_NONE;
        return BLE_K_GOVEE;
    }
    return BLE_K_NONE;
}

/* ---------------------------------------------------------------- SwitchBot */

static int decode_switchbot(const uint8_t * d, size_t n, ble_reading_t * r) {
    /* d = after the UUID: type ('T' meter, 'i' meter plus; bit 7 = encrypted
     * flag on some firmware), status, battery, temp fraction (low nibble),
     * temp whole (bit 7 set = above zero), humidity */
    if (n < 6) return BLE_K_NONE;
    int type = d[0] & 0x7F;
    if (type != 'T' && type != 'i') return BLE_K_NONE;
    float t = (float)(d[4] & 0x7F) + (float)(d[3] & 0x0F) / 10.0f;
    r->temp_c   = (d[4] & 0x80) ? t : -t;
    r->hum_pct  = d[5] & 0x7F;
    r->batt_pct = d[2] & 0x7F;
    r->have = BV_TEMP | BV_HUM | BV_BATT;
    if (r->hum_pct > 100 || r->batt_pct > 100) return BLE_K_NONE;
    return BLE_K_SWITCHBOT;
}

/* ---------------------------------------------------------------- vendors */

static const char * company_name(unsigned id) {
    switch (id) {
    case 0x004C: return "Apple";
    case 0x0006: return "Microsoft";
    case 0x0075: return "Samsung";
    case 0x00E0: return "Google";
    case 0x05A7: return "Sonos";
    case 0x0171: return "Amazon";
    case 0x0087: return "Garmin";
    case 0x0157: return "Huami";
    case 0x0499: return "Ruuvi";
    case 0x0969: return "SwitchBot";
    case 0xEC88: return "Govee";
    case 0x0059: return "Nordic";
    case 0x000F: return "Broadcom";
    case 0x0310: return "SGL Italia";
    case 0x02E5: return "Espressif";
    default:     return NULL;
    }
}

static const char * uuid16_name(unsigned u) {
    switch (u) {
    case 0xFE07: return "Sonos";
    case 0xFEF3: case 0xFE9F: case 0xFCF1: case 0xFE2C: return "Google";
    case 0xFD5A: case 0xFD69: return "Samsung";
    case 0xFE95: return "Xiaomi (versleuteld)";
    case 0xFD6F: return "Corona-melder";
    case 0xFCD2: return "BTHome";
    case 0x181A: return "Omgevingssensor";
    case 0xFD3D: case 0x0D00: return "SwitchBot";
    case 0x1812: return "HID";
    default:     return NULL;
    }
}

static void set_vendor(ble_reading_t * r, const char * v) {
    if (v && !r->vendor[0]) snprintf(r->vendor, sizeof r->vendor, "%s", v);
}

/* ---------------------------------------------------------------- decode */

/* the values of a successful decoder into r (r's name stays) */
static void take_values(ble_reading_t * r, const ble_reading_t * t) {
    char name[sizeof r->name];
    memcpy(name, r->name, sizeof name);
    *r = *t;
    memcpy(r->name, name, sizeof name);
}

int ble_decode(const ble_adv_t * a, ble_reading_t * r) {
    memset(r, 0, sizeof *r);
    if (!a || !a->data) return BLE_K_NONE;
    const uint8_t * d = a->data;
    size_t n = a->len;
    int kind = BLE_K_NONE;
    const char * vendor = NULL;
    size_t i = 0;
    while (i < n) {
        size_t L = d[i];
        if (L == 0) break;                   /* early end (padding) */
        if (i + 1 + L > n) break;            /* runs past the data: ignore the rest */
        int type = d[i + 1];
        const uint8_t * v = d + i + 2;
        size_t vn = L - 1;
        if ((type == 0x08 || type == 0x09) && vn > 0) {
            /* local name: printable ASCII only (the UI font has no others) */
            if (type == 0x09 || !r->name[0]) {
                size_t k = 0;
                for (size_t j = 0; j < vn && k + 1 < sizeof r->name; j++)
                    r->name[k++] = (v[j] >= 0x20 && v[j] < 0x7F) ? (char)v[j] : '?';
                r->name[k] = 0;
            }
        } else if (type == 0x16 && vn >= 2 && kind == BLE_K_NONE) {
            unsigned uuid = u16le(v);
            ble_reading_t t;
            memset(&t, 0, sizeof t);
            int k = BLE_K_NONE;
            if (uuid == 0xFCD2) k = decode_bthome(v + 2, vn - 2, &t);
            else if (uuid == 0x181A) k = decode_181a(a, v + 2, vn - 2, &t);
            else if (uuid == 0xFD3D || uuid == 0x0D00) k = decode_switchbot(v + 2, vn - 2, &t);
            if (k != BLE_K_NONE) { take_values(r, &t); kind = k; }
            else if (!vendor) vendor = uuid16_name(uuid);
        } else if (type == 0xFF && vn >= 2 && kind == BLE_K_NONE) {
            unsigned cid = u16le(v);
            ble_reading_t t;
            memset(&t, 0, sizeof t);
            int k = decode_govee(v, vn, &t);
            if (k != BLE_K_NONE) { take_values(r, &t); kind = k; }
            else if (cid == 0x004C && vn >= 4 && v[2] == 0x02 && v[3] == 0x15) vendor = "iBeacon";
            else if (!vendor) vendor = company_name(cid);
        } else if ((type == 0x02 || type == 0x03) && vn >= 2 && !vendor) {
            for (size_t j = 0; j + 1 < vn && !vendor; j += 2) vendor = uuid16_name(u16le(v + j));
        }
        i += 1 + L;
    }
    if (kind == BLE_K_NONE) {
        /* keep only the name and vendor of a device we do not decode */
        char name[sizeof r->name];
        memcpy(name, r->name, sizeof name);
        memset(r, 0, sizeof *r);
        memcpy(r->name, name, sizeof name);
        set_vendor(r, vendor);
    }
    r->kind = kind;
    return kind;
}

/* ---------------------------------------------------------------- hcidump */

size_t ble_hcidump_next(FILE * f, uint8_t * buf, size_t cap) {
    /* Lines: "> 04 3E 25 02 ..." starts a received packet, "  18 11 ..."
     * continues it; "< ..." (sent) and anything else end it. */
    char line[512];
    size_t n = 0;
    int in = 0;
    for (;;) {
        long pos = ftell(f);
        if (!fgets(line, sizeof line, f)) return n;
        if (line[0] == '>' || line[0] == '<') {
            if (in) { fseek(f, pos, SEEK_SET); return n; }   /* the next one starts */
            if (line[0] == '<') continue;
            in = 1;
        } else if (!(in && line[0] == ' ')) {
            if (in) return n;
            continue;
        }
        for (char * p = line + 1; *p; ) {
            while (*p == ' ' || *p == '\t') p++;
            int h = hexval((unsigned char)p[0]), l = h < 0 ? -1 : hexval((unsigned char)p[1]);
            if (h < 0 || l < 0) break;
            if (n < cap) buf[n++] = (uint8_t)(h << 4 | l);
            p += 2;
        }
    }
}
