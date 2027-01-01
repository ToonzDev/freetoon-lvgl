# Settings screens: plan and status (23 Dec 2026)

Goal: every Settings window on `ui_form` (blocks, label above the field, the full width, no scrolling on a Toon 1),
with the patterns of [STYLEGUIDE.md](STYLEGUIDE.md) section 9. Mockups first (`~/.kiro/crew/workspace/freetoon-mockups`), then build.
What was built and how is in the merged PRs; this file keeps the state and what is left.

## Rules for every PR
- Mockups before code; before/after screenshots on Toon 1 and Toon 2, NL and EN.
- Integer maths only; no new fonts; every label in NL and EN.
- Settings keys and saved values stay the same (no migration); a new key goes at the end of the struct (plugin ABI).
- Every new or changed `ui_form` part: in the gallery `win_formgrid`, in the STYLEGUIDE table and in `formstest`.
- Tests: the sim tests below pass, a Toon 1 binary (Bootlin) with `abi-check`.

## Status per step
| Step | Screens | State |
|---|---|---|
| 1 Header switch | Animaties, Agenda, Clientmodus, Domoticz, HA, Homey, Hue, MQTT, Telegram, Vent Homey, Pincode, Meldingen, Geluid, VNC | done |
| 2 Form parts | `ui_form.c/.h` and the gallery `win_formgrid` | done; grows per screen |
| 3 Forms | MQTT, Domoticz, Homey, Hue, Webtoegang, Pincode, Clientmodus, Ketel via Toon, OT Bridge, HA | done |
| 4 Tabs and blocks | Scherm, Agenda, Afval | done |
| | Home Assistant (other tabs), Verwarming (Telegram: done 30 Dec 2026) | open |
| 5 Small screens | Voorkeuren, Geluid, Meldingen, Weer, Stijl en systeem, Vent Homey | done |
| | Nieuwslezer (30 Dec 2026, PR #163) | done |
| | Tegelinhoud: part of the layout editor now (1 Jan 2027, backlog 155) | done |
| | Animaties (still own layout) | open |
| 6 Full screens | WiFi, WiFi delen, Gastnetwerk instellen | done (PR #134) |
| | Z-Wave, Bluetooth (mockups round 40), Marktplaats, layout editors | open |
| 7 Docs | README screenshots | open |

Decided: no header switch on Afval, Weer (their switches only cover the dim screen), Webtoegang, Nieuwslezer, Verwarming,
OT Bridge, Stijl en systeem, Voorkeuren. WiFi has a condition word on its tile, not aan/uit.

## Open points
- **Z-Wave / Bluetooth**: header switch "Inschakelen" (Z-Wave: "Bediening aan" becomes it, the list stays visible and
  greyed; Bluetooth: replaces "Luisteren"), aan/uit on their Settings tiles. Bluetooth still has two drop-downs.
- **Drop-downs left** (STYLEGUIDE buttons rule 9): `screen_ble.c` (2), `tile_content.c` (what a tile shows: a long list).
- **Old 860 px column**: windows not on `ui_form` yet (Animaties) get the full width
  when rebuilt. Same margin left and right in every window.
- **Scrolling allowed for now** (`k_scroll_ok` in `sim.c`): Weer, MQTT (topic ticks), and on purpose
  formgrid, Webtoegang, OT Bridge. Off the list when rebuilt.
- **Ketel via Toon**: a header switch instead of "empty IP = off"; the field "IP van de kamer-Toon" required on ReToon only
  (`platform_is_retoon()`), optional otherwise. Check on a ReToon and a FreeToon boiler Toon first.
- **Integraties**: done (23 Dec 2026): five tabs, one source by buttons with its status in the block, kWh meters and sockets as lists with all their places (STYLEGUIDE 9.3 and 9.5).
- **OT Bridge**: the test result lines in plain words (what was tested, OK or not, what to do).
- **Domoticz**: the long help text shorter, in a block or behind a "?".
- **MQTT**: the topic ticks get a heading ("Topics om te volgen") and a line on what they are (default: the parcel tracker
  `home/packages/*`), or their own block.
- **Home Assistant**: more than three trackers needs new keys and changes in settings, `ha_state.loc_*`, the web page and the
  stock home tile.
- **Klok Studio**: its own tile in the Apps group (window with tabs Thuistegel / Dimscherm, STYLEGUIDE section 10; done 2 Jan 2027).
- **Energy**: feed-in (negative power) as a filled bar in one colour, "Terug 1200 W", same square-root scale, also on the vertical
  bar and the Tegel-stijl Stroom tile. Decide if "Zon nu" uses the solar array size.
- **Tegelindeling, Inhoud**: the dim Integratie block may rotate (`dim_integ_update()` needs the built-in contents as a shared text helper);
  more than one Integratie block on the dim screen; pause per tile with a pause sign; weather icon in "Weer nu"; check that
  Marktplaats is easy to find from Settings. Swapping the big one-of-a-kind tiles is not planned.
- **WiFi**: test a real guest network and the fixed build on a Toon 1; Toon 2 and ReToon not tested.

## Sim tests (in CI)
`formstest`, `settingstest`, `wintest`, `layouttest`, `closetest` (the X always closes), `noscrolltest`, `taptest` (greyed controls
take no tap), `keytest` (every field gets a working keyboard), `logtest` (no LVGL warnings), `savetest` (a restart brings every
value back), `scripts/time_edges.sh`, `scripts/net_broken.sh`.
Ideas not built: screenshot compare in CI, memory per window after many opens, fast and double taps, a video on a failure.

## Z-Wave (full screen, 23 Dec 2026)
Built: two tabs, Apparaten and Netwerk. No lock any more (the old "Bediening aan" switch is gone; `settings.enable_zwave` stays in
the struct for the plugin ABI and nothing reads it). Every action has a popup: Nieuw apparaat, Repeater koppelen, Verwijderen
(ask, wait for the button on the device, then force), Verbinding verbeteren, Verbinding testen. Aan/Uit are two buttons. The
meter adapter has "Meetadapters" instead of a bin. Repeaters are remembered by uuid in `toonui_zwave_repeaters.cfg` (the driver
gives no type for them); a repeater linked before this version shows under Apparaten until it is linked again.
Sim test: `toonui-sim zwavetest` (in CI). Screens for pictures: `zwave_dlg` with `SIM_ZW_TAB` and `SIM_ZW_DLG`.
Open: the unpair result names the device that was unpaired, which can be another one than the one asked for (the Toon removes
what is pressed); not tried on a real Toon.
