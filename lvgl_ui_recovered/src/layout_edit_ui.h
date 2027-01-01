#ifndef LAYOUT_EDIT_UI_H
#define LAYOUT_EDIT_UI_H

/* layout_edit_ui: the parts the two layout editors share (screen_layout_editor.c for the home tiles,
 * screen_dim_layout_editor.c for the dim screen blocks): the grid geometry under a ui_page header,
 * the Verplaats | Formaat switch, the tabs and buttons at the bottom, the + / - buttons and the
 * dashed outline a tile gets when it grows, the move icon and the three-button popup.
 *
 * What the editors keep to themselves: their data (tiles / blocks), which cells are free, and what
 * a tap on + or - does to the data. */

#include "lvgl.h"
#include "ui_page.h"

enum { LE_MODE_MOVE = 0, LE_MODE_RESIZE, LE_MODE_CONTENT, LE_MODES };
/* Verplaats, Formaat or Inhoud: one setting for both editors, so a tab keeps it. In Inhoud the grid is smaller and the
 * panel with the choices stands beside it (tile_content.h), so every tile stays in sight. */
extern int le_mode;
enum { LE_D_RIGHT = 0, LE_D_LEFT, LE_D_BOTTOM, LE_D_TOP };

#define LE_TILE_R   8     /* corner radius of a tile and of the dashed outline */
#define LE_BOT_H    56    /* bottom row: 48 px buttons and the margin */
#define LE_EDGE_X   12    /* side margin of the grid */
#define LE_TABS     6     /* the home pages (LAYOUT_PAGES), then Dimscherm */

/* The grid area between the page header and the bottom row. */
typedef struct { int x0, y0, cw, ch; } le_grid_t;
void le_grid_init(le_grid_t * g, const ui_page_t * pg);           /* follows le_mode */
lv_obj_t * le_panel_create(const ui_page_t * pg, const le_grid_t * g);   /* the panel beside the grid, in Inhoud */

/* Header: the Verplaats | Formaat | Inhoud switch (the buttons get `cb` with the mode as user data),
 * the line under the title, and the look of Opslaan and of an icon button. */
void le_mode_build(ui_page_t * pg, lv_obj_t * btn[LE_MODES], lv_event_cb_t cb);
void le_mode_style(lv_obj_t * btn[LE_MODES], int selected);      /* Verplaats and Formaat are grey while nothing is selected */
/* An icon button in the header right of the switch (slot 0, 1, ...): what to do with the selected
 * tile belongs with the switch, not with Opslaan. Call after le_mode_build(). */
lv_obj_t * le_header_icon(ui_page_t * pg, int slot, const char * symbol, lv_event_cb_t cb);
/* The line under the title. no_room: the tile is in Verplaats mode and has nowhere to go. */
const char * le_hint(int selected, int mode, int no_room);
/* A pill with a line of text near the bottom of the grid; delete it to remove it. */
lv_obj_t * le_banner(lv_obj_t * parent, const char * text);
void le_set_subtitle(ui_page_t * pg, const char * text);          /* kept clear of the switch */
void le_save_style(lv_obj_t * btn, int changed);                  /* grey until something changed */
void le_icon_style(lv_obj_t * btn, int enabled, uint32_t on_color);

/* Bottom row: the tabs, then whatever the editor adds with le_bot_btn(). */
lv_obj_t * le_bottom_row(lv_obj_t * parent);
lv_obj_t * le_bot_btn(lv_obj_t * row, const char * txt, lv_event_cb_t cb, void * ud);
void le_tabs_build(lv_obj_t * row, lv_obj_t * tab[LE_TABS], lv_event_cb_t cb);   /* user data = tab index */
void le_tabs_style(lv_obj_t * tab[LE_TABS], int active);

/* A tile as drawn in the editor: state 0 normal, 1 selected, 2 lifted (held, about to be dragged). */
void le_rect_style(lv_obj_t * r, int state);
/* The name on a tile (child 0). In Inhoud: small, grey when its content is fixed, three dots when it shows things in turn. */
void le_rect_name(lv_obj_t * r, const char * name, int fixed, int rotating);

/* Round + (plus != 0) or - button centred on (cx, cy) in `parent`; `cb` gets LV_EVENT_CLICKED. */
int  le_ctl_d(void);
lv_obj_t * le_round_btn(lv_obj_t * parent, int cx, int cy, int plus, lv_event_cb_t cb, void * ud);
/* A blue round button with a symbol (LV_SYMBOL_xxx). With cb == NULL it only shows the symbol: the touch
 * goes to what is behind it, which is how a whole strip or tile becomes the target (le_target). */
lv_obj_t * le_round_icon(lv_obj_t * parent, int cx, int cy, const char * symbol, lv_event_cb_t cb, void * ud);
/* An invisible touch target over the area x,y,w,h: LV_EVENT_CLICKED goes to cb. */
lv_obj_t * le_target(lv_obj_t * parent, int x, int y, int w, int h, lv_event_cb_t cb, void * ud);
/* Where the + goes (the middle of the strip of free cells next to the tile at tx,ty size tw x th)
 * and where the - goes (inside the tile at that edge). */
void le_plus_pos(const le_grid_t * g, int dir, int tx, int ty, int tw, int th, int * cx, int * cy);
void le_minus_pos(int dir, int tx, int ty, int tw, int th, int * cx, int * cy);

/* Drawing, from an LV_EVENT_DRAW_MAIN_END / DRAW_POST handler. */
void le_draw_dots(lv_draw_ctx_t * dc, const le_grid_t * g);
void le_draw_grow_outline(lv_draw_ctx_t * dc, const le_grid_t * g, int dir, float X, float Y, float W, float H);
/* The dashed outline of a whole tile (round corners). The part that lies inside `hide` (the selected tile,
 * which is drawn there itself) is left out; hide may be NULL. */
void le_draw_dashed_rect(lv_draw_ctx_t * dc, float X, float Y, float W, float H, const lv_area_t * hide);

/* Opslaan: put a note with a spinner over the page ("Indeling wordt toegepast"), so the touch is answered
 * at once, and run `apply` a moment later (it saves and restarts the UI, which takes a few seconds on the
 * Toon). The note swallows every touch, a second call does nothing. */
void le_apply_then(lv_obj_t * parent, const char * text, void (*apply)(void));
int  le_applying(void);                       /* 1 while the note is up */

/* A popup over the whole page with a title, one line of text and up to three buttons (NULL label =
 * no button). The last button is the blue one. Returns the backdrop; delete it to close the popup. */
lv_obj_t * le_popup(lv_obj_t * parent, const char * title, const char * body,
                    const char * l0, lv_event_cb_t c0, const char * l1, lv_event_cb_t c1,
                    const char * l2, lv_event_cb_t c2);

#endif /* LAYOUT_EDIT_UI_H */
