# Settings screens: plan (16 Dec 2026)

Branch `settings-layout`. Mockups: 44 images of all 27 `win_*` screens (see the PR text).
Model screens: Update and Animations (grid, 2 per row, little scrolling).

## Problems today
- One column, about 620 of 800 px wide; the right side is empty.
- Label far left, field far right.
- Long help text pushes buttons off screen; Display has 20+ rows.

## Reusable parts (new, in `ui_form.c/.h`, built on `ui_page`)
| Part | What it does | Used by |
|---|---|---|
| `ui_page_add_switch()` | Enable switch in the header, next to the X; when off, dims and disables the body (`LV_STATE_DISABLED`, as in Animations) | 14 screens |
| `ui_form_grid()` | 2 columns, gap 12; a full-width item takes a whole row | all |
| `ui_form_switch/slider/dropdown/field()` | Card rows with one look; label above field | all |
| `ui_form_group()` | Card with heading and fields (MQTT Broker / Login) | forms |
| `ui_form_tabs()` | Tab bar; each tab is one page without scrolling | Display, Calendar, HA, Integrations, Telegram, Waste, Tile slots |
| `ui_form_note()` | Wrapped help text with a width limit | all |

Each part follows the block rules in STYLEGUIDE section 7 (size from `(w, h)`, no overlap,
compare before set).

## Header switch: which screens
Yes: Animations, Calendar, Client mode, Domoticz, Homey, Hue, Home Assistant, MQTT, Telegram,
Ventilation via Homey, Tile auto-rotate, Sound, Newsreader (ticker), Notifications, PIN, Web access.
No (no on/off of the whole function): Heating, Integrations, OT Bridge, Display, Waste,
Weather, UI mode, Presets, Tile slots, Tile assign, Boiler via another Toon.

Open for the user: see the doubt list in the chat (Waste, Weather, Web access, PIN,
Notifications, Sound, Newsreader, Boiler via another Toon).

## Phases (one PR each, small)
1. **Header switch** (`ui_page_add_switch`, dimming) on the screens above. No layout change yet.
   Test: settingstest + a new test "off = body disabled" per screen.
2. **Form parts** (`ui_form.c`) + a gallery screen `formgrid` in the sim (all parts, NL/EN,
   dark/light, Toon 1/2) and the layout checker at 0 findings.
3. **Forms first** (A style): MQTT, Domoticz, Homey, Hue, Web access, PIN, Client, Boiler,
   OT Bridge, HA Connection tab. Smallest risk, most gain.
4. **Many-option screens** (B style, tabs): Display, Calendar, Home Assistant, Integrations,
   Telegram, Waste, Tile slots.
5. **Small screens**: Presets, Sound, Notifications, Weather, UI mode, Rotate, Slot, Vent Homey.
6. **Full-screen apps** (WiFi, Z-Wave, BLE, Marketplace, layout editors): own mockups first.
7. Update README screenshots and STYLEGUIDE section 9.

## Rules for every PR
- Mock first (done for 1 to 5), then build; Toon 1 binary size and idle redraw checked.
- Integer maths only; no new fonts; every label in NL and EN.
- Before/after sheet per screen, Toon 1 and Toon 2.
- Settings keys and saved values stay the same: no migration.

## Risks
- Tabs hide settings: keep tab names short and remember the last tab per screen.
- Dimmed body must also block the on-screen keyboard and open dropdowns.
- Long Dutch labels in 2 columns: shorten, or give them a full row.

## Status (16 Dec 2026, end of day)

### Done (branch `settings-layout`)
Phase 1, header enable switch (`ui_page_add_switch`, `modal_add_enable`; body dims 40 % and is gated when off):
- Animations, Calendar, Client mode (subtitle "Spiegel een master-Toon"), Domoticz, Home Assistant, Homey,
  Philips Hue, MQTT, Telegram, Ventilation via Homey, Tile auto-rotate, PIN ("Pincode vereist voor
  wijzigingen"), Notifications (subtitle "Van buiten"), Sound.
- MQTT also has the grouped form: Broker block (host, port) and Login block (user, password), label above
  the field, "Apply + restart" at the right.
- Animations: master switch moved from the body to the header; the old own dimming code is gone.
- STYLEGUIDE section 9: grouped form, enable switch, button rules (bottom aligned, "do it" at the right),
  tabs when off, table "Components to use", rules for new screens.
- Tested in the simulator only: `settingstest` 142 checks, 0 failed (Toon 1 and Toon 2); before/after
  screenshots of the 14 screens, switch on and off.

### Decided: no header switch
Waste, Weather (their switches only cover the dim screen, they stay in the screen), Web access (stays a
switch in the screen), News reader (original row "Nieuwsticker op startscherm" kept), Heating, OT Bridge,
UI mode, Presets, Tile slots, Tile assign.

### Still to decide
- Boiler via another Toon: add a header switch (new behaviour), or keep "empty IP = off".
- Integrations: no master switch; per source a switch in its own block (option B of round 2) or as now.

### To do
2. **Form parts** `ui_form.c/.h` (grid, switch/slider/dropdown/field rows, group block, tabs, note, button row)
   and the gallery screen `formgrid`: done (branch `settings-forms`); MQTT now uses them. Still open: the
   layout checker, a field with a button beside it (bottom aligned), a long-label case in a card.
3. **Forms** (blocks, label above, buttons rules): Domoticz, Homey, Hue, Web access, PIN, Client mode,
   Boiler via another Toon, OT Bridge, HA (6 tabs): done (branch `settings-forms`), all on the full width
   (`g_modal_wide` + `modal_form_w()`, the column starts level with the title and ends level with the X).
   - **Check (Boiler via another Toon):** the field "IP van de kamer-Toon" on the boiler Toon is only needed when
     that Toon runs ReToon: `boiler_remote_heartbeat()` refuses every heartbeat without it on ReToon, and on
     FreeToon (stock firmware) it only checks the IP when one is set. The boiler Toon knows this itself
     (`platform_is_retoon()`), so the screen could show the field as required on ReToon and as optional (or
     hidden) otherwise, instead of the note "Alleen nodig als deze Toon ReToon draait". Check on a ReToon and a
     FreeToon boiler Toon, then choose.
   - **Look at (Boiler via another Toon):** at the bottom the status line says "Uit." when no IP is filled in
     ("empty IP = off"). Decide what to do with it; maybe a header on/off switch, as on the other integration
     windows, instead of "leeg = uit" (see "Still to decide" above).
   - Home Assistant trackers: three (A, B, C) in settings, `ha_state.loc_a..c`, the web page and the stock home
     tile. More trackers means new setting keys and a change in those three places; not started.
   - The other Settings windows still use the old 860 px column with fixed x offsets: they get the full width
     when they move to `ui_form` (steps 4 and 5).
   - **Spacing left / right:** make the margin left and right of every Settings window the same (title, blocks,
     buttons, the X) and use the screen well: one rule for the column (now `g_modal_wide` for the forms, the old
     860 px column elsewhere), checked by `formstest` / the layout checker on Toon 1 and Toon 2.
   - **OT Bridge test output:** the result lines at the bottom (OTGW test, GW mode check, boiler adapter test, the
     apply warning about /etc/inittab and quby_bridge) are technical and hard to follow. Rewrite them in plain words
     (what was tested, OK or not, what to do), maybe as a status per test in the Tests block.
   - **Domoticz help text:** the text under the buttons ("Stel de Domoticz-host in ..." and the tip about a
     Domoticz user with only the shared devices and Local Networks) is long. Find a way to fit it better in the
     screen: shorter, in a block, or behind a "?" / help button.
   - **MQTT topic ticks:** the two ticks at the bottom are the MQTT topics this Toon subscribes to (at most 8,
     `mqtt_topic_N`). By default `home/packages/banner` and `home/packages/state`: the parcel tracker from Home
     Assistant (`packages.c`, a banner on home and the dim screen). "Topics ontdekken" lists what the broker sends;
     a tick = subscribe, stored with "Toepassen + herstart". The screen does not say any of this: add a heading
     ("Topics om te volgen") and a short line what they are for, or move them to their own block.
4. **Many options** (tabs / blocks):
   - Display: tabs Start & klok, Dimmen (blocks "Dimmen" and "Helderheid"), Dimscherm.
   - Calendar (tabs Calendars, View & alerts), Home Assistant (4 tabs), Integrations (4 tabs),
     Telegram (3 tabs, first tab selected and tab bar dimmed when off), Waste (2 tabs). ("Tile slots" is gone:
     Tegelinhoud is one screen now, see below.)
   - Heating: option A (blocks Boiler control and Heating, installation row below; no "current mode" text).
5. **Small screens**: Presets, Sound, Notifications, Weather, UI mode, Vent Homey (2 columns). (Rotate and Slot
   are gone, replaced by Tegelinhoud.)
6. **Full-screen apps** (WiFi, Z-Wave, BLE, Marketplace, layout editors): mockups first.
7. README screenshots.
8. **Tegelinhoud follow-ups** (the screen from the tile-content PR; it replaces Tegelslots, Auto-wisselen and
   the single-tile window, so the "Tile auto-rotate" header switch above is gone with it):
   - **Dim screen, Integratie block rotates** (asked 2026-12-17, left for later). In Tegelinhoud the Dimscherm tab
     has no Vast / Wisselen for it. Needs: `dim_integ_update()` (screen_dim_grid.c) renders the built-in contents
     (local:energy, :clock, :weathernow, :thermostat, ... as the home tiles do in `render_local_into`, screen_home.c;
     make that a shared text helper), then allow Wisselen for `TILE_SLOT_DIM` in the panel. No pause after a touch
     needed there. Small.
   - **More than one Integratie block on the dim screen** (a slot per block; the editor already places blocks).
   - **Other dim blocks, and the big home tiles (Klok, Thermostaat, Weer strook, radar), swapping into each other**:
     not planned. They are one-of-a-kind widgets (one instance, own timers, a minimum size, the Toon 1 memory
     pool). Needs the multi-instance rework first; mockups before any code.
   - **As in the mockup, not built**: the pause per tile (now every rotating tile stops on a touch) with a pause
     sign (now the dots turn amber), and the weather icon in the compact "Weer nu" content (the generic tile has
     text labels only).
   - **Marketplace**: the "Marketplace openen" button is not on Tegelinhoud any more; check that Settings >
     Marketplace is easy enough to find, or put a link back.
   - Done: the dropdown text "Ingebouwd (Energie)" touched the arrow on Toon 1; it is "Ingebouwd" now (the panel
     title names the tile).

### Not checked yet
Toon 1 binary size and `abi-check`, the layout checker, idle redraw, a real Toon. The test that the body is
really gated when the switch is off (taps swallowed) is `taptest` now (branch `sim-tests`, 23 Dec 2026).

### Done 18 Dec 2026 (branch `settings-next`): Display window and VNC window
- **Scherm** is four tabs (Uiterlijk, Dimmen, Dimscherm, Verbruik) on `ui_form`; no setting was removed, VNC moved.
  Wait times and the electricity scale are buttons, brightness is a slider with stops (active 10..100 %, dimmed 5..50 %);
  stored values keep their scale (0..1000). Auto-dim / return-home / usage bars grey what depends on them ("Volg omgevingslicht" on a Toon 2 does not grey the active brightness: it is the top of the sensor range).
- **Hoofdscherm** block: "Tegel-stijl" and "Oude Toon-stijl", with a confirm popup and a switch at once to the home screen.
  The own colour theme is remembered (`ui_theme_before_stock`) and comes back with the tile style.
- **VNC schermovername** is its own window and tile (System > Network & access): header switch, address, "Vereis wachtwoord"
  with a password field (max 8 characters), new setting `vnc_pass_off` (default: on while no password is stored).
- Tests: `formstest` 212 / 213 checks (layout of every tab, greying, stops, password logic), `settingstest` 142, all 0 failed
  on Toon 1 and Toon 2, NL and EN. Toon 1 native build: abi-check OK. Not tested: a real Toon, the WASM build, idle redraw.

### TODO: Klok Studio and VNC (Display window, 18 Dec 2026)
- (VNC is done, see above; Klok Studio still sits in "Taal en meer".)
- **Klok Studio** stays in the Display window (block "Taal en meer") for now. It does not belong there: it sets the
  clock faces of the home tile and the dim screen. Entry points today: the button in Display, a tap on the clock tile
  on the home screen (full screen), and the gear inside full-screen Klok Studio. Decide later: its own tile in the
  Display group of the Settings landing page, next to "Dim indeling".
- **VNC** gets its own tile "VNC" under System > Network & access, with a header switch, a password field
  (`settings.vnc_pass` exists but has no field today: without it x11vnc runs with `-nopw`, so anyone on the network
  can see and control the screen) and a status line (x11vnc found or not). It leaves the Display window.
  `vnc_apply_state()` only does something on the Toon (`__arm__`); the sim and WASM show the window and do nothing.
  Needed: a `win_vnc` entry in `sim.c`, texts in NL and EN, `formstest` coverage.

### Done 21 Dec 2026 (branch `settings-elec`): setting "Elektra aansluiting"
Built in Scherm > Verbruik (mockup option B) as one block "Schalen": seven buttons for the connection with
"Volle balk bij 8,05 kW" in grey at the right end of the label row, then the day total scale. Setting `elec_max_w` (watts, at the end of
the struct), 0 = not chosen: counts as **1x35 A (8050 W)** and no button is lit (this replaces the default 1x25 and the fixed
5000 W below). Scale and colour live in `energy.c`: `energy_full_w()`, `energy_bar_ratio()` (square root of power / full
scale, so 100 or 250 W still shows), `energy_bar_zone()` (normal below 60 %, orange 60-85 %, red from 85 %, by the real
power) and `energy_bar_lit()` (segments, at least one from 50 W). Used by: dim screen "Stroom nu" (horizontal bar white /
orange / red, vertical segments green / orange / red) and "Zon nu" (same scale, stays yellow), the Tegel-stijl Stroom tile
(12 segments, was fixed 2500 W), the Energiestroom tile (arrow speed) and the remote web page (`elec_full_w` in the state).
Feed-in is still shown as it was (empty bar, number with minus). Tests: `formstest` 310 (Toon 1) / 312 (Toon 2) incl. the bar maths, `settingstest` 142, `layouttest` 182, NL and EN, all 0 failed;
WASM build ok. Not tested: a real Toon, the Tegel-stijl Stroom tile and the Energiestroom tile on screen (compiled, same maths).

### Earlier TODO text: setting "Elektra aansluiting" (18 Dec 2026)
A new setting for the size of the electricity connection, used to scale the energy bars. Today the bars "Stroom nu"
and "Zon nu" on the dim screen have a fixed full scale of 5000 W (`DIM_E_FULL_W` in `screen_dim_grid.c`), which is
wrong for a house with a bigger connection (and for solar). With the connection known, the full bar can be the most
the connection can deliver.
- Choice (buttons or a drop-down, in Display > Verbruik, or with the Energy settings): 1x25, 1x35, 3x25, 3x35, 3x50,
  3x63, 3x80 A, default 1x25. Maximum power at 230 V = phases x 230 V x amps: 1x25 = 5.75 kW, 1x35 = 8.05 kW,
  3x25 = 17.25 kW, 3x35 = 24.15 kW, 3x50 = 34.5 kW, 3x63 = 43.5 kW, 3x80 = 55.2 kW.
- New setting key (for example `elec_connection`), no migration: while it is not set, keep the 5000 W scale.
- Use it for: the full scale of "Stroom nu" (and "Zon nu") on the dim screen; check the power tile and the stats
  screens for the same fixed scale. The day total scale (`dim_elec_max_kwh`) stays a separate setting.
- Decide: negative power (solar feed-in) on the same scale; whether "Zon nu" should use the solar array size instead.
- Decided 21 Dec 2026: feed-in (negative power) is treated as it is now: the bar stays empty and the number shows the
  minus. TODO for later: show feed-in as a filled bar in one colour (never orange or red), label "Terug 1200 W", same
  square-root scale and maximum, also on the vertical bar and the Tegel-stijl Stroom tile. Not built.

### Done 20 Dec 2026 (branch `settings-next2`): Agenda window
- **Agenda** is two tabs (Agenda, Meldingen) on `ui_form`, header switch next to the X, **Open agenda** bottom right.
  Tab Agenda: list of calendars (Home Assistant first, then the iCal links), each with a colour bar, **Aanpassen** and a bin,
  a green **Agenda toevoegen** button, and a QR code + address for the web page `:10081/agenda`.
  Tab Meldingen: the notification before an appointment (it goes to the Inbox and the dim screen banner, not full screen,
  timed appointments only), the time as buttons (5, 10, 15, 30, 60 min; a stored other value is kept) with a preview line.
- **Agenda toevoegen** (link, name, colour; or from Home Assistant; or take over the ToonStore Agenda app's links, only shown
  when `/mnt/data/tsc/calendar.userSettings.json` exists) and **Agenda aanpassen** (name, link, colour, Verwijderen / Toepassen);
  the bin asks first. Both are full windows on top of the Agenda window.
- The toggle "Gekleurd balkje per agenda" is gone from the Toon: each calendar has its colour, or **Geen** (stored as `000000`
  in `calendar_feed_style`, so no new setting key). Choosing a colour switches `calendar_colors` on; the three places that draw
  the bar (full agenda, home tile, dim screen) skip a calendar whose colour is 0; the web page `/agenda` has a "Geen" option too.
- `calendar.c`: `calendar_ics_add/set/remove/get/normalize` (the links are positions: removing one moves the colours and names
  behind it up, which the old bin did not do), `calendar_set_feed_name`, `calendar_feed_none`.
- New parts in `ui_form`: `ui_form_list`, `ui_form_colors`, `ui_form_group_begin_btn`; `ui_form_field_btn` widens its button for a word.
- Tests: `formstest` 286 (Toon 1) / 288 (Toon 2) checks, `settingstest` 142, `layouttest` 177, NL and EN, all 0 failed.
  Not tested: a real Toon, the WASM build, the real Home Assistant picker, idle redraw.
- Left: the Home Assistant calendar picker (existing screen) still lists every entity of the domain; "Toon import" now is
  "Overnemen uit de Agenda-app"; the new parts are in the gallery `win_formgrid` (tab "List and colour", and a `formstest` check of its three tabs). Rule from now on: every new or changed `ui_form` part goes into the gallery in the same change.

### Done 20 Dec 2026 (branch `settings-next2`): Agenda follow-ups, the X always closes, no scrolling
- The list rows are 50 px high with a **pencil** and a bin (no "Aanpassen" word). The list **grows downwards**: at most 8 links
  and 1 Home Assistant calendar (9 rows); past what fits, the Agenda tab scrolls, not the window.
- Agenda toevoegen / aanpassen: the buttons sit right under the blocks, the error line is between them (`ui_form_buttons_msg`).
  The X asks "Stoppen met toevoegen?" / "Stoppen met aanpassen?" when something was filled in or changed (`modal_set_close_ask`).
- Colour choice: 8 px between swatches, 12 px above Automatisch / Geen (STYLEGUIDE section 3).
- Windows keep 12 px under their last control (was 40): "Open agenda" on a Toon 1 is in view without a swipe. Also fixed:
  Ketel via andere Toon (message beside Opslaan), Scherm (tabs 10 px lower).
- **The X always closes**: windows are a real stack (a third window lost the first one, whose X then closed nothing); a popup keeps
  the window's header on top (ui_form_dialog, UI-modus, Verwarming boiler type, Herstarten, Energiegeschiedenis herstellen);
  popups are deleted safely (LVGL runs async deletes newest first, so a popup was freed twice when its window closed with it);
  the full agenda's X deletes it after the click.
- New sim tests in CI: `closetest` (every window and full-screen page, random taps and swipes, then the X) and `noscrolltest`
  (allow-list `k_scroll_ok` in `sim.c`: formgrid, Webtoegang, OT Bridge, and Weer, Integraties, MQTT, Nieuws, Geluid, Telegram
  until they are rebuilt).
### Done 20 Dec 2026 (branch `settings-waste`, stacked on `settings-next2`): Afval window
- **Afval** is two tabs, **Afvalkalender** and **Meldingen ophaaldag**, with a status at the top right (Ophalen... / Bijgewerkt / failed).
  Tab Afvalkalender: a card with the collector and "Wijzigen" (a chooser window: search, filters Alle / Postcode / Kalendernummer /
  Andere with counts, an own-link card with an ICS badge, the list), only the fields that collector asks for (postcode and house
  number; a calendar number with three steps to find it; place and street; or the plugin's own explanation), Opslaan bottom right, a
  QR code to `/afval` next to the long inputs (calendar number, own link). The own iCal link is a choice in the chooser, not a
  second selector: it stores plugin `0` (before, the plugin default `33` won and the link only worked with "Alleen extra datums").
- **Meldingen ophaaldag**: Nooit / Altijd / Dagen vooraf, the days 1 to 7 as buttons, a wheel for the hour. `Nooit` is
  `show_dim_waste = 0`, so no new setting. When the Waste block is not in the dim layout: "Blok Afval staat niet op het dimscherm."
  with a button to the dim layout editor, the rest greyed.
- `waste_providers.c`: the plugin list with what each collector needs (the `data` and `info` of plugin_index.json), shared by the
  window and the web page. New `waste_fetch_status` in `wastecollection.c` (fetching, last result, last good time).
- `/afval` web page (like `/agenda`): the collector drop-down (fields follow it), the own link, the dim-screen choices, status.
- New parts: `ui_form_card_pick`, `ui_form_picklist` (with letter buttons that jump), `ui_form_stepper` (- value +, the hour of the
  dim-screen alert), `ui_page_status_create/set` (all in the gallery `win_formgrid`). The chooser has "Eigen link" as its fifth filter
  button and the list takes the room of the old own-link card.
- The first open after a boot used to wait for the plugin list download (several seconds on a Toon 1): the window now opens at once, greyed
  with a spinner, and the list is fetched on a thread (`waste_prov_refresh_async`, `waste_prov_poll`) and kept in `/tmp` (volatile: no flash
  wear), so once per boot, when the configuration is opened; not every hour.
- Tests: `formstest` 403 (Toon 1) / 405 (Toon 2), `settingstest` 142, `layouttest` 182: 0 failed, NL and EN. The Toon 1 binary passes abi-check.
  Not tested on a real Toon; the real plugin list (the sim has no internet; the test uses an inline copy).


### Done 21 Dec 2026 (branch `settings-next3`): the small screens (step 5)
- **Voorkeurstemperaturen**: four blocks (Comfort, Thuis, Slapen, Weg), each a - value + control in steps of 0.5 degrees (`ui_form_stepper`);
  no sliders. **Terug naar standaard** asks first and sets 20.0, 19.0, 16.0 and 15.0 (the example values of `docs/API.md`; the Toon itself
  has no stored defaults, so these are not checked on a real Toon). The writes to the thermostat wait 400 ms after the last tap.
- **Geluid**: blocks "Wanneer een geluid" (three switches and the volume as a slider with stops of 10 %, no tick at the two ends) and
  "Stille uren voor geluid" (switch, Van, Tot as steppers, "Urgent en deurbel blijven klinken").
- **Meldingen**: block "Stille uren voor meldingen" (the same block as Geluid, full width), "Soorten melding", "Sleutel" with Vernieuw and
  the buttons Testmelding and Toon voorbeeld JSON (a popup with the address, header, MQTT topic and an example). New setting
  `notify_quiet_on` (appended to the struct; -1 = not set: on when the two times differ).
- **Weer**: tabs Tonen (Dimscherm block, Radar block with three buttons Stil / Beweegt / Bij regen) and Plaats (field with Zoeken, id and
  coordinates, Toepassen). **Zoeken** opens a list window (`weather_search()`, Buienradar location search, Dutch places first); a tap on a
  place fills in the fields and Toepassen keeps what was chosen (no second lookup by name).
- **Stijl en besturingssysteem** (was UI-modus; tile "Stijl en systeem"): three cards with a small screenshot (Tegel-stijl, Oude Toon-stijl,
  Originele Toon / on ReToon the ReToon screen), the block Besturingssysteem (Eneco or ReToon; on ReToon the note that Eneco means a
  restart) and the block Bootkiezer with a picture of it. The home screen style left the Scherm window (its block Hoofdscherm is gone);
  the popups are the same. Screenshots: `docs/ui-polish/thumbs/`, `tools/gen_ui_thumbs.py` writes `ui_thumbs.c`.
- **Ventilatie via Homey**: each relay is a read-only field with Kiezen, which opens a list (no drop-downs); Stand Laag and Stand Hoog are
  buttons (Relais 1, Relais 2, Beide). Without Homey the window says so and has a button Homey koppelen.
- Tests: `formstest` 342 (Toon 1) and 344 (Toon 2) checks, `settingstest` 142, `layouttest` 182, NL and EN, all 0 failed. New in formstest: layout
  of every new window and tab, the presets steps and reset, the quiet-hours wrap and `notify_quiet_on`.
- Not done / not tested: a real Toon, the WASM build, the Toon 1 binary with abi-check, the real Homey list and the real Buienradar search
  (the sim answers three fixed places for "utre"), the Bootkiezer picture against the real boot picker, the Originele Toon and ReToon
  buttons on a real Toon.

### Done 23 Dec 2026 (branch `sim-tests`, from main): taptest, keytest, logtest
- New sim modes in `sim.c`, in CI (ASan Toon 2 NL and EN, Toon 1 NL). Each opens every Settings window and full-screen page, as
  `closetest` does, and takes a window name to run one.
  - `taptest`: every clickable control drawn greyed out (by `ui_form_enable()`, the header switch or `LV_STATE_DISABLED`) is
    tapped in its middle and nothing may change (states, texts, slider values, settings, no restart). Run as opened and once per
    switch flipped. Only controls the finger really reaches count (not a window under another one).
  - `keytest`: every text field opens the keyboard, stays above it, takes a key found by its text in the keyboard map, and the
    keyboard is gone after the X. Run as opened and with every switch that is off turned on.
  - `logtest`: windows are opened and tapped at random (fixed seed); an LVGL `[Warn]` or `[Error]` line fails. taptest and keytest
    read the log the same way. Known lines would go in `lg_known[]` (empty).
- Faults the tests found, fixed:
  - Integraties: the hint label was used after its window closed (ASan use-after-free), via the Home Assistant window's switch.
  - Integraties: the question "HomeWizard P1 als energiebron gebruiken?" covered the X (it was on the top layer); it is on the
    window under its header now.
  - Keyboard: a window that does not scroll (Afval) made the keyboard scroll the top layer, so the keyboard moved up over the
    field. The window body scrolls while the keyboard is up instead.
  - Keyboard: a field that takes only digits (Weer place id) opened the letters; it gets the number pad.
- Still open: the VNC walk-through and its CI step (Xvfb, xdotool, a screenshot per screen), and the other ideas: screenshot
  compare in CI, memory per window after many opens, fast and double taps, a video on a failure.

### Done 23 Dec 2026 (branch `sim-tests2`, on `sim-tests`): savetest, time edges, broken network
- In CI as their own job "Simulator (restart, time edges, broken network; ASan)".
  - `savetest [window]`: per Settings window, from the defaults, every switch, the last button of every small button
    group, every slider and every text field is changed; the X saves. The window is read, the settings go back to the
    defaults and `toonui.cfg` is loaded again (a restart), and the window is read again: the same controls with the
    same values, and the same `settings_t` (bytes behind the end of a string do not count). On a failure it names the
    controls and the cfg lines that differ. Checked by removing the `vent_homey` line from the save: three windows failed.
    A field that comes back on purpose as another value with the same meaning goes in `sv_derived[]` with the reason
    (now only `notify_quiet_on`: -1, never chosen, is saved as on or off).
  - `scripts/time_edges.sh` runs the sim's `timetest` under libfaketime from 10 s before each edge, in
    Europe/Amsterdam: midnight, summer time on (02:00 -> 03:00), summer time off (the hour twice; started as an offset
    so it is the first 02:59), New Year, 29 February. The clock and the date on the home and dim screens must be the
    new ones; then every screen and window is opened once. Checked with the dim clock frozen (TOONUI_SIM_TIME): it fails.
  - `scripts/net_broken.sh` runs the sim's `nettest` once per kind of broken answer (`scripts/net_broken.py`:
    empty, garbage, HTML, cut-off JSON, wrong types, 20 000-character texts, NUL bytes, deep nesting, 3 MB, HTTP 500,
    no answer in time). A fake `/usr/bin/curl` (in its own mount namespace on the CI runner) and a local server give
    the same answer; every integration is on and pointed there. Fails on a crash, an LVGL warning, a frame over
    1.5 s or a window that takes over 1.5 s to open, and when no request was made. Checked with a fetch added to
    the VNC window's open: "opening win_vnc took 8.1 s".
- Found and fixed: **Telegram** asked again at once when `getUpdates` answered "ok" with nothing in it and did not
  wait (a proxy, a broken answer): about 1 600 curl runs in 20 s. It waits 2 s then. `net_broken.sh` now fails a run
  with more than 150 requests, and has the mode `okempty` for exactly this answer.
- Not covered: MQTT, OTGW and the boiler (their own TCP protocols).

## Z-Wave (full screen, 23 Dec 2026)
Built: two tabs, Apparaten and Netwerk. No lock any more (the old "Bediening aan" switch is gone; `settings.enable_zwave` stays in
the struct for the plugin ABI and nothing reads it). Every action has a popup: Nieuw apparaat, Repeater koppelen, Verwijderen
(ask, wait for the button on the device, then force), Verbinding verbeteren, Verbinding testen. Aan/Uit are two buttons. The
meter adapter has "Meetadapters" instead of a bin. Repeaters are remembered by uuid in `toonui_zwave_repeaters.cfg` (the driver
gives no type for them); a repeater linked before this version shows under Apparaten until it is linked again.
Sim test: `toonui-sim zwavetest` (in CI). Screens for pictures: `zwave_dlg` with `SIM_ZW_TAB` and `SIM_ZW_DLG`.
Open: the unpair result names the device that was unpaired, which can be another one than the one asked for (the Toon removes
what is pressed); not tried on a real Toon.
