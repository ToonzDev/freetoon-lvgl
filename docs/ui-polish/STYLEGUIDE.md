# freetoon-lvgl UI style guide (draft)

Status: draft for review. Values marked "check" are taken from the most common value in
the code today and still need a look at a sheet. Numbers are DESIGN pixels (1024x600)
unless a device is named; they go through `SX()/SY()/SF()` and scale to Toon 1 (800x480).
Plan: [PLAN.md](PLAN.md).

## 1. Principles
1. One look: same header, same spacing, same type everywhere a page is shown.
2. Tokens, not numbers: no free pixel values or raw colours in screens.
3. Reuse: anything used twice is a block with `create` and `set(data)`.
4. Test the size and the data: a block must not overlap at any allowed size or with any data.
5. Toon 1 first: smallest and slowest device sets the rule.

## 2. Page frame (full pages)
```
+--------------------------------------------------------------+
| Title (left)           [extra buttons...]   [ X ]            |  header
+--------------------------------------------------------------+
| content                                                      |
```
| Part | Rule |
|---|---|
| Close button (X) | Top right. Toon 2: 70x50, Toon 1: 60x46 (check). Gap to the edge SX(12), to the top SY(12). Radius 12. Colour `THEME_BTN_BG`, icon `THEME_TEXT_HI`. Touch area at least 48 px (`ext_click_area`). Always `ui_pop()`. |
| Title | Left, x = 24, role `headline`, `THEME_TEXT_HI`, one line, DOT if too long. Optional subtitle under it in role `caption`, colour `THEME_TEXT_DIM`. |
| Extra header buttons | Left of X, gap 8, same height as X, role `label`. No more than 3. |
| Header height | 70 (content starts at y = 70). |
| Side margin | 12 for lists and cards, 24 for the title. |
| Settings window (`modal_open`) | A full page over the screen (`ui_page` overlay): the same header, title left, X top right. |

Not pages (no frame, no X): home, stock home, dim, dim grid, clock faces, black screen.
They still follow sections 3 to 6.

## 3. Spacing
Scale: **4, 8, 12, 16, 24**. No other values.
| Token | px | Use |
|---|---|---|
| `SP_XS` | 4 | inside a chip, between icon and text |
| `SP_S` | 8 | between buttons, list gap (`pad_row`, `pad_column`) |
| `SP_M` | 12 | card padding, side margin |
| `SP_L` | 16 | between groups |
| `SP_XL` | 24 | title indent, between sections |
Rules: use flex (`pad_row/pad_column`) for gaps, not hand-placed `y`. Touch targets at least
48 px high; gap between targets at least 8.

## 4. Type
Montserrat only (plus the custom readout fonts). Roles map to a design size; `SF()` picks the
real font. After the font step (body 14 px on Toon 1):

| Role | Design | Toon 2 font | Toon 1 font | Use |
|---|---|---|---|---|
| `caption` | 12 | 12 | 12 | tile sub-text, units, hints |
| `body` | 14 | 14 | 14 | list text, descriptions, help |
| `label` | 18 | 18 | 16 (needs Montserrat 16, +16 KB) | buttons, row titles, tab names |
| `title` | 22 | 22 | 18 | card titles, section headers |
| `headline` | 28 | 28 | 22 | page title |
| `value` | 36 / 48 | 36 / 48 | 28 / 36 | big numbers in tiles |
| `readout` | 64 / 96 | custom | custom | dim clock and temperature |

Notes:
- With step B only, `label` and `body` are both 14 px on Toon 1. With step D (16 px font) `label` is 16 px.
  In both cases keep the colour difference (`THEME_TEXT_HI` label, `THEME_TEXT_DIM` body).
- Do not call `SF()` with other sizes in new code. Use the role macros (`UI_FONT_BODY`, ...).
- Captions of one line only. Long captions: shorter NL and EN text, or `LV_LABEL_LONG_DOT`
  with a checked minimum width.
- Keep recolor markers (`#rrggbb text#`) out of measured labels or use two labels.

## 5. Colour
Only `THEME_*` from `theme.h` plus named status colours. Both dark and light mode must work.
| Token | Use |
|---|---|
| `THEME_BG` | page background |
| `THEME_CARD_BG`, `THEME_ROW_BG`, `THEME_ROW_BG_ALT` | cards, rows, zebra rows |
| `THEME_BTN_BG`, `THEME_BTN_ACCENT` | buttons, active button |
| `THEME_TEXT_HI`, `THEME_TEXT_DIM`, `THEME_TEXT_MUTED` | main, secondary, disabled text |
| `THEME_BORDER`, `THEME_OFF` | borders, off state |
| `THEME_ACCENT_BLUE`, `THEME_WARN_ORANGE` | accent, warning |
| `UI_OK`, `UI_BAD`, `UI_AMBER` | green, red, amber for text and icons (`ui_style.h`) |
| `UI_OK_BG`, `UI_BAD_BG`, `UI_OFFLINE` | filled green/red buttons, grey for unreachable |
No local `COL_*` aliases and no `lv_color_hex(0x...)` in `screen_*.c`.

### Themes
`settings.ui_theme` picks one of four palettes in `theme.h` (Settings → Weergave → Scherm → Kleurthema):
Blauw (default, the classic look), Licht, Donker (graphite) and Kleurrijk (deep purple, every
home tile in its own accent colour). `settings.home_light_mode` stays 1 only for Licht, so code
and plugins that only know light/dark keep working; the three dark themes differ only in the
`THEME_*` tokens. Rules:
- A screen that caches itself keys on `THEME_KEY`, not on `home_light_mode`.
- Home tiles get their fill from `make_tile`'s accent colour via `theme_tile_bg()`; an inner panel
  that covers a whole tile calls `tile_inner_clear()` so the colour shows in Kleurrijk.
- A raw dark colour in a `home_light_mode ? light : dark` pair shows in all three dark themes:
  prefer a `THEME_*` token for the dark side.
- Sim: `SIM_THEME=0..3` renders a theme; `SIM_WIN_SCROLL=<px>` scrolls an open Settings window.

## 6. Shape
| Token | px | Use |
|---|---|---|
| `RAD_CARD` | 12 | cards, buttons, X |
| `RAD_CHIP` | 8 | chips, small buttons |
| `RAD_PILL` | full | switches, tabs (if round) |
Border 1 px `THEME_BORDER` only when a card sits on the same colour.

## 7. Blocks
A block is a `.c/.h` pair like `wxblock`:
```c
typedef struct blk blk_t;
blk_t * blk_create(lv_obj_t * parent, int x, int y, int w, int h, blk_variant_t v, unsigned flags);
void    blk_set(blk_t * b, const blk_data_t * d);   /* compare before set (ui_lazy.h) */
```
Rules:
1. Layout is a function of `(w, h)` and the data, decided once at create or on size change.
2. Variants by size: compact, normal, large (`AUTO` picks). Document the minimum size.
   Below the minimum, hide secondary parts; never overlap.
3. Every text has a width limit and a long mode (`WRAP` with a height limit, or `DOT`).
4. `set()` only calls a setter when the value changed (`ui_label_set_text` etc.).
5. A gallery screen in the sim shows the block at all sizes with all data cases
   (empty, zero, normal, max, too long, UTF-8, error), NL and EN, dark and light, Toon 1 and 2.
6. The checker (`SIM_CHECK=1`) reports 0 findings for the gallery, or the gap is in the allow-list.
7. Register the `.c` in `APP_SRC` in the Makefile.

Existing block: `wxblock` (weather). Candidates: card, section header, list row, toggle row,
slider row, value tile, button/chip, tile header.

### Sidebar page (pattern, not yet a block)
The Settings screen is a sidebar with groups on the left and a scrolling pane of tiles on the
right, each group with small headings.
```
+--------------------------------------------------------+
| Settings                                          [ X ] |
| [Heating]       | THERMOSTAT                            |
| [Display]       |  [tile] [tile] [tile]                 |
| [Apps]          | BOILER CONNECTION                     |
| [Smart home]    |  [tile] [tile]                        |
|                 |                                       |
| [System]        |                                       |  <- pinned to the bottom
+--------------------------------------------------------+
```
Rules for this pattern:
1. Sidebar: at most 5 groups, the last one may be pinned to the bottom with a gap. The open
   group is highlighted and remembered while the screen lives.
2. Pane: as many columns as fit a minimum tile width (3 on Toon 1 and Toon 2; a fixed 4 on
   Toon 2 made its tiles narrower than Toon 1's); a heading starts a new row.
   Work sizes out from your own numbers, not from `lv_obj_get_width()` of an object just
   created: LVGL lays it out later and says 0 until then.
   Every group fits without scrolling on Toon 1; the pane scrolls only when it must (for
   example a group that grows with installed apps).
3. A heading with no visible tile is not drawn; a group with no visible tile is not listed.
4. Tiles that depend on hardware or an installed app are added by their own condition.
5. Heading text and group names exist in NL and EN (`tr()`).

Status: lives inside `screen_settings.c`. **Make it a block (`ui_navpage.c/.h`, built on
`ui_page`) when a second screen uses the same pattern** (candidates: Marketplace, the update
screen, the layout editor). Until then do not generalise: keep the code in one place, and
keep the group/heading/tile description as data so the move is mechanical.

### On / off (pattern)
A function that can be switched on and off shows its state in two places, with the same words:
1. **In its window:** an enable switch in the page header, left of the X, with the word "Inschakelen"
   ("Enable"); while it is off the rest of the window is dimmed and cannot be tapped
   (see "Enable switch in the page header" in the settings patterns).
2. **In the list it is opened from** (the Settings tiles, later also Marketplace cards and the like): a
   marker in the top right corner of the tile, `ui_state_marker()` in `ui_state.c`:
   - on = the small word "aan" ("on") in `UI_OK` (green);
   - off = the small word "uit" ("off") in `THEME_TEXT_DIM`;
   - a thing without an on / off gets no marker.

Rules:
1. Off is a normal state, not a fault: no orange or red, no dimmed tile, no replaced caption. The caption
   keeps saying what the tile is for, and the tile stays fully tappable (the switch is inside).
2. The marker is not clickable; the tap goes to the tile. It is child 2 of the tile (0 = title, 1 = caption)
   so the list can recolour it with `ui_state_marker_retheme()` when light / dark mode flips.
3. The list reads the state when it is built and builds again when the window of a function closes, so it
   is never out of date.
4. **A function that is always there has no on / off but a condition (22 Dec 2026, the WiFi tile).** It shows one word in
   the colour of its state, `ui_state_marker_text()` and later `ui_state_marker_set()` in `ui_state.c`: green `UI_STATE_ON`
   ("ok"), amber `UI_STATE_WARN` ("zwak", "offline": connected, no internet), red `UI_STATE_BAD` ("uit": not connected).
   The word is short, as short as "aan" / "uit", so it does not run into the title of a Toon 1 tile; the caption says what is
   useful in the state ("Huis-5G, 82 %", "tik om te verbinden"). No marker until the state is known. Add a new state to
   `ui_state.c`, not per screen.
5. A new list that needs this calls `ui_state_marker()`; never draw your own "aan" / "uit".

## 8. Checklist for a new or changed screen
- [ ] Frame: title left, X top right (`ui_page_create`), no own close button.
- [ ] Spacing from the scale; gaps by flex.
- [ ] Fonts from roles; colours from `THEME_*`; light mode checked.
- [ ] Blocks reused where one exists; new repeated parts become a block.
- [ ] Patterns of section 9 used, not re-invented: header enable switch, grouped form (cards with a
      heading), tabs for many options, buttons bottom-aligned with the field, the "do it" button at the right.
- [ ] `SIM_CHECK=1` shows no new finding on Toon 1 and Toon 2, NL and EN.
- [ ] Idle redraw budget and soak still pass.
- [ ] Sheet with OLD and NEW in the PR text; "only checked in the sim" stated.

## 9. Settings form patterns

### Grouped form (pattern, from the MQTT mockup)
Fields that belong together sit in one card with a small heading, side by side. The user sees
at once which settings form a unit. Chosen by the user (16 Dec 2026): MQTT with a **Broker**
card (host, port) next to a **Login (optional)** card (user, password).
```
+--------------------------------------------------------+
| MQTT                          Enable [switch]    [ X ] |
| +-- BROKER ----------+  +-- LOGIN (OPTIONAL) --------+ |
| | Host               |  | User                       | |
| | [______________]   |  | [______________]           | |
| | Port               |  | Password                   | |
| | [____]             |  | [______________]           | |
| +--------------------+  +----------------------------+ |
| [Test connection] [Discover topics] [Apply + restart]  |
| Ready. Test the broker or hit Discover.                |
+--------------------------------------------------------+
```
Rules:
1. A group card has a heading (`THEME_TEXT_DIM`, small, upper case) and 1 to 4 fields. Fields
   have the label above the field, never far to the left of it.
2. Two cards per row when each fits 300 px or more on Toon 1; otherwise stack them.
3. Short values (port, interval, IP octets) get a short field, not the full width.
4. Actions of the screen sit in one row under the cards; the result text under that.
5. Candidates: Domoticz, Home Assistant, Homey, Hue, Telegram, OT Bridge, Web access, Waste
   address, Client mode, Boiler via another Toon.

### Enable switch in the page header
A screen that switches a whole function on or off puts the switch in the header, left of the X,
with the word "Enable" (NL "Inschakelen") or a short own word ("Geluid aan"). When off, all
content below is dimmed and cannot be touched, like the Animations screen. A notification card
is drawn on the top layer over the whole screen, so it never clashes with the switch.

### Buttons in a form (rules, 16 Dec 2026)
1. **Bottom alignment.** A button in the same row as an input field has the height of the input
   (34 px on Toon 1) and its bottom edge on the bottom edge of the input, not on the label
   above it. Do not centre it on the whole row (label plus input).
2. **The "do it" action sits at the right.** The button that applies the screen (Save,
   Save + connect, Apply, Apply + restart, Pair, Add) is always the right-most button of its
   row, in the accent colour. Secondary buttons (Test, Discover, Open, Manage) stand to its left.
   A lone "do it" button is right-aligned to the content edge, not left.
3. Several buttons in a row: secondary first, "do it" last. Never put the "do it" button first.
4. **The active action is at the right, in green.** Save, Save + connect, Apply (Toepassen) is the
   right-most button of the last button row, bottom right of the form, green. A lone "do it" button is
   right-aligned too. Helper buttons (Test, Light/blinds) stay at the left, neutral. Name it for what it
   does, short: "Toepassen", not "Modus toepassen". Test buttons that belong together sit in their own
   "Tests" block, above the "do it" button.
5. **Restart is orange.** A "do it" button that restarts something after the press (MQTT "Toepassen +
   herstart", client mode "Toepassen & herstarten") is orange, not green: it is heavier, the user sees
   the service drop. Green = applies at once, orange = applies and restarts.
6. **Test buttons get their own "Tests" block only when there are several** and they logically belong
   together. One test button stays in the button row, to the left of the "do it" button.
7. **A test that is of no use in the current mode is greyed out** (disabled), like the fields of the
   other mode (e.g. OT Bridge, Direct: "Test OTGW" and "Check GW mode" grey, "Test keteladapter" stays).
8. **Avoid "Annuleer" / "Cancel" (rule, 22 Dec 2026).** A popup with a choice has two buttons that
   each say what happens: "Blijf verbonden met Huis-5G" and "Verbind met Buren-Ziggo". The safe
   choice (nothing changes) is on the left, neutral; the action is at the right. Use "Annuleer" only
   when nothing else can be said (a form the user has not changed). The X of a window is not a
   button of this kind and stays.
9. **Avoid the drop-down (rule, 22 Dec 2026).** A drop-down is a bad control on a Toon: the list covers the
   screen, a finger hides the options, it scrolls badly and the current choice is not visible until it is
   opened. Do not add a new one, and move an old one to a pattern below when its screen is touched anyway.
   - 2 to 8 fixed values: `ui_form_choice()` (a row of buttons, the chosen one lit) or `ui_form_modes()`.
   - A steady number of steps (hours, minutes): `ui_form_stepper()` or `ui_form_stops()`.
   - A long list (networks, places, collectors): a card with the current choice that opens a list window
     (`ui_form_card_pick()` + `ui_form_picklist()`).
   - On or off: a switch.
10. **Use the standard button (rule, 23 Dec 2026).** Every button is the standard one: `ui_form_buttons()` in a form,
    `ui_form_button()` where a screen places a button itself (a list row, a block, a popup). It is `UI_FORM_BTN_H` (50)
    high with the theme's shape; a text that does not fit is cut with "...", and `ui_form_dialog()` makes a button wider
    while both still fit. Do not make a plain `lv_btn` with an own height or radius: a lower button looks flatter and rounder
    than the rest. A smaller button only where the standard one does not fit on the screen (a row of 8 choice buttons), and
    the code says why.

### IP address and port (rule, 17 Dec 2026)
An address with a port is two fields side by side, never one text "ip:port": a wide field "IP address"
(2/3) and a short field "Port" (about 110 design px, numeric keyboard), the label of each above its field.
The stored setting may stay one string ("192.168.1.20:8080"); the screen splits it when it opens and joins
it when it saves, so no setting key changes.

### A switch that is only one option
A switch row for a single option ("Show hidden devices") is half the width of the form, not full width;
it does not need the whole line.

### Mode choice with a label
A choice of two or three modes (Direct / Via OTGW, like the update channel) is the label at the left and
the buttons at the right of the same row. Fields that only matter in one mode are dimmed (and disabled)
while the other mode is active, so the user sees what belongs to which mode.

### Tabs and the enable switch
When a screen with tabs is switched off, the first tab stays selected but the tab bar is dimmed
and disabled together with the body, so the user cannot open another tab. Switching on makes
everything usable again; the selected tab is the one that was selected before.

### Components to use (do not write your own)
| Need | Use | Where |
|---|---|---|
| Enable switch of a whole function, dims the page when off | `ui_page_add_switch(page, label, on, cb, ud, body)`; in Settings windows `modal_add_enable(label, on, cb, ud)` right after `modal_open()` | `ui_page.c`, `screen_settings.c` |
| One line under the title ("From outside") | `ui_page_set_subtitle()`; in Settings windows `modal_set_subtitle()` | `ui_page.c` |
| A control that must stay usable while the page is off | `ui_page_gate_exempt(sw, obj)` | `ui_page.c` |
| Set the switch from code (not by a tap) | `ui_page_switch_set(sw, on)`; never `lv_obj_add_state(sw, CHECKED)` on a header switch, the page would not dim | `ui_page.c` |
| Extra header button (Test, Open) | `ui_page_add_button*()`, called after the switch | `ui_page.c` |
| Form in 1 to 3 columns, label above field, drop-down, switch row, slider, note | `ui_form_begin/cols/field/dropdown/switch/slider/note/end` | `ui_form.c` |
| Group card with a heading (BROKER, LOGIN) | `ui_form_group_begin()` .. `ui_form_group_end()` | `ui_form.c` |
| Button row with the "do it" button at the right | `ui_form_buttons()` | `ui_form.c` |
| Tabs, one page per tab | `ui_tabs_create()`, build each page with `ui_form_begin(t->page[i], ...)` | `ui_form.c` |
| See all parts at once (every new or changed part is added here in the same change) | sim screen `win_formgrid` (`ui_form_gallery()`), tabs First / Second / List and colour / Card and steps | `ui_form.c` |
| IP and port fields (stored as one "ip:port" string) | `ui_form_ipport()`; split / join with `hp_split()` / `hp_join()`, for Home Assistant with a protocol `ha_addr_split()` / `ha_addr_join()` | `ui_form.c`, `hostparse.c` |
| A field with a small pick button at its right (HA entity) | `ui_form_field_btn()`; with a short second field `ui_form_ipport_btn()` | `ui_form.c` |
| A switch row without a card, label may wrap (inside a block, or a half-width single option) | `ui_form_toggle(f, span, label, on, cb, ud, max_w)` | `ui_form.c` |
| An address people open in a browser (blue link text) | `ui_form_url(f, span, caption, url)` | `ui_form.c` |
| The same as a QR code with a scan hint, caption + address at the bottom of the block | `ui_form_url_qr(f, span, qr_top, hint, caption, url)` | `ui_form.c` |
| Numbered steps (how to make an API key) | `ui_form_steps(f, span, texts, n)` | `ui_form.c` |
| A choice from a few fixed values (wait times, scale): n equal buttons, label above | `ui_form_choice()`; read with `ui_form_modes_get()`; dim with `ui_form_enable(lv_obj_get_parent(strip), on)` | `ui_form.c` |
| A slider that only stops at allowed values, with a tick per stop and the text of the stop at the right | `ui_form_stops()` | `ui_form.c` |
| A number with many steps (an hour, a temperature): a - button, the value and a + button; a held button repeats | `ui_form_stepper()` (+ `ui_form_stepper_cfg(step, tenths)` for 0.5 steps shown as 20.5); read with `ui_form_stepper_get()` | `ui_form.c` |
| A switch row with a one-line subtitle under its label | `ui_form_toggle_sub()` | `ui_form.c` |
| A label with a small button at the right (Klok Studio "Instellen") | `ui_form_row_button()` | `ui_form.c` |
| Something drawn by hand inside a block (colour swatches, a title with a tag) | `ui_form_custom()` gives the parent, x and width | `ui_form.c` |
| A confirm popup: title, text, "stay" button at the left, "go" button at the right | `ui_form_dialog()` | `ui_form.c` |
| One standard button placed by the screen itself (list row, block, popup); a too long text is cut with "..." | `ui_form_button()` | `ui_form.c` |
| A block heading with a small button at its right ("Toon import") | `ui_form_group_begin_btn()` | `ui_form.c` |
| A list of things the user manages (calendars): colour bar, name, small tag, a pencil and a red bin per row (rows 50 px); grows downwards (build it again with rows = count, at least 3) | `ui_form_list()` (edit_text NULL = pencil) + `ui_form_list_clear()` / `ui_form_list_add()` | `ui_form.c` |
| Button row with an orange message line between the left buttons and the "do it" button (an error beside the button that caused it) | `ui_form_buttons_msg()` | `ui_form.c` |
| A question before the X closes a window with input that is not applied | `modal_set_close_ask()` + `ui_form_dialog()` | `screen_settings.c` |
| A colour choice: 16 swatches (8 px apart), "Automatisch" and "Geen" 12 px below them | `ui_form_colors()`; read with `ui_form_colors_get()` (swatch, -1 automatic, -2 none) | `ui_form.c` |
| A card with the current choice and a pencil button "Wijzigen" that opens a chooser screen (not a drop-down: a field looks typeable) | `ui_form_card_pick()`, change it with `ui_form_card_pick_set()` | `ui_form.c` |
| The chooser itself: a list of rows (text, second line, tag, tick) to pick one from; scrolls with a finger and has a column of letter buttons ("A", "B-C", ...) that jump | `ui_form_picklist()` + `_clear()` / `_add()` / `_jump()` / `_show()`, with a search field and filter buttons (`ui_form_choice`, no label: it takes no room) above it | `ui_form.c` |
| A number with a - button, the value and a + button (an hour of the day: 24 steps, wraps, a held button repeats) | `ui_form_stepper()`, `ui_form_stepper_get/set/step()` | `ui_form.c` |
| A status text at the top right of a page, left of the X ("Ophalen...", a green spinner while busy, "Bijgewerkt vandaag 13:42", red on a failure) | `ui_page_status_create()` + `ui_page_status_set()`; in Settings windows `modal_status_create()` | `ui_page.c`, `screen_settings.c` |
| A field with a word on its button ("Kiezen") instead of "..." | `ui_form_field_btn()` widens the button when the text is longer than 3 characters | `ui_form.c` |
| Self-test of the forms (layout, switches, address round trip) | sim `formstest`, in CI | `sim.c` |
| The X always closes: every window and full-screen page, after random taps, swipes and popups | sim `closetest [window]`, in CI | `sim.c` |
| A window fits the screen without scrolling (allow-list `k_scroll_ok`, with the reason per window) | sim `noscrolltest`, in CI | `sim.c` |
| A greyed-out control takes no tap (block switch, header switch or disabled; nothing may change) | sim `taptest [window]`, in CI | `sim.c` |
| Every text field opens the keyboard, stays above it and takes a key; a digits-only field gets the number pad; the keyboard goes with the window | sim `keytest [window]`, in CI | `sim.c`, `screen_settings.c` |
| No LVGL `[Warn]` or `[Error]` while windows are opened and tapped (also read by taptest and keytest) | sim `logtest [window]`, in CI | `sim.c` |
| What a window shows survives a restart (change everything, close, reload `toonui.cfg`, open again) | sim `savetest [window]`, in CI | `sim.c` |
| Clock and date right across midnight, summer time on and off, New Year, a leap day | `scripts/time_edges.sh` (sim `timetest`, libfaketime), in CI | `sim.c` |
| No crash and no frozen screen (over 1.5 s) on broken answers from every integration | `scripts/net_broken.sh` (sim `nettest`, fake curl + local server), in CI | `sim.c`, `scripts/net_broken.py` |

### Things the user adds, edits and removes (pattern, 20 Dec 2026; Agenda)
A screen that manages a list of things (calendars, later Waste addresses, HA trackers) is built like this:
1. **The screen has the list** (`ui_form_list`): one row per thing with its colour, a name and a small tag ("HA"), an
   **pencil** button (edit) and a red **bin**. No free input field in the list screen: a green **Agenda toevoegen** button under
   the list opens the Add window. Nothing in the list screen needs a Save button; every window applies by itself.
2. **Add window**: the fields and the colour, with **Annuleren** at the left and **Toevoegen** at the right. The X closes it
   too. Other sources (Home Assistant, the ToonStore Agenda app) are buttons in a block "Of kies een andere bron"; a source
   that does not exist on this Toon is not shown (the ToonStore button only when its settings file exists), a source that
   needs a link-up first says so ("Home Assistant is niet gekoppeld.") with a button to do it.
3. **Edit window** ("Agenda aanpassen"): name, the full link and the colour; **Verwijderen** (red) at the left and **Toepassen**
   at the right. A wrong value shows an orange line in the window and keeps it open.
4. **Removing** (bin or Verwijderen) asks first with `ui_form_dialog`: "De agenda "Werk" verdwijnt van deze Toon. De agenda zelf
   blijft bestaan." with Annuleren at the left and Verwijderen (red) at the right.
5. A colour is chosen in the swatches of the Add / Edit window, never by tapping the colour bar of the row (nobody guesses that).
   "Automatisch" lets the Toon pick, "Geen" draws no bar for this one. Do not explain the colours.
6. **Open ... button** (a shortcut to the thing itself, "Open agenda") is bottom right, under the tabs, in the helper colour.
7. The header switch ("Inschakelen") sits directly left of the X.

### The X always closes (rule, 20 Dec 2026)
The X of a window or full-screen page always does something that ends in closing. A popup on a window keeps the
window's header (title, switch, X) on top, so the X still works while the popup is up (`ui_form_dialog` does this).
A window opened from a window opened from a window still closes one level per X (a real stack in `modal_open`).
Checked by `closetest`.

### Closing with input that is not applied (rule, 20 Dec 2026; Agenda toevoegen / aanpassen)
An Add or Edit window whose fields or colour were changed asks before the X closes it (`modal_set_close_ask`).
Nothing changed: the X closes at once. The question is a `ui_form_dialog`, like every confirm popup:
- title "Stoppen met toevoegen?" / "Stoppen met aanpassen?", one or two short lines on what is lost;
- the "stay" button at the left: "Verder met toevoegen" / "Verder met aanpassen";
- the "go" button at the right, red because input is lost: "Sluiten zonder toevoegen" / "Sluiten zonder toepassen".
A second tap on the X while the question is up closes the window. (The layout editors ask the same with three
buttons, because they can also apply from there: "Wijzigingen toepassen", "Verder bewerken", "Behoud oude indeling".)

### No scrolling (rule, 20 Dec 2026)
A window fits the screen on Toon 1 and Toon 2 without a swipe. The window keeps 12 px under its last control
(it was 40, which made "Open agenda" on a Toon 1 need a swipe). A window that scrolls by design is on the
allow-list of `noscrolltest` with its reason. A list that grows (more calendars than fit) scrolls inside its tab,
not the whole window.

### Room between targets (rule, section 3)
At least 8 px between two things you can tap, also between rows of swatches. A row of buttons under a group of
other targets (Automatisch / Geen under the colours) gets 12 px.
### Choosing from a long list (pattern, 20 Dec 2026; Afval)
A list of more than about 10 things (the 53 waste collectors) is not a drop-down. The screen shows a card with the
current choice and a pencil button "Wijzigen" (`ui_form_card_pick`); the button opens a full window:
1. A search field, then filter buttons that say what the things ask for ("Postcode (8)", "Kalendernummer (4)", counts in
   the label), then one line of grey text that explains the list (here: these are websites, not names of municipalities).
2. "None of these, use my own link" is the last filter button ("Eigen link"), not a card above the list: the list gets
   the room. That button swaps the list for an explanation and a green button "Eigen link gebruiken". The list
   (`ui_form_picklist`) has a small tag per row for what it asks for, the current one is ticked, and the best default comes
   first and pinned, with a second line ("Werkt voor de meeste gemeentes").
   A column of letter buttons at the right ("A", "B-C", "D-G" ...) jumps to the first name that starts there: crossing 50
   rows with a thumb is hard, and a long list that is alphabetical should always have it. Typing in the search field
   leaves the "Eigen link" button and shows the list again.
3. A tap on a row or the card chooses and closes the window; the screen behind rebuilds with the fields of the choice
   only. What was typed is kept. The X closes without choosing.
4. The list is never waited for. It is kept in the volatile part of the Toon (`/tmp/waste_providers.json`: no flash wear, gone
   after a reboot) and is only needed while configuring, so it is fetched on a thread when there is no copy (once per boot, or
   when the copy is older than 14 days) and on "Opnieuw proberen". Until it arrives the window is open at once with the page
   greyed and a spinner with "Afvalverwerkers laden..." at the top right; it rebuilds itself when the list is in. When it
   cannot be loaded at all the card still shows what is stored, with an orange line and "Opnieuw proberen".

### Status at the top right (pattern, 20 Dec 2026)
A window that fetches something shows it as the Update screen does, in the header left of the X: "Ophalen..." with a green
spinner while a fetch runs (also right after Opslaan), "Bijgewerkt vandaag 13:42" (grey) when it worked, a red line when it
failed. One status for the whole window, not per tab; a window timer (not `modal_timer`, which a nested window's close stops)
refreshes it every second.

### Fixed values instead of free sliders (rule, 18 Dec 2026)
A setting that only makes sense at a few values (a wait time, a brightness in steps, a scale) does not get a
free slider or an input box: up to 8 values are buttons (`ui_form_choice`), more are a slider with stops
(`ui_form_stops`, a tick per stop). A stored value that is not one of the stops is kept until the user taps
a button (no button lit) or drags the slider (the slider stands on the nearest stop).

### Quiet hours (rule, 21 Dec 2026; Geluid and Meldingen)
A block "Stille uren voor <wat>" has a switch "Stille uren gebruiken" and, under it, **Van** and **Tot** as `ui_form_stepper`
(an hour, 23:00 is followed by 00:00). Switched off, the two steppers are greyed and the times are kept. The block is the same
in both windows; it shows Van and Tot side by side when it is as wide as the form, and one under the other in a half block.
No explanation text: the switch and the two times say it. Notifications keep `notify_quiet_from/to` and have a new
`notify_quiet_on` (-1 = not set: on when the two times differ, which is how it worked before).

### Choosing from a list that is long or comes from outside (rule, 21 Dec 2026)
A drop-down is not used on a Toon (small, hard to scroll). A choice from a few fixed values is `ui_form_choice` (buttons); a choice
from a list the Toon does not know beforehand (the Homey relays, a place) is a read-only field with a **Kiezen** / **Zoeken**
button that opens a list on its own screen; a tap on a row picks it. Examples: Ventilatie via Homey (relay 1 and 2), Weer > Plaats.

### Screen style and operating system (21 Dec 2026)
The window **Stijl en besturingssysteem** (tile "Stijl en systeem") has three cards with a small screenshot (Tegel-stijl, Oude
Toon-stijl and the original Toon screen, on ReToon the ReToon screen), a block **Besturingssysteem** (Eneco original or ReToon)
and a block **Bootkiezer** with a drawing of the boot picker. The style popups are the ones the Scherm window had ("Ga naar Oude
Toon-stijl?"). The screenshots are in `docs/ui-polish/thumbs/`; `tools/gen_ui_thumbs.py` turns them into `ui_thumbs.c` (indexed
images, about 14 KB each on a Toon 1).

### Greyed because of a switch above (rule, 18 Dec 2026)
What depends on a switch is greyed with `ui_form_enable()` (one opacity on the block plus an invisible object that swallows taps; it never sets LV_STATE_DISABLED on every control inside, which makes all their theme transitions run at once and flicker; ask `ui_form_is_off()` whether a control is dimmed), not hidden: auto-dim off greys its wait time, return
to home off greys its wait time, usage bars off
greys "vertical" and the scale. A control that cannot work on this device ("Volg omgevingslicht" on a Toon 1) is shown greyed
with the reason in its label.

### Password with a switch (rule, 18 Dec 2026)
A password the user may switch off has a switch "Require password" above the field. Off: the field is greyed, the
stored password is kept, and an orange line says what that means ("Anyone on your network can ..."). On with an empty
field: Save does nothing and the line asks for a password. Examples: Web access, VNC.

### Address and QR code (rule, 17 Dec 2026)
A page people open on another device (the web page on :10081) is shown as a QR code AND as text, in one block
"Open in a browser": the QR code at the top left, level with the first field of the block next to it, the scan hint
at its right; "Or type the address in a browser:" and the address in the link colour at the bottom of the block.
One QR module is 4 design px (3 screen px on a Toon 1 at least) with a white border of two modules: about 22 mm on a
Toon 1. The screenshot decodes with zbar down to 60 % (Toon 1) and 50 % (Toon 2) of its size.

### Blocks side by side are equally high
Group cards in one row get the height of the row (`ui_form` does it when the row ends), so their bottoms line up.

Rules for new screens:
1. If the function has an on/off, it is the header switch with the word "Enable" ("Inschakelen"), never a
   row in the body. The word is the same on every screen; a short subtitle says what it is for.
2. A switch that is only one option of the screen (show on dim screen, login required) stays a row in
   the body; it does not dim the rest.
3. Settings that belong together go in one card with a heading (grouped form); do not scatter them.
4. Many options: tabs, so every tab fits without scrolling on Toon 1; the first tab stays selected and
   the tab bar is dimmed with the page when it is off.
5. Before building a new layout, mock it (Python, as in `docs/ui-polish/PLAN.md` Phase 0) and get a choice.
6. A new pattern that two screens need becomes a component in `ui_page.c` / a block (section 7) and a row in the table above.
