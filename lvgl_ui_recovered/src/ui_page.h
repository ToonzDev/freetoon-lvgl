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
 * The page is a screen you hand to ui_push_owned(), like any owned screen: it is built
 * fresh on every open, so the theme colours (read when the page is built) are current.
 * Put your own widgets in `content`; do not add a second close button.
 *
 * Nothing uses this yet except the simulator screens "page" and "page_btns" (sim.c).
 * Existing screens move over one by one in later PRs, each with an OLD/NEW sheet. */

#include "lvgl.h"

typedef struct {
    lv_obj_t * root;      /* the screen: pass to ui_push_owned() */
    lv_obj_t * header;    /* transparent strip, UI_PAGE_HEADER_H high */
    lv_obj_t * title;     /* title label */
    lv_obj_t * subtitle;  /* NULL until ui_page_set_subtitle() */
    lv_obj_t * close;     /* the X button */
    lv_obj_t * content;   /* area below the header, not scrollable by default */
} ui_page_t;

/* Create a page with a title and the close button. `flags` is reserved (pass 0). */
ui_page_t ui_page_create(const char * title, unsigned flags);

/* One line of small dim text under the title. Pass NULL or "" to remove it. */
void ui_page_set_subtitle(ui_page_t * p, const char * text);

/* A button left of the X (and left of earlier extra buttons). Same height as the X,
 * width from its text. Returns the button; `cb` gets LV_EVENT_CLICKED. At most 3. */
lv_obj_t * ui_page_add_button(ui_page_t * p, const char * text, lv_event_cb_t cb, void * user_data);

#endif /* UI_PAGE_H */
