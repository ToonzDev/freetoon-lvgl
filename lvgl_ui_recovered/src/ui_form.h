#ifndef UI_FORM_H
#define UI_FORM_H

/* ui_form: the parts of a settings form (docs/ui-polish/STYLEGUIDE.md, section 9).
 *
 *   +-- BROKER ------------+  +-- LOGIN ----------------+     group card: heading + fields
 *   | Host                 |  | User                    |     field: label ABOVE the input
 *   | [__________________] |  | [_____________________] |
 *   +----------------------+  +-------------------------+
 *   [Test]  [Discover]                        [Apply]         button row: "do it" at the right
 *   Help text, wrapped to the width of the form.              note
 *
 * A form is a cursor (ui_form_t) that places items left to right in 1..3 columns and goes to the
 * next row when the columns are full. All numbers are design px (SX / SY are applied inside).
 * The parent is any object with absolute placement (the body of a modal, a tab page, a group card).
 *
 *   ui_form_t f = ui_form_begin(body, 4, 70, 772);      // x, y, width
 *   ui_form_cols(&f, 2);                                // two columns from here
 *   ui_form_t g = ui_form_group_begin(&f, 1, "BROKER");  // a card in column 1
 *   ta = ui_form_field(&g, 1, "Host", 0);
 *   ui_form_group_end(&g);
 *   ...
 *   int y = ui_form_end(&f);                            // y below the last row, to go on by hand
 *
 * Rules (section 9): label above the field; short values get a short field (max_w); the "do it"
 * button is the right-most of its row; a group card holds 1 to 4 fields.
 * Items take the colours of the theme at build time; call nothing on a theme change (the settings
 * windows are rebuilt when they open). */

#include "lvgl.h"
#include "theme.h"
#include "ui_style.h"   /* UI_OK_BG */
#include <stddef.h>
#include <stdint.h>

#define UI_FORM_MAX_COLS 3

typedef struct ui_form {
    lv_obj_t * parent;
    int x, w;            /* left edge and width of the form inside `parent`, design px */
    int y;               /* top of the current row */
    int cols, col;       /* columns of the current row, next free column */
    int row_h;           /* height of the tallest item of the current row */
    int gap;             /* gap between columns and rows */
    struct ui_form * up; /* for a group: the form that holds the card */
    lv_obj_t * card;     /* for a group: the card object */
    int up_span;         /* for a group: columns taken in `up` */
    lv_obj_t * row_cards[UI_FORM_MAX_COLS];   /* group cards of the row in progress: all get the height of the row */
    int n_cards;
} ui_form_t;

/* The same sizes everywhere. */
#define UI_FORM_GAP      12
#define UI_FORM_LABEL_H  26   /* label above a field */
#define UI_FORM_FIELD_H  44   /* one-line input */
#define UI_FORM_BTN_H    52   /* the standard button height: the one of the update screen (update_modal.c) */
#define UI_FORM_PAD      14   /* inside a group card */
#define UI_FORM_BTN_SEC  0x2a4060   /* helper buttons (Test, Discover) */
#define UI_FORM_BTN_DO   UI_OK_BG   /* the "do it" button (Apply, Save): green */
#define UI_FORM_BTN_RESTART 0xc06030 /* a "do it" that restarts something after the press: orange */

/* Start a form at (x, y) design px in `parent`, w design px wide. One column to begin with. */
ui_form_t ui_form_begin(lv_obj_t * parent, int x, int y, int w);
/* From the next row on: n columns (1..3). Finishes the row in progress. */
void ui_form_cols(ui_form_t * f, int n);
/* Finish the row in progress (the next item starts a new row). */
void ui_form_newline(ui_form_t * f);
/* Finish the form; returns the design y just below the last row (+ the gap), so the caller can go on. */
int ui_form_end(ui_form_t * f);
/* Add vertical space (design px) before the next row. */
void ui_form_space(ui_form_t * f, int px);

/* A one-line text field with its label above. `span` columns wide; max_w > 0 limits the field to
 * that many design px (port, interval). Returns the textarea. */
lv_obj_t * ui_form_field(ui_form_t * f, int span, const char * label, int max_w);
/* A drop-down with its label above ("opt1\nopt2"). Returns the dropdown. */
lv_obj_t * ui_form_dropdown(ui_form_t * f, int span, const char * label, const char * options, int sel);
/* A card row: label on the left, switch on the right. Returns the switch. */
lv_obj_t * ui_form_switch(ui_form_t * f, int span, const char * label, int on, lv_event_cb_t cb, void * ud);
/* A slider with its label above and the value at the right of the label. Returns the slider; the
 * value label is its user-visible text, set with ui_form_slider_value(). */
lv_obj_t * ui_form_slider(ui_form_t * f, int span, const char * label, int lo, int hi, int val,
                          lv_event_cb_t cb, void * ud);
void ui_form_slider_value(lv_obj_t * slider, const char * text);

/* A card with a small upper-case heading, `span` columns wide. Add items to the returned form like
 * to any form (it starts with one column); close it with ui_form_group_end(). */
ui_form_t ui_form_group_begin(ui_form_t * f, int span, const char * heading);
void ui_form_group_end(ui_form_t * g);

/* Wrapped help text over the whole width of the form. Returns the label. */
lv_obj_t * ui_form_note(ui_form_t * f, const char * text);

/* A row of buttons: all but the last stand at the left (secondary), the last is the "do it" button
 * at the right, in the accent colour. Fills out[] with the buttons when out is not NULL. A button
 * whose cb is NULL is created without an event. */
typedef struct {
    const char * text;
    int w;                /* design px; 0 = 200 */
    lv_event_cb_t cb;
    void * ud;
    uint32_t col;         /* 0 = default (secondary blue; the last button green); UI_FORM_BTN_RESTART for a restart */
} ui_form_btn_t;
void ui_form_buttons(ui_form_t * f, const ui_form_btn_t * b, int n, lv_obj_t ** out);

/* The standard button on its own, for a screen that places its buttons itself (a list row, a block, a popup):
 * UI_FORM_BTN_H high, the theme's shape, w design px wide (0 = 200), colour `col` (0 = the helper colour). A text that
 * does not fit is cut with "...". Place it with lv_obj_align(). Use this rather than a plain lv_btn (STYLEGUIDE, buttons rule 10). */
lv_obj_t * ui_form_button(lv_obj_t * parent, const char * text, int w, uint32_t col, lv_event_cb_t cb, void * ud);
/* "This is the choice now", where the other choices have a button: the standard button's shape outlined in green, a check
 * mark before `text`, nothing to press (STYLEGUIDE 9.2 rule 12). Place it with lv_obj_align(). */
lv_obj_t * ui_form_chosen(lv_obj_t * parent, const char * text, int w);

/* The same, but every button stands at the left in the secondary colour (a row of tests inside a block). */
void ui_form_buttons_left(ui_form_t * f, const ui_form_btn_t * b, int n, lv_obj_t ** out);
/* ui_form_buttons() with an empty orange message line between the left buttons and the "do it" button
 * (right aligned, up to two lines). Returns the label; set its text for an error ("Dat is geen geldige link"). */
lv_obj_t * ui_form_buttons_msg(ui_form_t * f, const ui_form_btn_t * b, int n, lv_obj_t ** out);

/* An address with a port: a wide "IP address" field (about 2/3) and a short "Port" field next to
 * it, each with its label above (STYLEGUIDE section 9). Returns both through the out pointers. */
void ui_form_ipport(ui_form_t * f, int span, const char * ip_label, const char * port_label,
                    lv_obj_t ** ip, lv_obj_t ** port);
/* Split "host:port" in `in` into host and port text (port "" when there is none); see hostparse.h. */
void ui_form_hostport_split(const char * in, char * host, size_t hn, char * port, size_t pn);
/* The same, with a small button at the right of the wide field (the pick-an-entity button of the Home
 * Assistant screen); the button is as high as the field and bottom aligned with it. */
void ui_form_ipport_btn(ui_form_t * f, int span, const char * ip_label, const char * port_label,
                        const char * btn_text, lv_event_cb_t cb, void * ud,
                        lv_obj_t ** ip, lv_obj_t ** port, lv_obj_t ** btn);
/* One field with a small button at its right (same height, bottom aligned). Returns the textarea. */
lv_obj_t * ui_form_field_btn(ui_form_t * f, int span, const char * label, const char * btn_text,
                             lv_event_cb_t cb, void * ud, lv_obj_t ** btn);

/* A switch row without a card, for use inside a group card or on its own: the label wraps to two
 * lines at the left, the switch sits at the right. max_w > 0 limits the row (half width: the
 * single option of a screen). Returns the switch; dim the whole row with ui_form_enable(lv_obj_get_parent(sw), on). */
lv_obj_t * ui_form_toggle(ui_form_t * f, int span, const char * label, int on, lv_event_cb_t cb, void * ud, int max_w);

/* The same with a subtitle: the label with a smaller grey line right under it at the left, the switch at the
 * right, centred on the two. For an option that needs one line of explanation. Dim it with
 * ui_form_enable(lv_obj_get_parent(sw), on). */
lv_obj_t * ui_form_toggle_sub(ui_form_t * f, int span, const char * label, const char * sub, int on,
                              lv_event_cb_t cb, void * ud);

/* An address people open in a browser: a small caption and, under it, the address in the link
 * colour (SF 22). The caption wraps. Returns the address label. */
lv_obj_t * ui_form_url(ui_form_t * f, int span, const char * caption, const char * url);
/* Only the QR code: the white box with the code of `url` at (x, y) design px in `parent` (a block that places its own
 * text beside it, as the Telegram window does). *d gets the size of the box in design px. */
lv_obj_t * ui_form_qr(lv_obj_t * parent, int x, int y, const char * url, int * d);
/* The same address as a QR code (STYLEGUIDE section 9, "Address and QR code"): for a group card.
 * The QR code sits at the top left, `qr_top` design px below the top of the row (so it lines up with a
 * field in the card next to it), with `scan_hint` at its right; the caption and the address are
 * aligned to the bottom of the card, so they stay at the bottom when the card is made as high as its
 * neighbour. One module is 4 design px (3 px minimum); the white border is 2 modules. Returns the
 * white box that holds the QR code. */
lv_obj_t * ui_form_url_qr(ui_form_t * f, int span, int qr_top, const char * scan_hint,
                          const char * caption, const char * url);

/* Numbered steps: a round number at the left of each wrapped text. */
void ui_form_steps(ui_form_t * f, int span, const char * const * texts, int n);
/* The same look for the text of a popup: lines ('\n'), a line "1. ..." gets the blue numbered circle. Fills `box`
 * (cleaned first) from its top left, w design px wide, font px; returns the height in design px. */
int ui_text_steps(lv_obj_t * box, int w, const char * text, int font, uint32_t color);

/* A card row with a label at the left and a value at the right (read only). Returns the value label. */
lv_obj_t * ui_form_info(ui_form_t * f, int span, const char * label, const char * value);
void ui_form_info_set_label(lv_obj_t * value, const char * label);   /* change the label of an info row */

/* Label at the left, 2 or 3 mode buttons at the right of the same row (as the update channel).
 * `cb` gets LV_EVENT_VALUE_CHANGED on the returned object after a tap; read it with ui_form_modes_get(). */
lv_obj_t * ui_form_modes(ui_form_t * f, const char * label, const char * const * names, int n, int sel,
                         lv_event_cb_t cb, void * ud);
int  ui_form_modes_get(lv_obj_t * modes);
void ui_form_modes_set(lv_obj_t * modes, int sel);   /* does not send the event */
void ui_form_modes_none(lv_obj_t * modes);           /* none is lit (what runs is not one of them); get() is -1 then */


/* A row of n equal buttons (2 to 8) with the label above: a choice from a few fixed values (wait times,
 * scale). The returned object is the button strip; read it with ui_form_modes_get() / ui_form_modes_set()
 * (sel -1 = no button lit, for a stored value that is not one of the buttons). A tap sends
 * LV_EVENT_VALUE_CHANGED on the strip. To dim label and buttons together use
 * ui_form_enable(lv_obj_get_parent(strip), on). `names` must stay valid while the window exists. */
lv_obj_t * ui_form_choice(ui_form_t * f, int span, const char * label, const char * const * names, int n, int sel,
                          lv_event_cb_t cb, void * ud);

/* A slider that stops at n fixed values, with a tick at each stop and the text of the current stop at
 * the right of the label. The slider range is 0..n-1; LV_EVENT_VALUE_CHANGED is sent on a tap or drag
 * (not when it is set from code). `texts` must stay valid while the window exists. Dim label and slider
 * together with ui_form_enable(lv_obj_get_parent(slider), on). */
lv_obj_t * ui_form_stops(ui_form_t * f, int span, const char * label, const char * const * texts, int n, int sel,
                         lv_event_cb_t cb, void * ud);

/* `in` cut with "..." so it is at most w_px wide (screen px) in font f. Use it with a label that does not wrap (LV_LABEL_LONG_CLIP)
 * for an address or a path: LVGL's DOT mode wraps at "." and "/" first and cuts the text after its first piece. */
void ui_text_fit(const lv_font_t * f, int w_px, const char * in, char * out, size_t n);

/* Two captions on the row of the label of a ui_form_stops(): `left` at the left end, `right` at the right end ("Langzaam",
 * "Snel"). Pass label "" and texts "" to ui_form_stops() when the ends say it all. */
void ui_form_stops_ends(lv_obj_t * slider, const char * left, const char * right);

/* Label at the left, a small button at the right (Klok Studio "Instellen"). Returns the button. */
lv_obj_t * ui_form_row_button(ui_form_t * f, int span, const char * label, const char * btn_text,
                              lv_event_cb_t cb, void * ud);

/* Reserve h design px in `span` columns for something the caller draws itself: returns the parent and the
 * left edge and width (design px); place objects at (x, f->y + dy). */
lv_obj_t * ui_form_custom(ui_form_t * f, int span, int h, int * x, int * w);

/* A confirm dialog over `parent` (a window): title, body text, a secondary button at the left and the
 * "do it" button at the right (green, or `yes_col` when not 0). `yes_cb` gets the click; both buttons
 * close the dialog first. no_text NULL: only the button at the right (an explanation: "Sluiten"). Returns the
 * backdrop (deleted with its parent). */
lv_obj_t * ui_form_dialog(lv_obj_t * parent, const char * title, const char * body,
                          const char * no_text, const char * yes_text, uint32_t yes_col,
                          lv_event_cb_t yes_cb, void * ud);

/* An empty popup with the look of ui_form_dialog() (backdrop, framed card, title at the top left) for a popup that has its own
 * content, such as a status line that changes: add labels and ui_form_button()s to *panel (w x h design px). The X of the
 * window stays on top. Close it with ui_form_popup_close(), which is safe inside one of its own button callbacks. */
lv_obj_t * ui_form_popup(lv_obj_t * parent, const char * title, int w, int h, lv_obj_t ** panel);
void ui_form_popup_close(lv_obj_t * backdrop);

/* A ui_form_button() that can or cannot be used now ("Vorige" on the first article): greyed, it takes no tap. In the light
 * theme its text turns dark, as white on a faded button cannot be read. */
void ui_form_button_usable(lv_obj_t * btn, int usable);

/* A confirm dialog that explains choices: each of the n terms ("OpenTherm") stands at the left in the accent colour, its
 * text at the right wrapped under itself (a hanging indent); `closing` is a last paragraph under them (NULL: none).
 * Buttons as in ui_form_dialog(). 700 x 330 design px. Returns the backdrop (deleted with its parent). */
lv_obj_t * ui_form_dialog_terms(lv_obj_t * parent, const char * title, const char * const * terms,
                                const char * const * texts, int n, const char * closing,
                                const char * no_text, const char * yes_text, uint32_t yes_col,
                                lv_event_cb_t yes_cb, void * ud);
/* A question with one text field over `parent` (a window): title, an optional grey line under it, the field with
 * `value`, the "stay" button at the left ("Behoud Wasmachine") and the green "do it" button at the right ("Bewaar
 * nieuwe naam"). The card sits under the window's header, so the keyboard fits below it. `yes_cb` gets the click
 * while the field still exists (*ta_out, read it there); both buttons then close the question. The field gets
 * the on-screen keyboard through ui_form_kb_hook. Returns the backdrop (deleted with its parent). */
lv_obj_t * ui_form_prompt(lv_obj_t * parent, const char * title, const char * sub, const char * value,
                          const char * no_text, const char * yes_text, lv_event_cb_t yes_cb, void * ud, lv_obj_t ** ta_out);
/* Hooks the text fields under `tree` to the on-screen keyboard; set by the Settings screen (modal_attach_kb). */
extern void (*ui_form_kb_hook)(lv_obj_t * tree);

/* A block with a heading and, at the right of the heading, a small button ("Uit Home Assistant"). Close it
 * with ui_form_group_end(). Returns the block's form; *btn gets the button when btn is not NULL. */
ui_form_t ui_form_group_begin_btn(ui_form_t * f, int span, const char * heading, const char * btn_text,
                                  lv_event_cb_t cb, void * ud, lv_obj_t ** btn);

/* A list of rows, each with a colour bar (colour 0 = an empty frame), a text, an optional small tag ("HA")
 * and two buttons: a pencil (edit_text NULL or "", the usual choice) or a word, and a red bin. `rows` rows are
 * visible, more scroll; a list that grows downwards is built again with rows = its count (at least 3). A tap on
 * a button calls edit_cb / del_cb with the row's id in the event's user data ((int)(intptr_t)). Fill it with
 * ui_form_list_clear() + ui_form_list_add(); an empty list shows empty_text. */
lv_obj_t * ui_form_list(ui_form_t * f, int span, int rows, const char * empty_text, const char * edit_text,
                        lv_event_cb_t edit_cb, lv_event_cb_t del_cb);
void ui_form_list_clear(lv_obj_t * list);
/* color UI_FORM_LIST_NOBAR: no colour bar (meters, sockets: things without a colour). A tab in text
 * ("Wasmachine\t192.168.1.50") puts the part after it in a grey second column. */
#define UI_FORM_LIST_NOBAR 0xff000000u
void ui_form_list_add(lv_obj_t * list, uint32_t color, const char * text, const char * tag, int id);
/* Mark the row that ui_form_slot_row() made (pass its button) as "list full": the hint in amber, the add button greyed but still there. */
void ui_form_slot_row_full(lv_obj_t * add_btn);
/* A list whose rows have a switch left of the pencil (the news feeds: shown or hidden). Call ui_form_list_on_switch() once
 * after ui_form_list(); `cb` gets LV_EVENT_VALUE_CHANGED with the row's id in the user data, the target is the switch.
 * A row that is off has its text in the dim colour. Rows added with ui_form_list_add() have no switch. */
void ui_form_list_on_switch(lv_obj_t * list, lv_event_cb_t cb);
void ui_form_list_add_sw(lv_obj_t * list, const char * text, int on, int id);
/* A row with a dashed outline that is an item of the form (not of a list), so it stays in view under a list that scrolls:
 * `hint` at the left, the green add button `btn_text` at the right (NULL: no button, only the hint, as when the list is
 * full). Returns the button. */
lv_obj_t * ui_form_slot_row(ui_form_t * f, int span, const char * hint, const char * btn_text, lv_event_cb_t cb, void * ud);
/* A free place of a list with a fixed number of places: an outlined row. The first free one gets `hint` (what belongs
 * there) and the green add button `btn_text` at its right; the others pass NULL, NULL. Returns the button (or NULL). */
lv_obj_t * ui_form_list_add_slot(lv_obj_t * list, const char * hint, const char * btn_text, lv_event_cb_t cb, void * ud);

/* A colour choice: n swatches (2 rows of 8) and two buttons below, "Automatisch" (-1) and "Geen" (-2).
 * sel is a swatch index, -1 or -2. A tap sends LV_EVENT_VALUE_CHANGED on the returned object; read it with
 * ui_form_colors_get(), set it from code (no event) with ui_form_colors_set(). `pal` is copied at once. */
lv_obj_t * ui_form_colors(ui_form_t * f, int span, const uint32_t * pal, int n, int sel,
                          const char * auto_text, const char * none_text, lv_event_cb_t cb, void * ud);
int  ui_form_colors_get(lv_obj_t * colors);
void ui_form_colors_set(lv_obj_t * colors, int sel);

/* A card that shows the current choice (name, a line under it, an optional small badge like "ICS") with a pencil
 * button "Wijzigen" at the right; a tap on the button or the card calls cb. It does not look like a field, so nobody
 * tries to type in it: it opens a screen to choose from. Change what it shows with ui_form_card_pick_set(). */
lv_obj_t * ui_form_card_pick(ui_form_t * f, int span, const char * label, const char * name, const char * sub,
                             const char * badge, const char * btn_text, lv_event_cb_t cb, void * ud);
void ui_form_card_pick_set(lv_obj_t * card, const char * name, const char * sub, const char * badge);

/* A list to pick one row from, `h` design px high (scrolls with a finger). Rows have a text, an optional second line, an
 * optional small tag at the right and a tick when selected; a tap calls cb with the row's id in the event's user data
 * ((int)(intptr_t)). `letters` ("A|B-C|D-G|...", or NULL) adds a column of buttons at the right: a tap jumps to the first
 * row whose name starts with one of those letters, which is how a long alphabetical list is crossed with a thumb.
 * Fill it with ui_form_picklist_clear() + ui_form_picklist_add() (`pinned`: a row that stays out of the letter jumps, such
 * as "the best default" at the top); an empty list shows empty_text. */
lv_obj_t * ui_form_picklist(ui_form_t * f, int span, int h, const char * empty_text, lv_event_cb_t cb, const char * letters);
void ui_form_picklist_clear(lv_obj_t * list);
void ui_form_picklist_add(lv_obj_t * list, const char * text, const char * sub, const char * tag, int selected, int pinned, int id);
int  ui_form_picklist_count(lv_obj_t * list);
int  ui_form_picklist_jump(lv_obj_t * list, char from, char to);   /* what a letter button does; returns the row's id */
void ui_form_picklist_show(lv_obj_t * list, int show);             /* the list and its letter buttons together */

/* A number with a - button, the value and a + button, for a value with many steps (an hour of the day). One tap is one
 * step, and a button held down repeats. fmt is a printf format for the value ("%02d:00"). wrap: past the last value comes
 * the first. The returned object holds label and buttons: LV_EVENT_VALUE_CHANGED is sent on it, read it with
 * ui_form_stepper_get(); dim all of it with ui_form_enable(). */
lv_obj_t * ui_form_stepper(ui_form_t * f, int span, const char * label, int lo, int hi, int val, int wrap,
                           const char * fmt, lv_event_cb_t cb, void * ud);
/* The same with bigger buttons and value (UI_FORM_STEPPER_BIG_H high), for a value that is set often and with the thumb
 * (the room temperature correction). Read and set it like any stepper. */
#define UI_FORM_STEPPER_BIG_H 64
lv_obj_t * ui_form_stepper_big(ui_form_t * f, int span, const char * label, int lo, int hi, int val, int wrap,
                               const char * fmt, lv_event_cb_t cb, void * ud);
int  ui_form_stepper_get(lv_obj_t * stepper);
void ui_form_stepper_set(lv_obj_t * stepper, int v);               /* does not send the event */
void ui_form_stepper_step(lv_obj_t * stepper, int delta);          /* as a tap on - (-1) or + (+1) */
void ui_form_stepper_cfg(lv_obj_t * stepper, int step, int tenths);    /* a step of more than 1; the value in tenths (200 = 20.0, fmt "%d.%d") */

/* Dim and disable a block (group card, field, button) and everything in it, or bring it back. */
void ui_form_enable(lv_obj_t * obj, int enable);
/* 1 when `o` is (inside) a block dimmed with ui_form_enable(). Use this, not LV_STATE_DISABLED, on a control in a block. */
int  ui_form_is_off(lv_obj_t * o);

/* ---- check lines: what was checked, each with a coloured dot ---- */
/* Up to UI_CHECKS_MAX lines of "dot + text" (a connection test in plain words: "OTGW-kastje antwoordt").
 * The dot: green OK, amber WARN (not checked yet, partly), red BAD, grey WAIT (checking). A HIDE line takes
 * no room in the drawing but keeps its place (the block keeps its height). Every line is UI_CHECKS_ROW_H
 * design px high; the part takes n of them. */
#define UI_CHECKS_MAX   5
#define UI_CHECKS_ROW_H 28
enum { UI_CHECK_HIDE = 0, UI_CHECK_WAIT, UI_CHECK_OK, UI_CHECK_WARN, UI_CHECK_BAD };
lv_obj_t * ui_form_checks(ui_form_t * f, int span, int n);
void ui_form_check_set(lv_obj_t * checks, int i, int state, const char * text);
int  ui_form_check_get(lv_obj_t * checks, int i);                  /* the state of line i (sim test) */
const char * ui_form_check_text(lv_obj_t * checks, int i);         /* its text (sim test) */

/* ---- tabs ---- */
#define UI_TABS_MAX 28
#define UI_TABS_FIT 7            /* more tabs than this: the strip scrolls sideways */
/* The tab strip is a standard button high (STYLEGUIDE 9.2 rule 6); the pages start UI_TABS_OVER below the y given to
 * ui_tabs_create(): the strip plus 10. A window that fills the screen gives its pages DESIGN_VER - y - UI_TABS_OVER - room. */
#define UI_TABS_BAR_H UI_FORM_BTN_H
#define UI_TABS_OVER  (UI_TABS_BAR_H + 10)
typedef struct {
    lv_obj_t * bar;                 /* the strip with the tab buttons */
    lv_obj_t * page[UI_TABS_MAX];   /* one page per tab; only the selected one is shown */
    int n, sel;
    int y, h;                       /* the strip and pages: top and page height, design px */
} ui_tabs_t;

/* Tab strip at (x, y) w design px wide and, below it, n pages of h design px each (not scrolling).
 * `t` must stay valid while the pages exist (keep it static or in the screen's state). Build the
 * contents of page i with ui_form_begin(t->page[i], 0, 0, w). Tab 0 is selected.
 * With more than UI_TABS_FIT tabs the strip scrolls sideways; half a tab at the edge shows that there is more. */
void ui_tabs_create(ui_tabs_t * t, lv_obj_t * parent, int x, int y, int w, int h,
                    const char * const * names, int n);
void ui_tabs_select(ui_tabs_t * t, int i);

/* Text from outside (a log, release notes) made fit for font f, in place: a character the font does not have becomes a plain one
 * (a long dash "-", an arrow "->", curly quotes straight, else "?"). LVGL draws an empty box for such a character and writes
 * a warning to the log every time it draws it. */
void ui_text_known(char * s, const lv_font_t * f);

#ifdef SIM
/* The gallery of all parts (sim screen "win_formgrid"); fills the body of a modal. */
void ui_form_gallery(lv_obj_t * body);
void ui_form_gallery_tab(int i);      /* select a tab of the gallery (sim test) */
lv_obj_t * ui_form_gallery_prompt(void);   /* open the question with a field of the gallery (sim test); returns its backdrop */
lv_obj_t * ui_form_gallery_terms(void);    /* open the explaining popup of the gallery (sim test); returns its backdrop */
#endif

#endif /* UI_FORM_H */
