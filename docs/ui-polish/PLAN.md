# UI polish plan: one look, reusable blocks, no overlap

Status (7 Dec 2026): phase 0 started. The layout checker and these docs are on `main` (`2f7d81b`).
Font step D is merged into `main` (`4bd30fa`, squash of `font-step-d` `fbc8909`).
Companion: [STYLEGUIDE.md](STYLEGUIDE.md). Written 7 Dec 2026. Only checked in the
Toon 1 / Toon 2 simulator, never on a real Toon.

## Goals
1. A page opened from home has the close button (X) top right, always the same.
2. Good, equal spacing everywhere (one scale, no free numbers).
3. UI parts that repeat are reusable blocks, like `wxblock` (the weather block).
4. Blocks are testable: no overlap when the size changes, none for other data
   (empty, long, extreme numbers, Dutch/English, light/dark, Toon 1/Toon 2).

## Decisions
| # | Question | Decision | State |
|---|---|---|---|
| 1 | What does X do? | Always top right, closes one level (`ui_pop`). Settings sub-pages are popups over Settings and get a popup variant of the same frame. | proposed |
| 2 | Home, dim, clock screens in the page frame? | No. They are not pages (no close button). They use the same tokens. | proposed |
| 3 | Minimum body font on Toon 1 | **D (chosen): caption 12, body 14, label 16, title 18** (B plus the 16 px font). Tile captions in Settings stay 12 px (option 1; rewording at 14 px was tested and not chosen). | **done, merged**: `4bd30fa` on `main` |

### Why the font was 12 px (history)
`display.h` was added in commit `685f83a` (30 May 2026, "scale layout + text to 800x480").
The UI was drawn at 1024x600. On Toon 1 the text "stayed full-size and crowded the
panel", so `SF()/disp_font()` maps a design size through the panel ratio (0.78) to the
nearest enabled Montserrat. 12 px on Toon 1 is therefore a side effect of
proportional scaling plus the enabled font list, not a decision about readability.
`LV_FONT_MONTSERRAT_16` is not enabled (only 12, 14, 18, 20, 22, 24, 28, 36, 48), so
there is no 16 px step.

## Findings in the code (roadblocks)
- Close button is copied by hand in about 30 screens. Sizes: 60/70, 68/74, 68/80, 80/88.
  Four screens (crypto_pick, thermostat, vent_remote, wifi) put it top left.
  Titles sit at x=15, 18, 24 or centred.
- Layout is `set_pos`/`align` (430 calls in `screen_settings.c`). Flex/grid are enabled
  but little used. Several values are raw pixels, not `SX/SY`.
- 18 screens define their own `COL_*` macros on top of `theme.h`. `screen_dim_grid.c`
  has 0 `THEME_` uses, `screen_home.c` 6. Raw `lv_color_hex` is everywhere.
- `SF()` collapses sizes. Toon 1 today: design 11 to 16 all give 12 px; 17 to 20 all
  give 14 px. After B: design 13 to 20 all give 14 px, so body and label do not differ
  in size on Toon 1 (use colour and weight).
- No shared `lv_style_t` in any screen: every object has inline styles (RAM, hard to restyle).
- LVGL 8.3.11: setters invalidate even when the value is the same. New blocks must use
  `ui_lazy.h` (compare before set). CI has an idle redraw budget for this.
- Theme macros read `settings.home_light_mode` when evaluated. Owned screens are rebuilt
  per open, so they follow. Cached screens (home, dim) need `ui_refresh_theme()`.
- Navigation is `ui_push` / `ui_pop` / `ui_push_owned`. A frame can sit on top of it.
- Soak covered 8 screens and `sim.c` had two screen lists (`SCREENS[]`, `OWNED[]`): fixed by the registry (phase 0).
- `scripts/sim_sheets.py` makes the OLD/NEW sheets, `scripts/sim_compare.py` the weather contact sheets (phase 0, done).
- Marketplace `.so` plugins use the host (`plugin_abi.h`). Keep new helpers internal;
  bump `FT_PLUGIN_ABI_VERSION` if an exported function changes.
- `layout` and `dim_layout` render blank in the sim (check why before using them in tests).

## Phases

### Phase 0: safety net (started)
- [x] `ui_check.c`: layout checker, simulator only. `SIM_CHECK=1 toonui-sim1 all <dir>`
      prints `[check] <screen> <KIND> "<text>" x,y wxh detail`.
      Kinds: TRUNC, WRAPCUT, OVERLAP, ONBTN, OUTSIDE, OFFSCR. Text is measured with the real font.
- [x] First run on `main` (A) and with body 14 px (B): see "Findings for B" below.
- [x] False positives fixed: recolor markers are not measured; text clipped away by a parent (carousel pages) is ignored.
- [x] New check TIGHT: text leaves less than 12 px inside its button.
- [x] `SIM_LANG=en|nl` and `SIM_LIGHT=0|1`; `scripts/ui_check_matrix.sh` runs all four combinations.
- [x] `scripts/sim_variants.py`: one screen, one env variable, several values side by side on both devices (look alternatives). Used for the 14-day rain band, with `SIM_WX14_MM` 1..3 (three sets of rain amounts; see sim.c).
- [x] One screen registry (`SCREENS[]` in `sim.c`: name, create fn, flags `SCR_OWNED` / `SCR_SELF_PUSH`,
      optional `prep` data hook) used by `all` (and so the checker), `redrawstat`, `scrollbench`, the single-screen
      mode and the soak. `OWNED[]` is gone. `all` also renders `efanlamp` and `chart_24h` now (40 files, was 38);
      `ha_picker` pushes itself and is soak only. Branch `sim-screen-registry`. A screen opened with
      `ui_push_owned` in the app must carry `SCR_OWNED`.
- [x] Soak over all owned screens, not 8: 13 now (added `tilelights`, `tileflows`, `schedule_sw`, `prices`, `homey`).
      ASan, 30 rounds: stable (screens=5, timers=12, same as before), no ASan or leak report.
- [x] `scripts/sim_sheets.py`: builds OLD (git ref) and NEW (worktree) in Docker, renders the registry (`toonui-sim all`)
      on Toon 1 and Toon 2 with frozen clock (`faketime`, TZ=UTC), `SIM_ANIM=0`, fixed mock data; OLD left, NEW right;
      byte-identical screens are skipped and listed in `summary.txt`. Two runs give byte-identical files (checked with `diff -r`).
      It has no screen list of its own. Tile mode (`--tile`) is kept.
- [x] Allow-list: `scripts/ui_check_allow.txt` (7 Dec). Findings are matched on screen + kind + text,
      not on x,y (`ui_check_matrix.sh` normalizes both sides). The file may only shrink: fix the
      finding, delete the line; adding a line needs a reason in the PR text. Seeded from `main`:
      `dim` and `dim_grid` "20.0" box overlap (4 px, digits do not touch), plus `templogger` "4 °C"
      and `settings` "large notifications from..." which `font-step-d` fixes (delete those two
      lines when it is merged). Tested in the simulator on Toon 1: main = 0 new, `font-step-d` = 0 new,
      the first font-step version (before the button fixes) = 3 new (exit 1).
- [x] CI step (branch `ci-layout-check`): job `sim` in `.github/workflows/ci.yml`
      runs `sh scripts/ui_check_matrix.sh` on `build-sim` (Toon 2) and `build-sim1` (Toon 1), NL/EN x
      dark/light, and reports any finding that is not in `scripts/ui_check_allow.txt`. Soft fail
      (`continue-on-error`): findings show as warnings and in the job summary, the pipeline stays green.
      Since 2026-12-18 (#131) blocking, in its own `layout` job per geometry (#106): a new finding
      makes the job red.
      Run time measured in Docker: about 32 s per binary (65 s for both), almost all of it waiting in the simulator.
- [x] Artifact on failure (branch `ci-layout-check`): when the layout check fails, all screenshots
      (Toon 1 + Toon 2, NL/EN, dark/light, 304 images) are converted to PNG with
      `scripts/ppm_to_png.py` (pure Python, no pip) and uploaded with the findings as artifact
      `layout-check-screenshots`, kept 14 days. Measured: about 6 MB (4.2 MB compressed).
- [x] Flaky finding fixed: the fixed-width clock labels (home clock tile, Klok Studio faces) were sized
      for "88", but in Montserrat "4" is wider than "8". At any time with a 4 in it ("04", "40", "44",
      "48") the text was 1-2 px wider than its box (TRUNC). The real clock decided whether CI saw it.
      Now `disp_width_2digits()` (display.h) sizes them for the widest "00".."99". No pixel changes
      (only the trailing side bearing was clipped, the ink was never cut); tested at 14:48:48,
      04:44:44, 20:40:42 and 11:11:11 on Toon 1 and Toon 2, NL and EN.
- [ ] TODO later: the data matrix (long names, extreme numbers) in the CI run.
- [ ] Data matrix per screen: empty, normal, long names, extreme numbers, NL/EN, dark/light, Toon 1/2.
      Today the default mock hides many cases (lists show "(laden)", wifi has no networks).
      Started (branch `sim-data-matrix`): `SIM_DATA=normal|full|empty|long|extreme` in `sim.c`;
      `DATA_MODES="normal full empty long extreme" scripts/ui_check_matrix.sh <bin>` (default: normal only).
      `full` fills wifi networks, the Itho settings table and hourly energy prices (`ep_sim_seed`, sim only,
      no network). Still open: heater (no OTGW host), forecast radar, calendar, `empty` for those lists.

### Phase 0: open after the 10 Dec PRs (sheets A, data matrix B, UI fixes C)
A = `sim-sheets-script`, B = `sim-data-matrix` (on A), C = `ui-fix-glyphs-m3`. All three were
checked in the simulator only.

Not tested yet:
- [ ] C on a real Toon 1 and Toon 2: € and ³ in 16 px text (Toon 1: prices "gemiddeld €", stats
      "Gas: € …/m³"), m³ on dim, grid dim, thermostat, stats and prices, one-line device names,
      the setpoint line under the big temperature on both dim screens, the wider rate buttons.
- [ ] C: a Telegram message with m³ (the daily gas line) was not sent. Checked in the source only: `telegram.c`
      has the UTF-8 bytes `C2 B3` in the NL and EN gas line. Sending needs the bot token and a chat: do it from the Toon.
- [ ] A: CI does not install `faketime`, so the CI matrix runs on the real clock. Fine since the
      clock boxes fit every digit pair (`disp_width_2digits`), but not frozen. Add
      `apt-get install faketime` to the `sim` job.

Still to do:
- [x] Allow-lists after C: B was rebased on main after C (5251d66) was merged, so the per-mode
      allow-lists never had the lines for what C fixed; `ui_check_allow_long.txt` has the "..."
      lines for cut device names (`devices TRUNC "Woonkamer plafondlamp boven de..."` and shorter).
- [ ] Data matrix, still open: heater (needs a mock OTGW host) and forecast radar have no data; `empty` shows
      the loading states of wifi ("Tik op Scan"), Itho settings ("(laden)") and prices ("Prijzen laden..."),
      not a "loaded, nothing found" state, because the app has no such state to set from the sim.
- [x] Data matrix (11 Dec): `full`/`long`/`extreme` now fill six Domoticz devices (switch, dimmer, blind; `long`
      fills the 39-character name field). `empty` clears Domoticz as well. Calendar is covered by `long` and
      `empty`. Matrix over all five data modes, NL/EN x dark/light, Toon 1 and Toon 2: 0 findings outside the
      allow-lists. `lights` and `domoticz` with long names: cut or fitting, nothing overlaps (by eye, Toon 1).
- [x] Checker gap (11 Dec): does not reproduce on `main`. With `SIM_DATA=long` on Toon 1 every device name is one
      line cut with "..." (since `5251d66`) and the checker reports a TRUNC for each row, the cover row included
      (the lines in `ui_check_allow_long.txt`). No wrapped rows are left in `devices`, `hue` or `ha_devices`
      (checked by eye and with a debug print of box and text size: the box fits the text, no WRAPCUT expected).
      The old report was from before the DOT change. Simulator only; `lights`, `domoticz` and `homey` were not
      looked at with long names (`homey` has no devices in the mock).
- [x] The custom fonts (`lv_font_montserrat_56..116_*`, `lv_font_os_*`) have no € or ³. The matrix
      (all five data modes, both devices, NL/EN, dark/light) reports no NOGLYPH, so no text uses them
      with those characters. Watch item: NOGLYPH reports it if one ever does.
- [x] Compiler warnings, 106 to 91 (11 Dec): fixed misleading indentation (10: `screen_crypto`, `hue`, `layout`,
      `homeassistant`, `domoticz`), a signed/unsigned compare (`screen_domoticz`), a `/*` in a comment
      (`doorbell`) and 3 `-Wrestrict` guesses (`screen_chart_24h`, `tile_ext`: `copy_str()`). No behaviour change.
- [x] The other 89 `-Wformat-truncation` and the `-Wtype-limits` in `meteradapter.c` (11 Dec): `strutil.h`
      (`str_copy()`, `str_printf()`) where a cut is meant, bigger buffers where a cut would be a bug.
      Both builds now show 0 warnings.

### Phase 1: tokens (`ui_style.h`)
Spacing, radius, type roles, status colours. See STYLEGUIDE.md. No pixel change.
- [x] `ui_style.h` (included by `theme.h`): `SP_XS..SP_XL`, `RAD_CARD/RAD_CHIP`, `UI_FONT_*` roles,
      status colours `UI_OK`, `UI_BAD`, `UI_AMBER`, `UI_OK_BG`, `UI_BAD_BG`, `UI_OFFLINE` (values copied
      from the screens that had them, so nothing moves).
- [x] Mechanical commit: 17 files lose their `COL_*` aliases (`COL_BG` to `THEME_BG`, `COL_OK` to
      `UI_OK_BG`, ...). Only definitions equal to a theme or status token were removed. OLD/NEW sheets of all
      41 screens on Toon 1 and Toon 2 (NL dark, EN light) are byte-identical (`scripts/sim_sheets.py`).
- [x] Shared colours got tokens, no pixel change (sheets byte-identical): `UI_TILE_LIGHTS` (`0xddaa44`),
      `UI_TILE_FLOWS` (`0xc062d8`), `UI_FLAME` (`0xff5544`, also the raw copies in home, dim, dim_grid, layout editor),
      `UI_AMBER_BG` (marketplace busy button). The `CYC` palettes in `screen_home.c` keep their raw values.
- [ ] Left on purpose (one screen, one meaning): `COL_MAX/MIN/RAIN/GRID` (weather14), `COL_HEAT/IDLE/TRACK/PROG`
      (tile_dial). Maybe rename `WX_*` later.
- [x] `COL_DANGER` (switch_schedule Delete button) to `UI_BAD_BG`, `COL_ALARM` (homey alarm text) to `UI_BAD`. Look changes slightly
      (Delete: `0xb94a48` to the dark red of the other filled red buttons). Simulator only.
- [ ] Raw `lv_color_hex(0x...)` and raw pixel gaps: phase 5. SP/RAD tokens are defined but not used yet.
- [x] `scripts/sim_compare.py` (weather contact sheets over `SIM_WX_CASE` 0..9) moved from the outside folder into
      `scripts/`. Two runs give byte-identical files.

### Phase 2: page frame (`ui_page.c`)
`ui_page_create(title, flags)` returns root, header, content area. Slots for extra header
buttons left of X. Popup variant. Migrate: simple owned screens, then forecast, weather,
schedule, thermostat, adapters, wifi, zwave, then stats, settings, home popups.
Codemod for identical close blocks, in its own commit.
Exit: no `LV_SYMBOL_CLOSE` button outside `ui_page.c`; checker shows 0 header findings.
- [x] Groundwork (11 Dec): `ui_page.h/.c` with `ui_page_create(title, flags)` (root, header, title, close X, content),
      `ui_page_set_subtitle()` and `ui_page_add_button()` (up to 3, left of the X, the title stops before them).
      Sim only for now (in `Makefile` next to `ui_check.c`), so the Toon binaries do not change (3,185,848 bytes).
      Registry screens `page` and `page_btns` show it for the checker, sheets and soak. No existing screen uses it.
- [x] Close hook, button looks, overlay (11 Dec): `ui_page_set_on_close()` (cleanup first; return 1 to close it yourself),
      `ui_page_add_button_ex()` (neutral / accent / green / red, own minimum width), `UI_PAGE_OVERLAY` (a full-screen
      page on `lv_layer_top()`, the X deletes it: the waste and calendar pages). The title is as wide as its text, so a
      status or tip can sit against it (homey, devices). Titles stay left (decided 11 Dec).
- [x] Moved onto `ui_page` (11 Dec, simulator sheets on both devices): `tile_lights` ("Plek leeg" button), `lights`,
      `devices`, `homey`, `ha_devices`, `vent_advanced`, `waste`, `calendar` (both overlays), `meteradapters`, `stats`
      (two header buttons), `zwave` (the enable switch is placed relative to the X), `adapters`, and `domoticz` (with its "Stekkers" header button; sim switch `SIM_HW_SOCKET=1` configures one
      HomeWizard socket so the button shows). `ui_page.c` is in
      `APP_SRC`. Toon 1 binary 3,243,200 bytes before and after (the file grows in 4 KB steps; the 12 screens lost
      about as much code as `ui_page.c` added). Look changes: the title sits about 4 px lower (centred on the X row);
      the X is the standard 70x50 / 60x46 at 12 px from the edge (adapters, meteradapters, zwave, stats were 68-74 wide,
      16 px in; the waste and calendar overlays were 76x56); no border on the X in light mode (vent_advanced, waste,
      calendar had one); `vent_advanced` status line 4 px lower and in line with the title.
- [x] Wave 2 onto `ui_page` (13 Dec, simulator sheets on both devices, dark and light): the centred-title screens
      (`chart_24h` and the templogger, `crypto`, `crypto_picker`, `ha_picker`, `efanlamp`) now title left; `hue`, `wifi`,
      `marketplace`, `forecast` (no title: the radar fills the top left), `weather14`, `schedule` (title now
      "Weekschema", like the thermostat button and the settings tile), `prices`, `ble`, `vent_remote`,
      `heater_advanced`, `switch_schedule` (its editor and device picker are `UI_PAGE_OVERLAY` pages, Opslaan in the
      editor header), and `thermostat` (the clock is the title, the date the subtitle, Weekschema a header button).
      The news reader and the messages page ("Inbox", now "Berichten", with an X instead of "Sluit") are
      `UI_PAGE_OVERLAY` pages; the sim renders them as `news` and `inbox`.
      Status lines became the page subtitle (hue, heater, efanlamp, vent_remote). The X is top right everywhere
      (wifi, crypto_picker, ha_picker, vent_remote had it top left). `ui_page`: keeps a copy of the full title (a
      LONG_DOT label holds the cut text, so a later refit measured "..." and shrank the title), and
      `ui_page_set_title()` for titles that change. Toon 1 binary 3,304,756 -> 3,296,564 bytes.
- [x] Settings windows (`modal_open`, 27 of them) are `ui_page` overlays (13 Dec): the same header as every
      page (70 high, title left, the standard X); the page background (`THEME_BG`) instead of the old
      0x16243a / white panel. Callers are unchanged (content from y = 70, same column). The sim renders each
      as `win_<name>` (`SIM_WINDOWS=1` adds them to `all`); layout checker findings the same as before
      (4 on Toon 1, 0 on Toon 2). Toon 1 binary unchanged.
- [ ] Popup variant (home selector, dim layout chooser), then the rest: settings,
      clock_studio, dim_layout_editor, tile_flows.
      Each with an OLD/NEW sheet.

### Phase 2b: font step D (16 px) - DONE, merged (`4bd30fa`)
D = B plus `LV_FONT_MONTSERRAT_16 1` and, on Toon 1 only (`DISP_HOR < DESIGN_HOR`), `px >= 12` maps to 16 px and `px >= 10` to 14 px. Toon 2 is unchanged.
Change `disp_font()` (design >= 13 maps to 14 px on Toon 1) together with the fixes in
"Findings for B". Do it as its own PR with before/after sheets of every changed screen
(26 of 38 change).

### Phase 3: blocks (the `wxblock` pattern)
Candidates (confirm by counting repeats): card, section header, list row, toggle row,
slider row, value tile (big number, unit, caption), button/chip, tile header.
API like wxblock: `create(parent, x, y, w, h, variant, flags)`, `set(data)`,
size-driven variants (compact, normal, large), a stated minimum size, compare-before-set.
Layout from `(w, h)` once, with flex; no re-layout per tick. One block type per PR.

### Phase 4: block test gallery (`blockgrid`)
For each block: sizes (minimum up to 6x3, odd shapes) x data (empty, zero, normal, max,
too long, UTF-8 `e` with diaeresis, degree, micro, error) x NL/EN x dark/light x Toon 1/2.
Run the checker on every cell. A finding means: shrink, wrap, hide secondary text, or
raise the minimum size. Never clip silently.

### Phase 5: spacing and colour sweep
Raw numbers to the scale, raw hex to theme colours. `screen_dim_grid.c` and
`screen_home.c` light mode. `screen_home.c` and `screen_settings.c` last, in small PRs.

### Phase 6: guard rails
CI grep: no own close button, no raw `lv_color_hex(0x...)` in `screen_*.c` outside an
allow-list. Checker allow-list only shrinks. Update `.kiro/steering/freetoon.md`.

## Rules for every PR
- One branch, one worktree, one squashed commit, `Co-authored-by: Kiro <noreply@kiro.dev>`
  (GitHub fork). Do not push or commit until asked.
- Codemod commits show no pixel change; design commits come with an OLD/NEW sheet.
- Record in the PR text: binary size delta, idle redraw budget, soak result, checker findings.
- ALWAYS build and check BOTH devices before a PR, not only Toon 1:
  1. Toon 1 and Toon 2 ARM builds + `abi-check` (CI does both; locally Toon 1 with
     `docker-build-toon1.sh`).
  2. Toon 1 and Toon 2 simulators (`TARGET=sim1` and `TARGET=sim`), then run the layout checker on
     both: `sh scripts/ui_check_matrix.sh <binary>` (NL/EN x dark/light). It must report 0 findings
     that are not in `scripts/ui_check_allow.txt`. A new finding is fixed, or explained in the PR text.
  3. Look at the sheets (OLD left, NEW right) of every changed screen on both devices for overlap,
     cut-off text and tight buttons. The font step changed three Toon 2 screens too, and a checker
     run on Toon 2 found two more issues that Toon 1 did not show.
- Test on Toon 1 first (smallest, slowest). Say honestly that only the sim was checked.
- Behaviour stays the same while the look changes (except the agreed X rule).

## Findings for B (body 14 px on Toon 1)
Checker run on all 38 screens with default mock data, A = today, B = body 14 px.
Only B adds these (A has 13 findings, B has 23; the 4 dim/dim_grid items in both are
recolor-label false positives, the rest exist today):

| Screen | Kind | Text | What is wrong |
|---|---|---|---|
| settings | TRUNC | "een master-Toon…" (Clientmodus) | tile caption cut |
| settings | TRUNC | "tegelindeling…" (Indeling) | tile caption cut |
| settings | TRUNC | "grote meldingen va…" (Meldingen) | tile caption cut |
| settings | TRUNC | "bridge koppelen &…" | tile caption cut |
| settings | TRUNC | "wijzigingen…", "weekschema…", "30 s…" | tile captions cut |
| settings | TRUNC | "voorverwarmen,…", "ingebouwde…" | tile captions cut |
| wifi | OVERLAP | help text "Tik op Scan om netwerken ... WPS wordt niet ondersteund" | wraps to two lines and runs over the next line |

Seen by eye, not found by the checker (tight but not overlapping):
- stats: the "Tarieven" label and the two tariff buttons nearly touch.
- vent_adv: rows are readable, about one row fewer visible.

Not yet covered (default mock data hides them): lists with real data, wifi network list,
long Homey/Hue/HA names, popups (settings sub-pages), tiles at 1x1 to 6x3, English strings,
light mode. The data matrix in phase 0 closes this gap.

Fix options per item: shorter caption text (NL and EN), two-line caption area, caption
12 px for tile subtitles, or wider tile. Decide per item in the font-step PR.

## Risks
- Touches almost every screen; mitigated by small PRs and sheets.
- `screen_home.c` (6.5k lines) and `screen_settings.c` (7.8k lines) are the hardest.
- The checker measures text boxes, not ink. It may miss visual crowding (stats) and
  flag false positives (recolor labels, intentional overlays). Use an opt-out flag for
  intended overlays and keep the allow-list in git.
- Real device not tested; fonts and touch feel may differ.

## Open questions
- Enable Montserrat 16 px (ladder 12/14/16/18)? Needs a flash/size check on Toon 1.
- Popup frame: same header as pages, or a lighter one?
- Are the 2 blank screens in the sim (`layout`, `dim_layout`) a sim issue only?

## Font variants tested on Toon 1 (simulator, 7 Dec 2026)
| | Caption (design 11-12) | Body (13-15) | Label (16-20) | Title (21-24) |
|---|---|---|---|---|
| A today | 12 | 12 | 12 / 14 | 18 |
| B | 12 | 14 | 14 | 18 |
| D (16 px step) | 12 | 14 | 16 | 18 |

- Binary: enabling Montserrat 16 adds 16,384 bytes to `toonui-toon1` (3,021,180 to 3,037,564 bytes, +0.54%), abi-check passes.
  Unused font data costs no CPU. Speed was not measured on a real Toon.
- Checker (`SIM_CHECK=1`, 38 screens, default mock data): A 13 findings, B 23, D 23. D adds nothing on top of B;
  the extra B/D findings are the settings tile captions and the wifi help text (see "Findings for B").
- B and D differ on 28 of 38 screens (buttons, tabs, row titles and group headers become 16 px). By eye on
  stats and devices: D gives a clear body / label step that B lacks; nothing overlaps.
- Not yet checked for D: English strings, light mode, real data (long names), popups.

## Font step D: result (7 Dec 2026)
Commit `fbc8909` on `font-step-d`, merged as `4bd30fa` on `main` (one squashed commit, 9 files, +39/-16).
Includes the fixes the larger text needed (settings captions stay 12 px on Toon 1, wifi list
below the help text, "Geavanceerd" buttons grow with their text, devices cover buttons 58 px,
forecast tabs 12 px on Toon 1, temperature log date markers lower, English caption shortened).

Checked on the committed tree (clean export, simulator unless noted):
| Check | Result |
|---|---|
| Toon 1 ARM build + abi-check | OK, nothing newer than GLIBC_2.21; 3,037,564 bytes (+16,384, +0.54%) |
| Settings keys (loaded = saved) | OK, 221 keys |
| ASan soak, 30 rounds | OK, stable (screens=5, timers=12) |
| Idle redraw budget, Toon 2 | home 0.00, dim 0.22, dimgrid 0.15, thermostat 0.00 (budget 0.05 / 0.50) |
| Idle redraw budget, Toon 1 | home 0.00, dim 0.24, dimgrid 0.18, thermostat 0.00 |
| Unit tests | homey parser, solar 25/25, schedule 39/39 |
| Toon 2 vs main, 38 screens | fonts unchanged; 3 screens differ in geometry only: devices (cover buttons 6 px wider), thermostat ("Geavanceerd" button a few px wider), templogger (date markers lower) |
| Layout checker, Toon 1, NL/EN, dark/light | 2 findings left (dim, dim_grid: text box of "20.0" overlaps "Thuis: 19.5" by 4 px, digits do not touch; same as main) |

Not checked: a real Toon 1 or Toon 2; the Toon 2 ARM build (needs the Linaro toolchain; CI does it);
long real data (names), popups, light mode contrast.

Known leftovers (not from this change): doubled help text (wifi, domoticz, zwave), vent_remote slider
knob cut at the left edge, English date on the thermostat in a Dutch UI, schedule bottom buttons
(only cut because the list scrolls).

Option not chosen: reword the Settings captions at 14 px (shorter NL/EN text, 0 findings).
Sheets: `/Users/heinjan/.kiro/crew/workspace/toon1/sheets-font-d/` (28 screens), `sheets-font-d-fixes/`,
`sheets-settings-captions/`.

## Next
1. Font step PR is merged; its two lines are gone from `scripts/ui_check_allow.txt`.
2. Put the checker (`ui_check.c`, `SIM_CHECK`, `SIM_LANG`, `SIM_LIGHT`, `ui_check_matrix.sh`) and these docs on their own branch.
3. Phase 0 rest: screen registry, soak over all screens, `sim_sheets.py` into `scripts/`,
   and the CI step for `ui_check_matrix.sh` (the allow-list is done, so CI can start green).
4. Phase 1 and 2: tokens and the page frame.
