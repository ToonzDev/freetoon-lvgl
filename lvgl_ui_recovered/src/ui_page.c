/* ui_page.c: the page frame. See ui_page.h. */
#include "ui_page.h"
#include "screens.h"
#include "display.h"
#include "settings.h"
#include "theme.h"
#include "ui_style.h"
#include <string.h>

/* Design pixels (1024x600), scaled by SX/SY; the values of STYLEGUIDE section 2. */
#define PAGE_HEADER_DESIGN_H  70
#define PAGE_EDGE_GAP         12   /* close button to the screen edge and to the top */
#define PAGE_BTN_GAP          8    /* between header buttons */
#define PAGE_TITLE_X          24
#define PAGE_MAX_BUTTONS      3
#define PAGE_BTN_MIN_W        120  /* header buttons are at least this wide (Hue uses 140 today) */

/* Per page, kept on the root so a page needs no static state (several can exist). */
typedef struct {
    int       n_buttons;
    lv_coord_t left_x;        /* left edge of the leftmost header button: the title must stop before it */
    int     (*on_close)(void *);
    void     * on_close_ud;
    int        overlay;
    lv_obj_t * root;
    char     * title_txt;     /* the full title: a LONG_DOT label holds the cut text, so measure this */
} page_state_t;

/* Popped after the click event: popping inside it would delete the screen,
 * close button included, while LVGL is still delivering the event to it. */
static void close_async(void * u) {
    (void)u;
    ui_pop();
}

static void on_close(lv_event_t * e) {
    page_state_t * st = lv_event_get_user_data(e);
    if (st && st->on_close && st->on_close(st->on_close_ud)) return;   /* the hook closes it */
    if (st && st->overlay) { lv_obj_del_async(st->root); return; }
    lv_async_call(close_async, NULL);
}

static void free_state(lv_event_t * e) {
    page_state_t * st = lv_event_get_user_data(e);
    if (st->title_txt) lv_mem_free(st->title_txt);
    lv_mem_free(st);
}

/* Keep our own copy of the title text (see title_txt). */
static void keep_title(page_state_t * st, const char * text) {
    if (!text) text = "";
    size_t n = strlen(text) + 1;
    char * c = lv_mem_alloc(n);
    if (!c) return;
    memcpy(c, text, n);
    if (st->title_txt) lv_mem_free(st->title_txt);
    st->title_txt = c;
}

static lv_coord_t btn_h(void) { return (DISP_VER < 600) ? 46 : 50; }

/* Title (and subtitle) as one block, centred on the row of the header buttons, so the text
 * and the buttons share a middle line. Existing screens put the title at a fixed y that sits
 * a few pixels above the buttons' middle. */
static void place_title(ui_page_t * p)
{
    const lv_coord_t row_top = SY(PAGE_EDGE_GAP), row_h = btn_h();
    const lv_coord_t th = lv_font_get_line_height(SF(28));
    const lv_coord_t sh = p->subtitle ? lv_font_get_line_height(SF(12)) + SY(2) : 0;
    lv_coord_t y = row_top + (row_h - (th + sh)) / 2;
    if (y < 0) y = 0;
    lv_obj_align(p->title, LV_ALIGN_TOP_LEFT, PAGE_TITLE_X, y);
    if (p->subtitle) lv_obj_align(p->subtitle, LV_ALIGN_TOP_LEFT, PAGE_TITLE_X, y + th + SY(2));
}

/* The title may use the room between its x and the leftmost header button, and is not wider
 * than its text (so a note placed right of it, or a tip, can sit against it). */
static void fit_title(ui_page_t * p, const page_state_t * st) {
    lv_coord_t room = st->left_x - PAGE_TITLE_X - SX(PAGE_BTN_GAP);
    if (room < SX(80)) room = SX(80);
    lv_point_t sz;
    lv_txt_get_size(&sz, st->title_txt ? st->title_txt : "", SF(28), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    lv_obj_set_width(p->title, sz.x + 2 < room ? sz.x + 2 : room);
    if (p->subtitle) lv_obj_set_width(p->subtitle, room);
}

ui_page_t ui_page_create(const char * title, unsigned flags)
{
    ui_page_t p;
    memset(&p, 0, sizeof p);
    const lv_coord_t hdr_h = SY(PAGE_HEADER_DESIGN_H);

    if (flags & UI_PAGE_OVERLAY) {
        p.root = lv_obj_create(lv_layer_top());
        lv_obj_set_size(p.root, LV_HOR_RES, LV_VER_RES);
        lv_obj_set_pos(p.root, 0, 0);
        lv_obj_set_style_bg_opa(p.root, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(p.root, 0, 0);
        lv_obj_set_style_radius(p.root, 0, 0);
        lv_obj_set_style_pad_all(p.root, 0, 0);
    } else {
        p.root = lv_obj_create(NULL);
    }
    lv_obj_set_style_bg_color(p.root, lv_color_hex(THEME_BG), 0);
    lv_obj_clear_flag(p.root, LV_OBJ_FLAG_SCROLLABLE);

    page_state_t * st = lv_mem_alloc(sizeof *st);
    memset(st, 0, sizeof *st);
    st->root = p.root;
    st->overlay = (flags & UI_PAGE_OVERLAY) != 0;

    p.header = lv_obj_create(p.root);
    lv_obj_remove_style_all(p.header);
    lv_obj_set_size(p.header, DISP_HOR, hdr_h);
    lv_obj_align(p.header, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_obj_clear_flag(p.header, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(p.header, UI_PAGE_HEADER_FLAG);   /* a popup on the page keeps the header (and its X) on top */

    /* Close button: always top right. 70x50 (Toon 2) or 60x46 (Toon 1); the touch area is
     * widened so a thumb hits it. */
    const lv_coord_t x_w = (DISP_VER < 600) ? 60 : 70;
    p.close = lv_btn_create(p.header);
    lv_obj_set_size(p.close, x_w, btn_h());
    lv_obj_align(p.close, LV_ALIGN_TOP_RIGHT, -SX(PAGE_EDGE_GAP), SY(PAGE_EDGE_GAP));
    lv_obj_set_style_bg_color(p.close, lv_color_hex(THEME_BTN_BG), 0);
    lv_obj_set_style_radius(p.close, 12, 0);
    lv_obj_set_ext_click_area(p.close, 25);
    lv_obj_add_event_cb(p.close, on_close, LV_EVENT_CLICKED, st);
    lv_obj_t * xl = lv_label_create(p.close);
    lv_label_set_text(xl, LV_SYMBOL_CLOSE);
    lv_obj_set_style_text_color(xl, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(xl, SF(22), 0);
    lv_obj_center(xl);

    st->left_x = DISP_HOR - SX(PAGE_EDGE_GAP) - x_w;

    p.title = lv_label_create(p.header);
    lv_obj_set_style_text_color(p.title, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(p.title, SF(28), 0);
    lv_label_set_long_mode(p.title, LV_LABEL_LONG_DOT);
    lv_obj_set_height(p.title, lv_font_get_line_height(SF(28)));   /* one line: LONG_DOT cuts with "..." instead of wrapping */
    lv_label_set_text(p.title, title ? title : "");
    keep_title(st, title);
    place_title(&p);
    fit_title(&p, st);

    p.content = lv_obj_create(p.root);
    lv_obj_remove_style_all(p.content);
    lv_obj_set_size(p.content, DISP_HOR, DISP_VER - hdr_h);
    lv_obj_align(p.content, LV_ALIGN_TOP_LEFT, 0, hdr_h);
    lv_obj_clear_flag(p.content, LV_OBJ_FLAG_SCROLLABLE);

    /* The state lives and dies with the screen. */
    lv_obj_add_event_cb(p.root, free_state, LV_EVENT_DELETE, st);
    lv_obj_set_user_data(p.root, st);
    return p;
}

static page_state_t * state_of(ui_page_t * p) {
    return (page_state_t *)lv_obj_get_user_data(p->root);
}

void ui_page_set_title(ui_page_t * p, const char * text)
{
    page_state_t * st = state_of(p);
    lv_label_set_text(p->title, text ? text : "");
    keep_title(st, text);
    fit_title(p, st);
}

void ui_page_set_subtitle(ui_page_t * p, const char * text)
{
    if (!text || !text[0]) {
        if (p->subtitle) { lv_obj_del(p->subtitle); p->subtitle = NULL; }
        place_title(p);
        return;
    }
    if (!p->subtitle) {
        p->subtitle = lv_label_create(p->header);
        lv_obj_set_style_text_color(p->subtitle, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_obj_set_style_text_font(p->subtitle, SF(12), 0);
        lv_label_set_long_mode(p->subtitle, LV_LABEL_LONG_DOT);
        lv_obj_set_height(p->subtitle, lv_font_get_line_height(SF(12)));
    }
    lv_label_set_text(p->subtitle, text);
    place_title(p);
    fit_title(p, state_of(p));
}

lv_obj_t * ui_page_add_button_ex(ui_page_t * p, const char * text, lv_event_cb_t cb, void * user_data,
                                 ui_page_btn_style_t style, int min_w)
{
    page_state_t * st = state_of(p);
    if (st->n_buttons >= PAGE_MAX_BUTTONS) return NULL;

    uint32_t bg = THEME_BTN_BG;
    if (style == UI_PAGE_BTN_ACCENT) bg = THEME_BTN_ACCENT;
    else if (style == UI_PAGE_BTN_OK) bg = UI_OK_BG;
    else if (style == UI_PAGE_BTN_BAD) bg = UI_BAD_BG;

    lv_obj_t * b = lv_btn_create(p->header);
    lv_obj_set_height(b, btn_h());
    lv_obj_set_width(b, LV_SIZE_CONTENT);
    lv_obj_set_style_min_width(b, SX(min_w > 0 ? min_w : PAGE_BTN_MIN_W), 0);
    lv_obj_set_style_pad_hor(b, SX(16), 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), 0);
    lv_obj_set_style_radius(b, 12, 0);
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, user_data);
    lv_obj_t * l = lv_label_create(b);
    lv_label_set_text(l, text ? text : "");
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(l, SF(18), 0);
    lv_obj_center(l);

    /* Place it right to left, left of what is already there. The width is known after layout. */
    lv_obj_update_layout(b);
    st->left_x -= SX(PAGE_BTN_GAP) + lv_obj_get_width(b);
    lv_obj_align(b, LV_ALIGN_TOP_LEFT, st->left_x, SY(PAGE_EDGE_GAP));
    st->n_buttons++;
    fit_title(p, st);
    return b;
}

lv_obj_t * ui_page_add_button(ui_page_t * p, const char * text, lv_event_cb_t cb, void * user_data)
{
    return ui_page_add_button_ex(p, text, cb, user_data, UI_PAGE_BTN_NEUTRAL, 0);
}

void ui_page_raise_header(lv_obj_t * root)
{
    if (!root) return;
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(root); i++) {
        lv_obj_t * h = lv_obj_get_child(root, i);
        if (lv_obj_has_flag(h, UI_PAGE_HEADER_FLAG)) { lv_obj_move_foreground(h); return; }
    }
}

void ui_page_set_on_close(ui_page_t * p, int (*cb)(void *), void * user_data)
{
    page_state_t * st = state_of(p);
    st->on_close = cb;
    st->on_close_ud = user_data;
}

/* ---- enable switch + body gate ------------------------------------------------------------ */
typedef struct {
    lv_obj_t * body;      /* dimmed and gated while the switch is off */
    lv_obj_t * blocker;   /* invisible, floating, swallows taps; exists only while off */
    lv_obj_t * exempt[4]; /* stay bright and tappable while off (ui_page_gate_exempt) */
} gate_t;

static void gate_apply(lv_obj_t * sw)
{
    gate_t * g = lv_obj_get_user_data(sw);
    if (!g || !g->body) return;
    const int on = lv_obj_has_state(sw, LV_STATE_CHECKED);
    const uint32_t n = lv_obj_get_child_cnt(g->body);
    for (uint32_t i = 0; i < n; i++) {
        lv_obj_t * ch = lv_obj_get_child(g->body, i);
        if (ch == g->blocker) continue;
        int ex = 0;
        for (int k = 0; k < 4; k++) if (g->exempt[k] == ch) ex = 1;
        if (ex) continue;
        lv_obj_set_style_opa(ch, on ? LV_OPA_COVER : LV_OPA_40, 0);
    }
    if (on) {
        if (g->blocker) { lv_obj_del(g->blocker); g->blocker = NULL; }
        return;
    }
    if (!g->blocker) {
        g->blocker = lv_obj_create(g->body);
        lv_obj_remove_style_all(g->blocker);
        lv_obj_add_flag(g->blocker, LV_OBJ_FLAG_FLOATING | LV_OBJ_FLAG_CLICKABLE);
        lv_obj_clear_flag(g->blocker, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_pos(g->blocker, 0, 0);
        lv_obj_set_size(g->blocker, DISP_HOR, DISP_VER);
    }
    lv_obj_move_foreground(g->blocker);
    for (int k = 0; k < 4; k++) if (g->exempt[k]) lv_obj_move_foreground(g->exempt[k]);   /* above the blocker */
}

static void gate_changed(lv_event_t * e) { gate_apply(lv_event_get_target(e)); }

static void gate_free(lv_event_t * e)
{
    gate_t * g = lv_event_get_user_data(e);
    if (g) lv_mem_free(g);
}

static void gate_first(void * sw) { if (lv_obj_is_valid((lv_obj_t *)sw)) gate_apply((lv_obj_t *)sw); }

lv_obj_t * ui_page_add_switch(ui_page_t * p, const char * label, int on, lv_event_cb_t cb, void * user_data,
                              lv_obj_t * body)
{
    page_state_t * st = state_of(p);
    const lv_coord_t sw_w = SX(64), sw_h = SY(30), row_top = SY(PAGE_EDGE_GAP);

    lv_obj_t * sw = lv_switch_create(p->header);
    lv_obj_set_size(sw, sw_w, sw_h);
    if (on) lv_obj_add_state(sw, LV_STATE_CHECKED);
    st->left_x -= SX(PAGE_BTN_GAP) + sw_w;
    lv_obj_align(sw, LV_ALIGN_TOP_LEFT, st->left_x, row_top + (btn_h() - sw_h) / 2);

    lv_obj_t * l = lv_label_create(p->header);
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(l, SF(18), 0);
    lv_label_set_text(l, label ? label : "");
    lv_obj_update_layout(l);
    st->left_x -= SX(12) + lv_obj_get_width(l);
    lv_obj_align(l, LV_ALIGN_TOP_LEFT, st->left_x,
                 row_top + (btn_h() - lv_font_get_line_height(SF(18))) / 2);

    gate_t * g = lv_mem_alloc(sizeof *g);
    memset(g, 0, sizeof *g);
    g->body = body;
    lv_obj_set_user_data(sw, g);
    lv_obj_add_event_cb(sw, gate_free, LV_EVENT_DELETE, g);
    lv_obj_add_event_cb(sw, gate_changed, LV_EVENT_VALUE_CHANGED, NULL);
    if (cb) lv_obj_add_event_cb(sw, cb, LV_EVENT_VALUE_CHANGED, user_data);
    if (body && !on) lv_async_call(gate_first, sw);      /* after the caller has filled the body */
    fit_title(p, st);
    return sw;
}

void ui_page_switch_set(lv_obj_t * sw, int on)
{
    if (!sw) return;
    if (on) lv_obj_add_state(sw, LV_STATE_CHECKED); else lv_obj_clear_state(sw, LV_STATE_CHECKED);
    gate_apply(sw);
}

void ui_page_gate_exempt(lv_obj_t * sw, lv_obj_t * obj)
{
    gate_t * g = sw ? lv_obj_get_user_data(sw) : NULL;
    if (!g || !obj) return;
    for (int k = 0; k < 4; k++) if (!g->exempt[k]) { g->exempt[k] = obj; break; }
}

/* ---- the status text in the header ---- */

typedef struct { lv_obj_t * spin; } pstatus_t;
#define STATUS_W 300      /* design px: the most the text can take */

static void status_free(lv_event_t * e) {
    lv_obj_t * l = lv_event_get_target(e);
    pstatus_t * s = (pstatus_t *)lv_obj_get_user_data(l);
    if (s) { lv_obj_set_user_data(l, NULL); lv_mem_free(s); }
}

lv_obj_t * ui_page_status_create(ui_page_t * p) {
    if (!p || !p->header) return NULL;
    const lv_coord_t x_w = (DISP_VER < 600) ? 60 : 70;
    lv_obj_t * l = lv_label_create(p->header);
    lv_obj_set_width(l, SX(STATUS_W));
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_style_text_font(l, SF(14), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_label_set_text(l, "");
    lv_coord_t right = DISP_HOR - SX(PAGE_EDGE_GAP) - x_w - SX(PAGE_BTN_GAP) - SX(8);   /* right edge of the text */
    page_state_t * ps = state_of(p);
    if (ps && ps->n_buttons > 0) right = ps->left_x - SX(PAGE_BTN_GAP);   /* header buttons were added first: the text stands left of them */
    lv_coord_t y = SY(PAGE_EDGE_GAP) + (btn_h() - lv_font_get_line_height(SF(14))) / 2;
    lv_obj_set_pos(l, right - SX(STATUS_W), y);
    pstatus_t * s = (pstatus_t *)lv_mem_alloc(sizeof *s);
    if (s) { s->spin = NULL; lv_obj_set_user_data(l, s); lv_obj_add_event_cb(l, status_free, LV_EVENT_DELETE, NULL); }
    return l;
}

void ui_page_status_set(lv_obj_t * l, const char * text, uint32_t color, int spinner) {
    if (!l) return;
    if (!text) text = "";
    if (strcmp(lv_label_get_text(l), text) != 0) lv_label_set_text(l, text);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    pstatus_t * s = (pstatus_t *)lv_obj_get_user_data(l);
    if (!s) return;
    if (spinner && !s->spin) {                    /* a spinner only exists while it shows (a hidden one keeps animating) */
        s->spin = lv_spinner_create(lv_obj_get_parent(l), 1000, 60);
        lv_obj_set_size(s->spin, SX(18), SX(18));
        lv_obj_set_style_arc_width(s->spin, 3, LV_PART_MAIN);
        lv_obj_set_style_arc_width(s->spin, 3, LV_PART_INDICATOR);
        lv_obj_set_style_arc_color(s->spin, lv_color_hex(0x000000), LV_PART_MAIN);
        lv_obj_set_style_arc_opa(s->spin, LV_OPA_20, LV_PART_MAIN);
        lv_obj_set_style_arc_color(s->spin, lv_color_hex(UI_OK), LV_PART_INDICATOR);
        lv_obj_clear_flag(s->spin, LV_OBJ_FLAG_CLICKABLE);
    } else if (!spinner && s->spin) {
        lv_obj_del(s->spin);
        s->spin = NULL;
    }
    if (s->spin) {                                /* left of the text, which is right-aligned in its box */
        lv_point_t sz;
        lv_txt_get_size(&sz, text, SF(14), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        lv_coord_t x2 = lv_obj_get_x(l) + lv_obj_get_width(l);
        lv_obj_set_pos(s->spin, x2 - sz.x - SX(18) - SX(8), lv_obj_get_y(l) + (lv_obj_get_height(l) - SX(18)) / 2);
    }
}

/* The label deletes itself (and goes with the page): no pointer to keep. The user data marks it as a message. */
void ui_page_toast(lv_obj_t * root, const char * text) {
    static char mark;
    if (!root) return;
    for (int i = (int)lv_obj_get_child_cnt(root) - 1; i >= 0; i--) {
        lv_obj_t * c = lv_obj_get_child(root, i);
        if (lv_obj_get_user_data(c) == &mark) lv_obj_del(c);
    }
    lv_obj_t * l = lv_label_create(root);
    lv_obj_set_user_data(l, &mark);
    lv_obj_set_width(l, DISP_HOR - SX(80));
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(l, SF(16), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(0xffffff), 0);
    lv_obj_set_style_bg_color(l, lv_color_hex(0x8a5a1e), 0);
    lv_obj_set_style_bg_opa(l, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(l, 10, 0);
    lv_obj_set_style_pad_all(l, 10, 0);
    lv_label_set_text(l, text);
    lv_obj_align(l, LV_ALIGN_BOTTOM_MID, 0, -SY(12));
    lv_obj_del_delayed(l, 3500);
}
