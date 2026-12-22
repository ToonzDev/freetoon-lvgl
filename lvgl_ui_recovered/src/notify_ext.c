/* See notify_ext.h. */
#include "notify_ext.h"
#include "notify.h"
#include "settings.h"
#include "screens.h"
#include "display.h"
#include "i18n.h"
#include "icons.h"
#include "homey_parse.h"     /* hy_fold_text */
#include "sound.h"
#include "lvgl.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

enum { PR_INFO = 0, PR_NORMAL = 1, PR_URGENT = 2 };

typedef struct {
    char id[40];
    char title[96];
    char text[400];
    char sender[40];
    char icon[16];
    int  prio;
    int  timeout;            /* s, 0 = until OK (urgent) */
    long t;                  /* received */
} nx_t;

static pthread_mutex_t g_mtx = PTHREAD_MUTEX_INITIALIZER;
static nx_t g_q[NOTIFY_QUEUE];      /* [0] = the one shown (once g_shown) */
static int  g_qn = 0;
static int  g_shown = 0;            /* g_q[0] is on screen */
static int  g_redraw = 0;           /* g_q[0] changed while shown */
static int  g_close = 0;            /* close the shown one (clear request) */
static long g_rate[10];             /* times of the last 10 posts */
static int  g_rate_i = 0;
static unsigned g_seq = 0;

/* ---- small JSON reader (flat object, string / number / bool values) ---- */

static const char * json_val(const char * b, const char * key) {
    char k[40];
    snprintf(k, sizeof k, "\"%s\"", key);
    const char * p = b;
    while ((p = strstr(p, k)) != NULL) {
        p += strlen(k);
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        if (*p != ':') continue;
        p++;
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        return p;
    }
    return NULL;
}

static void put_utf8(char * o, size_t n, size_t * w, unsigned cp) {
    char tmp[4]; int k = 0;
    if (cp < 0x80)       tmp[k++] = (char)cp;
    else if (cp < 0x800) { tmp[k++] = (char)(0xC0 | (cp >> 6)); tmp[k++] = (char)(0x80 | (cp & 0x3F)); }
    else                 { tmp[k++] = (char)(0xE0 | (cp >> 12)); tmp[k++] = (char)(0x80 | ((cp >> 6) & 0x3F));
                           tmp[k++] = (char)(0x80 | (cp & 0x3F)); }
    for (int i = 0; i < k && *w + 1 < n; i++) o[(*w)++] = tmp[i];
}

static int json_str(const char * b, const char * key, char * o, size_t n) {
    const char * p = json_val(b, key);
    if (!p || *p != '"' || n == 0) return 0;
    p++;
    size_t w = 0;
    while (*p && *p != '"') {
        if (*p == '\\' && p[1]) {
            p++;
            char c = *p++;
            if (c == 'n')      { if (w + 1 < n) o[w++] = '\n'; }
            else if (c == 't') { if (w + 1 < n) o[w++] = ' '; }
            else if (c == 'u') {
                unsigned cp = 0; int ok = 1;
                for (int i = 0; i < 4; i++) {
                    char h = p[i];
                    if (!h) { ok = 0; break; }
                    cp = cp * 16 + (unsigned)(h >= '0' && h <= '9' ? h - '0' : h >= 'a' && h <= 'f' ? h - 'a' + 10 :
                                              h >= 'A' && h <= 'F' ? h - 'A' + 10 : 0);
                }
                if (!ok) break;
                p += 4;
                put_utf8(o, n, &w, cp);
            } else if (c == 'r' || c == 'b' || c == 'f') {
                /* dropped */
            } else if (w + 1 < n) o[w++] = c;              /* \" \\ \/ */
            continue;
        }
        if (w + 1 < n) o[w++] = *p;
        p++;
    }
    o[w] = 0;
    return 1;
}

static int json_int(const char * b, const char * key, int * out) {
    const char * p = json_val(b, key);
    if (!p) return 0;
    if (*p == '"') p++;                                    /* "60" as a string too */
    if (!(*p == '-' || (*p >= '0' && *p <= '9'))) return 0;
    *out = atoi(p);
    return 1;
}

static int json_true(const char * b, const char * key) {
    const char * p = json_val(b, key);
    return p && (!strncmp(p, "true", 4) || *p == '1' || !strncmp(p, "\"true\"", 6));
}

/* The UI fonts have no Latin-1: fold to ASCII, line by line (keeps \n). */
static void fold_lines(char * s) {
    char out[400];
    size_t w = 0;
    char * line = s;
    for (;;) {
        char * nl = strchr(line, '\n');
        if (nl) *nl = 0;
        char tmp[400];
        snprintf(tmp, sizeof tmp, "%s", line);
        hy_fold_text(tmp);
        for (char * c = tmp; *c && w + 2 < sizeof out; c++) out[w++] = *c;
        if (!nl) break;
        if (w + 2 < sizeof out) out[w++] = '\n';
        line = nl + 1;
    }
    out[w] = 0;
    snprintf(s, 400, "%s", out);
}

/* ---- posting (any thread) ----------------------------------------------- */

int notify_ext_quiet_now(void) {
    int f = settings.notify_quiet_from, t = settings.notify_quiet_to;
    if (settings.notify_quiet_on == 0) return 0;                   /* switched off: the times are kept, not used */
    if (f == t || f < 0 || f > 23 || t < 0 || t > 23) return 0;
    time_t now = time(NULL);
    struct tm lt;
    localtime_r(&now, &lt);
    int h = lt.tm_hour;
    return f < t ? (h >= f && h < t) : (h >= f || h < t);
}

static int find_id(const char * id) {
    if (!id[0]) return -1;
    for (int i = 0; i < g_qn; i++) if (!strcmp(g_q[i].id, id)) return i;
    return -1;
}

static void remove_at(int i) {
    if (i < 0 || i >= g_qn) return;
    memmove(&g_q[i], &g_q[i + 1], sizeof g_q[0] * (size_t)(g_qn - i - 1));
    g_qn--;
}

/* Fold, check and queue one notification; also to the inbox. */
static int post_core(nx_t n, const char * via) {
    hy_fold_text(n.title);
    fold_lines(n.text);
    hy_fold_text(n.sender);
    hy_fold_text(n.icon);
    if (!n.title[0] && !n.text[0]) return NOTIFY_ERR_BAD;
    if (!n.sender[0]) snprintf(n.sender, sizeof n.sender, "%s", via ? via : "");
    if (n.timeout < 5) n.timeout = 5;
    if (n.timeout > 3600) n.timeout = 3600;
    if (n.prio == PR_URGENT) n.timeout = 0;
    n.t = (long)time(NULL);

    /* rate limit: an 11th post within 60 s is dropped (g_rate is a ring of
     * the last 10 post times; g_rate_i points at the oldest) */
    pthread_mutex_lock(&g_mtx);
    long oldest = g_rate[g_rate_i];
    if (oldest && n.t - oldest < 60) {
        pthread_mutex_unlock(&g_mtx);
        fprintf(stderr, "[notify] rate limit: dropped '%s'\n", n.title);
        return NOTIFY_ERR_RATE;
    }
    g_rate[g_rate_i] = n.t;
    g_rate_i = (g_rate_i + 1) % 10;

    char key[40];
    if (n.id[0]) snprintf(key, sizeof key, "%s", n.id);
    else         snprintf(key, sizeof key, "n%u", ++g_seq);

    int i = find_id(n.id);
    if (i >= 0) {                                          /* same id: replace */
        g_q[i] = n;
        if (i == 0 && g_shown) g_redraw = 1;
    } else {
        /* urgent goes before everything that is not urgent (also before
         * the one shown); others at the end. Full: drop the last waiting. */
        int pos = g_qn;
        if (n.prio == PR_URGENT) {
            pos = 0;
            while (pos < g_qn && g_q[pos].prio == PR_URGENT) pos++;
        }
        if (g_qn == NOTIFY_QUEUE) {
            if (pos >= NOTIFY_QUEUE) pos = NOTIFY_QUEUE - 1;
            g_qn--;
        }
        memmove(&g_q[pos + 1], &g_q[pos], sizeof g_q[0] * (size_t)(g_qn - pos));
        g_q[pos] = n;
        g_qn++;
        if (pos == 0 && g_shown) g_redraw = 1;             /* urgent replaces the card shown */
    }
    pthread_mutex_unlock(&g_mtx);

    /* the inbox keeps it too (happ_usermsg, as FreeToon's own messages) */
    char inbox[520];
    if (n.title[0] && n.text[0]) snprintf(inbox, sizeof inbox, "%s: %s", n.title, n.text);
    else                         snprintf(inbox, sizeof inbox, "%s", n.title[0] ? n.title : n.text);
    for (char * c = inbox; *c; c++) if (*c == '\n') *c = ' ';
    notify_show("extern", key, inbox);
    fprintf(stderr, "[notify] %s via %s: '%s' (prio %d, %d s)\n", key, via ? via : "?", n.title, n.prio, n.timeout);
    return NOTIFY_OK;
}

int notify_ext_post_json(const char * body, size_t len, const char * via) {
    if (!settings.notify_enabled) return NOTIFY_ERR_OFF;
    static char b[2048];
    static pthread_mutex_t pm = PTHREAD_MUTEX_INITIALIZER;   /* guards b */
    pthread_mutex_lock(&pm);
    if (len >= sizeof b) len = sizeof b - 1;
    memcpy(b, body, len);
    b[len] = 0;

    nx_t n;
    memset(&n, 0, sizeof n);
    json_str(b, "id", n.id, sizeof n.id);
    hy_fold_text(n.id);

    if (json_true(b, "clear")) {                           /* {"id":"x","clear":true} */
        pthread_mutex_unlock(&pm);
        if (!n.id[0]) return NOTIFY_ERR_BAD;
        pthread_mutex_lock(&g_mtx);
        int i = find_id(n.id);
        if (i == 0 && g_shown) g_close = 1;
        else if (i >= 0) remove_at(i);
        pthread_mutex_unlock(&g_mtx);
        notify_clear("extern", n.id);
        fprintf(stderr, "[notify] clear '%s'\n", n.id);
        return NOTIFY_OK;
    }

    json_str(b, "title", n.title, sizeof n.title);
    if (!json_str(b, "text", n.text, sizeof n.text)) json_str(b, "message", n.text, sizeof n.text);
    json_str(b, "sender", n.sender, sizeof n.sender);
    json_str(b, "icon", n.icon, sizeof n.icon);
    char pr[16] = "";
    json_str(b, "priority", pr, sizeof pr);
    n.prio = !strcasecmp(pr, "urgent") || !strcasecmp(pr, "high") ? PR_URGENT
           : !strcasecmp(pr, "info") || !strcasecmp(pr, "low") ? PR_INFO : PR_NORMAL;
    n.timeout = 60;
    json_int(b, "timeout", &n.timeout);
    pthread_mutex_unlock(&pm);

    return post_core(n, via);
}

int notify_ext_post(const char * title, const char * text, const char * priority,
                    const char * icon, const char * sender, const char * id) {
    if (!settings.notify_enabled) return NOTIFY_ERR_OFF;
    nx_t n;
    memset(&n, 0, sizeof n);
    snprintf(n.title, sizeof n.title, "%s", title ? title : "");
    snprintf(n.text, sizeof n.text, "%s", text ? text : "");
    snprintf(n.icon, sizeof n.icon, "%s", icon ? icon : "");
    snprintf(n.sender, sizeof n.sender, "%s", sender ? sender : "");
    snprintf(n.id, sizeof n.id, "%s", id ? id : "");
    const char * pr = priority ? priority : "";
    n.prio = !strcasecmp(pr, "urgent") || !strcasecmp(pr, "high") ? PR_URGENT
           : !strcasecmp(pr, "info") || !strcasecmp(pr, "low") ? PR_INFO : PR_NORMAL;
    n.timeout = 60;
    return post_core(n, sender);
}

void notify_ext_new_token(void) {
    unsigned char r[12];
    FILE * f = fopen("/dev/urandom", "rb");
    size_t got = f ? fread(r, 1, sizeof r, f) : 0;
    if (f) fclose(f);
    if (got != sizeof r) {                                 /* no urandom (sim): time + pid */
        unsigned long s = (unsigned long)time(NULL) ^ (unsigned long)(size_t)&got;
        for (size_t i = 0; i < sizeof r; i++) { s = s * 1103515245UL + 12345UL; r[i] = (unsigned char)(s >> 16); }
    }
    static const char hx[] = "0123456789abcdef";
    size_t o = 0;
    for (size_t i = 0; i < sizeof r && o + 2 < sizeof settings.notify_token; i++) {
        settings.notify_token[o++] = hx[r[i] >> 4];
        settings.notify_token[o++] = hx[r[i] & 15];
    }
    settings.notify_token[o] = 0;
}

/* ---- the card (LVGL thread) --------------------------------------------- */

static lv_obj_t * g_card = NULL, * g_cnt = NULL, * g_more = NULL;
static long g_shown_at = 0;
static char g_sid[40];              /* the card on screen: id + time received */
static long g_st = 0;

static uint32_t prio_col(int p) {
    return p == PR_URGENT ? 0xe53935 : p == PR_INFO ? 0x3b82f6 : 0xf59e0b;
}

static void pulse_cb(void * o, int32_t v) { lv_obj_set_style_bg_opa((lv_obj_t *)o, (lv_opa_t)v, 0); }

static void card_close(void) {
    if (g_card) { lv_obj_del(g_card); g_card = NULL; g_cnt = g_more = NULL; }
    pthread_mutex_lock(&g_mtx);
    if (g_shown) {
        /* the one on screen, not blindly [0]: an urgent one can have been
         * put in front just before OK was tapped */
        for (int i = 0; i < g_qn; i++)
            if (!strcmp(g_q[i].id, g_sid) && g_q[i].t == g_st) { remove_at(i); break; }
        g_shown = 0;
    }
    g_close = g_redraw = 0;
    pthread_mutex_unlock(&g_mtx);
}

#ifdef SIM
/* sim `closetest`: a notification from outside covers every screen until OK (by design); close it like OK. */
int notify_ext_sim_close(void) { int was = g_card != NULL; if (was) card_close(); return was; }
#endif

static void on_ok(lv_event_t * e) {
    (void)e;
    /* ToonChat posts ids starting "tc-": OK also clears its inbox entry (the
     * inbox key is the id); other senders' messages stay in the inbox */
    if (strncmp(g_sid, "tc-", 3) == 0) notify_clear("extern", g_sid);
    card_close();
}

static void icon_make(lv_obj_t * parent, const nx_t * n, uint32_t col, int x, int y) {
    const lv_img_dsc_t * img = NULL;
    const char * sym = NULL;
    const char * k = n->icon;
    /* water / leak: no water symbol in the font and icon_drop (14 px) /
     * icon_faucet (40 px) look coarse this big: the warning triangle */
    if (!strcasecmp(k, "water") || !strcasecmp(k, "leak"))        sym = LV_SYMBOL_WARNING;
    else if (!strcasecmp(k, "fire") || !strcasecmp(k, "smoke"))   img = &icon_flame;
    else if (!strcasecmp(k, "bin") || !strcasecmp(k, "waste"))    img = &icon_trash_lg;
    else if (!strcasecmp(k, "door") || !strcasecmp(k, "home"))    sym = LV_SYMBOL_HOME;
    else if (!strcasecmp(k, "warning") || !strcasecmp(k, "alert")) sym = LV_SYMBOL_WARNING;
    else if (!strcasecmp(k, "mail") || !strcasecmp(k, "post"))    sym = LV_SYMBOL_ENVELOPE;
    else if (!strcasecmp(k, "power") || !strcasecmp(k, "energy")) sym = LV_SYMBOL_CHARGE;
    else if (!strcasecmp(k, "ok") || !strcasecmp(k, "check"))     sym = LV_SYMBOL_OK;
    else if (!strcasecmp(k, "none"))                               return;
    else sym = n->prio == PR_URGENT ? LV_SYMBOL_WARNING : LV_SYMBOL_BELL;   /* "bell" + unknown */
    if (img) {
        lv_obj_t * im = lv_img_create(parent);
        lv_img_set_src(im, img);
        int want = SY(48), h = (int)img->header.h;         /* only tiny icons scaled up (coarse) */
        if (h > 0 && h < SY(32)) {
            lv_img_set_size_mode(im, LV_IMG_SIZE_MODE_REAL);
            lv_img_set_zoom(im, (uint16_t)(want * 256 / h));
        }
        lv_obj_set_style_img_recolor(im, lv_color_hex(col), 0);
        lv_obj_set_style_img_recolor_opa(im, LV_OPA_COVER, 0);
        lv_obj_set_pos(im, x, y);
    } else {
        lv_obj_t * l = lv_label_create(parent);
        lv_obj_set_style_text_font(l, SF(48), 0);
        lv_obj_set_style_text_color(l, lv_color_hex(col), 0);
        lv_label_set_text(l, sym);
        lv_obj_set_pos(l, x, y);
    }
}

static void card_build(const nx_t * n, int waiting) {
    if (g_card) { lv_obj_del(g_card); g_card = NULL; }
    int light = settings.home_light_mode;
    uint32_t bg = light ? 0xf4f7fb : 0x0f1a2b, hi = light ? 0x14202e : 0xffffff, dim = light ? 0x5a6b80 : 0x9fb3c8;
    uint32_t col = prio_col(n->prio);

    {   /* a sound by priority (ReToon, sound.h); a redraw of the same post stays silent */
        char key[64];
        snprintf(key, sizeof key, "%s@%ld", n->id, n->t);
        sound_play(n->prio == PR_URGENT ? SOUND_NOTIFY_URGENT :
                   n->prio == PR_NORMAL ? SOUND_NOTIFY_NORMAL : SOUND_NOTIFY_INFO, key);
    }

    g_card = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(g_card);
    lv_obj_set_size(g_card, DISP_HOR, DISP_VER);
    lv_obj_set_style_bg_color(g_card, lv_color_hex(bg), 0);
    lv_obj_set_style_bg_opa(g_card, LV_OPA_COVER, 0);
    lv_obj_add_flag(g_card, LV_OBJ_FLAG_CLICKABLE);        /* taps don't reach the screen below */
    lv_obj_clear_flag(g_card, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t * band = lv_obj_create(g_card);
    lv_obj_remove_style_all(band);
    lv_obj_set_size(band, DISP_HOR, SY(18));
    lv_obj_set_style_bg_color(band, lv_color_hex(col), 0);
    lv_obj_set_style_bg_opa(band, LV_OPA_COVER, 0);
    if (n->prio == PR_URGENT) {
        lv_anim_t a;
        lv_anim_init(&a);
        lv_anim_set_var(&a, band);
        lv_anim_set_exec_cb(&a, pulse_cb);
        lv_anim_set_values(&a, LV_OPA_COVER, LV_OPA_30);
        lv_anim_set_time(&a, 700);
        lv_anim_set_playback_time(&a, 700);
        lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
        lv_anim_start(&a);
    }

    int x0 = SX(60), has_icon = strcasecmp(n->icon, "none") != 0;
    if (has_icon) x0 = SX(170);
    int tw = DISP_HOR - x0 - SX(60);
    int ok_top = DISP_VER - SY(44) - SY(70);               /* the OK button */
    int top = SY(60), bottom = ok_top - SY(30);           /* room for the text block */

    /* title / text / sender as one column, centred in the room above OK */
    lv_obj_t * blk = lv_obj_create(g_card);
    lv_obj_remove_style_all(blk);
    lv_obj_set_width(blk, tw);
    lv_obj_set_height(blk, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(blk, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(blk, SY(14), 0);
    lv_obj_clear_flag(blk, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t * t = lv_label_create(blk);
    lv_obj_set_style_text_font(t, SF(36), 0);
    lv_obj_set_style_text_color(t, lv_color_hex(hi), 0);
    lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(t, tw);
    lv_label_set_text(t, n->title[0] ? n->title : n->text);

    lv_obj_t * x = NULL;
    if (n->title[0] && n->text[0]) {
        x = lv_label_create(blk);
        lv_obj_set_style_text_font(x, SF(24), 0);
        lv_obj_set_style_text_color(x, lv_color_hex(hi), 0);
        lv_label_set_long_mode(x, LV_LABEL_LONG_DOT);
        lv_obj_set_width(x, tw);
        lv_label_set_text(x, n->text);
    }

    lv_obj_t * m = lv_label_create(blk);
    lv_obj_set_style_text_font(m, SF(18), 0);
    lv_obj_set_style_text_color(m, lv_color_hex(dim), 0);
    struct tm lt;
    time_t tt = (time_t)n->t;
    localtime_r(&tt, &lt);
    lv_label_set_text_fmt(m, "%s%s%02d:%02d", n->sender, n->sender[0] ? "  -  " : "", lt.tm_hour, lt.tm_min);

    lv_obj_update_layout(blk);
    int h = lv_obj_get_height(blk);
    if (h > bottom - top && x) {                           /* long text: cut it (...) to fit */
        int cut = lv_obj_get_height(x) - (h - (bottom - top));
        lv_obj_set_height(x, cut > SY(30) ? cut : SY(30));
        lv_obj_update_layout(blk);
        h = lv_obj_get_height(blk);
    }
    int by = top + ((bottom - top) - h) / 2;
    if (by < top) by = top;
    lv_obj_set_pos(blk, x0, by);
    if (has_icon) icon_make(g_card, n, col, SX(60), by + SY(4));

    g_more = lv_label_create(g_card);
    lv_obj_set_style_text_font(g_more, SF(18), 0);
    lv_obj_set_style_text_color(g_more, lv_color_hex(dim), 0);
    lv_obj_align(g_more, LV_ALIGN_TOP_RIGHT, -SX(24), SY(30));
    if (waiting > 0) lv_label_set_text_fmt(g_more, tr("+%d wachtend", "+%d waiting"), waiting);
    else             lv_label_set_text(g_more, "");

    lv_obj_t * ok = lv_btn_create(g_card);
    lv_obj_set_size(ok, SX(240), SY(70));
    lv_obj_align(ok, LV_ALIGN_BOTTOM_MID, 0, -SY(44));
    lv_obj_set_style_bg_color(ok, lv_color_hex(col), 0);
    lv_obj_set_style_radius(ok, 14, 0);
    lv_obj_set_ext_click_area(ok, SX(12));
    lv_obj_add_event_cb(ok, on_ok, LV_EVENT_CLICKED, NULL);
    lv_obj_t * ol = lv_label_create(ok);
    lv_obj_set_style_text_font(ol, SF(28), 0);
    lv_obj_set_style_text_color(ol, lv_color_hex(0xffffff), 0);
    lv_label_set_text(ol, "OK");
    lv_obj_center(ol);

    g_cnt = lv_label_create(g_card);
    lv_obj_set_style_text_font(g_cnt, SF(16), 0);
    lv_obj_set_style_text_color(g_cnt, lv_color_hex(dim), 0);
    lv_obj_align(g_cnt, LV_ALIGN_BOTTOM_RIGHT, -SX(24), -SY(20));
    lv_label_set_text(g_cnt, "");

    lv_obj_move_foreground(g_card);
    g_shown_at = (long)time(NULL);
    snprintf(g_sid, sizeof g_sid, "%s", n->id);
    g_st = n->t;
}

static void tick_cb(lv_timer_t * tm) {
    (void)tm;
    nx_t head;
    int have = 0, waiting = 0, redraw = 0, close = 0, shown;
    pthread_mutex_lock(&g_mtx);
    if (g_qn > 0) { head = g_q[0]; have = 1; waiting = g_qn - 1; }
    redraw = g_redraw; close = g_close;
    g_redraw = 0;
    shown = g_shown;
    pthread_mutex_unlock(&g_mtx);

    if (shown) {
        if (close || !g_card) { card_close(); return; }
        if (redraw && have) card_build(&head, waiting);
        else if (g_more) {
            if (waiting > 0) lv_label_set_text_fmt(g_more, tr("+%d wachtend", "+%d waiting"), waiting);
            else             lv_label_set_text(g_more, "");
        }
        ui_mark_activity();                                /* no auto-dim while it is up */
        if (head.timeout > 0) {
            long left = g_shown_at + head.timeout - (long)time(NULL);
            if (left <= 0) { card_close(); return; }
            if (g_cnt) lv_label_set_text_fmt(g_cnt, tr("sluit over %ld:%02ld", "closes in %ld:%02ld"), left / 60, left % 60);
        } else if (g_cnt) lv_label_set_text(g_cnt, "");
        return;
    }
    if (!have) return;

    /* not shown yet: info only on a screen that is on; normal leaves a dark
     * screen alone in the quiet hours (the inbox has it); urgent always */
    if (ui_is_dimmed()) {
        int skip = head.prio == PR_INFO || (head.prio == PR_NORMAL && notify_ext_quiet_now());
        if (skip) {
            pthread_mutex_lock(&g_mtx);
            if (g_qn > 0 && !strcmp(g_q[0].id, head.id) && g_q[0].t == head.t) remove_at(0);
            pthread_mutex_unlock(&g_mtx);
            fprintf(stderr, "[notify] '%s' only in the inbox (screen dark)\n", head.title);
            return;
        }
        ui_wake_now();                                     /* shown on the next tick, once awake */
        return;
    }
    pthread_mutex_lock(&g_mtx);
    g_shown = 1;
    pthread_mutex_unlock(&g_mtx);
    card_build(&head, waiting);
}

void notify_ext_init(void) {
    static lv_timer_t * t = NULL;
    if (!t) t = lv_timer_create(tick_cb, 300, NULL);
}
