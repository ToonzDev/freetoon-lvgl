# freetoon-lvgl UI style guide (draft)

Draft for review. Numbers are DESIGN pixels (1024x600) unless a device is named; they go through `SX()/SY()/SF()`
and scale to Toon 1 (800x480). "check" marks a value taken from the code that still needs a look on a sheet.
Plan: [PLAN.md](PLAN.md).

## 1. Principles
1. One look: the same header, spacing and type on every page.
2. Tokens, not numbers: no free pixel values or raw colours in screens.
3. Reuse: anything used twice is a block with `create` and `set(data)`.
4. Test the size and the data: a block must not overlap at any allowed size or with any data.
5. Toon 1 first: the smallest and slowest device sets the rule.

## 2. Page frame (full pages)
```
+--------------------------------------------------------------+
| Title (left)           [extra buttons...]   [ X ]            |  header, 70 high
| content                                                      |
```
| Part | Rule |
|---|---|
| X | Top right, 12 from the edge and the top. Toon 2 70x50, Toon 1 60x46 (check). Radius 12, `THEME_BTN_BG`, icon `THEME_TEXT_HI`. Touch area at least 48 px (`ext_click_area`). Always `ui_pop()`. |
| Title | Left, x = 24, role `headline`, `THEME_TEXT_HI`, one line, DOT if too long. Optional subtitle under it: role `caption`, `THEME_TEXT_DIM`. |
| Extra header buttons | Left of the X, gap 8, the height of the X, role `label`, at most 3. |
| Content | Starts at y = 70. Side margin 12 for lists and cards, 24 for the title. |
| Settings window (`modal_open`) | A full page over the screen (`ui_page` overlay) with the same header. It lives on the top layer: a screen pushed from it opens UNDER it, so hide the window while that screen is up and show it again after (Aansluitingen > Meteradapter does this). |

Not pages (no frame, no X): home, stock home, dim, dim grid, clock faces, black screen. They still follow sections 3 to 6.

## 3. Spacing
Scale **4, 8, 12, 16, 24**, no other values: `SP_XS` 4 (inside a chip, icon to text), `SP_S` 8 (between buttons, list
gap), `SP_M` 12 (card padding, side margin), `SP_L` 16 (between groups), `SP_XL` 24 (title indent, between sections).
- Gaps by flex (`pad_row` / `pad_column`), not hand-placed `y`.
- Touch targets at least 48 px high. At least 8 px between two things you can tap, also between rows of swatches;
  a button row under a group of other targets (Automatisch / Geen under the colours) gets 12.

## 4. Type
Montserrat only (plus the custom readout fonts). Roles map to a design size; `SF()` picks the real font.
| Role | Design | Toon 2 | Toon 1 | Use |
|---|---|---|---|---|
| `caption` | 12 | 12 | 12 | tile sub-text, units, hints |
| `body` | 14 | 14 | 14 | list text, descriptions, help |
| `label` | 18 | 18 | 16 (Montserrat 16, +16 KB) | buttons, row titles, tab names |
| `title` | 22 | 22 | 18 | card titles, section headers |
| `headline` | 28 | 28 | 22 | page title |
| `value` | 36 / 48 | 36 / 48 | 28 / 36 | big numbers in tiles |
| `readout` | 64 / 96 | custom | custom | dim clock and temperature |
- With font step B only, `label` and `body` are both 14 px on Toon 1 (16 with step D): keep the colour difference
  (`THEME_TEXT_HI` label, `THEME_TEXT_DIM` body).
- New code uses the role macros (`UI_FONT_BODY`, ...), not `SF()` with other sizes.
- A caption is one line. Too long: a shorter NL and EN text, or `LV_LABEL_LONG_DOT` with a checked minimum width.
  No text may be cut with dots in a window (checked by `formstest` and `settingstest`).
- Keep recolor markers (`#rrggbb text#`) out of measured labels, or use two labels.

## 5. Colour
Only `THEME_*` from `theme.h` and the named status colours; dark and light must both work. No local `COL_*`
aliases and no `lv_color_hex(0x...)` in `screen_*.c`.
| Token | Use |
|---|---|
| `THEME_BG` | page background |
| `THEME_CARD_BG`, `THEME_ROW_BG`, `THEME_ROW_BG_ALT` | cards, rows, zebra rows |
| `THEME_BTN_BG`, `THEME_BTN_ACCENT` | buttons, active button |
| `THEME_TEXT_HI`, `THEME_TEXT_DIM`, `THEME_TEXT_MUTED` | main, secondary, disabled text |
| `THEME_BORDER`, `THEME_OFF` | borders, off state |
| `THEME_ACCENT_BLUE`, `THEME_WARN_ORANGE` | accent, warning |
| `UI_OK`, `UI_BAD`, `UI_AMBER` | green, red, amber text and icons (`ui_style.h`) |
| `UI_OK_BG`, `UI_BAD_BG`, `UI_OFFLINE` | filled green / red buttons, grey for unreachable |

**Themes.** `settings.ui_theme` picks one of four palettes (Instellingen > Weergave > Scherm > Kleurthema): Blauw
(default), Licht, Donker (graphite) and Kleurrijk (deep purple, every home tile its own accent). `home_light_mode` is 1
only for Licht, so code that only knows light / dark keeps working; the three dark themes differ only in the tokens.
- A screen that caches itself keys on `THEME_KEY`, not on `home_light_mode`.
- Home tiles get their fill from `make_tile`'s accent via `theme_tile_bg()`; an inner panel that covers a whole tile
  calls `tile_inner_clear()` so the colour shows in Kleurrijk.
- A raw dark colour in a `home_light_mode ? light : dark` pair shows in all three dark themes: use a `THEME_*` token.
- Sim: `SIM_THEME=0..3` renders a theme; `SIM_WIN_SCROLL=<px>` scrolls an open Settings window.

## 6. Shape
`RAD_CARD` 12 (cards, buttons, X), `RAD_CHIP` 8 (chips, small buttons), `RAD_PILL` full (switches, round tabs).
A 1 px `THEME_BORDER` only when a card sits on the same colour.

## 7. Blocks
A block is a `.c/.h` pair like `wxblock`:
```c
typedef struct blk blk_t;
blk_t * blk_create(lv_obj_t * parent, int x, int y, int w, int h, blk_variant_t v, unsigned flags);
void    blk_set(blk_t * b, const blk_data_t * d);   /* compare before set (ui_lazy.h) */
```
1. Layout is a function of `(w, h)` and the data, decided at create or on a size change.
2. Variants by size: compact, normal, large (`AUTO` picks). Document the minimum size; below it hide secondary
   parts, never overlap.
3. Every text has a width limit and a long mode (`WRAP` with a height limit, or `DOT`).
4. `set()` only calls a setter when the value changed (`ui_label_set_text` etc.).
5. A sim gallery screen shows the block at all sizes with all data cases (empty, zero, normal, max, too long,
   UTF-8, error), NL and EN, dark and light, Toon 1 and 2.
6. The checker (`SIM_CHECK=1`) reports 0 findings for the gallery, or the gap is in the allow-list.
7. Register the `.c` in `APP_SRC` in the Makefile.

Existing: `wxblock` (weather). Candidates: card, section header, list row, toggle row, slider row, value tile,
button / chip, tile header.

### Sidebar page (pattern, not yet a block)
The Settings screen: groups in a sidebar at the left, a pane of tiles under small headings at the right.
```
| Settings                                  [ X ] |
| [Weergave]          | THERMOSTAAT                |
| [Thermostaat        |  [tile] [tile] [tile]      |
|  & energie]         | KETEL & METER              |
| [Apps]              |  [tile]                    |
| [Smart home]        |                            |
| [Systeem]           |                            |  <- pinned to the bottom
```
1. At most 5 groups; the last may be pinned to the bottom with a gap. The open group is highlighted and remembered
   while the screen lives. Every sidebar button has a 2 px border (card colour when closed) so its text never
   moves when another group opens; the symbol sits in a column of fixed width so all names start at one x; a long
   name wraps to two lines (break before "&"), it is not cut.
2. The pane has as many columns as fit a minimum tile width (3 on both Toons; a fixed 4 on Toon 2 made its tiles
   narrower than Toon 1's); a heading starts a new row. Work sizes out from your own numbers, not from
   `lv_obj_get_width()` of a new object (0 until LVGL lays it out). Every group fits on Toon 1 without scrolling;
   the pane scrolls only when it must (a group that grows with installed apps).
3. A heading with no visible tile is not drawn; a group with no visible tile is not listed.
4. Tiles that depend on hardware or an installed app are added by their own condition.
5. Headings and group names exist in NL and EN (`tr()`).

It lives in `screen_settings.c`. **Make it a block (`ui_navpage.c/.h` on `ui_page`) when a second screen uses it**
(Marketplace, the update screen, the layout editor). Until then keep the group / heading / tile description as
data, so the move is mechanical.

### On / off (pattern)
A function that can be switched on and off shows it in two places, with the same words:
1. **In its window:** the header switch "Inschakelen" ("Enable") left of the X; while off, the rest of the window is
   dimmed and takes no tap (section 9.1).
2. **In the list it is opened from** (Settings tiles, later Marketplace cards): `ui_state_marker()` (`ui_state.c`) at
   the top right of the tile: on = small "aan" in `UI_OK`, off = small "uit" in `THEME_TEXT_DIM`. A thing without
   on / off gets no marker.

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
- [ ] Spacing from the scale, gaps by flex; fonts from roles; colours from `THEME_*`; light mode checked.
- [ ] Blocks and the components of 9.7 reused; a new repeated part becomes a block or a component.
- [ ] Section 9 followed: header enable switch, cards with a heading, tabs for many options, buttons bottom-aligned
      with the field, the "do it" button at the right.
- [ ] No button covers a text, longest values, NL and EN, Toon 1 (9.2 rule 8; `sim_overlaps` in a sim test).
- [ ] A new layout was mocked first (Python, `docs/ui-polish/PLAN.md` phase 0) and chosen.
- [ ] `SIM_CHECK=1` and the sim tests of 9.8 show no new finding on Toon 1 and Toon 2, NL and EN.
- [ ] Idle redraw budget and soak still pass.
- [ ] Sheet with OLD and NEW in the PR text; "only checked in the sim" stated.

## 9. Settings windows

### 9.1 Layout
**Grouped form** (chosen 16 Dec 2026, MQTT): fields that belong together sit in one card with a small heading, cards
side by side.
```
| MQTT                          Inschakelen [switch]  [ X ] |
| +-- BROKER ----------+  +-- INLOGGEN (OPTIONEEL) -----+   |
| | Host  [__________] |  | Gebruiker   [___________]   |   |
| | Poort [____]       |  | Wachtwoord  [___________]   |   |
| +--------------------+  +-----------------------------+   |
| [Test verbinding] [Topics zoeken]   [Toepassen + herstart] |
```
1. A card has a heading (`THEME_TEXT_DIM`, small, upper case) and 1 to 4 fields, each with its label above the field.
2. Two cards per row when each is at least 300 px on Toon 1, else stacked. Cards in one row get the height of the
   row (`ui_form` does it), so their bottoms line up.
3. Short values (port, interval, IP octets) get a short field.
4. The actions sit in one row under the cards, a result text under that.
5. Candidates still to move: Domoticz, Home Assistant, Homey, Hue, Webtoegang, Afval address, Clientmodus,
   Ketel via andere Toon.

**Enable switch in the header.** A window that switches a whole function on or off has its switch in the header,
directly left of the X, with the word "Inschakelen" ("Enable") or a short own word ("Geluid aan"); never a row in the
body, and the same word on every screen (a short subtitle says what it is for). Off: everything below is dimmed and
takes no tap, as in Animaties. A notification card is drawn on the top layer over the whole screen, so it never
clashes with the switch. A switch that is only one option (show on the dim screen, login required) is a row in the
body that dims nothing, half the width of the form.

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
    `ui_form_button()` where a screen places a button itself (a list row, a block, a popup), `ui_form_choice()` for a
    row of fixed values. The height is `UI_FORM_BTN_H`: **52 design px**, the height of the buttons in the update screen
    (`update_modal.c`), so 41 px on a Toon 1 and 52 px on a Toon 2. It is the height of every button, also the ones in a
    card or a popup; the theme gives the shape, a text that does not fit is cut with "...", and `ui_form_dialog()` makes
    a button wider while both still fit. Do not make a plain `lv_btn` with an own height or radius: a lower button looks
    flatter and rounder than the rest and is harder to hit with a finger. A smaller button only where the standard one
    really does not fit on the screen (a row of 8 choice buttons, a button in a row with an input field), and the code
    says why. Before a button gets smaller, make something else smaller: a text, a block heading, a gap.
11. **A frame that comes and goes is an outline** (29 Dec 2026, Zon "Telt mee"). The blue frame of a value cell in use (Stroom
    en gas, Zon, Water) is an outline drawn inside the box (`outline_pad` -2), not a border: a border makes the content area
    smaller, so the text in the cell moved 2 px each time the frame came or went. The same for the current card (9.6).
12. **"This is the choice now"** (29 Dec 2026). Where the other choices have a button ("Kies dit scherm", "Toon op tegel"),
    the one that is chosen has `ui_form_chosen()` in its place: the standard button's shape and size, outlined in green, a
    check mark and the text in green ("huidige keuze", "Op de tegel", "ReToon (beta) draait nu"), nothing to press. Not a
    lit button: a lit button looks like something to press.

**Tabs.** Many options: tabs, so every tab fits Toon 1 without scrolling. When the window is switched off, the first
tab stays selected and the tab bar is dimmed with the body; switching on brings back the tab selected before.

**Mode choice.** Two or three modes (as the update channel) are a label at the left and buttons at the right of one
row, or `ui_form_choice` (label above, equal buttons). What only matters in one mode is dimmed in the other, or, when
it would only distract (the OTGW blocks while the Toon-keteladapter is chosen), not shown.

**Greyed because of a switch above** (18 Dec 2026). What depends on a switch is greyed with `ui_form_enable()`, not
hidden: auto-dim off greys its wait time, return to home off greys its wait time, usage bars off greys "vertical" and
the scale. `ui_form_enable()` puts one opacity on the block and an invisible object that takes the taps; it never sets
`LV_STATE_DISABLED` on every control inside (all their theme transitions would run at once and flicker). Ask
`ui_form_is_off()` whether a control is dimmed. A control that cannot work on this device ("Volg omgevingslicht" on a
Toon 1) is shown greyed with the reason in its label.

**No scrolling** (20 Dec 2026). A window fits Toon 1 and Toon 2 without a swipe, with 12 px under its last control
(40 made "Open agenda" on a Toon 1 need a swipe). A window that scrolls by design is on the allow-list of
`noscrolltest` with its reason. A list that grows scrolls inside its tab, not the whole window.

### 9.2 Buttons (16 Dec 2026)
1. **Bottom alignment.** A button in a row with an input field has the height of the input (34 px on Toon 1) and its
   bottom edge on the input's bottom edge, not centred on label plus input.
2. **The "do it" button is at the right.** The button that applies (Opslaan, Opslaan + verbinden, Toepassen, Koppelen,
   Toevoegen) is the right-most button of the last row, bottom right of the form; a lone one is right-aligned too.
   Helper buttons (Test, Zoeken, Openen, Beheren, Licht/zonwering) stand at its left, neutral: secondary first, "do it"
   last, never first. Name it for what it does, short: "Toepassen", not "Modus toepassen".
3. **Colour says what it does.** Green applies at once. Orange applies and restarts something (MQTT "Toepassen +
   herstart", client mode "Toepassen & herstarten", the boiler connection): heavier, the user sees the service drop.
   Red removes (Verwijderen) or loses input.
4. **Only when it can work.** A "do it" button is off (greyed) while nothing changed, or while what it needs is
   missing (an OTGW box that does not answer); the line beside it says why or what it will do (`ui_form_buttons_msg`).
5. **Tests.** Several tests that belong together get their own "Tests" block above the "do it" button; one test stays
   in the button row, left of the "do it" button. A test of no use in the current mode is greyed, like the fields of
   that mode. Better still: the check runs by itself (on opening, after a mode change, 1.5 s after the last key) and
   shows its result as check lines (9.4); the button only runs it again ("Controleer OTGW-verbinding").
6. **One height** (23 Dec 2026). The tabs (`UI_TABS_BAR_H`) and the buttons in a list row are the standard height too
   (rule 10 of 9.1). A list row is `UI_FORM_BTN_H` + 10, so its button has 5 above and below.
7. **The pencil** (26 Dec 2026). "Change this value" is always the same button: a square `UI_FORM_BTN_H` button in
   the neutral helper colour (`UI_FORM_BTN_SEC`) with the symbol `LV_SYMBOL_EDIT`, no text (`ui_form_list`, the meter
   cards in Stroom en gas, the pulses in Ingangen instellen). Never a drawn icon, a slash or a font-less picture; a
   word ("Wijzigen") only where there is room and the pencil would not be understood (`ui_form_card_pick`). A value
   the pencil changes stands left of it as text, left-aligned in a column with a small grey heading above it; when
   the value is changed but not saved, the text and the pencil turn orange until Opslaan.
8. **A button never covers text** (26 Dec 2026). A text next to a button has room for its longest value (the pulses:
   "10000 imp/kWh" in both languages) and is cut with "..." (`LV_LABEL_LONG_DOT`, a fixed width) rather than run under
   the button; this goes for every button, pencil, bin and switch. Check the longest text, NL and EN, on Toon 1. The
   sim test helper `sim_overlaps(root, ...)` in `sim.c` finds a visible text whose real width touches a button or a
   button matrix that is not its own parent; `ingangtest` runs it in every state of Ingangen instellen. A new window
   with buttons beside values runs it too.

### 9.3 Input
**IP address and port** (17 Dec 2026). Two fields side by side, never one text "ip:port": a wide "IP-adres" (2/3) and a
short "Poort" (about 110 design px, numeric keyboard), each label above its field. The setting may stay one string
("192.168.1.20:8080"): the window splits it when it opens and joins it when it saves.

**Fixed values instead of free sliders** (18 Dec 2026). A setting that only makes sense at a few values (a wait time,
a brightness in steps, a scale) gets no free slider or input box: up to 8 values are buttons (`ui_form_choice`), more
are a slider with stops (`ui_form_stops`, a tick per stop). A stored value that is not one of the stops is kept until
the user taps a button (no button lit) or drags the slider (it stands on the nearest stop).

**No drop-downs** (21 Dec 2026): small and hard to scroll on a Toon. A few fixed values: `ui_form_choice`. A list the
Toon does not know beforehand (the Homey relays, a place): a read-only field with a **Kiezen** / **Zoeken** button that
opens the list on its own screen; a tap on a row picks it (Ventilatie via Homey, Weer > Plaats).

**Choosing from a long list** (20 Dec 2026, Afval). More than about 10 things (the 53 waste collectors): a card with
the current choice and a pencil button "Wijzigen" (`ui_form_card_pick`) that opens a full window:
1. A search field, filter buttons that say what the things ask for with a count ("Postcode (8)", "Kalendernummer
   (4)"), one grey line that explains the list (these are websites, not municipalities).
2. "None of these" is the last filter button ("Eigen link"), not a card above the list: it swaps the list for an
   explanation and a green "Eigen link gebruiken"; typing in the search field brings the list back. The list
   (`ui_form_picklist`) has a small tag per row for what it asks, the current one ticked, the best default first and
   pinned with a second line ("Werkt voor de meeste gemeentes"), and a column of letter buttons ("A", "B-C", "D-G"...)
   that jump: every long alphabetical list has it.
3. A tap on a row chooses and closes; the window behind rebuilds with the fields of the choice, keeping what was typed.
   The X closes without choosing.
4. The list is never waited for. It is kept in volatile storage (`/tmp/waste_providers.json`: no flash wear, gone after
   a reboot), fetched on a thread when there is no copy (once per boot, or older than 14 days) and on "Opnieuw
   proberen". Until it arrives the window opens at once, greyed, with a spinner and "Afvalverwerkers laden..." at the
   top right, and rebuilds when the list is in. When it cannot load, the card still shows what is stored, with an
   orange line and "Opnieuw proberen".

**A field that says "empty = ..."** (23 Dec 2026, Integraties). A placeholder that explains what an empty field means
("leeg = HomeWizard", "leeg = HA-sensor", "leeg = niet in gebruik") is not used. Instead:
- sources of which one is read at a time: buttons (`ui_form_choice`), see "One source of several" below;
- things added one by one up to a maximum (kWh meters, sockets): a list with all its places shown (9.5);
- a correction that is off when empty: a button that opens a question with a field, and a button that switches it off
  ("Corrigeren..." / "Correctie uit").
A placeholder is a real example ("192.168.1.50"), never a rule.

**One source of several** (23 Dec 2026, Integraties: energy and water). The choice and the chosen source are one block:
the buttons at the top (`ui_form_choice`, no label; the heading says what is chosen: "ENERGIEBRON: WAAR KOMEN STROOM EN
GAS VANDAAN?"), a thin line, then one line that says it in words ("Stroom en gas komen van HomeWizard P1-meter.",
"Water komt van de HomeWizard-watermeter.") with the status under it, and the address field or "Instellen..." at the
right. No heading of its own for the chosen source and no on / off switches: the chosen one is read, what was typed for
another one is kept. The status is a dot and a line, refreshed every second and redrawn only on a change: green
"Verbonden, nu 384 W", grey "Controleren..." for 12 s after the address changed, red "Geen antwoord van 192.168.1.41."
(no advice like "Klopt het IP-adres?": it says nothing new), amber for a half state. A source the Toon finds by itself is
"Automatisch"; the line says what was found, and blocks that need a meter are only shown when there is one.

**Several sources at once** (24 Dec 2026, Stroom en gas). When every added source is read and each value can come from
another one, show only the sources the user has, one card each, and a dashed row "Een andere ... die je hebt" with the
green add button (none when all are added). A card shows its values as cells; the cell of a value in use has a blue
frame and "in gebruik" at the top right (left out where it does not fit); a value the source lacks is a dark cell "geen
sensor". "<bron> voor alles" puts every value on that source and is also how a mix ends. Mixing happens in place:
"Meters mengen..." gives the cells that can be picked a dashed frame, a tap picks one per value, the row becomes
"Terug" / green "Opslaan", and the X asks first when the pick is not saved. With three or more sources the cards get
smaller (the cells next to the buttons, a source not in use as one line) so four fit without scrolling. No orange for a
mix: it is a normal state.

**A button that opens something ends in "..."** ("Meter toevoegen...", "Ingangen...", "Grafiek nakijken..."); `navtest`
taps every such button and fails when nothing opens.

**Password with a switch** (18 Dec 2026). A password the user may switch off has a switch "Wachtwoord vereisen" above
the field. Off: the field is greyed, the stored password kept, an orange line says what it means ("Iedereen in je
netwerk kan ..."). On with an empty field: Opslaan does nothing and the line asks for a password (Webtoegang, VNC).

**Quiet hours** (21 Dec 2026, Geluid and Meldingen). A block "Stille uren voor <wat>" with a switch "Stille uren
gebruiken" and under it **Van** and **Tot** as `ui_form_stepper` (an hour; 23:00 is followed by 00:00). Off: the
steppers are greyed, the times kept. The same block in both windows: Van and Tot side by side at full width, one under
the other in a half block. No explanation text. Meldingen keeps `notify_quiet_from/to` and has `notify_quiet_on`
(-1 = not set: on when the two times differ, as before).

**Address and QR code** (17 Dec 2026). A page people open on another device (the web page on :10081) is a QR code AND
text, in one block "Openen in een browser": the QR code at the top left, level with the first field of the block next to
it, the scan hint at its right; "Of typ het adres in een browser:" and the address in the link colour at the bottom.
One QR module is 4 design px (at least 3 screen px on a Toon 1) with a white border of two modules, about 22 mm on a
Toon 1; the screenshot decodes with zbar down to 60 % (Toon 1) and 50 % (Toon 2) of its size.

### 9.4 Text, steps and status
**Steps have blue numbers** (23 Dec 2026). A how-to of numbered steps (make an API key, add or remove a meter
adapter) shows each number in the blue round badge, the text beside it, a little room between steps; never a plain
"1." in running text. In a form: `ui_form_steps()`. In a popup text: `ui_text_steps()`, which turns every line that
starts with "1. " to "9. " into such a step and leaves the other lines as they are.

**Check lines.** What a check found is said in plain words, one line each with a dot (`ui_form_checks`): green OK,
amber not checked yet or only partly, red wrong, grey checking. Never a raw answer, a file name or a process name
("Toon-keteladapter antwoordt", not "burnerInfo=0, otCommError=0").

**Status at the top right** (20 Dec 2026). A window that fetches something shows it as the Update screen does, in the
header left of the X: "Ophalen..." with a green spinner while a fetch runs (also right after Opslaan), "Bijgewerkt
vandaag 13:42" (grey) when it worked, a red line when it failed. One status for the whole window, not per tab; a window
timer (not `modal_timer`, which a nested window's close stops) refreshes it every second.

### 9.5 Lists the user manages, closing, popups
**Add, edit and remove** (20 Dec 2026, Agenda; later Afval addresses, HA trackers):
1. The window has the list (`ui_form_list`): a row per thing with its colour, a name, a small tag ("HA"), a **pencil**
   (edit) and a red **bin**. No free input field in the list; a green **Agenda toevoegen** under the list opens the
   Add window. Nothing in the list window needs a Save button: every window applies by itself.
2. **Add window:** the fields and the colour, **Terug** at the left and **Toevoegen** at the right; the X closes it
   too. Other sources (Home Assistant, the ToonStore Agenda app) are buttons in a block "Of kies een andere bron": a
   source that does not exist on this Toon is not shown (the ToonStore button only when its settings file exists), a
   source that needs a link-up first says so ("Home Assistant is niet gekoppeld.") with a button to do it.
3. **Edit window** ("Agenda aanpassen"): name, the full link and the colour; **Verwijderen** (red) at the left and
   **Toepassen** at the right. A wrong value shows an orange line and keeps the window open.
4. **Removing** (bin or Verwijderen) asks first with `ui_form_dialog`: "De agenda "Werk" verdwijnt van deze Toon. De
   agenda zelf blijft bestaan." with **Behoud "Werk"** at the left (**Behoud agenda** when the name is over 14
   characters) and Verwijderen (red) at the right.
5. A colour is chosen in the swatches of the Add / Edit window, never by tapping the bar of the row. "Automatisch" lets
   the Toon pick, "Geen" draws no bar. Do not explain the colours.
6. An **Open ...** button (a shortcut to the thing itself, "Open agenda") is bottom right, under the tabs, in the helper colour.

**A list with a fixed number of places** (23 Dec 2026, Integraties: 2 kWh meters, 4 sockets). All places are shown at
once, so the user sees how many fit: a filled place is a row (name, a grey second column with the address, the edit
button and a red bin; no colour bar), a free place is an outlined row. The first free row says what belongs there ("Een
HomeWizard Energy Socket") and has the green "... toevoegen" at its right; the other free rows are empty. A full list
has no add button. Toevoegen asks the device first and keeps the Add window open with an orange line when it does not
answer. Removing empties the place; the others keep their number (tiles use it). `ui_form_list_add_slot()`.

**A list that can grow, with a switch per row** (30 Dec 2026, Nieuwslezer feeds). A list the user adds to (up to a maximum) shows
about four rows and scrolls inside its card when there are more. Under it, outside the scrolling part, stands a row with a
dashed outline: what belongs there at the left ("Een andere RSS-feed") and the green add button at the right ("Feed
toevoegen..."), so the button never scrolls out of view (`ui_form_slot_row()`). At the maximum the row only says why there is
no button ("Je hebt 12 feeds. Verwijder er een om een andere toe te voegen."). A thing that can be hidden without removing it
has a switch left of its pencil (`ui_form_list_add_sw()`); a row that is off has its text in the dim colour. The card heading
counts: "FEEDS (4 VAN 12)". No separate on / off switch for the whole function: the function runs while one row is on.

**Test before add** (30 Dec 2026, Feed toevoegen). An address that is added is tested, but the user does not have to press Test
first. "Test" in the window shows the result as a check line under the field (9.4) and a later "Toevoegen" adds at once. "Toevoegen"
on an address that was not tested opens a popup "Feed testen": a dot and "Testen..." (amber) with "Stoppen" while it runs; when it works
(green, "De feed werkt", the number found) "Terug" and "Toevoegen"; when it fails (red, "Niet gelukt", what is wrong in plain words)
"Terug" and "Opnieuw". The test runs on a thread and the window stays usable (the X closes). A change in the field clears the result.
"Feed aanpassen" (the pencil) is a popup under the header with the address, "Behoud oude URL" at the left and "Toepassen" at the right: Toepassen is greyed while the address is as it was, tests the new address in the same popup ("Testen..." amber, a red line when it fails and the popup stays) and applies it only when the feed works. No remove button there: the bin of the row removes.

**The X always closes** (20 Dec 2026). The X of a window or page always ends in closing. A popup on a window keeps the
window's header (title, switch, X) on top, so the X works while the popup is up (`ui_form_dialog` does this). A window
opened from a window closes one level per X (a real stack in `modal_open`). Checked by `closetest`.

**Closing with input that is not applied** (20 Dec 2026, Agenda toevoegen / aanpassen). An Add or Edit window whose
fields or colour changed asks before the X closes it (`modal_set_close_ask`); unchanged, the X closes at once. The
question is a `ui_form_dialog`: title "Stoppen met toevoegen?" / "Stoppen met aanpassen?", one or two short lines on
what is lost, the "stay" button at the left ("Verder met toevoegen" / "Verder met aanpassen"), the "go" button at the
right in red ("Sluiten zonder toevoegen" / "Sluiten zonder toepassen"). A second X while the question is up closes the
window. The layout editors ask the same with three buttons: "Wijzigingen toepassen", "Verder bewerken", "Behoud oude indeling".

**No "Annuleren"** (22 Dec 2026). The button that does not go on says what happens instead: "Terug", "Behoud "Werk"",
"Blijf verbonden met Huis-5G", "Verder met toevoegen".

**Popups** have the size of their content: text and buttons only (add, remove, a confirm) about 700 x 330, as the
Z-Wave popups; near full screen only for rows to fill in (the meter choice, a keypad). A confirm has the "stay"
button at the left and the "go" button at the right.

**Herstarten window** (29 Dec 2026, was a text popup with three buttons). Two cards with a blue number: 1 "Scherm herstarten" (FreeToon, about 10 seconds, green button) and 2 "Toon herstarten..." (the whole Toon, a few minutes, red button, with "..." because a question follows). Each card says what it does and when it helps. On ReToon (`platform_is_retoon()`) card 2 adds what starts afterwards. "Niet herstarten" sits bottom right in the helper colour. Never call it "UI": the user does not know the word.

**Naar de Originele Toon?** (30 Dec 2026, was a red popup of its own). `ui_form_dialog_terms` with four terms (Wat stopt, Adapters, Duur, Terugkomen), the card 440 design px high for the row "Logboek bewaren (voor ontwikkelaars)" with its switch above the buttons. The "stay" button names the style that stays ("Blijf bij Tegel-stijl" / "Blijf bij Oude Toon-stijl"); the "go" button is orange ("Naar Originele Toon") because it restarts something. No "qt-gui" or bridge names in the text. After the tap a busy popup says it can take a few minutes.

**A popup without a choice** (24 Dec 2026) has one button, "Sluiten" (or what it does, "Klaar", "Begrepen"), at the
bottom right, in the helper colour; the left stays empty. Also while something runs in it ("Grafiek aansluiten"): the
work goes on after Sluiten.

**Status in a popup** (28 Dec 2026). A popup that shows how an action went (busy, done, failed) puts the status right under
the title: a round dot (8 px, `SP_S` from the text) and one line in the same colour, `UI_AMBER` while it runs ("Koppelen...
(max. 2 minuten)"), `UI_OK` when it worked ("Gekoppeld", "Losgekoppeld", "Verwijderd"), `UI_BAD` when it failed ("Niet
gelukt"). The explanation follows under it in the normal text colour. One word for the result, no sentence, no coloured
text in the explanation. Same look as the status lines in the Settings windows (dot and line).

**Rule (28 Dec 2026): a popup that only has a close button has "Sluiten" at the bottom right.** Not in the middle, not at
the left, not a self-made `lv_btn`: `ui_form_button(p, tr("Sluiten", "Close"), w, UI_FORM_BTN_SEC, cb, NULL)` aligned
`LV_ALIGN_BOTTOM_RIGHT`. This holds for a popup with a list as well (Boiler > Alle velden: "Overig (n)" and
"Meldingen"; the list may scroll, the button stays). The popup closes with that button, with a tap beside the panel and
with the X of the page under it.

### 9.6 Window notes
**Achtergrond van het dimscherm** (31 Dec 2026, `settings_wallpaper.c`): a grid of 4 columns of previews in the shape of the
screen with the name under it; the first two are "Geen" and "Eigen foto..." (opens a popup with a QR code). A tap chooses at
once: green frame and a tick. A photo that cannot be fetched leaves the old choice in place and says so. Text over a photo on
the dim screen is never darker than `dim_grey()`. At the top a row "Foto's wisselen" (switch, how often):
with it on, each tap adds or removes a photo and more than one has a tick (at most 10).

**Stijl en besturingssysteem** (21 Dec 2026, changed 23 Dec; tile "Stijl en systeem"): three cards, each with a screenshot,
a chip in its corner that says whose software it is (freetoon for Tegel-stijl and Oude Toon-stijl, Eneco for the original
Toon screen, ReToon on ReToon), the name in the middle, and under it "huidige keuze" (the standard button's shape in green,
nothing to press) or the standard button "Kies dit scherm"; the frame of the current card is an outline, not a border (a
border moved the buttons 3 px out of line with the other cards). Under the cards: a block **Besturingssysteem op deze
Toon** (a green box with a check mark says which one runs, "Eneco (Originele Toon) draait nu" or "ReToon (beta) draait nu";
next to it one standard button starts the other: "Start ReToon (beta)" or "Terug naar Eneco (Originele Toon)"; no text under
it) and a block **Toon keuzescherm bij het opstarten** (a switch and one line that says what happens
at start-up, with the name of the current style; not shown on ReToon). The window never scrolls, also not with all three
blocks on a Toon 1 (formstest checks it). The style popups are the ones the Scherm window had ("Ga naar Oude Toon-stijl?").
The same screenshots are in the boot picker (`bootpick.c`, "Keuze scherm-stijl"): each card has the chip and, under it, a
standard button "Start <style>" (the card and the button both start it); the line under the title says "Tegel-stijl start over
7 seconden" ("1 seconde" for the last one) and after a tap "<style> start nu"; the card that starts by itself has a frame, a
lit button, the label "Vorige keuze" and the countdown bar. One set of pictures, used by both: one set, made by `tools/gen_ui_thumbs.py` from
`docs/ui-polish/thumbs/` into `ui_thumbs.c` (indexed images, 214x126 on a Toon 1, about 27 KB each); LVGL cannot zoom them,
so the window shows them at full size. The name is "keuzescherm" everywhere, not "kiezer" or "boot picker".

**Marktplaats** (29 Dec 2026; the model for a list with choices): the choices stand in a column at the LEFT, the list at the
right. Left: **Alle apps**, **Geinstalleerd**, a gap, then the categories (Slim huis, Klimaat & energie, Nieuws & info,
Vrije tijd, Geld; **Overige** only when an app has no category), each with the number of apps at the right of its name.
One of them is lit (like `ui_form_choice`); a tap on another one replaces it, a tap on Alle apps shows everything again.
They are not combined: Geinstalleerd and a category are two choices, not two filters. There are no heading words and
every button is `UI_FORM_BTN_H` (52): eight of them fit 600 px. A list row is `UI_FORM_BTN_H` + 10 with the name and
version, one line of text cut with "..." on purpose (`UI_CUT_OK_FLAG`: the checker does not report it) and two standard
buttons: **Info...** (opens a popup with the whole text, the category and what the app needs; the "..." says a popup
comes) and the action: **Installeren** / **Update nu** (green) or **Verwijderen...** (neutral; the "..." says a question
comes). While an app installs, updates or is removed the action button has a spinner and no text (a word does not fit on a Toon 1), like the fetch status. A green check or an amber refresh symbol stands left of Info.... Apps with an update are on top, then by name.
At the top right, left of the X, the fetch status of the Update screen ("Ophalen...", "Bijgewerkt vandaag 13:42", red
"Ophalen mislukt") and, only when there is an update, **Alles updaten (N)**, also for one; the status moves left to make
room. There is no refresh button: the catalog is fetched when the window opens. The last good catalog is kept in the RAM cache (`fetchcache.h`, no flash writes): the next opening shows it at once while the status says "Ophalen...", and when the fetch gets no answer the old list stays with the red status "Ophalen mislukt, oude lijst". The Info popup: name and version, the
category as a pill, the whole text (it scrolls when it is long), one line for what matters (new version, FreeToon too
old, left the catalog), **Sluiten** at the left and the action buttons at the right (**Verwijderen...** in red).
**Verwijderen...** always asks first: "Verwijder <app>?", one short line, **Behoud <app>** at the left (nothing changes)
and the red **Verwijder** at the right; an app with a data folder (ToonChat) also has the switch "Ook mijn gegevens
wissen". The category comes from the catalog (`"category": "home" | "climate" | "info" | "leisure" | "money"`); an entry
without it is placed by id from a table in `screen_marketplace.c`, else it is Overige. Sim: `scripts/sim_marketplace.sh`
shows the window with all apps of `tests/fixtures/marketplace/` (no network, fake installed apps, a fake install helper);
`markttest` (`scripts/test_marketplace.sh`) taps through it.

**Nieuwslezer and the news screen** (30 Dec 2026). Settings window "Nieuwslezer": header button "Open nieuws" and the status "Bijgewerkt
13:42" (or "Ophalen..." while a fetch runs); two tabs, **Feeds** (list with a switch, a pencil and a bin per feed, the dashed add row under it)
and **Snelheid ticker** (a slider with nine stops, "Langzaam" and "Snel" as the only text, a preview line that scrolls at the chosen speed, a note
that the ticker is on the home screen when the tile Nieuwsticker is). "Feed toevoegen" is a window of its own: the address, a block
"Of kies een bekende feed" (one button, "Kies een bekende feed...", that opens the window **Bekende feeds**: a tab per category with a count, a row per feed with its host, and its own "Toevoegen" button at the right that adds at once; a tap on the rest of the row does nothing, so a scroll never adds; a feed that is in the list says "Toegevoegd" in the place of the button, and with a full list the buttons are greyed; the feeds are tested by `scripts/check_news_feeds.py`, weekly in CI), Terug / Test / Toevoegen. The news is read while at least one feed is on;
`settings.news_enabled` follows the list, so there is no switch for it. News screen: a full-width list of headlines in sections per feed
(the feed name in small caps), a tap opens the article on its own page (the feed name as title, "artikel 3 van 9" under it); the X of the article
returns to the list. The article page has Vorige and Volgende, and "Lees op je telefoon..." in the middle: a popup with the article's link as a
QR code (190 design px, white box), "Scan de QR-code met je telefoon", the article's title and the link in the link colour, "Sluiten" bottom
right. Both pages have "Instellen..." and the status in the header. The ticker tile and the Nieuws tile open the same screen.

### 9.7 Components to use (do not write your own)
Every new or changed `ui_form` part is also added to the gallery (sim `win_formgrid`, `ui_form_gallery()`; tabs
First / Second / List and colour / Card and steps), to this table and to the `formstest` checks, in the same change.

| Need | Use | Where |
|---|---|---|
| Enable switch of a whole function, dims the page when off | `ui_page_add_switch(page, label, on, cb, ud, body)`; in Settings windows `modal_add_enable(label, on, cb, ud)` right after `modal_open()` | `ui_page.c`, `screen_settings.c` |
| A control that stays usable while the page is off | `ui_page_gate_exempt(sw, obj)` | `ui_page.c` |
| Set the header switch from code | `ui_page_switch_set(sw, on)`; never `lv_obj_add_state(sw, CHECKED)` (the page would not dim) | `ui_page.c` |
| Extra header button (Test, Open) | `ui_page_add_button*()`, after the switch | `ui_page.c` |
| One line under the title ("Van buitenaf") | `ui_page_set_subtitle()`; in Settings windows `modal_set_subtitle()` | `ui_page.c` |
| Status at the top right, left of the X (9.4) | `ui_page_status_create()` + `ui_page_status_set()`; in Settings windows `modal_status_create()` | `ui_page.c`, `screen_settings.c` |
| Form in 1 to 3 columns: field (label above), switch row, slider, note (a drop-down exists, but is not used on a Toon: 9.3) | `ui_form_begin/cols/field/dropdown/switch/slider/note/end` | `ui_form.c` |
| Group card with a heading (BROKER, INLOGGEN) | `ui_form_group_begin()` .. `ui_form_group_end()` | `ui_form.c` |
| A block heading with a small button at its right ("Toon import", "Ketel-log") | `ui_form_group_begin_btn()` | `ui_form.c` |
| Tabs, one page per tab | `ui_tabs_create()`, each page with `ui_form_begin(t->page[i], ...)` | `ui_form.c` |
| Button row, "do it" at the right | `ui_form_buttons()`; all at the left (a row of tests in a block) `ui_form_buttons_left()` | `ui_form.c` |
| The same with a message line between the left buttons and the "do it" button (an error, or why it is off) | `ui_form_buttons_msg()` | `ui_form.c` |
| IP and port fields (one stored "ip:port") | `ui_form_ipport()`; split / join with `hp_split()` / `hp_join()`, for Home Assistant `ha_addr_split()` / `ha_addr_join()` | `ui_form.c`, `hostparse.c` |
| A field with a small button at its right (HA entity, "Kiezen") | `ui_form_field_btn()` (the button widens for a text over 3 characters); with a short second field `ui_form_ipport_btn()` | `ui_form.c` |
| A switch row without a card, label may wrap (in a block, a half-width single option) | `ui_form_toggle(f, span, label, on, cb, ud, max_w)`; with a one-line subtitle `ui_form_toggle_sub()` | `ui_form.c` |
| Mode buttons at the right of a label | `ui_form_modes()`, `ui_form_modes_get/set()`; `ui_form_modes_none()` lights none of them | `ui_form.c` |
| A choice from a few fixed values: n equal buttons, label above | `ui_form_choice()`; read with `ui_form_modes_get()`; dim with `ui_form_enable(lv_obj_get_parent(strip), on)` | `ui_form.c` |
| A slider that only stops at allowed values (a tick per stop, its text at the right) | `ui_form_stops()` | `ui_form.c` |
| A number with - and + (an hour that wraps, a temperature); a held button repeats | `ui_form_stepper()`, `ui_form_stepper_get/set/step()`; 0.5 steps shown as 20.5 with `ui_form_stepper_cfg(step, tenths)` | `ui_form.c` |
| The same with big buttons (64 high) and a big value, for a value set often with the thumb (the room temperature correction); a minus below zero, a format that starts with a plus shows `+0.3` | `ui_form_stepper_big()`, then as `ui_form_stepper()` | `ui_form.c` |
| A read-only label with a value at the right | `ui_form_info()`, `ui_form_info_set_label()` | `ui_form.c` |
| A label with a small button at the right | `ui_form_row_button()` | `ui_form.c` |
| Something drawn by hand inside a block (colour swatches, a title with a tag) | `ui_form_custom()` gives the parent, x and width | `ui_form.c` |
| A confirm popup: title, text, "stay" button at the left, "go" button at the right | `ui_form_dialog()` | `ui_form.c` |
| A confirm popup that explains choices (700 x 330): each term ("OpenTherm", "Aan/Uit") at the left in the accent colour, its text at the right wrapped under itself (a hanging indent), a last paragraph, "Behoud X" at the left and the red "Gebruik Y" at the right. First use: the question before the boiler is driven with another type (window Ketel, tab Regeling) | `ui_form_dialog_terms()` | `ui_form.c` |
| A popup with a list and only "Sluiten" (bottom right, helper colour); the list may scroll | `open_list_popup()` in `screen_heater_advanced.c` (to be moved to `ui_form` when a second screen needs it) | `screen_heater_advanced.c` |
| A question with one field (rename a socket, correct a meter reading): under the header so the keyboard fits, "Behoud Wasmachine" at the left, "Bewaar nieuwe naam" (green) at the right; the field gets the keyboard by itself | `ui_form_prompt()` | `ui_form.c` |
| A list row without a colour bar and with a grey second column ("Wasmachine\t192.168.1.50"); a free place with the add button | `ui_form_list_add(list, UI_FORM_LIST_NOBAR, ...)`, `ui_form_list_add_slot()` | `ui_form.c` |
| One standard button placed by the screen itself (list row, block, popup); a too long text is cut with "..." | `ui_form_button()` | `ui_form.c` |
| A small picture of a home tile (add window, later the tiles in the layout editor), made when needed from the tile's own build code: built off-screen at its size, photographed, shrunk by averaging, one step per timer tick; only for what is on the screen; kept in a cache until the window closes | `tile_thumb_create()` (`tile_preview.h`); a tile gets a real picture by a `xx_tile_preview()` that builds and updates it and puts the home tile's own widget pointers back (every type except the main thermostat tile, which is built inline in `screen_home.c`; types with a card of their own return the whole card from a `*_preview()` function) | `tile_preview.c` |
| The window "Tegel toevoegen" / "Type wijzigen" of the home layout editor: map of the free places, five tabs (Tijd en weer, Huis, Info, Energie, Apps), sizes step for a tile with more sizes, "Terug" at the bottom left (not "Annuleren") | `ui_tile_add_open()` | `ui_tile_add.c` |
| A popup for an action that takes time (Z-Wave: add a device, wait for the button, test the connection): title, text, an optional progress bar, one button in the middle (it stops the action) or two (stay / go) | `dlg_open()` in `screen_zwave.c` (to be moved to `ui_form` when a second screen needs it) | `screen_zwave.c` |
| Status in a popup: dot and one coloured line under the title (busy amber, done green, failed red) | drawn by the popup itself: `ov_text()` in `screen_meteradapters.c`, `dlg_status()` in `screen_zwave.c` (a shared part when a third screen needs it) | `screen_meteradapters.c`, `screen_zwave.c` |
| On / Off of a device as two buttons, the lit one is the state (green Aan, red Uit); never a small switch | `style_choice()` in `screen_zwave.c` | `screen_zwave.c` |
| A bin button (red, `LV_SYMBOL_TRASH`) instead of the word "Verwijder"; it always asks first | `add_row()` in `screen_zwave.c` | `screen_zwave.c` |
| A technical id next to a friendly name: a small grey label "ID 5" after the name | `add_row()` in `screen_zwave.c` | `screen_zwave.c` |
| A block heading with a small button at its right ("Toon import") | `ui_form_group_begin_btn()` | `ui_form.c` |
| A list of things the user manages (calendars): colour bar, name, small tag, a pencil and a red bin per row (rows 50 px); grows downwards (build it again with rows = count, at least 3) | `ui_form_list()` (edit_text NULL = pencil) + `ui_form_list_clear()` / `ui_form_list_add()` | `ui_form.c` |
| A list row with a switch left of the pencil (shown / hidden); `ui_form_list_on_switch()` once, the row's id in the event's user data | `ui_form_list_add_sw()` | `ui_form.c` |
| A dashed row as an item of the form, under a list that scrolls: a hint at the left, the green add button at the right (no button: only the hint) | `ui_form_slot_row()` | `ui_form.c` |
| Two captions at the ends of a `ui_form_stops()` slider ("Langzaam" / "Snel") when the ends say it all (pass label "" and texts "") | `ui_form_stops_ends()` | `ui_form.c` |
| A popup with its own content and buttons (a status that changes), the look of `ui_form_dialog()`; close it with `ui_form_popup_close()` | `ui_form_popup()` | `ui_form.c` |
| A button of the window just opened, left of the X, with the status text left of it | `modal_add_button()` + `modal_status_create()` (the button first) | `screen_settings.c` |
| Button row with an orange message line between the left buttons and the "do it" button (an error beside the button that caused it) | `ui_form_buttons_msg()` | `ui_form.c` |
| Numbered steps with blue numbers (9.4) | `ui_form_steps(f, span, texts, n)`; in a popup text `ui_text_steps(box, w, text, font, color)` | `ui_form.c` |
| Check lines with a dot (9.4) | `ui_form_checks(f, span, n)` + `ui_form_check_set(checks, i, UI_CHECK_*, text)` | `ui_form.c` |
| Only the QR code, the block places its own text beside it (Telegram, tab Koppel Bot) | `ui_form_qr(parent, x, y, url, &d)` | `ui_form.c` |
| An address to open in a browser (link colour) | `ui_form_url(f, span, caption, url)`; as a QR code with a scan hint `ui_form_url_qr(f, span, qr_top, hint, caption, url)` | `ui_form.c` |
| A colour choice: 16 swatches 8 px apart, "Automatisch" and "Geen" 12 px below | `ui_form_colors()`; `ui_form_colors_get()` (swatch, -1 automatic, -2 none) | `ui_form.c` |
| A pencil button: square, `UI_FORM_BTN_SEC`, `LV_SYMBOL_EDIT` (9.2 rule 7) | `LV_SYMBOL_EDIT` on a `UI_FORM_BTN_H` square button; `BTN_SQ` in `settings_meters.c` | `settings_meters.c`, `ui_form.c` |
| "This is the choice now" in the place of a button: green outline, check mark, nothing to press (9.2 rule 12) | `ui_form_chosen()` | `ui_form.c`; used in `settings_uimode.c`, `settings_zonwater.c` |
| A card with the current choice and a pencil "Wijzigen" that opens a chooser (not a drop-down: a field looks typeable) | `ui_form_card_pick()`, `ui_form_card_pick_set()` | `ui_form.c` |
| The chooser: rows (text, second line, tag, tick), finger scroll, letter buttons that jump | `ui_form_picklist()` + `_clear/_add/_jump/_show()`, with a search field and filter buttons (`ui_form_choice` without a label) above | `ui_form.c` |
| Dim a block because of a switch (9.1) | `ui_form_enable(obj, on)`, ask `ui_form_is_off()` | `ui_form.c` |
| A question before the X closes a window with input that is not applied | `modal_set_close_ask()` + `ui_form_dialog()` | `screen_settings.c` |
| On / off marker in a list (section 7) | `ui_state_marker()`, `ui_state_marker_retheme()` | `ui_state.c` |

### 9.8 Sim tests (all in CI)
| Checks | Test | Where |
|---|---|---|
| The forms: layout, no text cut with dots, switches, address round trip, the gallery | `formstest` | `sim.c` |
| The X always closes, after random taps, swipes and popups | `closetest [window]` | `sim.c` |
| A window fits without scrolling (allow-list `k_scroll_ok`, a reason per window) | `noscrolltest` | `sim.c` |
| A greyed control takes no tap (block switch, header switch or disabled: nothing may change) | `taptest [window]` | `sim.c` |
| Every text field opens the keyboard, stays above it and takes a key; digits-only fields get the number pad; the keyboard goes with the window | `keytest [window]` | `sim.c`, `screen_settings.c` |
| No LVGL `[Warn]` or `[Error]` while windows are opened and tapped (also read by taptest and keytest) | `logtest [window]` | `sim.c` |
| What a window shows survives a restart (change everything, close, reload `toonui.cfg`, open again) | `savetest [window]` | `sim.c` |
| Clock and date across midnight, summer time on and off, New Year, a leap day | `scripts/time_edges.sh` (`timetest`, libfaketime) | `sim.c` |
| No crash and no frozen screen (over 1.5 s) on broken answers from every integration | `scripts/net_broken.sh` (`nettest`, fake curl + local server) | `sim.c`, `scripts/net_broken.py` |
| Every way in still works: each Settings tile opens something and its X brings you back; each button ending in "..." opens something (a popup, a window, a page); named ways into another screen's flow (Aansluitingen > Ingangen, Stroom en gas > Ingangen...) open it. A button that does nothing in the sim by design goes in `nv_known[]` with a reason | `navtest [tile]` | `sim.c` |
| Every home tile on its own, at every size from its minimum (the way the add window builds it): cut or overlapping text, text outside the tile, missing glyphs; with the data modes of `SIM_DATA` and both languages; and the home screen stays whole after every picture (same objects, no memory kept, a home tile still follows its data). Allow-list `scripts/ui_check_allow_tiles.txt` (may only shrink) | `tiletest [dir [allow-list]]` | `sim.c` |
| Marktplaats with all apps (tests/fixtures/marketplace): the choices at the left (one lit), the list, Info... and its popup, Installeren and Verwijderen... (with its question) through a fake helper, the status and Alles updaten at the top right, standard button height, no button over text; nl and en, dark and light | `scripts/test_marketplace.sh <sim>` (`markttest`) | `sim.c`, `screen_marketplace.c` |
| Stroom en gas for every combination of meters and choices: each value from one meter, each history logger written by one side, the bin moves only its own values, the chart shift | `make test-energy-mix` | `tests/energy_mix_test.c`, `energy_mix.h` |

### Rules for new screens
1. An on / off of the whole function is the header switch "Inschakelen", never a row in the body (9.1).
2. A switch that is only one option stays a row in the body and dims nothing (9.1).
3. Settings that belong together go in one card with a heading (9.1).
4. Many options: tabs, each fitting Toon 1 without scrolling (9.1).
5. Mock a new layout first (Python, `docs/ui-polish/PLAN.md` phase 0) and get a choice.
6. A pattern two screens need becomes a component in `ui_page.c` / `ui_form.c` or a block (section 7), and a row in 9.7.

## 10. Names (24 Dec 2026)
One name per thing, in the UI, the code comments, the README and the manual. NL is the label on a Dutch Toon.

| Thing | EN | NL | Not |
|---|---|---|---|
| The project and the app | FreeToon | FreeToon | freetoon, Freetoon, "freetoon-UI" (`freetoon-lvgl` only for the repo and file names) |
| Tile style: FreeToon home with tiles | Tile style | Tegel-stijl | Tiles, Tegels, "stock theme" |
| The lamps/plugs/flows/scenes home tile (LT_LIGHTS) | Lights and scenes | Lampen en scenes | Apparaten, Verlichting ("Apparaten" is the hub screen) |
| The Home Assistant pinned devices home tile (LT_PINNED) | HA favourites | HA-favorieten | Vastgepind, Pinned |
| Old Toon style: FreeToon home with light cards | Old Toon style | Oude Toon-stijl | classic Toon look, Stock theme, stock thema |
| Eneco's own screen | Original Toon | Originele Toon | stock qt-gui, standaard qt-gui, Eneco UI, original UI |
| The same on ReToon | ReToon screen | ReToon-scherm | |
| The three together | screen style | scherm-stijl | UI mode, UI-modus, theme |
| Software under the screen | operating system | besturingssysteem | |
| Window that holds the style choice | Style and operating system (tile: Style and system) | Stijl en besturingssysteem (tegel: Stijl en systeem) | UI mode |
| Screen at start-up with the three styles | choice screen | keuzescherm | boot picker, picker, bootkiezer, kiezer |
| First screen after boot and after back-to-home | home screen | hoofdscherm | Startscherm, Beginscherm, Thuisscherm |
| Screen that dims when idle | dim screen | dimscherm | screensaver, slaapscherm |
| Chip on a style card | FreeToon, Eneco, ReToon | FreeToon, Eneco, ReToon | freetoon (lower case) |
| Pressing a button, in help text and steps | Choose | Kies | Tik, Tik op, Druk op ("Kies Toevoegen", not "Tik op Toevoegen"). Pressing the physical button of a device stays "Druk op de knop" |
| The window that installs apps (Settings tile and title) | Marketplace | Marktplaats | Marketplace in a Dutch text, Winkel, ToonStore (that is Eneco's) |

`qt-gui`, `toonui` and `ui_choice` are program and file names: write them in `code` style, and only in developer text.

## 11. Thermostat screen (26 Dec 2026)
Only thermostat things on the screen; the boiler's values are on the Ketel page, the room air is on the climate tile.
| Part | Rule | Code |
|---|---|---|
| Ring | Room temperature big, setpoint small under it ("Streef 19.0"). While the setpoint changes (knob, - or +) the setpoint is big in light blue, the room temperature small ("In huis 20.0"), back after 3 s. The swap is animated, 660 ms, in two steps: first the sizes (the top one shrinks, the bottom one grows, each where it is), then the places. Sizes go in steps of the fonts that exist (design px 100, 72, 56, 44, 32, 22): no scaling of text, no layers, no float (the Toon 1 has no FPU); places and colours are whole numbers; the words "In huis" / "Streef" show from the small steps. The degree sign is a ring that hangs at the top right of the digits at every size and every moment (rest, swap, adjusting). The ring is 260 degrees. The - and + buttons sit with their middle on the two ends of the ring, so the ring starts out of them; the state text between them is on the line through the middle of the buttons (with a second line: the two lines around it) and takes the smaller font when a long word does not fit; the range of the ring is wider than the setpoint range so the knob stays about 3/4 visible beside them at 6.0 and 30.0. No "C" after the degree sign. | `thermo_ring.c` |
| Boiler state in the ring | Icons above the number: flame + modulation % (heating), red tap + % (hot water), both icons with one % at the flame and "en warm water" under the text when the boiler reports both, blue tap (cold water runs), amber flame (pre-heating), red circle with a cross (no answer); none at rest. Text between - and +: "Verwarmen", "Warm water", "Koud water", "Voorverwarmen" (with "naar 20.0, 1u30"), "Ketel rust", "Niet bereikbaar". Nothing may cross the ring. The % shows on OpenTherm boilers only. | `thermo_ring.c` |
| Stands card | "Programma / Handmatig" and the four stands in ONE card (they belong together). A stand shows its colour, name and temperature; the pencil opens a popup with - value +, "Behoud 19.5" (leaves it) and "Opslaan" (greyed until the value changed). While a holiday runs, Programma, Handmatig and the stands are grey and take no tap (the pencils stay): the holiday is stopped first. Programma -> Handmatig keeps the stand that ran selected (thermostat_set_manual_preset when the setpoint is that stand's). The stands take a tap in Handmatig too (the Toon then holds that temperature without the schedule); the pencil works in both modes. The Settings window "Voorkeurstemperaturen" is gone. | `screen_thermostat.c` |
| Boost | A bar "Boost +1.0 voor 1 uur", tag "tijdelijk". A tap starts it, there is no popup. While on: amber bar with the end time, where it goes back to, and "Stop". | `screen_thermostat.c` |
| Holiday and boost on the home tiles | Thermostat tiles with stands (round and classic). **Holiday:** an amber bar (`0x463a24` fill, amber border, `thermo_bar.c`) takes the place of the stands: a chip "Weg 17.0Â°" (purple bar, as wide as the button), the text "Vakantie tot 7 jan 21:12" and a button "Stoppen..." (three dots: it opens the thermostat screen). The text is as long as it fits (date and time, the date, the word). A narrow or high column gets a card: title, end, chip, button at the bottom; when even that is too small the title goes, then the date, then the chip. A narrow bar shortens chip and button ("Weg 17Â°", "Weg", "Stop..."). The - and + are dimmed (40 %, no tap) and a tap anywhere on the tile, also on "Stoppen...", opens the thermostat screen. A tile without stands keeps the word "Vakantie" under the number. **Boost:** no button on the tile (it starts on the thermostat screen). While it runs the words on the ring read "Boost 40 min" in orange (`THERMO_BOOST`, not the amber of a holiday) and the stand it runs on has an orange border and fill with a bolt: in the place of its colour strip, or before its name when there is room, else only the border. On a wide tile that row reads "19.5Â° > 20.5Â°". After the boost or the holiday every part stands where it was built. - or + (or a stand) ends the boost without going back: the new temperature stays (`thermo_boost_forget`). | `thermo_bar.c`, `tile_dial.c`, `screen_home.c`, `thermo_ring.c` |
| Week schedule card | Title and "Aanpassen" (the week schedule screen) on top, under them the day as a bar (colours of the stands) with a line at now, then the next switch of the program ("Om 23:00 op Slapen", "Morgen om 07:00 op Thuis"). While a holiday runs the bar is striped too and the line says when the schedule is back ("7 januari 17:00 op Comfort"). While Handmatig is on: the title reads "WEEKSCHEMA UIT", the bar is dimmed and striped, the line reads "Handmatig aan, het schema wacht" (only the word "Handmatig" in amber); "Aanpassen" keeps working. There is no schedule button in the header. | `screen_thermostat.c` |
| Settings tile | Settings > Thermostaat & energie > Thermostaat (first tile of the group, "bediening & stand") opens this screen. | `settings_devices.c` |
| Pages from the screen | Buttons that open a page end in three dots: "Vakantie...", "Ketel...". While a holiday runs the chip reads "Vakantie wijzigen..." and the bar where the Boost bar is shows the holiday in amber ("Vakantie tot 7 januari 17:00", "Daarna weer het weekschema") with a Stop button (boost is not possible then). The vacation page itself is the same and also has "Stop vakantie". | `screen_vacation.c`, `screen_boiler.c` |
| Water pressure | Green 1.2 to 2.5 bar, amber 1.0 to 1.2 and 2.5 to 3.0, red below 1.0 and above 3.0, always with the text next to the colour (a coloured edge as well). A warm boiler reads 0.3 to 0.5 bar higher, so the green zone is wide. | `screen_boiler.c` |
| Vacation | A month calendar (Monday first), up to 60 days ahead, the days away in blue, the hour with big - and + (no word in the buttons). | `screen_vacation.c` |

**Whole circles** (27 Dec 2026): the knob of a dial and every round button must be a whole circle, never cut by the object that holds it.
A dial gets a margin all round (`thermo_ring.c`: the knob is wider than the ring). The layout check (`ui_check.c`, in CI) reports
`KNOBCUT` (a dial's knob cut by a parent or the screen) and `BTNCUT` (a round button cut by a parent that clips it).

## 12. The window "Klok Studio" (Instellingen > Apps > Klok Studio, 2 Jan 2027)

The tile is in the group Apps, shown while `cs_installed()` (later: while the Marketplace app is installed). There is no button in Scherm any more.
All of it is in `clock_studio_ui.c`; the rest of toonui only calls `cs_open_settings()`, `cs_create()`, `cs_apply()` and `cs_installed()`.

- **Header:** the tabs **Thuistegel** / **Dimscherm** (which clock is edited; two header buttons, the lit one in the accent colour) left of the X.
- **Left (the wider column, 430 design px, so the preview is big):** the preview (the real tile or dim block shape; black for the dim
  screen) and under it the block GROOTTE EN VORM with the sliders Schaal and Afronding, one per row.
- **Right (scrolls when it must):** WIJZERPLAAT (8 faces, 4 by 2, short names: Auto, Klassiek, Minimaal, Vierkant, LED, Gestapeld, Digitaal, Agenda), KLEURTHEMA (5 buttons in the theme's own colours) and OPTIES:
  Seconden, Datum and 12-uurs side by side, each name and its switch on one framed tile (a name next to another switch was read as
  belonging to it; Seconden gets a wider tile), and under them the row **Titel [field] (switch)**. The field holds a real example ("Woonkamer", never "leeg = ...");
  switch off: the field is dimmed and the clock has no title; on again brings back the text it had. Tapping the field brings the keyboard and
  scrolls the row above it.
- **Bottom:** **Meer groottes tonen...** (a window with the clock at 3x3, 4x3, 6x3, 2x2, 3x2 and 4x2, 80 % of the real size, and Terug) and
  **Eigen kleuren...** at the left, **Opslaan** (green) at the right; Opslaan is only usable with a change. No Terug: the X closes.
  Changes show at once on the preview and on the real tile; nothing is stored before Opslaan.
- **The X with a change** asks "Klok opslaan?": **Oude klok behouden** (goes back to what is stored), **Verder bewerken**, green **Nieuwe klok opslaan**.
  A second X while the question is up is "Oude klok behouden": the X always closes.
- **Eigen kleuren** (own window, subtitle says which clock): per colour a **Thema** button (lit = follows the theme), **Tegel** (background of the home tile only) and ten circles; **Alles op thema** resets. A theme button resets the own colours (the background Tegel stays).
- Sim test: `clockstudio-test` (and `clocktheme-test`); screenshots with `smodal:klok`, `smodal:klokdim`, `smodal:klokkleuren`, `smodal:kloktitel`, `smodal:klokgroottes`, `smodal:klokvraag` (see `cs_sim_open()`).

## 10. The window "Ketel" (Instellingen > Thermostaat & energie > Ketel)

Everything about how the Toon works with the boiler, in one window with three tabs (`settings_ketel.c`, `settings_heating.c`).
The title has a grey line under it: "Ketel en verwarming van deze Toon". The tile says "verbinding & aansturing". The meter
adapters are in Stroom en gas.

- **Verbinding**: Toon-keteladapter or an OTGW box, the checks, Toepassen (the former tab Keteladapter and window OT Bridge).
- **Regeling**: "Hoe stuurt de Toon de ketel aan?" as a choice OpenTherm / Aan/Uit with a line under it that says what runs now. A tap on the
  other one does not change it: a popup explains both (`ui_form_dialog_terms`), "Behoud X" leaves it, the red "Gebruik Y" changes it. The
  popup says nothing is broken by a wrong choice and tells what to do when the heating does not work well afterwards (set it back).
  After "Gebruik OpenTherm" the Toon looks for the boiler for 35 s and goes back to Aan/Uit when nothing answers. With an OTGW the choice is
  always OpenTherm: the Aan/Uit button is dim and takes no tap. "Maximale watertemperatuur": Standaard (90 degrees, at most 3 degrees an hour)
  or Aangepast with two steppers, both sent 1 s after the last tap, or when the window closes before that. What loses something asks
  first (`ui_form_dialog`): Aangepast to Standaard forgets the own values, and both replace ReToon's heating curve. An OTGW gets an amber note: the box does not pass this maximum on to the
  boiler separately (quby_bridge forwards the control setpoint, the room set point and temperature, DHW and CH enable only).
- **Comfort**: Voorverwarmen with its explanation in the schedule example (19.0 at 7:00), and one block "Door Toon gemeten temperatuur
  corrigeren": a switch with its line, the big - value + at the left, "De Toon meet 20.5 > Scherm toont 20.8" at the right, and the line
  "Toon gaat regelen op de temperatuur die het scherm toont." The block stays in view, dimmed, while the switch is off; off writes 0.0, on brings
  the last value back. A tap is 0.1 degree and is sent 1 s after the last tap. The value is added to the measurement (+1.0 on 18.0 shows 19.0).

Tests: `formstest` (ketel_checks in `sim.c`: layout of every tab, the question, the countdown, the OTGW case, the correction), the gallery
checks of `ui_form_dialog_terms` and the big stepper.

**Telegram window** (30 Dec 2026): header switch "Inschakelen", three tabs. **Koppel Bot**: one block "Bot-token" with the QR code of `/telegram` at the left (`ui_form_qr()`), the scan hint, the field "Of typ het token hier" with a green "Opslaan", the check line ("Token ingesteld: 123456789:****k3Qz") and the address at its right (a token cannot be pasted on the Toon, so the web page is the easy way); under it the steps to make a bot with blue numbers (step 3 "Plaats het token hierboven") and the Status block (the bot, chats approved, chats waiting). **Chats**: a line says what the words mean: an allowed chat may control the Toon (/info, /energie), the switch "Krijgt meldingen" also gives that chat alerts from the Toon. One row per chat (`UI_FORM_BTN_H` + 10 high) with the name and the id; waiting: red "Weigeren" and green "Toestaan"; allowed: the switch and the red bin; denied: a grey "Toch toestaan" and the bin. The bin asks first ("Behoud "Gezin Thuis"" / red "Verwijderen"). **Meldingen**: the three alert switches, "Testmelding sturen" and the last messages. The window does not scroll; the chat list scrolls inside its block after four rows. The web page `/telegram` (`pwa_server.c`) has the same choices and never sends the token back.
