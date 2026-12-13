#ifndef UI_PAGE_H
#define UI_PAGE_H

/* ui_page: the frame of a full page (docs/ui-polish/STYLEGUIDE.md, section 2).
 *
 *   +----------------------------------------------------------+
 *   | Title                    [extra buttons...]        [ X ]  |  header
 *   +----------------------------------------------------------+
 *   | content                                                   |
 *
 * The close button (X) is always top right and closes one level (ui_pop). The title is
 * on the left, one line, cut with "..." before it runs into the buttons. Extra header
 * buttons sit left of the X, right to left, with the same height.
 *
 * The page is a screen you hand to ui_push() / ui_push_owned(), like any screen. Put your own
 * widgets on `root` below the header (or in `content`); do not add a second close button.
 *
 * Two kinds of page:
 *   - a screen (flags 0): the X pops it (ui_pop).
 *   - an overlay (UI_PAGE_OVERLAY): a full-screen object on lv_layer_top() (a "modal"); the X
 *     deletes it. Such a page is not pushed on the screen stack.
 *
 * ui_page.c's numbers are copied in plugin_ui.h for marketplace plugins: keep them in step. */

#include "lvgl.h"

enum {
    UI_PAGE_OVERLAY = 1u << 0,   /* built on lv_layer_top(), covers the screen; X deletes it */
};

typedef struct {
    lv_obj_t * root;      /* the screen (or, with UI_PAGE_OVERLAY, the overlay object) */
    lv_obj_t * header;    /* transparent strip, 70 design px high */
    lv_obj_t * title;     /* title label; as wide as its text, or less when it would hit a button */
    lv_obj_t * subtitle;  /* NULL until ui_page_set_subtitle() */
    lv_obj_t * close;     /* the X button */
    lv_obj_t * content;   /* area below the header, not scrollable by default */
} ui_page_t;

/* Create a page with a title and the close button. */
ui_page_t ui_page_create(const char * title, unsigned flags);

/* Change the title later (a dynamic title): sets the text and refits the label to it and the buttons. */
void ui_page_set_title(ui_page_t * p, const char * text);

/* One line of small dim text under the title. Pass NULL or "" to remove it. */
void ui_page_set_subtitle(ui_page_t * p, const char * text);

/* What a header button looks like. */
typedef enum {
    UI_PAGE_BTN_NEUTRAL = 0,   /* grey, like the X */
    UI_PAGE_BTN_ACCENT,        /* the accent blue (the main action of the page) */
    UI_PAGE_BTN_OK,            /* green */
    UI_PAGE_BTN_BAD,           /* red (disconnect, delete) */
} ui_page_btn_style_t;

/* A button left of the X (and left of earlier extra buttons). Same height as the X, wide enough
 * for its text and at least min_w design px (0 = 120). Returns the button; `cb` gets
 * LV_EVENT_CLICKED. At most 3; NULL when there is no room. */
lv_obj_t * ui_page_add_button_ex(ui_page_t * p, const char * text, lv_event_cb_t cb, void * user_data,
                                 ui_page_btn_style_t style, int min_w);
/* The same, neutral, at least 120 wide. */
lv_obj_t * ui_page_add_button(ui_page_t * p, const char * text, lv_event_cb_t cb, void * user_data);

/* What the X does first. `cb` runs when the X is tapped (clean up: timers, modals, a running
 * pairing). Return 0 and the page closes as usual; return 1 and the page leaves the closing to
 * `cb` (it may close the page itself). */
void ui_page_set_on_close(ui_page_t * p, int (*cb)(void * user_data), void * user_data);

#endif /* UI_PAGE_H */
