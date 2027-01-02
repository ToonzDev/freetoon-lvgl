# FreeToon Backlog

## Completed / In Testing

### 1. Marketplace Catalog Dynamic Refresh & Rebuild (Implemented)
- **Status**: Fixed in current working build.
- **Implemented Fixes**:
  - Re-fetch catalog on every Marketplace screen entry (`start_catalog_fetch()`).
  - Added timestamp query parameter (`?t=<timestamp>`) to bypass GitHub CDN 5-minute HTTP cache.
  - Added explicit Refresh button (`LV_SYMBOL_REFRESH`) in Marketplace header.
  - Rescan local installed integration manifests (`tile_slots_init()`).
  - Cleaned up refresh timer and reset entry change detector across screen navigation.
  - Enforce larger touch target for close ('X') and refresh buttons.
  - Automatically sort apps with an update available to the top of the Marketplace list.

### 2. Homescreen Swipe Left vs. Tile Click Discrimination (Implemented)
- **Status**: Fixed in current working build.
- **Implemented Fixes**:
  - Added `lv_indev_wait_release(indev)` inside `on_home_gesture()` on recognized horizontal swipes to cancel pending release/click dispatch on the pressed tile.
  - Added `tile_click_wrapper()` to check pointer gesture direction and displacement (`gesture_sum`, `scroll_sum` > 15px); any swipe drag completely suppresses tile click activation.

### 3. Page 2 Tile Slot 1 (Linksboven) Assignment Conflict (Implemented)
- **Status**: Fixed in current working build.
- **Implemented Fixes**:
  - `tile_slots_bind()` clears `settings.tile_rotate_enabled` when assigning a specific integration to `TILE_SLOT_P1_0`.
  - Auto-rotate background loop and tap handler in `screen_home.c` only run on slot 0 if slot 0 is unassigned (`!tile_slots_binding(TILE_SLOT_P1_0)`).

### 4. Dynamic Font Scaling for Long Titles on Page 2 Tiles (Implemented)
- **Status**: Fixed in current working build.
- **Implemented Fixes**:
  - `render_tile_slot()` and `render_meta_into()` inspect the character length of `m->latest_value`.
  - For values with `length > 15` (e.g. news headlines, Teletekst articles), the label enables multi-line text wrapping (`LV_LABEL_LONG_WRAP`) within the tile's content width and scales font dynamically to `SF(18)` or `SF(15)`. Short numeric values retain large bold fonts (`SF(28)` / `SF(48)`).

### 5. Layout Editor Close & Re-open Double Free Crash (Implemented)
- **Status**: Fixed in current working build.
- **Implemented Fixes**:
  - In `screen_layout_editor.c`, `on_cancel()` and `screen_layout_editor_show()` now properly reset all dangling pointers (`rects[]`, `size_btns[]`, `theme_btn`, `page_btn`, `sel_lbl`) when the editor is closed, preventing use-after-free / double-free crashes when re-opening Indeling.

### 6. Buienradar Rain Forecast Graph & Multi-Timeframe Radar (Implemented)
- **Status**: Completed in Release 0.9.77.
- **Implemented Features**:
  - Integrated dedicated Buienradar rain background polling thread (`buienradar_rain.c`) fetching 3-hour forecast (`RainHistoryForecast`) and 24-hour forecast (`Rain24Hour`).
  - Added homescreen tile `LT_RAINFALL` with toggle buttons (`[3u]`, `[24u]`), rainfall bars, and dynamic time markers.
  - Added ambient dim screen block `DB_RAINFALL` with black background (`#000000`), borderless floating chart, and time labels.
  - Added multi-timeframe view to detailed forecast screen (`screen_forecast.c`) with floating pill bar (`[ Radar ]`, `[ 3 uur ]`, `[ 24 uur ]`).
  - Added horizontal threshold divider lines and labels (*Zwaar*, *Matig*, *Licht*) matching Buienradar mobile app.
  - Implemented clean centered *"Geen neerslag verwacht"* display when dry, hiding chart and redundant top messages.
  - Added GPS coordinate configuration in Settings → Weer with automatic seeding from `buienradar.userSettings.json` or fallback.

### 7. Hourly Weather Forecast Screen, Clock Hour Labels & Layout Polish (Implemented)
- **Status**: Completed in Release 0.9.78.
- **Implemented Features & Fixes**:
  - **Detailed 24-Hour Weather Forecast Screen (`screen_weather_hourly.c`)**:
    - Clickable 5-day forecast cards on the weather screen (`screen_forecast.c`) opening an hourly breakdown for any selected day.
    - Full 24-hour vertical scrollable list with auto-scroll to the current hour on today's view.
    - Shows hourly time, weather icon, temperature, feel temperature, rain probability & rainfall (mm), Beaufort wind force, and rotated wind direction arrow.
    - Integrated day switcher buttons (`<` and `>`) sized identically to the close button (`X`) and placed snug around the title block.
    - High-contrast warm amber temperature text in light mode for excellent legibility.
  - **24-Hour Rain Chart Clock Labels**:
    - Replaced relative time labels (`+6u`, `+12u`, etc.) with actual forecast hour numbers (`10`, `16`, `22`, etc.) on both the homescreen rain tile and the big forecast screen.
  - **Homescreen Rain Tile Proportions & Margins**:
    - Kept header *"Neerslag"* title next to `[3u]` and `[24u]` toggle buttons.
    - Dropped summary subtitle line on compact tiles (e.g. 3x2).
    - Capped graph height to 60px on compact tiles to avoid overlapping the header row.
    - Increased threshold label margin (44px) so *Zwaar*, *Matig*, and *Licht* sit cleanly inside tile padding without clipping.
  - **Dim Screen Program State & Setpoint Alignment**:
    - Horizontally centered the program state and target temperature row on the dim thermostat block (`DB_THERMO`).
    - Anchored flame/faucet icons below the centered label.
    - Automatically hide the *"Neerslag"* tile title when no rain is expected, leaving *"Geen neerslag verwacht"* centered.
  - **Forecast Screen Layout**:
    - Increased clearance above the rain chart to ensure no collision with the subtitle text.

### 8. Release 0.9.79: Classic Look Integrations, Dynamic Filtering & Auto Light Theme (Implemented)
- **Status**: Completed in Release 0.9.79.
- **Implemented Features**:
  - **Dynamic Integrations in Classic/Stock Theme (`screen_home_stock.c`)**:
    - Tile picker modal (`open_picker`) now lists all installed marketplace integrations (Sonos, Temperature Logger, NOS Teletekst, Domoticz, etc.) and enabled extra local tiles (Afval, Water P1).
    - Integrations render in native stock card style with matching Open Sans typography, dynamic title, live value, and subtitle.
    - Live values and subtitles update automatically every second from BoxTalk/REST state cache (and directly from `templogger` / `wastecollection`).
    - Tapping an integration tile opens its full native detail screen (`open_integration_by_id`).
    - Dynamic layout persistence in `settings.stock_tiles` preserves integration IDs seamlessly.
  - **Dynamic Tile Filtering**:
    - `tile_is_available()` dynamically filters the picker so disabled services (Ventilation, Calendar, Trackers, Solar, Fan+Lamp) are hidden.
    - Default layout slots are sanitized so disabled hardware does not appear as dead tiles.
  - **Auto Light Theme for Classic Look**:
    - Switching to Classic Toon look in *Instellingen → Scherm* automatically enables the Light Theme (`settings.home_light_mode = 1`) and live updates the UI and switches.
  - **Carousel Arrow Wrap-Around**:
    - Pressing right arrow on page 4 wraps to page 1; pressing left arrow on page 1 wraps to page 4.
  - **Marketplace Auto-Restart**:
    - Successfully updating a plugin in the Marketplace automatically triggers `ui_request_restart()` to reload fresh `.so` libraries.
  - **Tmpfs Hygiene & Cleanup**:
    - Auto-purge of stale `/tmp/freetoon.*` update folders and consolidated Domoticz cookie jar (`/var/volatile/tmp/.dz_cookies`).

### 9. Release 0.9.80: Vertical Usage Bars, Preset Black Screen & UI Polish (Implemented)
- **Status**: Completed in Release 0.9.80.
- **Implemented Features**:
  - **Vertical Segmented Usage Bars (`dim_bars_vertical`)**:
    - New toggle switch in *Instellingen → Scherm*: *"Balken: verticaal (klassieke Toon-stijl)"*.
    - Replaces continuous/horizontal energy and gas bars with 12-segment vertical bars inspired by the classic Toon look (bottom 7 green, top 5 amber/yellow, unlit dark grey).
    - Fully supported in both standard standby screen (`screen_dim.c`) and custom dim grid (`screen_dim_grid.c`).
  - **Black Standby Screen on Slapen & Weg Presets**:
    - Optional setting (*"Zwart scherm bij Slapen/Weg"*) that blanks the dim screen completely when the heating program is in *Slapen* or *Weg* preset, matching stock Eneco GUI behavior.
    - Automatically wakes up on screen touch or whenever the program state changes.
  - **Classic Look Home Screen Alignment**:
    - Shifted carousel `G_X0` to 64 and refined the collapsible Devices/HA handle in `screen_home_stock.c` to prevent any overlap with the left tiles on both Toon 1 and Toon 2.
  - **Auto-Rotate Modal Layout Fix**:
    - Resolved collision in *Tegel automatisch wisselen* where the *Toepassen* button overlapped the marketplace notice and checkbox list.
    - Checkbox list now dynamically sizes and clips neatly within view.
  - **Z-Wave Rename Keyboard Fix**:
    - Decoupled the virtual keyboard from the rename card in `screen_zwave.c`, placing the card at the top and the full keyboard at the bottom so the device name input field is never obstructed during typing.

### 10. Release 0.9.81: Solar Integration, Vertical 1-Col Bars, Master Schedule Sync & Appliances Cleanup (Implemented)
- **Status**: Completed in Release 0.9.81.
- **Implemented Features**:
  - **Solar Return Metrics Tab in Energy Statistics Screen (`screen_stats.c`)**:
    - Added dedicated *Zon* (Solar) tab alongside Elektriciteit, Gas, Water en CV bar.
    - Queries DSMR smart meter return registers (`elec_flow_prod`, `elec_quantity_nt_prod`, `elec_quantity_lt_prod`) with automatic summation of normal- and low-tariffs.
    - Built-in automatic fallback to `solar_flow` and `solar_quantity` for dedicated Toon Zon solar inverters.
    - Gracefully handles absent or empty solar RRD archives without errors or crashes.
  - **Dim Block Zon (`DB_SOLAR`) & 1-Column Vertical Bars**:
    - Added dedicated *Zon* block to custom dim layout grid (`screen_dim_grid.c`, `layout.c`, `layout.h`, `screen_dim_layout_editor.c`).
    - Allowed minimum width of 1 unit (`min_w = 1`) for energy, gas, and solar blocks when vertical bar mode (`dim_bars_vertical`) is enabled.
    - When 1-column wide, the value and measurement unit (e.g. `m³`, `W`) are stacked onto two rows with adjusted chart height so labels never truncate or clip outside tile bounds.
  - **Master Toon Heating Schedule Synchronization (`screen_schedule.c`)**:
    - Fixed schedule editing from a Client Toon to reliably update the Master Toon via XML payload (`updateThermostatSettings` and `setThermostatSettings` on `happ_thermstat`), ensuring persistence across master restarts.
  - **Obsolete Apparaten & NILM UI Removal**:
    - Removed redundant *Apparaten* tile from Instellingen (`screen_settings.c`).
    - Removed *Apparaten >* button from Energy Statistics (`screen_stats.c`).
    - Removed obsolete step-change timeline (`screen_energy_timeline.c`) and custom appliance naming screen (`screen_appliances.c`), freeing memory and simplifying UI.

### 11. Release 0.9.82: Auto-Dim Wake Fix, Screen Cleaning Fix, Tile Localization, HA/Z-Wave Modal Overlaps & Stats Euro Mode (Implemented)
- **Status**: Completed in Release 0.9.82.
- **Implemented Features & Fixes**:
  - **Auto-Dim Spontaneous Wake Fix (`screen_settings.c`)**:
    - Fixed an issue where the Toon would automatically wake from the dim standby screen every few minutes without user touch.
    - When the auto-home timer expired while dimmed, `screen_settings_close_modals()` was called, invoking `clean_finish()`.
    - `clean_finish()` previously marked user activity unconditionally (`ui_mark_activity()`), causing `ui_idle_tick()` to register pending wake and dismiss the dim screen.
    - Added an active check guard in `clean_finish()` (`if (!g_clean_overlay && !g_clean_tmr) return;`) to ensure inactive screen-cleaning logic never emits false activity wakeups.
  - **Screen Cleaning Stability on Toon 1 (`screen_settings.c`)**:
    - Completely decoupled cleaning overlay cleanup from UI timer callbacks to prevent access to deallocated objects on Toon 1.
  - **Energy Statistics: Euro Display Mode, Rates Editing & Gas Polish (`screen_stats.c`, `stats.c`, `settings.c`, `settings.h`, `client_link.c`)**:
    - Added toggle between physical units (*Verbruik*: kWh, m³) and financial cost (*Euro*: €) across Energy statistics tabs (Elektriciteit, Gas).
    - Added interactive modal dialogs on the left panel to configure electricity rate (€/kWh) and gas rate (€/m³).
    - Persisted `rate_elec_kwh`, `rate_gas_m3`, and `stats_show_euro` in `toonui.cfg`.
    - Extended LVGL Montserrat fonts with Euro (`€`) and superscript 3 (`³`) glyphs across all font sizes.
    - Displayed gas flow in m³/h instead of l/h in *Gas - Nu*.
    - Added hourly delta fallback in *Gas - Nu* for DSMR smart meters reporting NaN in 5-minute `gas_flow`.
    - Fixed bar rounding in *Gas - Dagen* by enforcing higher Y-scale for small values.
    - Defaulted stock Toon HTTP queries in client/slave mode to port 80.
  - **Tile Localization (`tile_metadata.c`)**:
    - Localized Weather integration tile title to Dutch *"Weer"* instead of English *"Weather"*.
  - **Modal Layout & Component Overlap Fixes**:
    - Fixed Home Assistant entity picker list overlapping the top close button (`screen_ha_settings.c`).
    - Fixed button overlap on Z-Wave rename device modal (`screen_zwave.c`).
    - Fixed field row overlap on Domoticz settings modal (Host row overlapping the *"Domoticz inschakelen"* row, `screen_settings.c`).
    - Fixed input field overlap with labels on OT Bridge settings modal (Gebruiker en Wachtwoord fields overlapping label text, `screen_settings.c`).
    - Fixed Agenda settings modal layout and theming on Toon 1 (consistent `SY()` coordinate scaling preventing *"Meldingen"* row from covering ICS buttons, and themed calendar feeds list for light/dark mode, `screen_settings.c`).

### 28. Homey Integration (Implemented)
- **Status**: Done: released in 1.0.17 (2026-11-22) and confirmed working by the requester on his Homey Pro. History: Requester has a Homey Pro (2023) -> local API key route confirmed (2026-11-10). Sample data received 2026-11-21 (devices + flows export, ~130 devices); not stored in the repo because it holds the requester's third-party passwords/API keys in device `settings`. Poller + parser built 2026-11-21 (homey.c, homey_parse.c, synthetic fixtures + `make test-homey`, ASan); real exports only in the git-ignored tests/local/. Control queue + setters built 2026-11-21 (non-blocking, coalesced, optimistic). Settings -> Homey modal built 2026-11-21 (address, masked API key, threaded "Save + test", live status). Web page http://<toon>:10081/homey built 2026-11-21 (behind the web login; key write-only; cross-site POSTs refused; a new address needs the key again so the stored key cannot be redirected). The Toon modal writes only fields edited there and follows web changes live. Devices hub (Apparaten) shows Homey devices by zone (merged with Hue/HA rooms by name) and manual flows, 2026-11-21: on/off (state with dim % or W), covers open/stop/close (up/idle/down, or position 1/0), scene/button + flow Start; locks left out on purpose; hub cap 96 -> 160 rows; names folded to the ASCII fonts (accents -> base letter, emoji dropped). Homey screen (hub chip "Homey", screen_homey.c) 2026-11-22: per zone, dim and position sliders, setpoint -/+ (0.5), sensor values (temp, humidity, power, energy, lux, contact, motion, smoke, water, battery), locks and garage doors read-only (garage doors also left out of the hub). Test against tests/homey_mock.py (synthetic, --bind 0.0.0.0 for a real Toon). Verlichting home tile 2026-11-22: the home button on the Homey screen puts a device on the tile (a third drops the oldest). Tile chooser 2026-11-22: long press on the Verlichting tile opens a list of every switchable light (Domoticz, HA, Homey, Z-Wave) with buttons 1/2; stored as settings tile_light1/2 ("dz:<idx>", "ha:<entity>", "hy:<id>", "zw:<uuid>", "" or "auto" = the old Domoticz T1/T2 + HA Home + Z-Wave rule, fixed on the first change). Domoticz T1/T2, the HA Home flag and the Homey home button write the same two slots (tile_lights.c). Remote page (:10081) Lampen card 2026-11-22: Homey on/off devices (state "hy_devs", max 40, pins first; POST /api/homey/toggle only for listed switchable ids). Locks and garage doors are refused in the setters themselves (homey_read_only), not just hidden in the UI.
- **Findings from the sample (2026-11-21)**:
  - Devices: object keyed by id; per device `name`, `zone` (uuid only: names need `GET manager/zones/zone/`), `class`, `virtualClass`, `capabilities[]`, `capabilitiesObj{cap:{value,units,setable,getable,min,max,decimals,values[]}}`, `available`, `ready`, `unavailableMessage`.
  - Classify by `virtualClass` first: many lights are `class:"socket"` + `virtualClass:"light"` (KaKu, Fibaro, Zigbee strips); also `virtualClass` fan / coffeemachine.
  - Unavailable devices (`available:false`, "App Unavailable" / Tuya "subscription expired") come with `capabilitiesObj:{}` and `settingsObj:null`: show greyed or skip, never crash on missing objects.
  - Controls seen: `onoff`, `dim` (0..1), `light_temperature`/`light_hue`/`light_saturation` (0..1), `windowcoverings_state` enum up/idle/down (Somfy RTS + group devices, no position), `windowcoverings_set` 0..1 (curtain/Tuya blind), `play_scene` and `button` (momentary, `getable:false`), `locked` (Nuki), `target_temperature`.
  - Sensors worth tiles: `measure_temperature`, `measure_humidity`, `measure_power`, `meter_power`, `alarm_contact`, `alarm_motion`, `measure_battery`/`alarm_battery`.
  - 433 MHz devices (KaKu, Somfy) report assumed state only; remotes have `capabilities:[]` (skip).
  - The requester's Homey also controls this Toon via the "Toon Water" app (`nl.toonwater.toonwater`, thermostat + water meter, polls the Toon's local IP; flows set `temperature_state` home/sleep and mirror `target_temperature` to an airco). Hide that device from FreeToon's Homey list (it is the Toon itself), and keep the stock local endpoints it uses working.
  - Flows export holds only standard flows (`manager/flow/flow/`); advanced flows referenced by other flows need `manager/flow/advancedflow/`. Good trigger candidates: flows with `trigger.id == "homey:manager:flow:programmatic_trigger"`. The "Start a flow" ACTION card uses the same id, so advanced flows must check the card type too.
  - Payload is large (full device list several hundred kB): stream/parse into a compact table, keep only id/name/zone/class/caps/values; never keep `settings`.
- **Description**:
  - Add Athom Homey as a smart-home source next to Home Assistant and Domoticz: show and switch Homey devices (lights, plugs, blinds) and read sensors on FreeToon tiles.
- **Decisions (2026-11-10)**:
  - Built into toonui (like Domoticz/HA), not a Marketplace app: Settings -> Homey (IP + API key), devices on the Lights screen, home tile switches.
  - First version: switch lights/plugs (on/off + dim), blinds/covers (open/close/position), sensor values on tiles, trigger Flows.
  - Target the Homey Pro (2023) local Web API with an API key. Older Homey Pro / Homey Bridge need Athom cloud OAuth — only if the requester has one of those.
- **API plan (Homey Pro 2023, local)**: `Authorization: Bearer <API key>` against `http://<homey>/api/`:
  - devices: `GET manager/devices/device/` (class, capabilities, capabilitiesObj values/units, zone); control: `PUT manager/devices/device/<id>/capability/<cap>` `{"value": ...}` (onoff, dim 0..1, windowcoverings_state / windowcoverings_set).
  - flows: `GET manager/flow/flow/` + `manager/flow/advancedflow/`; trigger: `POST .../<id>/trigger`.
  - zones for grouping: `GET manager/zones/zone/`. Poll (~5 s); Homey's realtime API is socket.io, not worth it for v1.
  - API key scopes needed: device read + control, flow start.
  - Build/test against real JSON from the requester first (device list can be large; parser must be robust).
- **Investigation Points**:
  - **API**: Homey Pro exposes a local Web API (`http://<homey>/api/...`, bearer token / API key from the Homey developer tools); Homey Bridge/cloud-only setups need the cloud API. Decide which to support first.
  - **Reuse**: Follow the Domoticz/HA pattern (`domoticz.c`, `homeassistant.c`): poller thread, device list picker, tile binding. TLS-verified fetches (Toon CA bundle is kept current via tsc).
  - **Events**: Check whether Homey can push state changes (websocket / Flow webhook to the PWA server) instead of polling.

---

## Open / Backlog

### 13. Settings Cleanup: Remove Redundant Options from 'Scherm'
- **Status**: Implemented.
- **Description**:
  - Clean up and streamline `Instellingen -> Scherm` (`screen_settings.c`) by removing obsolete/redundant configuration rows:
    1. **Taal (Language selection)**: Remove toggle; streamline default UI language.
    2. **Licht thema: grote waarde = binnentemp**: Hardcode to 1 (`settings.stock_big_indoor = 1`) and remove the row.
    3. **Maanstand op kloktegel**: Obsolete feature on modern clock tile; remove switch and associated row.

### 14. Waste Tile on Dim Screen: Category Name Abbreviations
- **Status**: Implemented (Dim Screen).
- **Description**:
  - On the standby/dim screen waste tile (`DB_WASTE` in `screen_dim.c` / `screen_dim_grid.c` / `wastecollection.c`), shorten long category names for better fit and legibility:
    - *"GFT"* instead of *"Groente/Fruit/Tuinafval"*.
    - *"PMD"* instead of *"Plastic/Metaal/Drankpakken"*.

### 15. Dim Screen Transition Over Detail / Modal Screens
- **Status**: Implemented.
- **Description**:
  - When detail/settings modals (`lv_layer_top()`) are open, the dim screen now cleanly covers them by hiding the top layer while dimmed, and restoring it on wake (or closing it when auto-home expires). Doorbell alerts remain on `lv_layer_sys()` so they always appear over the dim screen with full brightness.

### 16. Dim Screen Waste Tile: Dynamic Category Icon
- **Status**: Implemented (Dim Screen).
- **Description**:
  - On the Dim screen, the next upcoming waste collection date now displays the category-specific waste icon (e.g. leaf for GFT, milk carton for PMD, newspaper for paper, bin for residual) rendered in crisp 80x80 white.

### 17. Thermostat Home Tile: Preset Buttons Should Resume Program Mode from Manual
- **Status**: Implemented.
- **Description**:
  - When the thermostat is in Manual mode and the user taps one of the preset buttons (Comfort, Thuis, Slapen, Weg) on the homescreen tile, the thermostat should activate Program mode (`PROG_TEMPOVERRIDE` or `PROG_BASE`) with that preset, rather than staying in Manual mode.

### 18. Vertical Meter Bars on Dim Screen: Value Text Below Bar
- **Status**: Implemented.
- **Description**:
  - When vertical segmented usage bars (`dim_bars_vertical`) are selected on the dim screen, position the reading / unit text underneath the bar rather than beside it to optimize horizontal space.

### 19. Calendar Tile Layout & Background Consistency Across Tile Slots
- **Status**: Implemented.
- **Description**:
  - If the Agenda/Calendar function is assigned to a different slot (such as the ventilation or family tile), the background color and layout differ from the dedicated Agenda tile. Standardize them so all calendar representations use the preferred native Agenda tile style.

### 20. Temporary Setpoint Override Alignment Across Dim, Tile, and Full Thermostat Screen
- **Status**: Implemented.
- **Description**:
  - When the thermostat is in Program mode and the user adjusts the setpoint temperature on the homescreen tile (+/-), the dim screen switches its label to "Handmatig" while the homescreen tile and big thermostat screen stay in Program mode.
  - Align behavior so that a setpoint change is treated as a temporary override in Program mode (holding the new setpoint until the next scheduled program switch), consistently reflected across all screens.

### 21. Big Thermostat Screen: BoxTalk Debug Banner Cleanup
- **Status**: Implemented.
- **Description**:
  - The big thermostat screen currently displays `"BoxTalk OK msg=xxx"`.
  - Hide this debug status during normal operation, only surfacing an alert if communication fails (or routing connectivity warnings to the Inbox).

### 22. Animation Overlay Engine (Oepi-Loepi QML Animation App Port)
- **Status**: Implemented.
- **Description**:
  - Full native LVGL animation overlay engine (`anim_overlay.c` / `anim_overlay.h`) running on `lv_layer_sys()`, inspired by the rooted Toon Animation app by Oepi-Loepi.
  - Click-transparent overlay where touches pass straight through to whatever screen, modal, or tile is underneath (`LV_OBJ_FLAG_CLICKABLE` cleared).
  - Lightweight, high-performance particle engine with zero heap allocations during the tick loop (24-particle object pool, ~1-2 ms per frame on Toon 1 ARM9).
  - Supported animation effects:
    - **Feest** (`balloons`): Realistic teardrop balloons with tapered neck, flared tied knot, dangling wavy ribbon string, and 3D specular curved gloss highlight (`icon_anim_balloon.h`, restored 54x84 full size), floating upwards with natural sine sway. Particle count balanced by 1/3 reduction (16 in burst mode, 8 in continuous 24h mode).
    - **Confetti** (`confetti`): Festive colored strips fluttering downwards with a 3D tumble flip effect.
    - **Sneeuw** (`snow`): Realistische 6-puntige kristallijne sneeuwvlokken (`icon_anim_snowflake.h`, 64x64) met dendrieten, diamantvormige tips, centrale hexagoon en een langzame dwarrelende rotatie tijdens het vallen.
    - **Vuurwerk** (`fireworks`): Rockets climb on a slant and burst as a ring, heart, star or falling rain in two colours; square sparks shrink in three steps and glitter, in volleys of 1-4 rockets every 2-6 s (`anim_fw.inc`). One canvas object draws every spark and marks only what changed.
    - **Herfstbladeren** (`leaves`): Realistisch Canadees esdoornblad (sugar maple, Acer saccharum, `icon_anim_leaf.h`, 64x64) met 5 karakteristieke scherpe lobben, diepe U-vormige insnijdingen (sinuses), gekromde bladsteel en delicate handvormige nervenstructuur (palmate venation). Vliegt en dwarrelt met een natuurlijke aerodynamische wiebeling begrensd op maximaal ±35° (strikt binnen ±45°).
    - **Hartjes** (`hearts`): Rijk gevulde 64x64 Valentijnshart asset (`icon_anim_heart.h`, ~55x50px body), 100% frontaal zichtbaar zonder rotatie omklap, met een subtiele zweeftilt begrensd op maximaal ±22° (ruim binnen ±45°), gecentreerd draaipunt (32, 32) en herkleurd in levendige robijn- en rozetinten.
    - **Sinterklaas** (`sint`): Feestelijke ingepakte pakjes met deksel, lint en strik (`icon_anim_present.h`, 64x64) vallend uit de lucht met een zachte slingerbeweging, geïnspireerd op de originele rooted Toon `Present.qml` animatie.
    - **Kerst** (`christmas`): Een sfeervolle combinatie van dwarrelende 6-puntige kristallijne sneeuwvlokken en feestelijke kerstcadeaus.
    - **LVGL 8 Software Transform Renderer Fix**: Opgelost dat LVGL 8 in `lv_draw_sw_transform.c` en `lv_draw_img.c` getransformeerde (geroteerde of ingezoomde) `LV_IMG_CF_ALPHA_8BIT` alpha maskers niet tekende (afgekapt naar 0 pixels door ontbrekende case in de software transform pipeline). Volledige alpha-masker transformatie met recoloring en anti-aliasing direct in het LVGL tekencircuit geïmplementeerd.
  - Multi-source triggers:
    1. **Agenda app (verjaardagen)**: When calendar events refresh in `calendar.c`, any event matching birthday terms (*"jarig"*, *"verjaardag"*, *"birthday"*, *"bday"*, *"gefeliciteerd"*, *"feest"*) automatically launches continuous 24h celebratory balloons throughout the birthday. Animations pause/hide during screen dimming to preserve zero CPU overhead and quiet sleep, resuming immediately upon wake.
    2. **Seizoensauto-triggers**: Built-in date checker for Sinterklaas (5 dec: `sint` cadeautjes), Kerst (24-26 dec: `christmas`), Winter (1-5 jan: `snow`), Oud & Nieuw (31 dec 18:00 - 1 jan 06:00: `fireworks`), en Valentijnsdag (14 feb: `hearts`).
    3. **Remote API & Socket triggers**: Callable via HTTP `POST /api/animation` (of `GET /api/animation?effect=balloons`), en via het `ui_cmd` socket (`anim <effect>`, `anim stop`).
    4. **Instellingen modal**: Nieuwe tegel *"Animaties"* in *Instellingen* met toggles voor verjaardagen, seizoenen, dimstand, en directe handmatige startknoppen voor alle effecten (Ballonnen, Confetti, Sneeuw, Vuurwerk, Herfst, Hartjes, Sint, Kerst, Stop). Handmatig gestarte animaties lopen tot het einde van de dag (automatische middernacht-stop) of tot de 'Stop'-knop wordt ingedrukt.

### 23. Release 1.0.0: Animation Engine, Neerslag & Dim Polish, Thermostat Manual Presets, Stats Bar Tooltips & Afval Venster (Milestone Release)
- **Status**: Completed in Release 1.0.0.
- **Implemented Features & Highlights**:
  - **Animation Overlay Engine (Oepi-Loepi QML Port)**:
    - Native LVGL particle overlay engine running click-transparently on `lv_layer_sys()` with zero heap allocations during the tick loop.
    - Complete suite of animations: 3D realistic Balloons, Confetti, Crystalline 6-point Snowflakes, Fireworks, realistic Sugar Maple Leaves with palmate veins, Valentine Hearts, Sinterklaas Presents, and Christmas Snow/Present blend.
    - Built-in LVGL software transform engine fix for `LV_IMG_CF_ALPHA_8BIT` masks.
    - 24-hour continuous birthday celebrations triggered by calendar events, seasonal auto-triggers, remote socket/HTTP endpoints, and interactive Instellingen modal.
  - **Energy Statistics: Interactive Bar Popup (`screen_stats.c`)**:
    - Tapping any bar in the day, week, month, or year charts opens a compact balloon popup displaying the exact consumption (kWh, m³) or cost (€) value.
  - **Thermostat Preset Buttons in Manual Mode (`screen_home.c`)**:
    - In Manual mode, tapping any of the 4 program preset buttons applies that state's temperature setpoint and marks the button with a highlighted border (without inner background), preserving Manual mode while showing the active preset state.
  - **Neerslag Tile & Grid Polish (`screen_home.c`, `screen_dim_grid.c`, `screen_forecast.c`)**:
    - Matched the dim screen Neerslag tile layout to the homescreen design (droplet icon, styled container, typography).
    - Added subtle vertical division lines for the +1h and +2h marks across homescreen, dim screen, and full forecast charts.
    - On the dim screen, when no rain is expected, the tile header and droplet icon are hidden and *"Geen neerslag verwacht"* is cleanly centered.
  - **Waste Collection Alert Window & Configurable Time (`wastecollection.c`, `screen_settings.c`, `screen_dim.c`, `screen_dim_grid.c`, `pwa_server.c`)**:
    - Added configurable *Afval-waarschuwingstijd* slider in Settings (default 18:00, range 00:00–23:00).
    - Standby dim screen waste icon now appears starting at the configured hour (18:00) $N$ days before collection, and remains visible until 18:00 on collection day.






### 24. Release 1.0.1: Doorbell Timing & go2rtc Integration, Calendar Add & webcal Support, UI-Modus Polish
- **Status**: Completed in Release 1.0.1.
- **Implemented Features & Highlights**:
  - **Deurbel Timing & go2rtc Integratie (`doorbell.c`, `homeassistant.c`)**:
    - Direct scherm openen en ontwaken uit dimstand zodra het deurbelsignaal binnenkomt, zonder te blokkeren op een initieel beschikbaar snapshot.
    - Achtergrond polling om de 800 ms zodat slapende camera's (zoals Eufy) die enkele seconden nodig hebben om te ontwaken naadloos getoond worden zodra de stream beschikbaar is.
    - Automatische herkenning en conversie van go2rtc `stream.html?src=...` naar de rechtstreekse `/api/frame.jpeg?src=...` snapshot-endpoint.
    - Dynamische canvas-creatie zodra het eerste frame binnenkomt, ter vervanging van de statische foutmelding.
  - **Agenda Toevoegknop & webcal:// Ondersteuning (`screen_settings.c`, `calendar.c`)**:
    - Duidelijke statusfeedback in het Agenda-instellingenvenster bij ontbrekende invoer.
    - Ondersteuning voor `webcal://` URLs en domeinen zonder http/https-prefix (automatische rewrite naar `https://`).
    - Vergroot touch-oppervlak (`ext_click_area`) op Toon 1 voor betrouwbare registratie op resistieve schermen.
    - Toetsenbord "OK" (Enter) koppeling: direct toevoegen van de agenda bij afronden via het schermtoetsenbord.
    - Automatisch inschakelen van de Agenda bij toevoegen van een feed.
  - **UI-Modus Venster Polish (`screen_settings.c`)**:
    - Tekst aangepast naar "... Eneco-UI neemt het daarna over."
    - Actieknoppen ("Annuleren" en "Naar qt-gui") worden direct verborgen na het indrukken om duidelijke visuele feedback te geven dat de overgang naar qt-gui gestart is.
  - **UI Herstarten & Toon Reboot Keuze (`screen_settings.c`, `screens.h`, `ui_stack.c`)**:
    - Dialoog uitgebreid met een tweede optie om het Toon-apparaat volledig te herstarten (`sync` + `/sbin/reboot`).
    - Drie knoppen: Annuleren, UI herstarten en Toon herstarten.
    - Direct verbergen van de knoppen en tonen van statusmelding met geforceerde render (`lv_refr_now`) bij indrukken.
    - Vergroot touch target op Toon 1 en tegel-subtitel aangepast naar "UI of Toon herstarten".

### 25. Release 1.0.2: Device Reboot Optie & Toon 1 Opstart-vervorming Fix
- **Status**: Completed in Release 1.0.2.
- **Implemented Features & Bugfixes**:
  - **Volledige Toon Herstart (Device Reboot)**:
    - Dialoog *Instellingen → UI herstarten* uitgebreid met een optie om het Toon-apparaat volledig te herstarten (`sync` + `/sbin/reboot`).
    - Drie knoppen: *Annuleren*, *UI herstarten* en *Toon herstarten*.
    - Direct verbergen van de knoppen en tonen van statusmelding met geforceerde render (`lv_refr_now`) bij indrukken.
    - Vergroot touch target op Toon 1 en tegel-subtitel aangepast naar *"UI of Toon herstarten"*.
  - **Toon 1 Boot-vervorming & Koude vs. Warme Herstart Fix (`fbdev.c`, `bootpick.c`, `ui_launcher.sh`)**:
    - **Oorzaak**: Koude boot op Toon 1 duurt circa 140–180 seconden. Daardoor overschreed de uptime de `BP_WARM_RESTART_S` drempel (120 s) en toonde `bootpick` direct het *"UI herstart"* scherm. Daarnaast faalde `ioctl(FBIOPUT_VSCREENINFO)` door ontbrekende RGB565 bitfields, waardoor de LCD-controller in 32bpp bleef staan en de 1600-byte stride door 4 gedeeld werd (400 px), wat resulteerde in een dubbele horizontale weergave en een zichtbare onderste helft van de 32bpp bootsplash.
    - **`fbdev.c`**: Correcte RGB565 bitfields (R 5/11, G 6/5, B 5/0, transp 0/0) en `FB_ACTIVATE_NOW | FB_ACTIVATE_FORCE` toegevoegd. Framebuffer wordt bij start direct met `memset(0)` geschoond. Forceren van 32bpp in `fbdev_exit()` verwijderd. Stride in `fbdev_flush()` geclamped op minimaal `vinfo.xres`.
    - **`bootpick.c`**: `BP_WARM_RESTART_S` verhoogd naar 300.0 s op Toon 1 (`#ifdef TOON1 300.0 #else 120.0 #endif`). Warme herstart wordt nu exclusief herkend via `TOONUI_WARM_RESTART` of de restart marker file.
    - **`ui_launcher.sh`**: Volledige `PATH` export toegevoegd bovenaan het script, `fbset` uitgebreid met expliciete geometrie (`-g 800 480 800 480 16`), en `TOONUI_WARM_RESTART=1` export bij bewuste UI herstart.

### 26. Release 1.0.3: Toon 1 Inittab Beveiliging, Oude BusyBox Compatibiliteit & Aandelen Marktplaats App
- **Status**: Completed in Release 1.0.3.
- **Implemented Features & Bugfixes**:
  - **Inittab Beveiliging & Zero-Day Boot Hang Fix**:
    - **Oorzaak**: Op zeer oude Toon 1 apparaten (BusyBox < 1.27) faalden `sed -i -E` commando's met een syntax error. Door het ontbreken van inhoudsvalidatie bij tijdelijke bestanden (`> inittab.new && mv inittab.new inittab`) kon `/etc/inittab` leeg raken, waardoor init tijdens het opstarten geen enkel proces startte en de Toon bleef hangen op de kernel splash.
    - **POSIX Regex**: Alle scripts (`install.sh`, `scripts/switch_to_freetoon.sh`, `scripts/ot_mode_switch.sh`, `scripts/ui_launcher.sh`, `scripts/integrations-install.sh`, `toonvnc.sh`, `screen_settings.c`) herschreven naar pure POSIX basic regular expressions zonder `-E`.
    - **Validerende Inittab Backup**: Ieder script maakt nu automatisch een backup (`/etc/inittab.bak`) en verifieert vóór overschrijving dat het nieuwe bestand niet-leeg is en minimaal 5 regels telt (`[ -s /etc/inittab.new ] && [ $(wc -l < /etc/inittab.new) -ge 5 ]`).
    - **Runlevel 2345**: Runlevels voor alle UI en VNC regels uniform ingesteld op `2345` (oudere Toon 1 firmwares starten standaard in runlevel `2`).
    - **Oude Stock Qt Fallback**: `ui_launcher.sh` ondersteunt nu ook oudere Qt-installatiepaden (`/qmf/bin/startqt`, `/qmf/sbin/startqt`, `/qmf/bin/qt-gui` met `-platform linuxfb -plugin Tslib`).
  - **Aandelen Marktplaats App & Dynamische Tegel Titels**:
    - Aandelen / AEX koers app toegevoegd aan de ingebouwde marktplaatscatalogus (`stocks` met fallback manifest).
    - Ondersteuning voor dynamische tegeltitels (`title` property) in de UI zodat tegels de actuele naam van het aandeel of de feed kunnen tonen.

### 27. Release 1.0.5: Toon 1 Stock UI Splash Herstel, Bulletproof Inittab Engine, Philips Hue Integratie & UI Verbeteringen
- **Status**: Completed in Release 1.0.5.
- **Implemented Features & Bugfixes**:
  - **Bulletproof Inittab & Flash Filesystem Beveiliging (`scripts/inittab_edit.sh`)**:
    - **Oorzaak & Risico's**: Analyse wees uit dat schrijfoperaties naar `/etc/inittab` kwetsbaar waren voor afkapping bij schijf-vol (BusyBox `grep -v > new && mv` gaf rc 0 ondanks lege buffer), race-conditions door gelijktijdig schrijven naar dezelfde `.new` file, ongevalideerde writes (`sed -i` en directe `>>`), en zero-byte risico op UBIFS door het ontbreken van expliciete `sync` voor en na `mv`. Bovendien konden 4-letterige integratie-IDs (`${id:0:4}`) botsen met essentiële stock Toon daemons (zoals `ther` voor `happ_thermstat` of `toon` voor de UI).
    - **Centrale `inittab_edit.sh` Helper**: Alle inittab operaties in het hele ecosysteem (`install.sh`, `switch_to_freetoon.sh`, `integrations-install.sh`, `ot_mode_switch.sh`, `ui_launcher.sh`, `toonvnc.sh`, `screen_settings.c`, `toon_tailscale.sh`) lopen nu uitsluitend via een zwaarbeveiligde atomic helper.
    - **Atomic Locking & Space Pre-flight**: Beveiligd met `mkdir /etc/inittab.lock` (spin-lock met time-out en automatische opruiming van stale locks). Schrijfoperaties weigeren direct als er minder dan 100 KB vrij is op `/etc`.
    - **PID-geïsoleerde Temp Files**: Iedere operatie gebruikt een unieke `/etc/inittab.tmp.$$` file.
    - **Strikte Multi-point Validatie**: Nieuwe configuratie wordt pas geaccepteerd als het bestand niet-leeg is, minimaal 15 regels telt, alle vitale sysvinit-ankers bevat (`:initdefault:`, `:sysinit:`, `rcS`, `/etc/init.d/rc`) én binnen een veilige line-delta valt ten opzichte van het origineel.
    - **Permanente Fabrieksbackup & Fallback**: Eenmalige aanmaak van `/etc/inittab.orig` die **nooit** wordt overschreven. Bij validatiefout herstelt de helper direct automatisch de backup.
    - **UBIFS Flash Veiligheid**: Verplichte `sync` vóór `mv` en direct na `mv` om write buffers op UBIFS/JFFS2 naar flash te forceren vóórdat init een SIGHUP ontvangt.
    - **Gegarandeerde ID Isolatie**: Alle integratie-IDs worden voortaan geforceerd voorafgegaan door een `i`-prefix (`i<id:0:3>`, bijv. `itel`, `isto`, `ison`, `ithe`), waardoor botsing met de 4-letterige stock Toon daemons wiskundig uitgesloten is.
    - **Veilig Downloadpad**: `DL_DIR` in `install.sh` verplaatst van `/tmp` naar `/mnt/data/.freetoon_dl.$$` om defecte symlinks of ramfs/tmpfs-tekorten op Toon 1 te omzeilen.
  - **Toon 1 Stock UI Switch & Opstartsplash Herstel (`scripts/ui_launcher.sh`)**:
    - **Oorzaak**: Op Toon 1 start `psplash` tijdens vroege boot (`rcS`). Wanneer `bootpick` opent, tekent het over de framebuffer. Bij het kiezen van Stock UI (`qt-gui`) controleerde `startqt` met `pidof psplash` of psplash al draaide; omdat het oude proces nog aanwezig was, werd psplash niet herstart en bleef de framebuffer circa 2-3 minuten bevroren op het keuzemenu totdat Qt klaar was met laden.
    - **Fix**: `ui_launcher.sh` herstart `psplash` nu direct vers bij de selectie van `qt-gui` zodat de officiële Toon laadbalk direct getoond wordt. Bij het opstarten van FreeToon wordt `psplash` juist netjes afgesloten om framebuffer- en geheugengebruik te voorkomen.
  - **Philips Hue Bridge Ondersteuning (`hue.c`, `hue.h`, `screen_hue.c`)**:
    - Automatische detectie en migratie van gekoppelde Philips Hue bridges via bestaande Toon instellingen.
    - Directe bediening van lampen, groepen en scènes met native UI-schermen en helderheidssliders.
  - **Home Assistant Entity Picker & Instellingen Modal Fixes (`screen_ha_picker.c`, `screen_settings.c`)**:
    - Top-layer (`lv_layer_top`) wordt nu correct verborgen tijdens het openen van de HA entity picker en hersteld bij terugkeren, zodat zoekresultaten en lijsten niet overlapt worden.
    - Geheugenbeheer van `ha_browse_ctx`: context wordt pas vrijgegeven bij vernietiging van de knop (`on_browse_delete`) i.p.v. direct bij de eerste klik, wat crash-resistentie biedt bij herhaaldelijk klikken.
  - **Quby Bridge & Afvalwijzer Optimalisaties**:
    - Logging reductie en automatische rotatie voor `quby-bridge` om tmpfs opslagruimte te besparen.
    - Standaard afvalwijzer provider ingesteld op *Overige gemeentes* voor verbeterde directe werking.

### 29. P1 Meter Readings (Meterstanden) Like the Stock QML UI
- **Status**: Implemented (495d80a, 2026-11-10).
- **Description**:
  - The stock (QML) firmware shows the actual P1 meter readings (cumulative kWh import/export per tariff, gas m3). Show these in FreeToon too, e.g. on the Energy statistics screen.
  - Stock UI: a "Meterstanden" button top-right on the "Grafiek" screen (Energy statistics) opens a pop-up with the three absolute P1 meter readings. Mirror that.
  - Note: hcb_rrd already serves the cumulative loggers (`elec_quantity_nt`, `elec_quantity_lt`, `gas_quantity`; Wh / L) — the latest sample of each is the current reading.
- **Investigation Points**:
  - Source: which BoxTalk/hcb service the stock UI reads them from (meteradapter / `hdrv_p1` dataset), or the HomeWizard/ESPHome P1 integrations when those are the energy source.

### 30. Energy Statistics Show Data for the Next Day (User Report)
- **Status**: Fixed (4566336, 2026-11-10).
- **Cause**: hcb_rrd stamps a bucket with its END time (the daily archive already returns "11-11 01:00" with today's running total), and each usage delta took the later reading's label. Deltas are now labelled with the interval start.
- **Description**:
  - A user sees energy statistics attributed to the following day.
- **Investigation Points**:
  - Likely a day-boundary / time zone issue: check how `stats.c` / the rrd queries bucket samples per day (UTC vs local, rrd bucket end timestamps that lie at the next midnight). Note the Toon 1 clock bug fixed in dc2b27f (toonui ran in Europe/London) — check whether the reporter is on a Toon 1 without that fix.

### 31. Close-Button (X) Touch Area Smaller on Toon 1
- **Status**: Fixed (8528245, 2026-11-10), confirmed on a Toon 1.
- **Cause**: Toon 1 touch ignored the factory tslib calibration (/etc/pointercal); the linear mapping was ~27 px off at the top and ~18 px at the right edge. toon1_touch now applies the calibration.
- **Description**:
  - On Toon 2 the whole X button responds; on Toon 1 only the upper part seems to.
- **Investigation Points**:
  - Toon 1 touch goes through `toon1_touch.c` (own calibration/scaling, 800x480); check the Y mapping near the top edge. Also check the buttons: sizes are hard-coded per screen (`x_w`/`x_h` with `DISP_VER < 600`) while positions use SY(); compare `lv_obj_set_ext_click_area` per screen.

### 32. Installer Takes Scripts From the Release Instead of `main`
- **Status**: Done (2026-11-19). install.sh takes helper scripts from the release tag (main only as a logged fallback) and installs exactly the release in FREETOON_TAG when given. toonui (update button, nightly auto-update) fetches install.sh from the tag it found for its own channel and passes FREETOON_TAG, so a push to main no longer reaches updating Toons and a stable-channel Toon never gets a beta prerelease (install.sh used to pick the newest release incl. prereleases). Toons on <= 1.0.14 still run main's install.sh without a tag: newest release, but with matching scripts. Not device-tested yet.
- **Description**:
  - `install.sh` downloads the binary from the latest release but the helper scripts (ui_launcher.sh, inittab_edit.sh, integrations-install.sh, ...) from the `main` branch, so every push to `main` is live for every updating Toon and the scripts can mismatch the binary.
- **Approach**:
  - Ship the scripts as release assets (or a scripts tarball) and fetch them from the same release tag as the binary; keep `main` only as fallback for old releases. Pairs naturally with parked review step 4 (signed SHA256SUMS per release).

### 33. Release 1.0.6: Security & Stability Review, Toon 1 Touch/Clock, Meterstanden
- **Status**: Released (tag 1.0.6, 2026-11-10).
- **Contents**:
  - Security: no takeover of the web login via /set-password; all settings/remote values shell-quoted (no root command injection); marketplace catalog/plugins verified; plugin ABI gate (Sonos 1.0.8 / Stocks 1.0.5 / Teletekst 1.0.6).
  - Installer: verified downloads (no truncated binaries/scripts), synced copies, inittab order that always keeps a UI row, uninstall releases the boiler UART and stops FreeToon before stock qt-gui; Toon 1 stock UI back at 32bpp.
  - Stability: timer use-after-free fixes (stats tooltip, family map, package banner), per-open screens freed (no memory growth), OTGW advanced screen off the UI thread, thread-safe calendar/HA data, crash-safe settings and schedule saves.
  - Toon 1: clock no longer 1 h behind (TZ), factory touch calibration (whole X button responds), no pkill dependency.
  - Features/fixes: "Meterstanden" pop-up, energy usage on the right day, boiler flow/return correct (incl. HA MQTT), calendar retries a timed-out feed, pinned HA tiles follow their entity, forecast radar refreshes.

### 34. Release 1.0.7: Telegram Bot, Hue Rooms & Zones, Lighter Toon 1, Weather Location Fixes
- **Status**: Released (tag 1.0.7 on 9012fb7, 2026-11-11).
- **Contents**:
  - Built-in Telegram bot (ToonBot replacement, approved chats, optional alerts); Philips Hue rooms & zones and a Hue home tile.
  - Performance: idle home/dim screens no longer redraw the whole screen (Toon 1 toonui ~32% -> ~14% CPU on home, ~18% -> ~4% on dim); no button drop shadows on Toon 1 (Settings scroll frame ~45% cheaper).
  - Weather: Dutch place names preferred over namesakes abroad (Ede/Epe resolved to Nigeria); saving Weer settings applies the location at once (was: only after a UI restart); a place that can't be found keeps the entered Buienradar-id and resolves the coordinates from it.
  - Fixes: Freetoon default UI on Toon 1 after install, waste icon flicker on dim.
  - Marketplace: Sonos Player 1.0.9 (TuneIn favourites start again).

### 35. Daily Check for Marketplace App Updates
- **Status**: Implemented (2026-11-12): app_updates.c checks the catalog once a day alongside the FreeToon check (and on "Controleer"). The home banner shows "N app-updates" when there's no FreeToon update (tap = Marketplace; stays hidden until the set of updates changes), the Settings Marketplace tile shows the count, and the Update modal has an opt-in "Apps ook automatisch" at the auto-update hour (UI restart afterwards). Optional catalog field `min_toonui` gates updates/installs for the plugin ABI. The Marketplace screen has an "Alles updaten (N)" button (one UI restart at the end).
- **Description**:
  - FreeToon checks for its own updates (update_check.c: GitHub releases every 6 h, update banner, optional nightly auto-update), but marketplace apps are only compared with the catalog when the Marketplace screen is opened. A user never hears that e.g. Sonos 1.0.9 is out unless they go looking.
- **Approach**:
  - Once a day (alongside the FreeToon check), fetch the catalog (`catalog/index.json`, with the `?t=` cache-buster) and compare each installed integration's manifest version with the catalog version.
  - Show it the same way as FreeToon updates (banner / badge on the Marketplace tile, "N app updates"); optionally an "update all" and an opt-in automatic update at the nightly auto-update hour.
  - Reuse the existing compare/sort logic of the Marketplace screen; respect the plugin ABI gate (an update that needs a newer toonui must not be offered).

### 36. Settings That Only Take Effect After a Restart
- **Status**: Implemented (2026-11-12): audit, then fixes. Builds and ABI checks pass on all targets; not yet tested on a Toon.
  - Waste: the fetcher starts as soon as an address/ICS source or dim-waste is set (`waste_ensure_started()`). It used to start only with a postcode at boot, so ICS-id/street/ICS-URL-only setups never fetched.
  - Home Assistant: Save reconnects the running client (it used to start an extra WebSocket thread on every Save). It runs after the fields are stored, so a newly entered doorbell starts its worker. HA MQTT discovery starts too.
  - Calendar: switching it on or adding a source starts the periodic thread (30-min refresh + pre-event notifications), not just a one-shot fetch.
  - OTGW: Apply starts the telemetry poller. Domoticz: the enable switch starts it, and "Save + connect" no longer adds a poller each time.
  - MQTT: Apply reconnects the Itho status subscriber and the HA discovery push with the new `mqtt.cfg`. Both now wait for the file instead of giving up when it was missing at boot. Switching MQTT off drops the session at once.
  - Video (Toon 1): the switch starts/stops the warm pipeline and frees the VPU.
  - Auto-update switches turn update checks back on when they were off. Hue: a quick off/on no longer leaves two pollers running.
  - Web settings API: applies waste/news/HomeWizard/OTGW/Domoticz/HA/MQTT changes live (MQTT only when it actually changed). It now reads `mqtt_pass` and `auto_home_*` (they were sent but ignored), and a changed Buienradar id relocates the weather.
  - Still restart-only (with the hint): Itho ventilation on/off, HA on/off, energy source, ESPHome P1; client mode (prompts). Not done: `home_theme` and `ot_bridge_mode` from the web API (theme needs the LVGL thread; the OT mode switch must run the script).
- **Description**:
  - The weather location was resolved only at start-up, so saving Settings -> Weer did nothing until a UI restart (fixed in 97a42e2). Audit the other settings screens for the same pattern: a value read once at start-up or cached in a thread, while the screen suggests it is applied immediately.
- **Approach**:
  - Grep for settings fields read only in thread start-up / init code; per hit either apply live (like `weather_relocate_async()`) or show the existing "restart needed" hint.

### 37. HomeWizard: IP Fields on the Toon, Energy Sockets & kWh Meters, v2 API
- **Status**: Implemented (2026-11-12), sim-tested against fake devices; not yet on a real HomeWizard device.
  - Settings > Integraties: IP fields for the P1 and the water meter (filling one in switches it on), a kWh meter (solar) field and 4 Energy Sockets (name + IP), plus a "Lokale API" hint. All apply without a restart (`homewizard_ensure_started()`; the poller reads hosts live).
  - kWh meter: `abs(active_power_w)` feeds the Solar tile (`energy_solar_w()`), ahead of the HA solar sensor.
  - Energy Sockets: a "Stekkers (HomeWizard)" section on the Devices screen (the HA lights page, also shown when HA is off) with on/off (PUT `/api/v1/state`) and watts. Every device is polled once per ~10 s, on separate ticks.
  - v2 API: not needed. HomeWizard's docs (2026-11) list v1 for P1, Socket, water meter and kWh meters; v2 is "planned" for the Socket and water meter, and no end date for v1 is given. v2 only matters for v2-only devices (Plug-In Battery HWE-BAT).
  - Follow-up (2026-11-12): the hw_* fields are in the web settings API (GET + POST); Hue and Domoticz screens get a "Stekkers" button to the Devices screen; a client Toon mirrors the master's sockets (state "hws") and switches them via POST /api/hw/socket. Entering a P1 IP offers to switch Energiebron to "HomeWizard P1".
- **Description**:
  - A user reports that the HomeWizard water meter, socket plugs, P1 meter and kWh meters don't work. P1 (HWE-P1) and water meter (HWE-WTR) are supported, but their IP addresses (`p1_elec_host` / `p1_water_host`) can only be set in `/mnt/data/toonui.cfg` over SSH: there is no field on the Toon. Energy Sockets (HWE-SKT) and kWh meters (HWE-KWH1/3, SDM230/630) are not supported at all.
  - Workaround until then: "Lokale API" on per meter in the HomeWizard Energy app + a fixed IP in the router; the two hosts in toonui.cfg; Settings > Integraties: energy source "HomeWizard P1", switch on HomeWizard P1 and Watermeter, restart the UI.
- **Approach**:
  - Settings > Integraties: IP fields for the P1 and the water meter, like the ToonWater field (commit-on-defocus, host characters only), plus a short hint about "Lokale API".
  - Energy Sockets: power on a tile, on/off via the local API (`/api/v1/state`, PUT `{"power_on":…}`); kWh meters: power like the P1. Mind the ESP socket-table limit (poll slowly, see hw_thread).
  - HomeWizard v2 API: newer firmware has a local API v2 (HTTPS + bearer token, obtained by pressing the device button; README already mentions a v2 `P1_TOKEN` for p1bridge). Check whether v1 keeps working on current firmware or whether v2 should become the default, and how a user pairs on the Toon.

### 38. Meterstanden Pop-up Shows Readings That Match Neither the Old Nor the New Meter (User Report)
- **Status**: Resolved (2026-11-13). Cause of confusion: the readings were actually correct (17 kWh, 14 kWh, 13 m3 on the new meter), but were formatted with three decimal places (e.g. `17,000` / `14,000`), which looked like seventeen thousand / fourteen thousand. `fmt_reading()` now displays whole kWh and m3 with thousands-grouping and no decimals (e.g. `17 kWh`, `47.123 kWh`), matching the stock UI and physical meters.
- **Investigation on a Toon with a meter adapter (2026-11-13)**:
  - The datasets arrive at `<hostname>:happ_pwrusage`, also when subscribed in the same burst as ssdp:connect, in exactly the format 1.0.8 parses. On that Toon the stock pop-up, the dataset and the hcb_rrd totals all show the same values.
  - The update only restarts the UI (happ_pwrusage keeps running), so an updated, not-rebooted 1.0.8 should show the stock values. Not explained yet; open questions for the reporter: version, whether the note "Geteld door de Toon" shows, energy source, and the toonui.log lines `[bxt-meter]` / `[meter] Meterstanden source`.
  - After a reboot, though, toonui starts before hcb_comm/happ_pwrusage (inittab order), and a subscription sent before happ_pwrusage is up is lost; the same after a happ_pwrusage restart. Fixed (next release): subscribe on happ_pwrusage's ssdp:alive, as the stock BxtDatasetHandler does. Added logging of the first datasets and of the pop-up's source; rrd fallback asks for `elec_quantity_*_produ` (was `_prod`).
  - Stock source (qresource `apps/graph/GraphApp.qml` + `GraphScreen.qml`): BoxTalk dataset subscriptions `powerUsage` / `gasUsage` on `happ_pwrusage`, fields `meterReading` (normal) / `meterReadingLow` / `meterReadingProdu` / `meterReadingLowProdu` in Wh, gas `meterReading` in litres.
  - FreeToon now subscribes to the same datasets (boxtalk.c, `meter_state.reading_*`). The pop-up shows those registers, or with HomeWizard / ESPHome as energy source that device's P1 totals (DSMR: t1 = low, t2 = normal). The hcb_rrd loggers are only a fallback, with a note "Geteld door de Toon - kan afwijken van de meter".
  - Side finding, not changed: homewizard.c `push_to_rrd()` writes `kwh_import_t1` (NL low tariff) into `elec_quantity_nt` (normal) and t2 into `_lt`, so the HomeWizard normal/low split in the charts is probably swapped. Fixing it would mix up existing history; decide separately.
- **Description**:
  - A user's "Meterstanden" pop-up (#29) shows ~17,000 and ~14,000 kWh for electricity and ~13,000 m3 for gas. Their meter was replaced a week ago; the old meter read ~47,000 / ~40,000 kWh and ~41,000 m3, and the new meter is still close to zero. So the pop-up shows neither.
- **Cause (hypothesis)**:
  - `on_meter_open()` in `screen_stats.c` shows the latest sample of the hcb_rrd cumulative loggers (`elec_quantity_nt` / `elec_quantity_lt` / `gas_quantity`). These are hcb_rrd's own running totals, not the meter's register. They probably started counting when the Toon (or the logger) was set up, so they never matched the meter. After a meter swap they keep going instead of dropping to the new meter's value.
  - Supported by a second report (2026-11-12): on the stock QML UI the Meterstanden are correct. So the right values exist on the Toon and FreeToon reads the wrong source.
- **Investigation Points**:
  - Where the stock QML UI gets its Meterstanden: probably the live P1 dataset from meteradapter / `hdrv_p1` (the raw DSMR registers 1.8.1 / 1.8.2 / gas). If so, read that instead of the rrd loggers.
  - Compare on a test Toon: rrd latest sample vs the P1 telegram / meteradapter values vs the physical meter.
  - With HomeWizard / ESPHome P1 as the energy source, use that device's `total_power_import_t1/t2_kwh` / `total_gas_m3` (actual meter registers).
  - If no meter-register source is available, hide the pop-up or label the values as "counted by Toon" rather than showing them as meter readings.

### 39. Suppress the TSC "Resource File Update" Inbox Message
- **Status**: Fixed (2026-11-12): inbox.c drops notifications whose text mentions "resource file" / "TSC menu" (sent by /usr/bin/tsc for the stock TSC menu).
- **Description**:
  - The inbox shows "Er is een TSC resource file update beschikbaar. Update via TSC menu aub". The TSC script sends it for the stock QML UI's TSC menu, which FreeToon doesn't have, so the user can't act on it.
- **Approach**:
  - `inbox.c` already drops the "Service Center" notifications in `inbox_parse_dataset()` (CR2 filter). Add the TSC resource-file message there, matching on its type/subType if it has a stable one, otherwise on "TSC resource file". Also consider sending a DeleteNotification so it doesn't stay in happ_usermsg.

### 40. Empty Inbox Message "telegram / imported" on Both Toons
- **Status**: Fixed (2026-11-12), sim-tested. Cause confirmed in the stock source: `qb/notifications/Notifications.qml` sends CreateNotification with the argument `text`; FreeToon's `notify_show()` sent `plainText`, so every FreeToon notification (telegram, update, calendar, system, ...) arrived without a body. notify.c now sends `<text>`. The inbox falls back to `plainText`, and hides body-less entries of FreeToon's own types; stock types without text are kept.
- **Description**:
  - Both Toons show an inbox message with the header "telegram / imported" and no text. It comes from `telegram.c` (ToonBot settings import, `notify_show("telegram", "imported", ...)`).
- **Cause (hypothesis)**:
  - `notify_show()` (notify.c) sends the message as `<plainText>`, but `inbox_parse_dataset()` reads `<text>`. happ_usermsg probably fills `<text>` only for types it knows, so our own notifications arrive without a body. Check the other `notify_show` users too ("update"/"freetoon", "telegram"/"pending").
- **Approach**:
  - Dump the happ_usermsg dataset for this notification to see which field carries the text; fall back to `plainText` in the inbox parser when `text` is empty.
  - Decide whether a one-time "settings imported" note should go to the inbox at all, or only be a banner/log line.

### 41. Release 1.0.8: HomeWizard Sockets & kWh Meter, Remote Web Page, App Updates, Meter Readings, Live Settings
- **Status**: Released (tag 1.0.8).
- **Contents**:
  - HomeWizard: IP fields on the Toon, Energy Sockets (Devices screen, Hue/Domoticz "Stekkers" button, client mirror), kWh meter as solar source, offer to use the P1 as energy source (#37).
  - Remote-control web page on :10081; client mode signs in on a master with a web password; ToonWater sensor as water meter.
  - Daily marketplace app-update check with home banner, "Alles updaten" and optional nightly app updates (#35).
  - Weather from Buienradar only; radar buttons off the timestamp.
  - Settings that apply without a restart (#36); Meterstanden from the meter's registers (#38); FreeToon notifications with text, TSC notice hidden (#39, #40).

### 42. Release 1.0.9: HA Lights on Tile and Web Page, Gas Today, Water Statistics, Meter Readings After Restart
- **Status**: Released (tag 1.0.9).
- **Contents**:
  - Home Assistant lights/switches on the Verlichting tile (T1/T2 in Apparaten beheren) and switchable on the :10081 web page.
  - "Gas vandaag" on the Energie tile; gas today since 00:00 for HomeWizard/ESPHome P1 and Home Assistant.
  - Water statistics from hcb_rrd's 10yrhours archive (was 0.01 m3 instead of 1.84 m3).
  - HomeWizard P1 gas from the "external" list; Meterstanden subscribe on happ_pwrusage's ssdp:alive (#38).
  - Apparaten beheren in front of the HA modal; tracker picker lists person entities; waste tile on a low tile; Toon 1 bold dim font.

### 43. Energy Use per HomeWizard Socket (History in Statistics)
- **Status**: Done (2026-11-15): covered by #48 (HomeWizard socket loggers in Stekkers), confirmed working by the user.
- **Description**:
  - A user wants to see the energy use per HomeWizard Energy Socket. Today the Devices screen ("Stekkers (HomeWizard)") shows only the live watts; no history is kept.
- **Options**:
  - Small: kWh today + total per socket on the Devices screen, from the socket's `total_power_import_kwh` (today = now minus the 00:00 value, as for gas).
  - Larger: a Stekkers tab in Statistics. hcb_rrd has no API to create a logger (only get/set data, ChangeRrdProperties, RemoveRrd, SetRrdDeviceUuid, RevertToFactoryDefaults), but loggers are `<rrdLogger>` blocks in `/qmf/config/config_hcb_rrd.xml`; adding blocks + restarting hcb_rrd creates the .rra files, after which `setRrdData` works as for the P1/water. Risks: a malformed file stops hcb_rrd (all graphs); Eneco config updates / factory reset can drop the extra loggers. Needs backup, atomic replace, check after restart with automatic rollback. First step: one test logger on the test Toon 1 (.52), only with the user's go-ahead. Alternative: FreeToon keeps its own history file (as airhist does).

### 44. Dynamic Energy Tariffs for Costs in Statistics
- **Status**: Done: released in 1.0.14 (dynamic contract per commodity in 1.0.15), tested on a device by the user (2026-11-19).
- **Implementation**: Statistics rate modal has a "Dynamisch contract (uurprijzen)" switch; with it on, the number entered is the surcharge per kWh / m3 incl. VAT (mark-up + energy tax; defaults 0.15 / 0.75) and all-in = EnergyZero market price x 1.21 + surcharge. Euro view: hourly bars use each hour's price; day/week/month/year bars use per-UTC-day usage-weighted prices (hourly `5yrhours` deltas x hourly price) computed by a worker thread and cached in `toonui_price_days.dat` (finished days only); hourly prices (~6 months) in `toonui_prices.dat`. Solar valued at the all-in price (net metering), smart plugs at the plain day average. "Energieprijzen" screen (from Statistics): today + tomorrow hourly bars, cheap/expensive per day by quartile, current hour outlined, cheapest 2-hour block. Energie tile: current all-in price bottom-right (green/orange vs today's quartiles, plus "laag HHu" on wide tiles). Prices refresh every 30 min (tomorrow after ~13:00); while prices load the fixed rate is used and the caption says so. No new libc imports (ABI baselines unchanged).
- **Description**:
  - The Euro view in Statistics uses one fixed price per kWh and per m3 (Settings: Stroom / Gas tariff). With a dynamic contract the price changes every hour (electricity) or every day (gas), so the costs shown are not real.
- **Approach**:
  - Fetch hourly day-ahead prices (EPEX NL) from a free source (e.g. EnergyZero or Frank Energie public API: all-in or market price), plus the user's own surcharge (energy tax, supplier mark-up, VAT) as settings.
  - Keep the prices per hour for as far back as the statistics go (own file on /mnt/data, or hcb_rrd logger as in #43), and compute costs per hour bar as usage x that hour's price; days/weeks/months as the sum of their hours.
  - Gas: daily price (gas day 06:00-06:00) the same way.
  - Show the current price (and cheapest hours ahead) on the Energie tile or dim screen as an option; fixed tariffs remain the default.
  - Feed-in (solar export) at the same hourly price, minus the supplier's feed-in fee.

### 45. Room-Temperature Correction Not Shared With the Stock GUI and Not Used by the Boiler (User Report)
- **Status**: Resolved (2026-11-14), tested on the test Toon 1 (.52).
- **Description**:
  - FreeToon had its own correction (`temp_offset_centi` in toonui.cfg, slider under Heating). It was only added to the displayed temperature: the boiler, the web page and the stock GUI ignored it. On top of that, happ_thermstat already applies the stock GUI's correction, so with both set the screen was corrected twice (production: qt-gui -1.0 plus FreeToon -2.0 showed 19.7 while the room was 21.6).
  - The slider worked in 0.01 C steps, so it rarely landed on exactly 0 ("-0.0" / "+0.0" still shifted the value 0.1).
- **Findings**:
  - The correction lives in happ_thermstat (config key `i2cTempError` in config_happ_thermstat.xml). It is added to every sensor reading, so `currentTemp` (HTTP, thermostatInfo dataset, ThermostatInfo notify) is already corrected and the thermostat regulates on it.
  - Stock qt-gui (`apps/thermostatSettings/ThermostatSettingsApp.qml`, `TemperatureCorrectionScreen.qml`): BoxTalk service `Thermostat` on happ_thermstat, `GetTempOffset` -> `<offset>-1.0</offset><measuredTemp>2265</measuredTemp>` (offset in C, measuredTemp raw in centi-C), `AdjustTempOffset(<offset>)` sets the absolute offset (no response). Range +-6.0 in 0.1 steps. There is no `SetTempOffset` (toonsim's model is wrong).
  - Binary detail: Get reports `i2cTempError - E`, Adjust stores `new - E`, where E is the factory `i2cTempError` from `/HCBv2/etc/qmf_release.xml` (0 on the checked Toons), so Adjust is a clean absolute set.
- **Fix**:
  - FreeToon reads the offset with GetTempOffset at startup and when the Heating modal opens, and writes it with AdjustTempOffset when the slider is released (0.1 steps, +-6.0), then reads it back. No local offset is added anymore; `temp_offset_centi` is gone from toonui.cfg. The PWA settings API keeps the `temp_offset_centi` key, now backed by happ_thermstat, and only writes on an actual change.
  - Client mode: slider stays disabled ("Beheerd door Master"); the slave shows the master's corrected temperature.

### 46. Verlichting Tile Ignores the Domoticz/HA Switches on a Slave Toon
- **Status**: Works as designed (2026-11-14), left as is.
- **Description**: On a slave Toon (client mode) switching Domoticz or Home Assistant off in Settings does not change the Verlichting tile; it keeps showing the Domoticz lights. Earlier report: after enabling Domoticz the tile showed nothing until a GUI restart.
- **Explanation**: In client mode the slave takes its Domoticz devices from the master (`/api/state` "dz" list) and the tile uses them whenever that list is non-empty (`client_mode && domoticz_state.count > 0`); the slave's own `enable_domoticz` / `enable_ha` are not consulted. The two tile switches are still the slave's own choice (`domoticz_tile_idx1/2`) from the master's list. Switching Domoticz off on the master removes them on the slave too.
- **Possible later change**: show "Beheerd door Master" on the slave's Domoticz/HA switches, or add a per-slave "show master lights" setting.

### 47. Energy History of Z-Wave Smart Plugs (Already Logged by the Toon)
- **Status**: Done (2026-11-15): Statistics tab "Stekkers" (plugs.c + screen_stats.c), confirmed working on a Toon by the user. Related: #43, #48.
- **Implementation**: plugs.c reads `config_hcb_rrd.xml` (/mnt/data/qmf/config, fallback /qmf/config) for `<rrdLogger>` blocks with deviceSvc ElectricityQuantityMeter + deviceVar CurrentElectricityQuantity + an rra `1monthhour`; logger `<name>` is used with getRrdData loggerName=, names and live W from `hdrv_zwave?action=getDevices.json`. Tab only shown when plugs exist (not on a slave). Nu = last 12 h hourly, Uren from 1monthhour, Dagen/Weken/Maanden/Jaren from 1yearday; small values in Wh; Euro with the electricity tariff. hcb_rrd also accepts `logger=<logger-uuid>` (the .rra/.dat file name), used by the sim hook TOONUI_PLUG_LOGGERS.
- **Finding (production Toon 2, read-only, 2026-11-14)**: when a Z-Wave smart plug is added in the stock UI, hcb_rrd creates a logger for it by itself, although the stock UI never shows that data. On the production Toon two NAS_WR01Z plugs ("Tuin", node 10, uuid `482195c7-f27e-4958-8c43-600996d7be5f`; "Kerstboom", node 11, uuid `6f78136e-c3f9-429f-bb8d-834bec7dfba9`) each have a logger in `/mnt/data/qmf/var/hcb_rrd/<logger-uuid>.*`:
  - variable `CurrentElectricityQuantity` (cumulative, Wh) of service `ElectricityQuantityMeter`, integer
  - archives `1monthhour` (3600 s steps, one month) and `1yearday` (86400 s steps, one year), consolidation "last"
  - the `.dat` header names the device uuid; the archive files are `<logger-uuid>-1monthhour.rra` / `-1yearday.rra`.
  - live values in `hdrv_zwave?action=getDevices.json`: `CurrentElectricityFlow` (W) and `CurrentElectricityQuantity` (Wh).
- **Approach**:
  - Z-Wave plugs need no config editing: read the history with the existing `boxtalk_get_rra_data(<device uuid>, "1monthhour" / "1yearday")` (hcb_rrd GetRraData, as the meter history), turn the cumulative counter into usage per hour/day.
  - Show it per plug: an "Stekkers" tab in Statistics (hours for the last month, days for the year), and/or a history view on the Devices screen.
  - Only HomeWizard sockets (#43) would need extra `<rrdLogger>` blocks in `config_hcb_rrd.xml`; the Z-Wave loggers above show the exact block shape to copy.

### 48. New Z-Wave Plugs and HomeWizard Sockets in "Stekkers" (Loggers via hcb_config)
- **Status**: Done (2026-11-15): pairing + EnableDevice, HomeWizard socket loggers and the plug fixes up to 20094eb, confirmed working by the user. Follows #47.
- **Facts (static RE of happ_smartplug / hcb_rrd, Toon 1 binaries)**:
  - Stock "add plug" = Z-Wave IncludeDevice, then `EnableDevice` (arg `ZwUuid` only) to happ_smartplug (handler table `default`, i.e. the specific1 route). happ_smartplug then creates the plug, matches the device's services against its templates and sends one ConfigProvider `SetObjectConfig` to `<host>:hcb_config` with `<Config>` holding one `<rrdLogger>` per match. A plug paired through FreeToon without EnableDevice gets no loggers.
  - Logger block (no `<uuid>`, internalAddress = name; futureBins/sampleOffset only when > 0; no saveInterval):
    `<rrdLogger><package>hcb_rrd</package><name>N</name><internalAddress>N</internalAddress><visibility>0</visibility><deviceVar>CurrentElectricityQuantity</deviceVar><deviceSvc>ElectricityQuantityMeter</deviceSvc><deviceUuid>U</deviceUuid><sampleType>integer</sampleType><rra><binLength>3600</binLength><bins>744</bins><consolidator>last</consolidator><name>1monthhour</name><minSamplesPerBin>1</minSamplesPerBin></rra><rra><binLength>86400</binLength><bins>365</bins><consolidator>last</consolidator><name>1yearday</name><minSamplesPerBin>1</minSamplesPerBin></rra></rrdLogger>`
    plus `plug_elec_flow_%` (CurrentElectricityFlow / ElectricityFlowMeter, double, rra 5min 300 s x 2016, avg). Name = template with `%` replaced by the uuid minus its first character (happ_smartplug bug).
  - Delete: specific1 `RemoveRrd` to hcb_rrd with `<intAddr>`(logger name) and/or `<uuid>`; files removed ~5 s later.
  - Feeding: HTTP `hcb_rrd?action=setRrdData` (or BoxTalk `SetRraData`), `logger=<uuid>` or `loggerName=`, `rra=`, `samples={"<ts>":value,...}`; works with an empty deviceUuid (no live sampling). Write only bins that have already closed: at slot close hcb_rrd pushes its own consolidated (possibly NaN) value into the bin.
- **Plan**: (1) after pairing a plug in FreeToon send EnableDevice; (2) per HomeWizard Energy Socket create a `hw_socket_qtty_<n>` logger (empty deviceSvc) via SetObjectConfig and push the socket's `total_power_import_kwh` (Wh) for each closed hour/day; show them in Stekkers next to the Z-Wave plugs. Existing sockets get a logger too; history starts at creation (the socket API has none).

### 49. Simpler Forecast Strip on the Dim Screen
- **Status**: Done (2026-11-15, e2104c6): dim_fc_build / dim_fc_paint shared by the classic and grid dim; weekday + max temp in 24/28 px, icon tinted halfway to white; checked in the sim on Toon 1 and Toon 2.
- **Description**: The 5 forecasts at the bottom of the dim screen show hour/day, temperature and wind (e.g. "16:00 / 26°C ZO2") in small print and are hard to read from a distance.
- **Wanted**:
  - Per forecast only: day of the week (e.g. "zo", "ma") and that day's maximum temperature, both in a bigger font, plus the weather icon.
  - So daily forecasts (5 days), not the 3-hourly slots; no wind.
  - Weather icons in a lighter colour (they now use the full colour icon tint; lighter/softer for the dark dim screen).
- **Scope**: both the classic dim layout (screen_dim.c) and the custom grid (screen_dim_grid.c, forecast block); check Toon 1 (800x480) as well.

### 50. Dead-Code Check After 250+ Commits
- **Status**: Done 2026-11-17 (1cfafc2, 4eca8df, 94af246, 4acd392): the 9 statics + 46 globals below and the orphans they exposed removed, `screen_dim_stock.c` deleted; `boxtalk_lock`, `boxtalk_zwave_basic_set` and `fbdev_set/clear_cutout` (Toon 1 video) turned out to be used and stay. Verified: all 4 targets + ABI, sim renders, soak. Open follow-ups: `icon_ha`/`icon_domoticz` data, `sonos_port`/`vnc_pass` load/save, ~25 functions that could become static.
- **Description**: After many features, rewrites and removed paths, find code that is no longer used and remove it.
- **Approach**:
  - Compiler/linker: build with `-Wunused-function -Wunused-variable` (+ `-ffunction-sections -fdata-sections -Wl,--gc-sections -Wl,--print-gc-sections`) for both targets and the sim; list functions the linker drops.
  - Symbols: exported functions with no callers (`nm` / grep across src), static helpers never called, `#if 0` blocks, settings keys that are loaded/saved but never read, screens/integrations no longer reachable from any menu.
  - Known candidates seen recently: the old fire-and-forget `boxtalk_zwave_include/exclude` (Z-Wave screen now uses ma_admin), the unused `boxtalk_get_rra_data` / `rrd_response_buf`, `screen_dim_stock` (not wired into screen_dim_create), the generic `display_indoor_temp` users removed in #45.
  - Remove in small commits per area; build + sim render of the affected screens after each.
- **Review result (2026-11-17)**: method = sim build with `-Wunused-function/-variable` (the Makefile passes `-Wno-unused-function`; `-rdynamic` keeps every global, so `--gc-sections` can't show dead globals) + `nm` cross-reference of the Toon 2 and sim objects + text grep over freetoon-lvgl (incl. `web/` WASM client, scripts) and the plugin repos (freetoon-integrations, sonos, …). No `#if 0` blocks.
  - **Unused statics (9)**: `pwa_server.c mime_for`, `screen_home.c fc_compact / on_program_tap / on_vent_bump / on_home_gesture_to_lights` (last one left over from #53), `ventilation.c fetch_status / fetch_lastcmd`, `wastecollection.c json_int / ics_slot`.
  - **Unused globals (46, no caller anywhere)**: airhist `airhist_series`, `airhist_pres_series`; backlight `backlight_get`; boxtalk `boxtalk_get_object_config`, `boxtalk_get_rra_data` (+ `rrd_response_buf/ready`), `boxtalk_lock`, `boxtalk_temp_override_active`, `boxtalk_zwave_include/exclude`; canonical_state `canonical_state_subscribe/unsubscribe`; client_link `client_link_curtain`; domoticz `domoticz_set_level_async`; fbdev `fbdev_clear_cutout/get_sizes/set_cutout/set_offset`; homeassistant `ha_cover_stop_async`, `ha_devices_lock/unlock/save`, `ha_get_snapshot`, `ha_light_toggle_async`, `ha_lights_all_on/off_async`, `ha_lock/unlock`; homewizard `homewizard_get_snapshot`; inbox `inbox_load`; layout `dim_block_default`, `layout_load/save`; mqtt `mqtt_subscribe_async`; `screen_dim_layout_editor_close`, `screen_layout_editor_close`, `screen_weather_hourly_close`; screen_zwave `zwave_switch_count` (#53 now uses the cached count); stats `stats_elec/gas/water_flow_5min`; ui_stack `clock_colon_pulse`; update_modal `update_modal_is_open`; ventilation `vent_bump_speed`, `vent_refresh_settings`, `vent_settings_json`; weather `weather_refresh_async`.
  - **Only used in their own file (~25)**: could become `static` (no size win; keeps the exported surface plugins can bind to small).
  - **Unreachable on device**: `screen_dim_stock.c` (465 lines, only the sim opens it) — decide: wire into the stock theme or delete. `icon_ha` / `icon_domoticz` image data: last user was the #53 lights handle.
  - **Settings**: `sonos_port`, `vnc_pass` are loaded/saved but never read (keep the struct fields — removing shifts plugin offsets; can drop load/save + export entry). `_reserved_temp_offset` is a deliberate placeholder.
  - Not dead: monocypher's unused API (vendored library), icons reached via `wxicon_set` / `waste_icon_for_label` / `moon_phase_slot`, `client_link_apply_state` / `video_*` (used by `web/` WASM client).

### 51. Fetch Log Files Without SSH/SCP
- **Status**: Done (2026-11-15, 728fb17): /logs HTML index + /log raw tail on :10081, 256 KB rotation in healthcheck.c + ui_launcher.sh.
- **Description**: Retrieving `/tmp/toonui.log` (and e.g. ui_launcher.log, integration logs) now needs SSH/SCP into the Toon. Wanted: download them from a browser.
- **Implementation**: FreeToon serves them on port 10081: `/logs` provides a browsable HTML list of all `/var/volatile/tmp/*.log` files with file sizes and download/view links, and `/log?file=<name>` streams the log directly. A direct icon link was added to the header of the remote web app.
- **Log rotation & capping**: `healthcheck.c` checks every 60 s and rotates `toonui.log` at 256 KB, and `scripts/ui_launcher.sh` watchdog checks all `/var/volatile/tmp/*.log` every 60 s, truncating in place with a `.1` copy kept.

### 52. Direct Solar Inverter Integration (Porting QML `solarPanel`)
- **Status**: Merged into #60 (2026-11-22): the plan of approach for porting the QML `solarPanel` app lives there.
- **Description**: The community QML app `solarPanel` (ToonSoftwareCollective / oepi-loepi) allowed rooted Toons to read solar power and cumulative yield directly from solar inverters over the local network (LAN / Wi-Fi) without needing a hardware meter adapter (ZonOpToon) or physical kWh submeter in the fusebox. Wanted: bring this capability natively into FreeToon.
- **Background & QML Architecture**:
  - The QML `solarPanel` app uses `inverters.json` and brand-specific plugin definitions (`solarpanel-plugins`) to query inverters (Enphase Envoy, SolarEdge, SMA Sunny Boy, Fronius, Growatt, GoodWe, APSystems, Hoymiles/OpenDTU, etc.) or local platforms (Home Assistant).
  - It retrieves two core metrics: current production (W) and total cumulative production (kWh).
  - To integrate with Toon's native energy graphs, it pushed data into `hcb_rrd` (`solar_flow` and `solar_quantity`) using `setRrdData`, emulating a hardware solar meter adapter.
- **FreeToon Status Today**:
  - `energy.c` already provides `energy_have_solar()` and `energy_solar_w()`, currently fed by hardware meter adapters, HomeWizard kWh meters (single or dual array), or Home Assistant.
  - FreeToon already has a fully functional Solar home tile and a dedicated "Zon" tab in Statistics (`screen_stats.c`), which queries `solar_flow` and `solar_quantity` from `hcb_rrd`.
- **Implementation Approach**:
  - **Inverter Driver / Poller (`solar_inverter.c`)**:
    - Settings under Instellingen → Integraties → **Zonnepanelen**: select inverter brand / type, IP address / hostname, optional API token/port.
    - Support the most common local LAN inverter endpoints natively (e.g. Enphase Envoy `/production.json`, SolarEdge local/Modbus, SMA WebConnect `/dyn/getDashValues.json`, Fronius Solar API, OpenDTU/Hoymiles `/api/livedata/status`, and a configurable generic JSON endpoint with custom JSON paths for W and kWh).
    - Polling interval ~10–30 s while daylight / connected.
  - **Feed `energy.c` & `hcb_rrd`**:
    - Feed live wattage into `energy_solar_w()` so the home Solar tile and remote web interface show real-time production.
    - Feed hourly and daily cumulative kWh into `hcb_rrd` via `rrd_push()` (or BoxTalk `SetRraData`), ensuring the "Zon" tab in Statistics populates full historical graphs.
  - **Conflict check**:
    - As with the original QML app, ensure direct inverter polling is disabled if a hardware meter adapter or HomeWizard solar meter is already bound, preventing double counting.

### 53. Unified Devices hub — one entry point for lights & plugs
- **Status**: Stage 1 released in 1.0.12 (hub by room, swipe / status-bar entry, handle removed) and in use since. Stages 2-3 (favourites, merged Apparaten tile, one-time migration notice) not started.
- **Decisions (2026-11-17)**: handle removed entirely from the LVGL home (the stock theme keeps its handle — no other entry there — but it now opens the hub); hub grouped **by room** (Hue rooms + HA areas merged by name, case-insensitive; devices without a room grouped per source); tile migration in stage 2 = silent conversion **plus** a one-time notice.
- **Stage 1 notes**: `screen_devices.c` (owned screen, max 96 rows); HA areas via one `POST /api/template` (`area_name()`) on list change / every 30 min (`ha_devices[].area`, not persisted); Hue room membership from `/groups` `lights` (`hue_group_t.light_ids`, `hue_light_room()`); backend screens via chips at the top; Verlichting + Slimme stekker tile taps open the hub; devices button left of the gear, envelopes shift one slot. Client (slave) Toons: HA devices are not mirrored, so they do not appear in the hub there (same as the old HA screen).
- **Problem**: Five entry points reach different things:
  - left-edge handle (Domoticz / HA logo or ⚡) and swipe-right on the thermostat half open **one** backend by fixed priority Domoticz → Hue → HA → Z-Wave (`open_lights_backend()` in `screen_home.c`) — a second system (e.g. HA next to Hue) is unreachable from home;
  - the handle floats left-middle and overlaps tiles;
  - **Verlichting** tile (`LT_LIGHTS`): 2 quick switches from Domoticz *or* HA pins *or* Z-Wave;
  - **Slimme stekker** tile (`LT_SMARTPLUG`): Z-Wave switch #0 only, tap opens the Z-Wave *management* screen;
  - sockets appear in the Hue, Domoticz and HA screens (HomeWizard section); favourites are set three ways (`domoticz_tile_idx1/2`, HA `pin_home`, Z-Wave index 0).
- **Proposal**:
  1. **"Apparaten" hub screen** listing devices of all enabled backends (Hue, HA, Domoticz, Z-Wave, HomeWizard sockets, efanlamp) with a small source badge, toggle, wattage where known, and ★ favourite. Filter chips Alles / Lampen / Stekkers / Overig. Backend screens remain as "Beheer" links (scenes, groups, pairing); Z-Wave include/exclude only under Settings.
  2. **One "Apparaten" tile** replacing Verlichting + Slimme stekker: shows the ★ favourites from any backend (2 at 2×2, 4 at 3×2, 6 at 3×3), title tap → hub. Migrate layouts (`LT_LIGHTS`/`LT_SMARTPLUG` → new type) and existing pins → ★.
  3. **No floating handle**: keep swipe-right (→ hub) and add a devices icon in the status bar next to the inbox envelope; hide it when the Apparaten tile is placed.
- **Order**: (1) hub + swipe/status-bar entry, drop handle — fixes overlap and the second-backend problem; watch Toon 1 memory (cap/paginate rows). (2) ★ favourites + merged tile + layout migration. (3) remove per-backend socket sections and old tile types after one release.
- **Open decisions**: remove the handle entirely vs. keep as off-by-default option; hub grouped by type (filter chips) or by room (only HA/Hue have rooms); silent migration of old tiles vs. one-time notice.

### 54. Meter adapter: analog solar (and analog elec/gas) pulse divider + solar display
- **Status**: Implemented 2026-11-17 (8147621 stats loggers, e03471b pulse step, 66da2fb solar source); sim-verified only — needs feedback from a tester with an analog (S0) solar or analog elec/gas meter after release. Open questions for testers: does hdrv_p1 answer SetMeterConfiguration (else the UI says "Niet bevestigd"), does the card show the new pulse value, do Zon tab history + Zonnepanelen tile show production.
- **Findings**:
  1. **No pulse setting.** Stock QML (`apps/eMetersSettings`) sets the pulse rate per resource with hdrv_p1 `specific1` action `SetMeterConfiguration`: `<devices><device uuid=…><solar><meterType/><divider/><dividerType/></solar></device></devices>`, and sends the default the moment a meter type is chosen (`setDividerMeterType`). FreeToon's Adapters → Beheren only sends `SetSensorConfiguration` (which input type), never a divider — an adapter switched to analog solar/elec/gas in FreeToon runs on hdrv_p1's own default; a divider set earlier in the stock UI is kept. Units/defaults (`Constants.js` `cValueUnits`): solar imp/kWh (def 10000) or Wh/imp; elec imp/kWh (def 1000) or Wh/imp, Ferraris rev/kWh (def 300); gas rev/m³ (def 100) or L/pulse. Current values come back per sensor in `usageDeviceInfo` (`divider`, `dividerType`, `meterType`).
  2. **Solar tile ignores the adapter.** `energy_have_solar()/energy_solar_w()` only know a HomeWizard kWh meter and the HA sensor; happ_pwrusage's `powerProduction` is only used to compute the net grid power.
  3. **Statistics → Zon reads loggers that don't exist.** `screen_stats.c` asks hcb_rrd for `elec_flow_prod`, `elec_quantity_nt_prod/lt_prod`, `solar_flow`, `solar_quantity` — "unknown logger" on .18. Stock/community names are `elec_solar_flow` (5min) + `elec_solar_quantity` (5yrhours/10yrdays) for a solar meter, `elec_produ_flow` + `elec_quantity_nt_produ/lt_produ` for P1 return delivery (seen in a user's config_hcb_rrd.xml and on .18).
- **Plan**: (a) divider field in the adapter editor for analog elec/gas/solar (read from usageDeviceInfo, write with SetMeterConfiguration, stock units/defaults); (b) meter adapter as third solar source for the tile; (c) fix the Zon logger names (try elec_solar_*, then *_produ). (c) can be checked on any Toon; (a) on .52 with the spare adapter's analog input; real numbers need a tester.

### 55. "Klok Studio": configurable clock faces as home tile and dim block
- **Status**: Done: released in 1.0.14; confirmed on Toon 2 (.16) and Toon 1 (.24) by the user (2026-11-18).
- **Implementation**: tile type `LT_CLOCKSTUDIO` (18, layout editor, page 1, min 2x2) and dim block `DB_CLOCKSTUDIO` (14, grid dim only, hidden by default). Faces: Automatisch, Klassiek analoog, Minimaal analoog, Vierkant analoog, LED digitaal, Gestapeld, Digitaal, Agenda. Themes Blauw/Paars/Wit/Rood/Groen, per-config colour overrides (background, foreground, accent, hour/minute/second hand), seconds, date, 12 h, scale 65-100 %, corner radius 0-40, title. Two configurations (home tile, dim block) in `toonui_clockstudio.cfg` (`home.*` / `dim.*`, no `settings_t` change). Settings: Instellingen > Scherm > Klok Studio, or the gear in the full-screen view (tap the home tile); changes apply live. Analog faces are custom-drawn in one object; each second only the second-hand area is redrawn, LED digits redraw once a minute. One home tile and one dim block (the layout shows each type once). Sim: `TOONUI_SIM_TIME=HH:MM:SS`, steps `csfull` / `csset:<0|1>`, `SIM_CAL=1` agenda mock.
- **Inspiration**: ReToon app Clock Studio by Nomzi Design (https://github.com/Vibestar/ReToon-apps/tree/clock-studio-duo, `clock-studio/`). That app is GPL-2.0-or-later and FreeToon is MIT, so this is a **native LVGL implementation written from scratch** — use the app only for the feature list, copy no code or assets.
- **Scope** (no world-map face — user decision):
  - Faces: classic analog, minimal analog, square analog (small/large), LED digital (chamfered segments), stacked (HH over MM), calendar (clock + upcoming appointments from FreeToon's existing calendar data: HA calendar / iCal feeds), auto (picks a face that fits the cell; small cells fall back to simpler faces).
  - Themes: blue, purple, white, red, green + per-tile colour overrides (background, foreground, accent, hour / minute / second hand).
  - Per-tile settings: face, theme, colours, seconds (second hand / blinking colon), date on/off, title, 12/24 h, scale (65–100 %), corner radius (0 = square).
  - Available as a home grid tile (layout editor) and as a dim block (dim layout editor), each with its own settings; tap on the home tile opens a full-screen view with the same settings.
- **Implementation notes**: retained objects, update only what changes each second (hands via rotation / line points, LED segments recoloured, not rebuilt) — keep Toon 1 CPU low (see ui_lazy.h). Settings per tile stored with the layout entry. Existing clock tile / dim clock (incl. moon phase) stay; Klok Studio is an additional tile type.
- **Later (separate)**: option B — a ReToon app host on QuickJS (ReToon app API levels 1–10) so ReToon apps run unchanged as separate downloads; large and a moving target, not planned.

### 56. Indoor humidity from the Toon's own sensor on screen
- **Status**: Done (2026-11-18): also a dim block `DB_CLIMATE` (02f76ff, Toon 2 only); option (3), new "Binnenklimaat" layout tile (`LT_CLIMATE`, appended to the enum; min 2x2): humidity big, air-quality word (coloured, "Lucht: Goed" on wider tiles), CO2 + TVOC line; "--" for unreported values. Not offered in the Toon 1 layout editor (no sensor). Sim-verified at 2x2 and 3x2.
- **Situation**: `toon_state.humidity` is already filled from the Toon 2's own sensor (BoxTalk `HumiditySensor` / thermostatInfo `currentHumidity`) and exported over MQTT and the PWA, and the classic theme has a "Luchtvochtigheid" tile — but the FreeToon dashboard shows it nowhere (`lbl_t_humidity` is a leftover of the old thermostat tile and always NULL). Toon 1 has no humidity sensor.
- **Options**: (1) add "RV 45%" to the dim screen's metrics row (TVOC / CO2 / CV bar / air quality) in `screen_dim.c` + `screen_dim_grid.c` — small; (2) small "RV 45%" on the home thermostat tile — small, but that tile is already full on Toon 1; (3) new "Binnenklimaat" layout tile (humidity + CO2 + TVOC + air-quality label) — append the LT_* value at the end of the enum. In all cases hide it when no value is reported (Toon 1).

### 57. Layout editor: pick an integration directly on page 2
- **Status**: Done (2026-12-12, 9404a96): the layout editor picks an app directly for an Integratie tile.
- **Situation**: since 85ff5df page 2's "+ Tegel" offers only "Integratie" (and Neerslag); the integration itself (e.g. Teletekst) is chosen afterwards by tapping the empty tile on the home screen. A user expected to find Teletekst in the editor list.
- **Options**: (a) clearer label, e.g. "Integratie (bijv. Teletekst - koppelen op het scherm)" plus one line of explanation; (b) list the installed integrations in "+ Tegel" on page 2 and place the tile already bound. Page-2 slots are bound by position (slot 4+i), so (b) must keep a binding with its tile when tiles are moved or deleted in the editor.

### 58. Release 1.0.14: first non-beta release
- **Status**: Published (2026-11-18), tag 1.0.14 on ed11e1a.
- **Contents**: OT bridge Proxy mode removed (b984bd1, a5e0531, adcb532); Klok Studio (#55); dynamic energy contracts (#44); Binnenklimaat tile and dim block (#56); thin dim-screen font option; brighter Neerslag dim block; Toon 1: half the animation sprites, Wi-Fi keyboard, dim energy-bar gap; release notes without CRLF "r". The "- beta" label next to the version in the update screen is gone; the Beta / dev channel stays for test prereleases.

### 59. Release 1.0.15: dynamic tariff per commodity, fixes, CI
- **Status**: Published (2026-11-19), tag 1.0.15 on 874d306.
- **Contents**: dynamic contract separately for electricity and gas (field request) + fix: 1.0.14 never saved the dynamic setting and surcharges (6aaca37); updates install exactly the release the Toon found, scripts from that tag (#32, 71a65b9); thermostat screen no longer redraws the whole screen twice a second (52ebf96); Toon 1 thermostat setpoint row no longer overlaps Water / Retour (a43ba76). Build side: lvgl submodule back on upstream + patches (a72f6fe), CI on every push (e6ea064 and follow-ups). First release that also ships the browser UI (index.html / index.js / index.wasm) since 1.0.12.

### 60. Solar production: one holistic approach (all sources, all users)
- **Status (2026-12-19)**: CLOSED by the user. What shipped: Omvormers (1.0.18; Enphase, Solis, Omnik, SolisCloud), SolarEdge cloud (#82), two inverters (#113), HA solar total (#71), Zon statistics. The status line on the Toon itself was not built (the status is on :10081/solar); reopen as its own item if users ask.
- **Status**: First part ships in 1.0.18 (#66): app "Omvormers" (Enphase, Solis, Omnik) in the catalog with min_toonui 1.0.18; the user has testers for all three brands. Still to do: Zon statistics in hcb_rrd, status on the Toon itself. Supersedes #52 (porting the QML `solarPanel` app is part of this).
- **Progress (2026-11-23)**:
  - Marketplace app `inverters` ("Omvormers", 0.1.0) in freetoon-integrations (832073e): C daemon, drivers Enphase Envoy (firmware < 7 plain HTTP; 7+ HTTPS + owner token, pasted or fetched via Enlighten login.json + entrez `/tokens`, cached per Envoy address), Solis / Ginlong and Omnik WiFi sticks (`/status.html`, `/js/status.js`), SolisCloud API (HMAC-SHA1). Omnik portal and the old Solarman portal left out (dead). In the catalog with `"min_toonui": "1.0.18"` (ships with the 1.0.18 core; testers for all three brands are available, so no separate test round first).
  - Contract: the app POSTs `/api/v1/solar/source` on 127.0.0.1:10081 (`power_w`, `today_wh`, `total_wh`, `ok`, `msg`; loopback only) instead of a BoxTalk service: same channel the other apps use for `/state`.
  - Core: `solar_app.c` keeps the reading; `energy_solar_w()` / `energy_have_solar()` take the app first while it is active (posts < 10 min, a reading in the last 24 h, so a sleeping stick at night keeps the source), then HomeWizard, HA, meter adapter. One source at a time.
  - Settings via the manifest (decision 2026-11-23: web page + manifest, not a UI plugin): `app_settings.c` builds a generic form from the manifest's `settings` block (select / text / secret, `show` per TYPE, `guards` = secrets that must be typed again when the address changes; secrets write-only, file 0600). Page `:10081/solar` shows the active source, the app's status and its form; linked from the /logs page. `minijson.c` (path lookup, shared with the app) parses manifests and answers.
  - Tested: app `make test` (44 checks: parsers, MD5/SHA-1/HMAC vectors, SolisCloud signature vs openssl); e2e with the sim and synthetic mocks (stick, Envoy old/fw7 with 301 + Bearer, SolisCloud with real signature check, guards, cross-site 403, non-loopback 403, no secrets in page/logs); daemon binaries ran on .16 and .24 (curl 7.50 on Toon 1, TLS to the real SolisCloud). Not tested: the Enlighten token fetch (needs a real account), real inverters.
  - Version gate: catalog `min_toonui` 1.0.18 (Toons 1.0.8+ show "Vereist 1.0.18"); on top of that the app's tile says "Vereist FreeToon 1.0.18" when the core answers the source post with 404 / 401, which covers `/api/install` and Toons older than 1.0.8. New core imports `getpeername` and `fdopen`: resolved by the device linker on .24 and .16 (`ld.so --verify`), ABI baselines refreshed.
  - Zon statistics (built 2026-11-23, not on a device yet). Found: HomeWizard kWh meters only fed the live W (tile, dim, "Huidig"), their counters were never read and nothing reached hcb_rrd, so the Zon tab fell back to P1 net export (or stayed empty with a HomeWizard P1). **Decision (user): all reported solar production adds up**, live and in the statistics (two sources on the same panels count twice: set up one).
    - `solar_acc.c` (host test `make test-solar`, 25 checks): one running total in Wh; each source adds only its own increase (lifetime counter, daily counter with the new day detected, or power integrated with gaps > 3 min not bridged), so sources appearing, going offline or resetting never make it jump. Persisted in `/mnt/data/freetoon_solar_acc.dat`.
    - `solar_rrd.c` (master): every 10 s feeds HomeWizard kWh 1+2 (`total_power_import/export_kwh`, the larger counter), the inverter app (`total_wh`, else `today_wh`), the HA sensor (W) and the meter adapter's solar meter (W); writes the total to `elec_solar_quantity` 5yrhours / 10yrdays at the end of each hour / UTC day (closed bins, END label, re-sent after 10 min) and the 5-minute average W to `elec_solar_flow` 5min. Creates the loggers when missing (stock layout; .24 has none, .16 has `elec_solar_quantity` bound to a device and no `elec_solar_flow`). Loggers that sample a device are pointed at placeholder while FreeToon has its own sources (device saved in `/mnt/data/freetoon_rrd_solardev.cfg`, given back when none is left); the total continues from the logger's last value.
    - `energy_solar_w()` / `energy_have_solar()` sum all sources (was: one at a time); /solar lists every source that counts.
    - Tested on .16 (2026-11-23/24, master; two fake kWh meters of 3.6 kW served by the Toon's own lighttpd on 127.0.0.1 and its LAN IP): `elec_solar_quantity` taken over (device saved), `elec_solar_flow` created, 5-minute values 7200 W (both meters summed), every hour 00:00-14:00 written (+7160..7180 Wh per hour), the day at 01:00 CET (UTC midnight), shown on the Zon tab. Restart at 09:58:30: the missed 10:00 hour was written at start (a63da45). Sources removed + restart: the saved device was given back. Then the test archive was restored from the backup; `elec_solar_flow` (created) keeps 7200 W test values for its 31 days.
    - Not tested yet: the inverter-app and HA paths, and continuing from real Eneco history (.16's old solar logger only held NaN).
  - Next: a status line on the Toon itself.
- **Problem**: solar today has three unrelated entry points, none of them usable for a non-technical user without extra hardware: HomeWizard kWh meter (`hw_kwh_host` / `hw_kwh2_host`, needs a meter in the fuse box), meter adapter S0/analog solar (#54, rare, untested on real hardware), Home Assistant (`ha_solar_entity`, live W only). `energy_solar_w()` (energy.c) picks the first one that's set. The P1 meter only sees net export, not production.
- **Gaps**:
  - No route without Home Assistant or extra hardware (the old QML `solarPanel` app read inverters directly).
  - Home Assistant: only live W from one hand-picked entity; the kWh total isn't read, so the Zon statistics (`elec_solar_flow` / `elec_solar_quantity` in hcb_rrd) stay empty. HA's Energy dashboard already knows the solar kWh sensor (websocket `energy/get_prefs`); the W sensor is usually on the same device (`device_class: power`).
  - No rule against counting the same panels twice when several sources are configured.
- **Inverter landscape** (from general knowledge, verify before building): readable on the home network: Enphase Envoy, SMA, Fronius, OpenDTU / AhoyDTU (Hoymiles); often cloud-only (account + API key) or Modbus: Growatt, Huawei, newer SolarEdge, GoodWe, Solax, Sungrow.
- **To decide in the design**:
  - One "Zonnepanelen" settings entry that lists every source (inverter, HomeWizard kWh, meter adapter, HA) with one active source, instead of separate settings per integration.
  - Which inverter brands first; auto-discovery on the LAN so users needn't know the IP.
  - Whether cloud-only brands are in scope at all (API keys are what these users want to avoid).
  - HA: auto-pick the solar sensor from the Energy dashboard, and store the kWh total so statistics fill.
  - Every source writes live W + hourly/daily kWh into hcb_rrd the same way (only closed bins, as for the HomeWizard sockets in #48).
  - Before starting: ask users (forum) which inverter brands they actually have.
- **Decisions (2026-11-22)**:
  - Split: the core owns the solar pipeline (source choice, `energy_solar_w()`, hcb_rrd writing, tiles / dim / stats / remote page, no double counting); inverter drivers are a marketplace app. Matches STRATEGY pillar B ("solar as marketplace apps") and "no built-in integrations the maintainer cannot test".
  - oepi-loepi (author of the QML `solarPanel` app and `solarpanel-plugins`) is in the team, so porting his driver logic is fine (both repos carry no license file; get his OK on the license of the port, MIT like the rest).
- **The QML app (studied 2026-11-22, ToonSoftwareCollective/solarPanel 1.4.13 + solarpanel-plugins)**:
  - 38 plugins in `inverters.json` (JS downloaded at run time). Local (~13): Enphase (old Envoy), Fronius, SMA, OpenDTU, Zeversolar, Omnik, Kostal, SAJ, FP4ALL, Domoticz, Home Assistant (2x), HomeWizard. Cloud (~25): Growatt, GoodWe SEMS, SolarEdge, Huawei FusionSolar, Solis / SolisCloud, Hoymiles, APS, Deye, Fox, Solax, Delta, Canadian Solar, Autarco, Solarman, PVOutput, Zonneplan, Enphase Enlighten / token. The "-T" variants get tokens through `solarPanel.sh` (curl).
  - Reads current W, total kWh, today kWh; up to two inverters; own use = production minus P1 export; 6 tile variants; today / day / month graphs with sunrise/sunset (Buienradar); JSON for phones at `/solar.html`.
  - hcb_rrd: merges three loggers into config_hcb_rrd.xml and reboots (`elec_solar_flow` 5 min avg, `elec_solar_quantity` 5yrhours + 10yrdays "last", `elec_produ_flow`), then `setRrdData` per 5 min / hour / day.
- **Architecture**:
  - Contract: one BoxTalk service (e.g. `solarSource`) every source speaks: `power_w`, `total_kwh`, optional `today_kwh`, per-inverter index. Third-party apps only need this contract.
  - Core `solar.c`: exactly one active source (inverter app, HomeWizard kWh, Home Assistant, meter adapter) -> `energy_solar_w()`; creates the loggers via `SetObjectConfig` (no config edit, no reboot, as #48) and writes closed bins only; the app never writes hcb_rrd itself.
  - Migration for QML-app users: their loggers have the same names but other `deviceUuid`s; repoint via `SetObjectConfig` keeps the history.
- **Phases**:
  - 0. Forum poll which brands users have; testers per brand (no driver to stable without a real inverter).
  - 1. Core pipeline, testable in the sim with a synthetic fake source (like `tests/homey_mock.py`): `solar.c`, one "Zonnepanelen" settings entry listing every source, rrd writer, HA kWh sensor from the Energy dashboard (`energy/get_prefs`). Already useful on its own: HomeWizard and HA users get filled Zon statistics.
  - 2. Marketplace app "Omvormers", local brands first (Fronius, SMA, OpenDTU / AhoyDTU, older Enphase, Zeversolar, Omnik, Kostal, SAJ); Domoticz / HA / HomeWizard stay in the core. Settings: a UI plugin `.so` (as Stocks / Sonos) or, preferred, settings fields declared in the manifest (STRATEGY pillar B; helps every app, needs a manifest extension first).
  - 3. Cloud brands, opt-in and clearly labelled (same app or a separate "Omvormers (cloud)" app; open decision). Passwords / tokens never in logs or the diagnose report.
  - 4. Extras from the QML app: own-use tile / dim block, two inverters summed, sunrise/sunset in the day graph, 5-min "today" graph.
- **Risks**: double counting (one active source is a hard rule); Toon 1 CPU (poll ~30 s, slower at night, as the app does); cloud APIs change often (Growatt / Huawei fixes fill the app's changelog), another reason for app ownership per brand.
- **Open decisions**: cloud brands in the same app or a separate one; app settings via UI plugin or manifest extension; start phase 1 now.

### 61. Release 1.0.16: diagnose report, Ketel dim block, OT bridge and boiler-type safety
- **Status**: Published (2026-11-20), tag 1.0.16 on efcab22 (binaries built from 2fa940f, same code). The Toon 1 serial-line fix of the diagnose report (6c39643) came after the tag and ships with 1.0.17.
- **Contents**: diagnose report for support without SSH (56bde25, 990807c: :10081/diag, port 80 /freetoon-diag.txt under both UIs); dim block "Ketel" with flow / return / CH pressure (efcab22); OT bridge "Draadloos" renamed "Via OTGW" and only allowed with an OTGW host, quby_bridge gets the configured host instead of a built-in test address, updates fall back to Direct without one (9266104); no automatic switch of the boiler type to On/Off outside the user's own OpenTherm check (489579a); calendar backs off for a dead feed instead of retrying every 10 s (b5ef15f); classic dim: units under the bar values (2d86a50), NILM label removed from the forecast strip (7e14166); missing glyphs in the big readout fonts fall back to Montserrat 48 (178f1a8); waste: no provider fetch without an address (96dc739).

### 62. "Via OTGW" (wireless OT bridge) never worked on a Toon 1: boiler UART is ttymxc1 there
- **Status**: Open (2026-11-20), low priority (experimental mode, no known Toon 1 user with an OTGW).
- **Finding**: the boiler UART is `/dev/ttymxc0` on a Toon 2 but `/dev/ttymxc1` on a Toon 1 (Z-Wave: ttymxc1 on a Toon 2, ttymxc2 on a Toon 1; checked on .16 and .24 via `/proc/<happ_thermstat>/fd`). quby_bridge, ot_mode_switch.sh, ui_launcher.sh, install.sh (RELEASE_UART) and the settings / adapters screens hard-code ttymxc0 (~35 places). On a Toon 1 "Via OTGW" therefore bind-mounts its PTY over an unused line: happ_thermstat keeps talking to the boiler module on ttymxc1, the bridge never sees OT traffic. Harmless, but the mode does nothing there. The umount / release steps for Direct are no-ops on a Toon 1 for the same reason (nothing was mounted).
- **Fix options**: (a) detect the line at run time (the one happ_thermstat holds, or by model: arch.conf without "nxt" = Toon 1 -> ttymxc1) in one shared place and pass it to quby_bridge (`-d <dev>`, new option) and the scripts; (b) hide "Via OTGW" on a Toon 1 until (a) is done. Test on .24 only with a spare OTGW; Toon 1 .24 has no boiler.
- **Related**: diagnose report already lists every ttymxc holder (6c39643); #61.

### 63. CH pressure warning still shown for the "CV druk te laag 0,6" reporter
- **Status**: Done: fixed in 49bc2f4 (2026-11-26, released in 1.0.23). The reporter's diagnose report showed happ_thermstat answering BoilerChPressure = 6.00, which FreeToon read as decibar (0.60 bar); a unit is now only guessed for a real CH pressure (0.2-4 bar / 10-40 decibar / 100-400 centibar), anything else counts as no value. Confirmed solved by the user (2026-12-12).
- **History**: user report (2026-11-17) "CV druk te laag 0,6" with a boiler that reports no pressure. 86228f4 / 65386fc: hcb_rrd seed ages out after 6 h, but only once a live reading was seen. 3f472c4: the seed also ages out when happ_thermstat answers the BoilerChPressure query WITHOUT a value (>= 3 times; first one logged in full, format still unknown). The reporter still sees the warning (2026-11-20).
- **Unknown**: his FreeToon version (3f472c4 is in 1.0.12+); whether his happ answers the query at all, with a value, or valueless in a format the parser misses; where the 0.6 comes from (rrd seed, a live value, OTGW, the master via client_link).
- **Next steps**: ask his version and a 1.0.16 diagnose report (`http://<ip>/freetoon-diag.txt`; its toonui.log section includes the `[bxt]` pressure lines and the first valueless answer). Depending on the answer: fix the valueless-answer detection, or add a setting to hide the pressure / the low-pressure banner for boilers without a sensor (the "suppress switch" idea from 2026-11-17).

### 64. On/Off warm-air heater fires under the Eneco GUI but not under FreeToon: serial capture for 1.0.17
- **Status**: Done. Ketel-log shipped in 1.0.17 (#65). The reporter's case is explained (2026-11-24): the living-room master Toon has no boiler, the boiler is wired to his second Toon in a cold room (Thermostat+ "Local" under Eneco); solved by "Ketel via andere Toon" (#70, 1.0.20).
- **Built** (2026-11-21): `ttysniff/ttysniff.c` + `build.sh` (10 KB, glibc <= 2.21), `scripts/ketellog.sh` (start/stop/status/expire/note; drops the hook and restarts happ clean if it does not answer within 30 s with the tap), `freetoon_diag.sh` (status line per minute, expiry, report section), toonui `ketellog.c`: "Ketel-log" button on the Adapters screen (Keteladapter card; hidden without the tap) and a start/stop block on the :10081 /logs page (POST behind the web login; GET /ketellog public). install.sh installs/uninstalls both.
- **Verified on .16**: stock happ_thermstat sets the boiler UART to **4800 8E1** itself at every start (answers the parity question; quby_bridge's old 8N1 proxy explains "ketelmodule niet gevonden"). Tap reloads across ot_mode_switch / UI switches, header labels ui=qt-gui / ui=freetoon, self-stop at the deadline, hook removed by the diag loop, port 80 serves the log. ~2 KB/min without heat demand (~120 KB/h).
- **Toon 1 (parked, 2026-11-21, Toon 2 only for now)**: the tap builds with the Toon 1 toolchain (armv5 soft-float, only GLIBC_2.4; strip `.note.ABI-tag` like toonui) and already matches ttymxc1. Blocker: the Toon 1 `/etc/init.d/HCBv2` (checked on .24) has no `/tmp/etc-default-HCBv2` hook, it only sources `/etc/default/HCBv2` on flash. Plan if wanted: install.sh appends one guarded line `[ -f /tmp/etc-default-HCBv2 ] && . /tmp/etc-default-HCBv2` there (Toon 1 only, once, atomic + `sh -n` + backup; uninstall removes it); then ketellog.sh works unchanged. Avoid an inittab `ther` wrapper (HCBv2 rewrites its rows). Test on .24 (happ holds ttymxc1, no boiler).
- **Facts** (two diagnose reports, 2026-11-21): very old warm-air unit, genuinely On/Off (boiler_type = 1 is correct; the Eneco GUI says On/Off too). Direct mode, no OTGW, no qbri, nothing mounted over ttymxc0, happ_thermstat holds the port under both UIs. Under FreeToon at setpoint 24 the write is accepted (`HTTP roomSetpoint=2400 rc=0`), happ reports ControlSetpoint 90 and BoilerBurnerMinutes counts up every minute: the heat demand reaches happ_thermstat, so it gets lost below it (happ -> boiler module -> relay). FreeToon never sets termios on the port (no stty / tcsetattr anywhere), so 8N1/8E1 drift from our side is unlikely.
- **Correction**: 489579a blamed this report on an OpenTherm boiler flipped to On/Off. Wrong for this user; that fix is still right but does not solve his problem.
- **Suspect**: every switch to the Eneco GUI restarts happ_thermstat (`ot_mode_switch.sh off`), so "Eneco works" may really be "a freshly started happ_thermstat works". happ_thermstat was also restarted during the FreeToon session (pid newer than toonui) without a FreeToon log line explaining it. His FreeToon test with demand lasted only ~3 minutes.
- **Plan**:
  - `boxtalk_re/ttysniff.c` (LD_PRELOAD, passive, inside happ_thermstat only): one 7-byte frame per line instead of one line per byte; hook `tcsetattr` / `ioctl(TCSETS*)` to log baud/parity/stop bits; header per process start with the active UI (`/mnt/data/ui_choice`); self-stop at `TTYSNIFF_UNTIL` (epoch) and at a ~20 MB cap. Match any ttymxc happ opens (Toon 1 = ttymxc1, #62), but release for Toon 2 only.
  - Loading: stock `/etc/init.d/HCBv2` sources `/tmp/etc-default-HCBv2` (line 59, after `XTRAARG=$2`, before the exec) - verified on .16. Write `[ "$XTRAARG" = happ_thermstat ] && export LD_PRELOAD=/mnt/data/libttysniff.so TTYSNIFF_UNTIL=<epoch>` there, then restart happ_thermstat. RAM only, gone after a reboot; the restart by a UI switch reloads the tap, so one capture spans both UIs. (On .16 /tmp -> /var/tmp/; mind the sometimes-broken /tmp symlink.)
  - Start: button "Ketel-log starten (60 min)" in FreeToon (Settings -> Support and/or :10081/diag). Removes a stale hook past its deadline.
  - freetoon_diag.sh loop (runs under both UIs): every 60 s append time, UI, setpoint, room temp, burnerInfo, currentInternalBoilerSetpoint to the capture; report section with status + summary; serve the full log as `http://<toon>/freetoon-ketellog.txt` (symlink in /qmf/www like the report).
  - Test on .16 first, including the switch to Eneco and back (brief heating-control gap from the happ restart).
- **Test script for the reporter**: in FreeToon, Instellingen -> Adapters -> Keteladapter card -> "Ketel-log" (or the :10081/logs page); setpoint 2 °C above room, wait 10 min, note whether it fires; set back, switch to the Eneco GUI, repeat; send `freetoon-ketellog.txt` + `freetoon-diag.txt`. Compare the frames to the boiler module during demand.

### 65. Release 1.0.17: Homey, Verlichting tile chooser, Ketel-log
- **Status**: Published (2026-11-22, non-prerelease, tag on a9fc32c). Prepared in release_v1.0.17/ (built from the "chore(release): 1.0.17" commit, BUILD_VERSION=1.0.17, helpers copied from 1.0.16 as their sources are unchanged, index.* from web/build.sh, libttysniff.so from ttysniff/build.sh). To publish: push, tag 1.0.17 on the release commit, publish non-prerelease with all files incl. `libttysniff.so`.
- **Contents**: Homey Pro (2023) support (#28: Settings -> Homey and :10081/homey, devices hub + Homey screen, remote page Lampen card; locks and garage doors read-only); Verlichting tile chooser (long press; Domoticz, HA, Homey, Z-Wave; old choices kept until the first change) with a tip on the Apparaten screen; Ketel-log boiler serial capture for support (#64, Toon 2; 118918a, 763f989); client mode: boiler flow/return temperatures from the master (5e91605); classic home: accent border on the selected programme, programme switch in sync, Toon 1 outlines (e00f046); diagnose report lists every serial-line holder (Toon 1 boiler = ttymxc1, 6c39643).

### 66. Release 1.0.18: solar via the inverter, meter adapter solar, dim fixes
- **Status**: Published (2026-11-23, non-prerelease, tag 1.0.18 on 46751cf). Prepared in release_v1.0.18/ (built from the "chore(release): 1.0.18" commit, BUILD_VERSION=1.0.18, helpers and libttysniff.so copied from 1.0.17 as their sources are unchanged, index.* from web/build.sh). To publish: push freetoon-lvgl, tag 1.0.18 on the release commit, publish non-prerelease with all files; then push freetoon-integrations (a5378bc: the `inverters` catalog entry needs `min_toonui` 1.0.18, so the tag must be exactly 1.0.18).
- **Contents**: solar from the inverter (#60: core source `/api/v1/solar/source`, `/solar` web page with the form from the app's manifest; app "Omvormers" 0.1.0 for Enphase Envoy, Solis stick / SolisCloud, Omnik); meter adapter analog solar: "Zon nu" / "Verbruik nu" from the powerUsage dataset like the stock tiles (63a9318, not yet verified on a real analog sensor); dim water flow under the setpoint instead of through the room temperature (76ebf01); moon phase ~3.5 days late fixed, weather icon in a low dim block no longer cut in half (212ac20); clock tile moon icon and its setting removed (79b2014).

### 67. Verlichting tile make-over: up to 8 lights, sliders, Hue
- **Status**: Ships in 1.0.19 (#69); seen working on .16 by the user (2026-11-24).
- **Request**: more lights on the Verlichting tile (at least 4, configurable), sliders where possible. Decisions: max 8, sliders where they fit, Hue as a source.
- **Built**:
  - `tile_lights.c`: 8 places (`tile_light1..8`; 3..8 appended to `settings_t`, so the plugin ABI is unchanged; "auto" stays for 1 and 2 only). New sources `hu:<lamp>` and `hg:<room/zone>` (Hue). `tl_level()` / `tl_set_level()`: Domoticz dimmers (new `domoticz_set_level_async`), HA lights (new `dimmable` flag from `supported_color_modes`; poll buffer 768 -> 2560 bytes so it fits), Homey `dim` (switches on first), Hue lamps and groups. Z-Wave stays on/off. Pins from the Domoticz / HA / Homey screens fill the places the tile shows (`tl_set_capacity`).
  - Tile (`screen_home.c`): rows follow the tile size (2x2 = 2 as before, 4x4 = 5, a wide tile two columns, max 8); empty places leave no gap. A slider in the row when the name keeps ~120 px (not on Toon 1); otherwise the row shows the level ("70%") and a long press opens a dim popup (slider, on/off, "Lampen kiezen"). Geometry is only re-applied when it changes; idle redraw 0.00 screens/s with 5 and 8 lights (Toon 1 and 2).
  - Chooser (`screen_tile_lights.c`): 8 place chips, pick a place then tap a light (tap again clears it, a light moves when it was elsewhere); places the tile is too small for are greyed with a hint; "dimbaar" marks; Hue rooms/zones and lamps listed.
  - `ui_label_set_text_cached()` (ui_lazy.h): LONG_DOT labels hold the cut text with "...", so `ui_label_set_text()` re-set a cut name every tick (a redraw per second per long name; the old 2x2 tile had it too). 36 other LONG_DOT labels in the tree may have the same issue where they are refreshed periodically.
  - Remote page "pin", Homey home button and HA T-labels (T1..T8) know all 8 places. Sim: HA starts with `HA_SIM_TOKEN` + `enable_ha`/`ha_host` in the cfg.
- **Tested in the sim**: Hue mock (lamps, room, zone), synthetic HA mock (dimmable colour light, onoff light, switch: `brightness_pct` sent from the slider), `tests/homey_mock.py` (an off light dimmed: `onoff=true` then `dim`), chooser taps, dim popup on Toon 1, ASan/UBSan runs, device builds + ABI checks. Not tested: Domoticz Set Level against a real Domoticz, real Hue bridge, real devices.

### 68. Schakelschema: plugs and lights on/off at set times (successor of the QML app "Slimme stekkers")
- **Status**: Ships in 1.0.19 (#69). Tested on .16 by the user (2026-11-24): a lamp switched by a rule. Follow-ups in the same release: "Willekeurig +/-20 min" per rule (a8cdd8e, holidays; a fixed shift per rule and day), the QML import takes only Z-Wave uuids (f5a2626; .16 had "domoticzLamp TV" entries).
- **Request**: a function like (or better than) oepi-loepi's ToonStore app "Slimme stekkers" (plugSchedule): Z-Wave plugs (and Hue-driver switches) on/off at a time on chosen weekdays; it ran inside qt-gui, missed every moment while the UI was down, and sent each command twice. Decisions (user): every device FreeToon can switch, clock + sun times, Toon screen + web page, import the QML rules once.
- **Built**:
  - `switch_sched_core.c` (host test `make test-schedule`, 32 checks incl. Amsterdam sunrise/sunset, DST day, weekdays, catch-up, save/load, QML import): rule = device ref (tile_lights.h) + on/off + clock time or sunrise/sunset +-180 min + weekdays + active. Due = most recent occurrence not handled yet and at most 3 h old (a restart or power cut still switches afterwards); per device only the latest due occurrence is executed (restart at 09:00 after "on 07:00" + "off 08:00" gives "off"); a saved rule starts handled up to now. Stored in `/mnt/data/freetoon_schedule.cfg`.
  - `switch_schedule.c`: LVGL timer every 15 s on the master (client Toons show a note; the headless WASM host runs no schedule), every command sent again on the next tick; sun times for the weather Lat/Lon, else mid-NL; imports `/mnt/data/tsc/plugSchedule_userSettings.json` once (as `zw:<uuid>`; Hue-driver uuids from the QML app have no FreeToon equivalent and simply match nothing).
  - Explicit on/off per source: `ha_device_set_on_async`, `hue_light_set_on_async`, `zwave_set_switch_uuid` (new), Domoticz On/Off, Homey onoff, Hue groups, HomeWizard sockets; `tl_set_on_ref()`. `tl_enumerate()` lists every switchable device once for the tile chooser, the schedule picker and the web page; HomeWizard Energy Sockets (`hs:<ip>`) are a source now, also on the Verlichting tile.
  - Toon: Apparaten -> "Schakelschema" chip -> `screen_switch_schedule.c` (list with next action and active switches, editor with device picker, Aan/Uit, Tijd/Zonsopkomst/Zonsondergang, -/+ steps, weekday buttons). Idle redraw 0.00 screens/s.
  - Web: `:10081/schema` (behind the web login, POSTs same-origin only), linked from /logs.
  - New import `sincos` (sun calc): exported by libm on .24 and .16, binaries resolve with the device linker (`ld.so --verify`), ABI baselines refreshed.
- **Tested**: host tests; sim renders Toon 1 + 2; a due rule switched within one tick and was marked handled, an already handled one did not; a rule created through the screen taps; /schema add / edit / toggle / delete, cross-site 403, missing device / day / bad time refused; ASan/UBSan run over the screen. Not tested: switching real devices from a schedule on a Toon.

### 69. Release 1.0.19: Verlichting tile, Schakelschema, Zon statistics
- **Status**: Published (2026-11-24, non-prerelease, tag 1.0.19 on 4b412bc). Prepared in release_v1.0.19/ (built from the "chore(release): 1.0.19" commit, BUILD_VERSION=1.0.19, helpers and libttysniff.so copied from 1.0.18 as their sources are unchanged, index.* from web/build.sh). To publish: push, tag 1.0.19 on the release commit, publish non-prerelease with all files. Also push freetoon-integrations (4f8d649: Omvormers 0.1.1, Envoy over HTTPS when plain HTTP is closed; no core change needed).
- **Contents**: Verlichting tile up to 8 lights with sliders and Hue (#67); Schakelschema with sun times and "Willekeurig +/-20 min", on the Toon and on :10081/schema, one-time import of the "Slimme stekkers" app (#68); HomeWizard Energy Sockets as a light source; Zon statistics from every solar source, summed, and live solar power summed (#60); classic home: programme border also with the programme off; dim forecast: optional night temperature (Instellingen -> Scherm); Marketplace rows fit long descriptions; LONG_DOT labels no longer redrawn every second.

### 70. Ketel via andere Toon (Thermostat+ "Local" style)
- **Status**: Ships in 1.0.20 (#73). Tested on .16 (sender) -> .24 (boiler side) 2026-11-24: on 30.0, off 6.0, safety net 6.0 after 900 s; heartbeat peer check only in client mode (15ccc8e).
- **Why**: a user has the master Toon in the living room but the boiler is wired to a second Toon in a cold room. Under Eneco, Thermostat+ "Local" let the living-room Toon decide and the boiler Toon execute.
- **How** (boiler_remote.c): Instellingen -> "Ketel via Toon" on the living-room Toon: IP of the boiler Toon, on / off setpoint (default 30 / 6 °C). Every 10 s the own happ_thermstat burnerInfo (1 or 3 = heat demand) is read; on a change, and every 60 s, the boiler Toon's happ gets setSetpoint (on or off value) and its programme is switched off (changeSchemeState 0). Works with stock Eneco or FreeToon on the boiler Toon. Own happ silent 5 min: off setpoint sent.
- **Safety net**: when FreeToon runs on the boiler Toon, the sender also POSTs a heartbeat to its /api/v1/boiler/remote (private / loopback peers only; with a master_host set, only that peer). After 15 min without one, the boiler Toon sets its own happ to the off setpoint, once. Without FreeToon there the boiler stays on the last setpoint if the living-room Toon dies (the modal says so).
- **Tested**: e2e in the sim with two FreeToon instances and two mock happs (demand on / off / on, sender killed: boiler Toon fell back to 6.0 after the silence window); modal renders Toon 1 + 2 incl. live status. inet_ntop verified on .24 and .16 (ld.so --verify), baselines refreshed.

### 71. Home Assistant: lifetime solar total sensor for the Zon statistics
- **Status**: Ships in 1.0.20 (#73); sim-tested only.
- **What**: Instellingen -> Home Assistant -> "Zon totaal (kWh)" (settings.ha_solar_total_entity, appended at the end of settings_t; ha_state.solar_total_wh / have_solar_total appended to ha_state_t). Unit from unit_of_measurement: kWh / Wh / MWh, anything else refused with one log line; unknown / unavailable ignored. When set, solar_rrd counts its increase (SACC_LIFETIME, id "ha:total:<entity>") instead of integrating the W sensor, so gaps (restarts, HA sending no update for a steady value) lose no energy; the W sensor stays for the live tiles only (never counted twice). /solar page source shows "Home Assistant (totaal)".
- **Tested**: sim against a synthetic HA mock: kWh and MWh converted, W refused, unavailable ignored; modal renders Toon 1 + 2. The accumulator path itself is covered by tests/solar_acc_test.c; not tested on a Toon with a real HA.

### 72. Homey flows tile
- **Status**: Ships in 1.0.20 (#73); sim-tested against the Homey mock only.
- **What**: new home tile type LT_HOMEY_FLOWS ("Homey flows", min 2x1, Toon 1 + 2, layout editor palette). One button per chosen flow (homey_start_flow: flows with the "This flow is started" card); green check / red cross for 1.5 s after a tap. As many buttons as fit (min ~130 px wide, max 8); a one-row tile hides the title. Long press on the tile opens the chooser (tile_flows.c, sim screen "tileflows"): 8 places as chips, tap a flow to put it on the selected place, again to remove. settings.tile_flows (appended to settings_t): "auto" = the first flows Homey lists, else comma-separated flow ids.
- **Tested**: sim vs tests/homey_mock.py: 6x3 / 4x2 / 2x1 on Toon 1 + 2, tap triggered "Movie Evening" on the mock (POST .../trigger -> 204), long press opened the chooser. Toon 2 binary built, abi-check OK.

### 73. Release 1.0.20: Ketel via andere Toon, Homey flows tile, HA solar total
- **Status**: Published (2026-11-25, non-prerelease, tag 1.0.20 on af25a98). Prepared in release_v1.0.20/ (built from the "chore(release): 1.0.20" commit, BUILD_VERSION=1.0.20, helpers and libttysniff.so copied from 1.0.19 as their sources are unchanged, index.* from web/build.sh).
- **Contents**: Ketel via andere Toon (#70, Thermostat+ "Local" style, with safety net when the boiler Toon runs FreeToon); Homey flows home tile (#72); Home Assistant lifetime solar total sensor for the Zon statistics (#71).

### 74. Marketplace apps on the home page and the dim screen
- **Status**: Implemented (2026-11-25, f1f5f8e), tested on .16 by the user with the Verkeer app (home tile + dim block); ships in the next release.
- **Why**: a marketplace app (e.g. Verkeer) could only take the place of one of the four fixed tiles (Energie / Familie / Ventilatie / Water, long press) or go on page 2; the layout editor's "Vervang type" never listed apps, and the dim screen had no app block.
- **Home**: the "Integratie" tile type (LT_SLOT) is now allowed on page 1 of a custom layout, up to 4 (TILE_SLOT_HOME_0..3, settings.tile_slot_home[4], keys tile_slot_home_N); the k-th in layout order uses slot HOME_0 + k. Rendering shared with the page-2 slots (render_assignable_slot); tap opens the app, an unbound tile or a long press opens the chooser.
- **Dim**: new dim block DB_INTEG "Integratie" (default hidden) showing the app's title / value / subtitle; the app is TILE_SLOT_DIM (settings.tile_slot_dim), chosen in the dim layout editor: long press on the block -> "App kiezen" (apps only).
- **Sim**: screen modes now call tile_slots_init() (apps from /mnt/data/integrations); SIM_INTEG_VALUE="<id>|<value>|<subtitle>" stands in for an app's tile post.

### 75. Hourly forecast: wind arrow too close to the wind direction text
- **Status**: Fixed (2026-11-25), sim-checked on the forecast cards (Toon 1 + 2); the per-day hourly table has no hourly data in the sim, check on .16. The same overlap was in the forecast screen's hour cards (label at 20 / 26 px, arrow 32 px): both now start the text after the arrow's width plus a gap.
- **What**: on the hourly forecast of a day (screen_weather_hourly.c) the rotated wind arrow sits at `col_wind_x` and the "ZW 4 Bft" label at `col_wind_x + SX(28)` (line ~237): the arrow (rotated around its centre, so wider than its 24 px when diagonal) touches the text. Give the label more room (e.g. arrow width + SX(10), measured from the image) on Toon 1 and Toon 2.

### 76. Dim forecast strip: night temperature drops out per day when the strip is narrow
- **Status**: Fixed (2026-11-25): dim_fc_paint_strip() decides for the whole strip (big font, else smaller font, else day temperature only on all days), using the column's real room (the label width has a floor). Sim-checked with the photo's temperatures at 9 / 7 / 5 columns, grid + classic dim, Toon 1 + 2. SIM_FC_WINTER=1 gives those temperatures.
- **What**: with Instellingen > Scherm "Ook nachttemperatuur" each day of the 5-day strip shows "max°/min°" only if that text fits its column (dim_fc_paint in screen_dim.c, `both = sz.x <= width`); otherwise just "max°". In a narrow strip some days show the night temperature and others not (photo: "2°/-1°  1°/-3°  0°  2°  5°/-1°"), which looks like missing data. Make it one decision for the whole strip: if any day doesn't fit, first step the temperature font down for all days, and only if it still doesn't fit drop the night temperature on all days.

### 77. ToonWater (oepi-loepi) water meter needed the HomeWizard water switch
- **Status**: Fixed (2026-11-25), sim-tested (watertest against a fake sensor), all targets build.
- **Report**: water tile empty with the oepi-loepi water meter, its IP filled in under Integraties; works under the stock GUI.
- **Cause**: the ToonWater row has only an address field; reading it (and the water tile) also required `enable_p1_water`, the switch on the "Watermeter (HomeWizard)" row. Filling in the address switched it on only when the address changed, so a switch turned off later (no HomeWizard) left the water meter off with no obvious way back. Workaround on 1.0.20: switch on "Watermeter (HomeWizard)" (its IP may stay empty).
- **Fix**: `water_enabled()` = the HomeWizard switch or a ToonWater address; used by the poller start, the ToonWater poll, the water tiles (home, classic home) and the tile-slot check. The address field strips "http://" / "https://" and any path ("/water.html") and shows what it kept. ToonWater problems are logged once per kind with the reason (no answer / reply without "waterquantity" + its start). Sim watertest no longer switches the meter on itself.

### 78. /logs: the Marketplace apps' logs
- **Status**: Fixed (2026-11-25), sim-tested (webserve with fake logs).
- **What**: /logs listed only toonui.log(.1), ui_launcher.log and x11vnc.log, so `integration-<id>.log` (each app daemon's output, e.g. integration-inverters.log) and integration_install.log could only be fetched over SSH - support texts had told users to get them from /logs. Now a section "Apps uit de Marketplace" lists every /var/volatile/tmp/integration*.log, and /log?file= serves them (name checked: integration*, .log, [a-z0-9-_.], no ".."). The app daemons were checked not to log secrets (tokens / passwords only go into request buffers); /logs is public like the other logs.

### 79. A date and time on every log line (toonui.log and the app logs)
- **Status**: Implemented (2026-11-25), on .16 (core + script, apps rewired); host-tested logstamp; Toon 1 binary checked with ld.so --verify only.
- **toonui.log**: logstamp.c, started first thing in main(): fd 1 and 2 go to a pipe, a thread writes each line to the original log with "YYYY-MM-DD HH:MM:SS " in front (children such as sh / curl included; lines that already start with a date kept). Write end non-blocking (a stalled thread drops lines instead of hanging toonui); at exit it waits up to 0.5 s for queued lines; on SIGSEGV/BUS/ILL/FPE/ABRT the handler copies what is queued (unstamped) before the crash goes on. FT_NO_LOGSTAMP=1 switches it off. Not in the sim (tests grep its output).
- **App logs**: the inittab row of an app is now `/bin/sh /mnt/data/integrations-install.sh run <id>`, which runs the app's binary and stamps each line (date per line; own dates kept). Short on purpose: sysvinit refuses a process field over 127 characters ("process field too long") - a first version with the binary and log path in the row left every app stopped on .16 until fixed. Rows are found for drop / kill by their own dir (old form) or "integrations-install.sh run <id>" (new form). `rewire <id>` turns an installed app's row into the new form (no-op when it already is); install.sh runs it for every installed app on a FreeToon update.
- **ABI**: dup, signal, __cxa_atexit (glibc 2.4) added to both baselines after ld.so --verify on .24 and .16.

### 80. User feedback: network message, teruglevering, Energie tile, inverter "Geen verbinding"
- **Status**: Implemented (2026-11-25); sim-checked (stats Toon 1 + 2 with a fake hcb_rrd, home tile with and without dynamic prices), core build running on .16; Omvormers 0.2.4 e2e-tested with a synthetic Envoy.
- **"Toon is niet verbonden met internet, bekijk hier de oplossingen"**: not FreeToon's own text - it is hcb_netcon's notice (stock network service, "notification-no-connection-to-internet / -network"), posted to happ_usermsg after a few failed pings and deleted when they work again; FreeToon only mirrored it in the Inbox. inbox.c now keeps the full list and holds hcb_netcon's internet / router notices (all firmware languages) back until they have been there 10 min (INBOX_NETCON_HOLD_S) and FreeToon's own internet check fails too; re-checked every healthcheck round. The healthcheck's own "X niet bereikbaar" messages (incl. "Geen internet (DNS niet bereikbaar)") now need 3 failed probes in a row (~3 min) instead of one.
- **Teruglevering**: the Elektriciteit tab shows the P1 return delivery (elec_quantity_nt/lt_produ; "Nu" elec_produ_flow) as green bars below the zero line, the total under the rates, and "terug" in the bar tooltip; not in the euro view. lv_chart draws bars from its bottom edge, so the draw hook moves them to the zero line and draws the export under each bar. The Zon tab says where its numbers come from: "opwek (zonnemeter of omvormer)" or "teruglevering P1 (geen zonnemeter of omvormer)" (the old silent fallback). Bucketing moved into bucket_series(); export matched to the import bars in order (a 12-month view has the same month twice).
- **Energie tile**: the NILM step label ("~120 W AAN", 10 s after a jump) is off by default (Instellingen > Scherm "Energie-tegel: sprong in verbruik tonen", settings.energy_nilm_label, appended to settings_t) and sits next to the title when on; the dynamic price reads "€ 0,23 per kWh" right under the watts (was a bare "€ 0,23" bottom right next to "Gas 1,23 m3", read as money spent); gas always "Gas vandaag".
- **Omvormer tile "Geen verbinding"** (integrations, Omvormers 0.2.4): when the last good reading is < 20 h old and was low (< 150 W) or it is 17:00-08:00, a failed read shows "0 W / Slaapt, vandaag x kWh" (inverters and their sticks switch off without sun); other failures show the short reason (time-out, TLS-fout, ...). The core still gets "no reading".
- **Water tile**: no change; it shows "--" until the first reading, and the spinning circle means water is flowing (not loading).
- **Meterstanden + solar total**: not done (not a meter reading); the Zon tab source line covers the confusion.

### 81. Release 1.0.21: home/dim app tiles, boiler modulation, teruglevering, log timestamps
- **Status**: Prepared (2026-11-25) in release_v1.0.21/ (built from the "chore(release): 1.0.21" commit, BUILD_VERSION=1.0.21, helpers and libttysniff.so copied from 1.0.20 as their sources are unchanged, index.* from web/build.sh). To publish: push, tag 1.0.21 on the release commit, publish non-prerelease with all files.
- **Contents**: Marketplace apps as a home tile (page 1) and dim block (#74); boiler modulation on the thermostat screen and in the dim Ketel block; hourly forecast wind arrow spacing (#75); dim forecast night temperature decided per strip (#76); ToonWater works without the HomeWizard water switch (#77); /logs lists the Marketplace apps' logs (#78); date and time on every log line, toonui.log and app logs (#79); user feedback (#80): stock "niet verbonden met internet" notice held back unless the outage is real, healthcheck messages after 3 failed probes, teruglevering below the zero line in the Elektriciteit chart, Zon tab names its source, clearer Energie tile (price "per kWh", NILM label opt-in).

### 82. SolarEdge via the cloud (Monitoring API v2, OAuth "Site Access")
- **Status**: Implemented (2026-11-26); e2e-tested with a synthetic SolarEdge API (sim webserve + app host build); core on .16. Not yet tried against a real SolarEdge account. Needs core 1.0.22 (catalog min_toonui for Omvormers 0.3.0).
- **Why**: a user got a client ID + secret from SolarEdge. Since November 2026 the old v1 API (one site API key) is off; v2 for homeowners is OAuth (authorization code) with a Site Access app on developer.solaredge.com. Local Modbus TCP (SunSpec, port 1502) stays the advice when possible: live and without credits.
- **Core**: generic, for any app's settings form (app_settings.c): field type "link" (a button to an https:// URL built from the stored values; disabled until they are filled in) and templates `{REDIRECT}` / `{KEY}` in defaults, help and link URLs. `{REDIRECT}` = "http://<Host header>/solar/callback". GET /solar/callback hands its query (read from the request line, not the 255-char path) to the solar app as file `oauth_callback` in its directory and redirects to /solar?linked; the core keeps no secrets. abi: strpbrk (glibc 2.4) added after ld.so --verify on .24 / .16.
- **App** (Omvormers 0.3.0, type solaredge_cloud): fields client ID, secret, Redirect URI (default {REDIRECT}), "Koppelen met SolarEdge" (connect.solaredge.com/authorize with client_id, scope SITE_DATA DEVICE_DATA, access_duration 24, external_id, redirect_uri), and a paste field for the address after approval when the redirect to the Toon does not work. Token exchange / refresh: JSON POST to monitoringapi.solaredge.com/v2/oauth2/token with client id + secret in the body (retry with redirect_uri on a 4xx); the refresh token rotates and is stored each time (solaredge.state); a code is used once. Data: /sites/{id}/power (QUARTER_HOUR, W, last non-null value) every 30 min and /sites/{id}/lifetime-energy (unit-scaled) every 2 h, 06:00-22:00 only (~1500 calls/month of the ~2000 free); today from the lifetime counter. HTTP 429 with "credit" pauses until the 1st, other 429 5 min; 401 drops the access token; refresh 400/401 asks to link again.
- **Sources** (official docs are JS-rendered and could not be read): Home Assistant solaredge_v2 (aarondrabeck/ha-solaredge-api-connector), Domoticz PR #7028, ecoflow PR #4. Unverified: whether SolarEdge accepts a plain http LAN Redirect URI (HA reports a local http address working), exact token lifetime.

### 83. 14-day forecast chart, dim status icons in one row
- **Status**: Implemented (2026-11-26), sim-checked on Toon 1 + 2; ships in 1.0.22.
- **14 dagen** (488ba69): Buienradar's per-place forecast holds 14 days; weather.c keeps them in weather_ext[] (weather_state untouched). New screen from "14 dagen" on the weather screen: max/min lines, icons, rain-chance bars, second week dimmed; tap = the day's hours (when kept) or a detail card. User: "looks very nice".
- **Dim status row** (2c58a02): user photo of the radiator running through "19.5 L/m" on the grid dim screen; radiator, hot-water faucet + drop and water flow now share one centred flex row under the setpoint.
- **Log noise** (5373f8a): an unknown hcb_rrd logger (e.g. *_produ without P1 export, since #80) is logged once per logger.

### 84. Release 1.0.22: SolarEdge cloud linking, 14-day forecast
- **Status**: Prepared (2026-11-26) in release_v1.0.22/ (built from the "chore(release): 1.0.22" commit, BUILD_VERSION=1.0.22, helpers and libttysniff.so copied from 1.0.21 as their sources are unchanged, index.* from web/build.sh). To publish: push, tag 1.0.22 on the release commit, publish non-prerelease with all files; then push freetoon-integrations (Omvormers 0.3.0, min_toonui 1.0.22).
- **Contents**: /solar link button + OAuth callback for cloud inverter apps (#82, used by Omvormers 0.3.0 for SolarEdge via the Monitoring API v2); 14-day forecast chart; dim status icons side by side; log noise.
- **Rebuilt** (2026-11-26) after the first 1.0.22 was withdrawn: also the update dialog's progress inside "Helpers + assets" (0f770ff, shown from the next update on) and the Toon 1 weather fix (144d2ff: https connect may use the whole timeout, the TLS handshake alone is ~4.4 s on a Toon 1; feed/forecast 20 s, radar 30 s; the weather report and radar URL were missing on .24).

### 85. Round thermostat tile ("Thermostaat (rond)")
- **Status**: Implemented (2026-11-26), sim-checked on Toon 1 + 2 (four sizes, dark + light, drag, +, tap); not yet tried on a Toon (resistive touch on a Toon 1).
- **Why**: user asked for a thermostat like a dial (image of a round setpoint knob with -/+ under it).
- **What**: new home tile type LT_THERMO_DIAL (tile_dial.c, min 2x2, both Toons, layout editor palette). lv_arc over 6-30 °C (270°, gap at the bottom) with a knob; ring orange while the boiler heats (or pre-heats), blue otherwise. In the middle the setpoint (large), "In huis x,x°" and the boiler state ("Verwarmen 45%" with the OpenTherm modulation, "Warm water", "Ketel rust"); -/+ in the gap. Dragging previews the value in 0.5 °C steps and sends ONE request on release (boxtalk_setpoint_user: the same temporary-override bookkeeping as +/-), via pin_gate; the tile keeps its value for 5 s until the happ follows. A tap in the middle opens the thermostat screen. Size classes (fonts, buttons; 2x2 = setpoint + -/+ only). Idle redraw on the home screen stays 0. The classic thermostat tile is hidden when the layout has the round one (before, a thermostat tile missing from the layout always stayed visible).
- **Program line** (user: you could not see whether the program runs): under the setpoint "Programma - Thuis" (green) / "Thuis - handmatig" / "Handmatig"; "In huis" only on the largest size, where it clears -/+. Tried on .24 by the user: dragging fine once the Toon 1 is fully started, less smooth than a Toon 2 but acceptable.
- **Sim**: "drag:x1,y1,x2,y2" gesture.

### 86. CH pressure "6.00" became 0.60 bar and a false "pressure low" banner (#63 reporter)
- **Status**: Fixed (2026-11-26), built for all targets; not yet on the reporter's Toon.
- **Diag** (reporter, Toon 2, OpenTherm): `[bxt] query response BoilerChPressure = 6.00 (stored 0.60)`. happ_thermstat gives the pressure in bar (.18: 1.50 / 1.19); FreeToon took everything from 5 up as decibar, so 6.00 became 0.60 bar -> "CV-waterdruk KRITIEK/laag". 6 bar is no CH pressure; the stock UI never shows this raw value (it uses Eneco's boiler monitor states OK/LOW/HIGH/UNSUPPORTED), hence no warning there.
- **Fix**: pressure_bar(): the unit is only guessed where the result is a real CH pressure (0.2-4 bar as bar, 10-40 decibar, 100-400 centibar); other values are ignored with one log line per source and count as "answered without a value", so a leftover hcb_rrd value ages out too. hcb_rrd seed and the statistics CV-druk tab use the same rule.
- **Ask the reporter**: what the manometer on the boiler shows, and whether the log keeps saying 6.00.

### 87. Ventilation tile via Homey (a plain fan on two Shelly relays)
- **Status**: Implemented (2026-11-26), e2e-tested against tests/homey_mock.py (sim, Toon 1 + 2); not yet tried with a real Shelly.
- **Request**: a user made a plain 3-position fan (off / low / high) smart with a Shelly Plus 2PM (switch mode), driven by Homey; wants the ventilation tile for it. Timer wanted, Auto not (Homey does that). Route: via Homey.
- **What** (vent_homey.c): Instellingen > Integraties > "Ventilatie via Homey (Shelly)" > Instellen: switch, relay 1 / relay 2 (Homey switchable devices), which relays make Laag / Hoog (default relay 1 / relay 2; Uit = both off). It fills vent_state like the Itho source (1 s LVGL timer, independent of the screen), so the tile and the dim screen work unchanged: position read back from the relays' onoff in Homey (changes made by Homey show too), Shelly measure_power shown as "x W via Homey". Buttons Laag / Hoog / Uit (the Auto button) / Timer (10/20/30 min high, then back to the position before; 4th press cancels). Off-before-on: relays that go off are switched first (Homey control queue keeps the order). The Itho remote screen is not opened in this mode. Ventilation position words now Dutch in the Dutch UI (Laag / Hoog / Uit / Handmatig). Integrations modal scrolls (it no longer fit).
- **Sim**: "smodal:venthomey" / "smodal:integrations".

### 88. Round thermostat as a dim block
- **Status**: Implemented (2026-11-26), sim-checked (Toon 1 + 2, heating / idle, small size); device builds not made yet (user: commit only).
- **What**: dim block DB_DIAL "Thermostaat (rond)" (default hidden; dim layout editor). Read-only: ring = setpoint over 6-30 C (no knob, not clickable: a tap wakes the Toon), orange while heating / pre-heating, muted blue otherwise; room temperature large, "naar 21,0" under it, "Verwarmen 45%" over it while heating (left out on small blocks, the ring colour says it). Dim-friendly colours.

### 89. Dim editor "Vervang type" added a block instead of replacing it
- **Status**: Fixed (2026-11-27, abd2a71), sim-checked (tap through the editor, saved layout) and on .16.
- **What**: open_add_modal() began with close_chooser(), which clears replace_idx, so the replace path never ran since 0178bd1: the old block stayed and the new one landed in a free spot or at 0,0 over other blocks (seen when switching the thermostat to "Thermostaat (rond)"). The home layout editor was not affected.

### 90. Release 1.0.23: round thermostat, ventilation via Homey, CH pressure fix
- **Status**: Prepared (2026-11-27) in release_v1.0.23/ (built from the "chore(release): 1.0.23" commit, BUILD_VERSION=1.0.23, helpers and libttysniff.so copied from 1.0.22 as their sources are unchanged, index.* from web/build.sh). To publish: push, tag 1.0.23 on the release commit, publish non-prerelease with all files.
- **Contents**: #85 round thermostat tile, #88 round thermostat dim block, tile accent bars removed, narrow ventilation tile, #87 ventilation via Homey, #86 CH pressure "6.00", HomeWizard water meter logging, #89 dim editor "Vervang type".

### 91. Home page 3 (optional) + edit pencil on pages 2 and 3
- **Status**: Implemented (2026-11-27), sim-checked (Toon 1 + 2: pages 1-3, swipes left/right incl. the last page, pencil opens the editor on that page); not on a device yet.
- **What**: custom layout only: tiles on layout page 3 (index 2) get a third swipe page (full-screen like a custom page 2): up to 12 integration slots (TILE_SLOT_P3_0 = 21.., settings tile_slot_page3[12] appended to settings_t, keys tile_slot_p3_N) plus the rain tile. The page exists only when it has tiles; a third pagination dot then. Layout editor: page button cycles 1 -> 2 -> 3, page 3 offers the page-2 palette (slot, rain), max 12 slots; LAYOUT_MAX_TILES 24 -> 36. Pencil (top right) on pages 2 and 3 opens the editor on that page (screen_layout_editor_show_page). Also fixed: a left swipe on the last page landed as a tap on the tile under the finger (opened "Tegel toewijzen").
- **Sim**: nav mode with TOONUI_SIM_PAGE=1|2 and drag:x1,y1,x2,y2 (drag added to nav mode).

### 92. Integratie tiles: a Home Assistant entity or Domoticz device
- **Status**: Implemented (2026-11-27), sim-checked against a synthetic HA (REST) + Domoticz mock (scratchpad ext_mock.py): tiles on Toon 1 + 2, tap toggles (HA switch, Domoticz switch), assign dialog, both pickers, pick -> saved binding, dim Integratie block; not on a device yet.
- **What**: "Tegel toewijzen" (slots 4+: pages 2/3, home Integratie tiles, dim block) has "Home Assistant..." / "Domoticz..." buttons (only when configured) -> picker (HA: sensor, binary_sensor, switch, light, input_boolean, sorted by domain + name; Domoticz: every used device). Binding "local:ext" + settings.tile_slot_ext[33][96] = "ha:<entity>" / "dz:<idx>" (appended to settings_t). tile_ext.c caches per slot (mutex): name, value incl. unit (numbers max 2 decimals, on/off -> Aan/Uit, door/window -> Open/Dicht, Domoticz "C" -> "°C", P1 Data -> Usage), last change -> "x min geleden". HA: seed_all + state_changed events + new bindings within 2 s (WS idle) / at once (refresh thread); Domoticz: on every push, new ones within 5 s, all every 60 s. Tap: toggles switch/light/input_boolean (HA) or On/Off/Dimmer (Domoticz); sensors do nothing; long press = dialog with "Nu: ..." + "Ontkoppel". HA service buffer domain[24] (input_boolean).
- **Homey (2026-12-22)**: a third source, "Homey..." (when Homey is on) -> picker of the Homey poller's devices (by zone, then name; detail = zone + current value). Binding "hy:<device id>". No fetch of its own: tile_ext_get reads homey_state at each redraw (value: on/off + dim, cover state, lock, smoke/leak, temp (+ hum), power, contact, motion, presence, meter, battery; "n.b." when unavailable); the age counts from the first change seen (Homey sends no change time). Tap: homey_onoff, or homey_press for a scene/button; locks and garage doors stay read-only. Not offered for the Energiestroom values.

### 93. Ventilation via Homey: the Shelly relay was missing from the relay list
- **Status**: Fixed (2026-11-27), sim-checked against tests/homey_mock.py with synthetic fixtures + 60 plugs + a 2-channel "Shelly Plus 2PM" (onoff.1 / onoff.2); not yet confirmed by the reporter (asked: '[homey] connected: N devices' + which Homey app the Shelly uses).
- **What**: the relay dropdown listed only the first 40 devices with a plain "onoff". Now every setable onoff / onoff.N capability of every device (one entry per channel, "Name (onoff.1)" when a device has several), sorted by name, up to 256; the channel is stored in vent_hy_c1 / vent_hy_c2 (appended, "" = onoff) and vent_homey.c switches / reads that capability (power of a 2-channel device counted once). HY_MAX_DEV 160 -> 256, logged once when Homey has more.

### 94. WiFi QR tile (like the ToonStore app "wifiqr")
- **Status**: Implemented (2026-11-27), sim-checked (Toon 1 + 2: tile, full-screen view, settings dialog, no-WiFi hint, WiFi-screen button; QR payloads checked via WIFIQR_DEBUG); not on a device yet.
- **What**: home tile type LT_WIFIQR "WiFi QR" (layout editor, min 2x2): a QR code with the network name. Tap = full screen (QR + network + password, closes on tap or after 2 min; "Instellen"); long press = settings: the Toon's own network (/qmf/config/config_hcb_netcon.xml: wifi_essid / wifi_key / wifi_auth; WIFIQR_NETCON overrides in the sim) or a guest network (wifiqr_ssid / wifiqr_pass / wifiqr_sec WPA|WEP|none / wifiqr_hidden, appended to settings_t). Payload "WIFI:S:..;T:WPA|WEP|nopass;P:..;H:true;;" with \ ; , : " escaped. Also a "QR-code" button on the WiFi screen. LVGL's built-in qrcode widget (LV_USE_QRCODE was already on); no new imports.
- **Update** (2026-11-27, user feedback): no password on the full-screen view (the QR code is there to keep it from visitors); "Kies" next to the network name scans (hcb_netcon GetWirelessNetworks, like the WiFi screen; the Toon's WiFi pauses briefly; 2.4 GHz only) and lists the networks strongest first, a pick fills in name + security; "WiFi QR-code" is also a choice for Integratie tiles (binding local:wifiqr: home tiles, pages 2 and 3), so it need not take home-screen room. Sim: "netscan" = a synthetic scan answer.
- **Update 2** (2026-11-27): no "Instellen" button on the full-screen view (visitors could open the settings from there); the password field in the settings shows ***** (password mode, the stored password is kept until replaced); the long press on the WiFi QR tile goes through pin_gate (PIN when set), like opening Instellingen.
- **Update 3** (2026-11-27): the settings are reachable from Instellingen > WiFi ("Gast-QR", was a QR view) and from "Tegel toewijzen" of an Integratie tile with the WiFi QR code ("WiFi-netwerk...", PIN when set). Also fixed: a long press on a slot tile also acted as a tap on release (LVGL sends CLICKED after LONG_PRESSED): it opened the app / the QR over the dialog or toggled an HA switch; app tile texts are folded for the fonts (Teletekst "e trema" showed an empty box), the degree sign kept.

### 95. Agenda settings via the web page (:10081/agenda)
- **Status**: Implemented (2026-11-27), tested in the sim's web server with curl (page, save with webcal:// / no scheme / duplicate / blank lines, bad line, cross-site 403) and the Toon dialog render; not on a device yet.
- **What**: a /agenda page like /homey (same login and same-origin rule): Agenda on/off, the iCal links in a textarea one per line (webcal:// and a missing scheme -> https://, duplicates dropped, no spaces/quotes, 640 per link, 1000 together), the Home Assistant calendar entity (calendar.<name>), the notification switch and lead minutes. Saving refreshes the calendar. The Toon's Agenda dialog shows "Lange link? ... http://<ip>:10081/agenda" until a link is added there.

### 96. x11vnc back in the releases (multitouch build, Toon 1 + 2)
- **Status**: Prepared (2026-11-27). The Toon 1 build CONFIRMED by the user on .24 with a VNC client (/mnt/data/x11vnc, toonvnc.sh start: 800x480x16, UINPUT:mt with tslib_cal, port 5900); the Toon 2 build is what .16 already runs. install.sh path tested for syntax only (needs a release with the assets).
- **What**: early releases (Ierlandfan/freetoon-lvgl up to v0.9.57) had x11vnc-bundle.tgz: a dynamically linked stock x11vnc 0.9.13 + libssl/libcrypto/libjpeg, Toon 2 (ARMv7 hard-float) only, installed only when a Toon had no x11vnc at all. Now the ToonSoftwareCollective multitouch build (github.com/ToonSoftwareCollective/x11vnc; statically linked, both Toons) ships as release assets `x11vnc` (Toon 2) and `x11vnc-toon1`; install.sh puts it at /mnt/data/x11vnc (non-fatal if it fails; restarts x11vnc when the vncs inittab row exists). toonvnc.sh already prefers it; its multitouch check now greps "mt_major" (a bare "mt" also matches the stock help text).
- **Release recipe**: copy `Documents\_Toon_Root\X11vnc multi-touch\x11vnc-mt\x11vnc` -> `x11vnc` and `...\x11vnc-mt\toon1\x11vnc` -> `x11vnc-toon1` into release_vX/, include both in SHA256SUMS, upload with the other assets.

### 97. Screen off when dimmed in Thuis too (next to Slapen / Weg)
- **Status**: Implemented (2026-11-27), sim-checked (SIM_IDLE=1 nav mode: Thuis+option on -> black, Thuis+off -> dim, Slapen+Slapen/Weg option -> black, Weg+only Thuis option -> dim); not on a device yet.
- **What**: settings.dim_home_black (appended; Instellingen > Scherm "Scherm uit bij Thuis", web settings + JSON mirror). ui_stack.c: one rule want_black() (Slapen/Weg with dim_sleep_away_black, Thuis with dim_home_black) for dimming, preset changes while dimmed (black <-> dim, wake from black) and a live settings change.
- **Sim**: SIM_IDLE=1 runs ui_idle_tick during nav-mode waits (auto-dim / auto-home).

### 98. "Weer nu" tile on the home screen (outside temperature, as on the dim screen)
- **Status**: Implemented (2026-11-28), sim-checked (3x2, 2x3 light theme at -12.4, 2x2 minimum); not on a device yet.
- **What**: new layout tile type LT_WEATHER_NOW ("Weer nu", appended after LT_WIFIQR = 22, min 2x2, home page only like the other typed tiles). Title "Buiten"; big temperature (dim_set_outside_temp fallbacks) with the Buienradar icon next to it, or under it on a narrow tile; the current description at the bottom when the tile is tall enough. Font picked by height and width: SF(64) like the home clock, smaller only when that does not fit (not the bold dim readout font). Tap = the weather screen (open_forecast). Refreshed with the other home tiles.

### 99. Programme buttons on the round thermostat tile
- **Status**: Implemented (2026-11-28), sim-checked (Toon 2: 4x4 unchanged, 4x5 full names, 3x4 / 2x3 C-T-S-W, 3x6 light theme; Toon 1: 4x5, 3x4; tap on Weg -> Programma - Weg); on .16.
- **What**: field request (users of LT_THERMO_DIAL missed Comfort / Thuis / Slapen / Weg). No new tile type: tile_dial.c adds the row under the dial when the tile is taller than wide (dial still >= 3/4 of the width); dial + row are centred as one block. Same behaviour and colours as the classic tile (preset_apply: program on -> boxtalk_set_program, else manual preset; PIN gate; active preset bordered, filled while the program runs).

### 100. Statistieken: "Dit jaar" view (Jan..Dec vs the year before, with forecast)
- **Status**: Implemented (2026-11-28), sim-checked against real .18 history (client mode, read-only): elec, gas, gas euro, 2025 vs 2024, tooltip, CV bar fallback, light theme, Toon 1. Water on .18 has no history ("geen data"). Not on a device yet.
- **What**: 7th period tab "Dit jaar" between Maanden and Jaren (tabs narrower). 12 month pairs: the year before grey (left, `cs`), the year in the metric colour (right, an extra series that only exists in this view: LVGL 8.3 sizes bars by ALL series, hidden ones too). Coming months: transparent bar (label "transparant = verwachting") = last year's month x the trend so far (full months this year / last year; in January the running month), clamped 0.5..2; the running month: actual + transparent extension to its expected total. Left column: total Jan..now, same period last year (+/- %), forecast for the whole year. Arrows: earlier years (2025 vs 2024). Same data path as Maanden (10yrdays, elec tariffs summed, water from 10yrhours, solar P1 fallback, euro incl. dynamic prices). Not for CV bar / Stekkers (tab greyed, falls back to Maanden).

### 101. Water tile: today's usage option + meter reading correction
- **Status**: Implemented (2026-11-28), sim-checked (SIM_WATER_M3: reading, reading + correction, "L vandaag"; typing "1.300,5" in Meterstand water gives offset 65.9323); on .16 (no water meter there: .18 has none).
- **What**: Instellingen > Integraties, under the ToonWater sensor: "Watertegel: verbruik vandaag" (settings.water_tile_mode) and "Meterstand water (m3)": type what the physical meter shows; the difference with the meter's total becomes settings.water_offset_m3 (empty = 0; dots/commas both accepted). The correction is display only (Water tile, Integratie tile, stock home tile, thermostat screen); hcb_rrd keeps the raw counter so statistics don't jump. Today = reading now - reading at 00:00 from hcb_rrd water_quantity 10yrhours (energy.c water_since_midnight, same pattern as gas), since start-up until that is found.
- **Sim**: SIM_WATER_M3=<m3>; nav step "type:<text>" fills the focused textarea and sends READY.

### 102. Large notifications from outside (HTTP + MQTT), first version
- **Status**: Implemented (2026-11-28), sim-checked (cards normal / urgent (+1 wachtend) / info light theme / Toon 1; OK shows the next; clear; dimmed screen: info -> inbox only, normal wakes, normal in quiet hours -> inbox only, urgent in quiet hours wakes; webserve + curl: 401 without / wrong token, 200 header / Bearer / json token, 400 empty, 429 after 10 per minute, login still on the rest). On .16 (off by default). User docs: docs/NOTIFY.md.
- **What**: notify_ext.c: thread-safe queue (5), LVGL timer shows a full-screen card on the top layer (band colour per priority, urgent pulses; icon; title / text / sender + time centred; OK; countdown), keeps the screen awake while shown, wakes a dimmed / dark screen per the priority rules; every notification also to the inbox (notify_show "extern"). Same id replaces, {"id":..,"clear":true} removes. Inputs: POST /api/notify (public path; handler wants notify_enabled, a private IPv4 peer and the token: X-FreeToon-Token / Bearer / "token"), MQTT topic freetoon/toon/notify (ha_mqtt.c, broker from mqtt.cfg). Settings appended: notify_enabled, notify_token, notify_quiet_from/to (23-7). Instellingen > Meldingen: switch, quiet hours, Testmelding, Nieuwe sleutel, the URL / topic / JSON.
- **Telegram** (2026-11-28): /melding [info|normal|urgent] Titel + next lines = text (also /melding_urgent, /notify), approved chats only, sender "Telegram: <name>"; tested with a fake Bot API (scratchpad tg_fake) in `toonui-sim telegram`.
- **Later**: action buttons with a callback / MQTT result, camera stills.
- **Sim**: nav steps "notify:<json>" and "smodal:<name>" (needs the settings screen: tap 990,30 first).

### 103. Release 1.0.24: notifications from outside, "Dit jaar", Weer nu, page 3, HA/Domoticz tiles, WiFi QR, x11vnc
- **Status**: Prepared (2026-11-28) in release_v1.0.24/ (built from the "chore(release): 1.0.24" commit, BUILD_VERSION=1.0.24, helpers and libttysniff.so copied from 1.0.23 as their sources are unchanged, index.* from web/build.sh, x11vnc + x11vnc-toon1 from the TSC multitouch build). To publish: push, tag 1.0.24 on the release commit, publish non-prerelease with all files.
- **Contents**: #102 notifications from outside (HTTP, MQTT, Telegram), #100 Statistieken "Dit jaar", #98 "Weer nu" tile, #99 round thermostat programme buttons, #101 water tile today / correction, page 3 + edit pencils, HA / Domoticz on Integratie tiles, WiFi QR tile, #95 /agenda web page, #97 screen off in Thuis, #96 x11vnc in the release, ventilation relay list, WiFi status line, long press is not a tap, folded app texts.

### 104. Split screen_settings.c and screen_home.c (STRATEGY "structure under strain")
- **Status**: In progress. Step 1 (screen_settings.c) DONE 2026-12-12 in eleven checked commits (d3a74a4 .. e511823): settings_internal.h (shared window helpers and state) + settings_notify.c, settings_telegram.c, settings_otbridge.c, settings_calendar.c, settings_integrations.c, settings_tiles.c, settings_uimode.c, settings_devices.c, settings_clients.c, settings_news.c, settings_anim.c, settings_mqtt.c, settings_access.c, settings_display.c, settings_heating.c; screen_settings.c 8228 -> 820 lines (the grid, the shared helpers, Schoonmaken). Each step: four builds and every Settings window (34) rendered on Toon 2 and Toon 1 before/after, byte-identical (Programma left out: its 'now' line follows the clock); at the end also 16 sub-windows and dialogs against the build from before the split (9404a96), byte-identical. Step 2 (screen_home.c tiles) in progress 2026-12-12: the right-column tiles and more are modules (tile_water.c 20066d8, tile_energy.c 7b31cad, tile_family.c with the Life360 map 16d2a19, tile_vent.c eb1e19f, tile_waste.c c53552e, tile_climate.c + tile_wxnow.c 7e28ad8; home_internal.h for shared helpers), plus 97 lines of dead bottom-row refresh code removed (8b070fd); screen_home.c 6573 -> 5112 lines. Each step: four builds, home screen rendered in up to five cases on Toon 2 and Toon 1 against the previous commit (identical outside the clock), ASan soak, idle redraw budget. Then tile_smartplug.c (50f5854), tile_sonos.c (437292c), tile_clock.c (3b35976) and tile_news.c (ticker, summary tile and news reader; this commit); since the clock step the renders run with the wall clock frozen (LD_PRELOAD shim), so the full frame incl. the clock is compared, in eight cases (one custom layout with clock, agenda, Verlichting, news summary, ticker and an Integratie slot); screen_home.c now 4294 lines. Stopped there on request; next candidates: Verlichting view (tile_lights_view.c), agenda (tile_agenda.c), the integration-slot rendering (home_slots.c). The thermostat block stays in screen_home.c (user decision).
- **Why**: screen_home.c 6,348 lines / 143 file-level statics, screen_settings.c 7,255 lines / 180 statics / 40 open_*_modal windows; they changed in 49 and 67 commits in November. Size breeds duplication (the water tile text was set in three near-identical blocks in screen_home.c, found with #101).
- **Plan**: (1) screen_settings.c first (low risk, mechanical): a small internal header with the shared helpers (modal_open, panel_row, row_switch, modal_small_btn, keyboard), the windows moved per area (settings_display.c, settings_integrations.c, settings_notify.c, settings_heating.c, ...), screen_settings.c keeps the tile grid. (2) screen_home.c tile by tile into tile_*.c modules with build / update / forget, as tile_dial.c, tile_wifiqr.c, tile_flows.c, tile_ext.c already do; the home screen becomes a host that places tiles from the layout. Water first.
- **Risks**: lifecycle (pointers not reset on a home rebuild -> dangling pointer crash), hidden coupling between tiles and the refresh / page-visibility code, Toon 1 redraw cost, harder git blame, conflicts with work in flight.
- **Safety net**: render every screen and settings window in the sim before and after each step and compare pixel for pixel (the manual screenshot tooling: nav steps stile:/smodal:, fake hcb_rrd), plus CI (ASan soak, redrawstat budget, both Toon builds) and a run on .16 / .24.
- **Not in this item**: "one definition per setting" (table / X-macro for default, load, save, web API) - separate.

### 105. Inline documentation: fix stale comments, add file maps, comment rule
- **Status**: Done (2026-12-16): the comment pass over the UI source (b21364c), the bridges and Z-Wave driver (b8330e6), and the scripts and web build (72516d1); the file maps became largely unneeded with the #104 split.
- **Assessment**: comments are strong on the "why" (device quirks: hcb_rrd stamps / archives, happ_thermstat, BoxTalk, LVGL event order, the ABI baseline) and newer modules have good header docs (notify_ext.h, tile_dial.h, tile_wifiqr.h, energy.h, ui_cmd.h). Weak spots: stale comments (screen_stats.c header still says three metric / five period tabs; README install section and docs/topicstart_nl.md outdated), comments that tell a bug's history instead of the current behaviour, no map of the two big files (screen_home.c / screen_settings.c), terse "archaeological" comments in the recovered code ("splat-recovered", "CR10"), and shared state (toon_state, hw_state, weather_state) without a note on who writes it and whether a lock is needed.
- **Plan**: (1) one pass over file header comments and the user docs (README install section, topicstart_nl.md) to match the code; (2) a "map" comment at the top of screen_home.c and screen_settings.c (which statics belong to which tile / window, where refresh and page visibility live) until #104 splits them; (3) a note at each shared state struct: writer thread(s), readers, locking; (4) rule from now on: comments describe the current behaviour, the history goes in the commit message (a "#NN" reference to the backlog is fine).
- **Related**: #104 (the split makes the maps largely unnecessary).

### 106. "Dim scherm altijd uit" replaces "Scherm uit bij Thuis" (#97)
- **Status**: Implemented (2026-11-29), sim-checked (SIM_IDLE nav: always-off -> black in Comfort, Thuis, Slapen and handmatig; Slapen/Weg option -> black in Slapen, dim screen in Thuis; neither -> dim screen). No Toon build yet (user: more CRs first).
- **What**: the #97 requester meant Thuis and Comfort; the user chose one unconditional switch. settings.dim_home_black (key name kept for the cfg, web API and plugin ABI) now means "Dim scherm altijd uit": want_black() is true in every program and in manual mode. The other switch is renamed "Dim scherm uit bij Slapen en Weg". HANDLEIDING updated. Who switched the 1.0.24 option on gets the new behaviour.

### 107. Domoticz device list missed sensors on a large installation (CO2)
- **Status**: Fixed (2026-11-29), tested in the sim against a fake Domoticz (scratchpad dztest: unfiltered list answers after 12 s, a text sensor with JSON in Data, CO2 "Air Quality" sensors). No Toon build yet.
- **Cause**: (1) the Integratie-tile picker asked all used devices in one getdevices call; on a large Domoticz that takes longer than curl's 8 s (http_fetch_cookies --max-time 8) or exceeds the buffer, the answer came back cut off and the devices at the end were silently missing. (2) The answer was split per device with strchr('{' / '}'), so a device whose Data / Description holds a brace (MQTT text sensor with JSON) threw the walk off and later devices were skipped or misread.
- **Fix**: domoticz_list_all() asks per filter (light, temp, weather, utility - CO2 and meters are utility), merges (dedup on idx: Temp+Hum is in temp and weather) and sorts by name. dz_first()/dz_next() walk the result array with minijson (string- and nesting-aware), also for the lights poll and the per-tile read; values via mj_str (unescaped). The log says per filter how big the answer was and whether it was cut off; the picker shows "Lijst onvolledig" when an answer was incomplete.
- **Note**: the lights poll (filter=light) still uses a 64 KB buffer; with the new walk a cut-off answer stops cleanly, but a very large set of lights could still be truncated there.

### 108. Domoticz: password field, log in as the configured user first
- **Status**: Implemented (2026-11-29), sim-tested against a fake Domoticz with users (scratchpad dztest/fake_dz2.py: without login it returns everything, as for a "Local Networks" address; with user toon only the shared devices): no user -> 6 devices, user toon -> 3. No Toon build yet.
- **Request**: set a Domoticz user that only shares a few devices, so the list on the Toon stays short; the Toon had no password field (domoticz_pass only via /api/settings).
- **What**: "Wachtwoord (opt)" in Instellingen > Domoticz (password mode; empty = keep the stored one; no user = no password). The auth ladder tried without a login first and logged in only on failure: with the Toon in Domoticz's Local Networks that succeeded as admin and the user never took effect. dz_ensure_login() now logs in first when a user is set (lights poll, dz_get, probe, switching). domoticz_reset_session() drops the cookie jar + DMZSID on "Opslaan + verbinden" and when /api/settings changes host / user / password, so a new user applies at once. Tip in the dialog: Setup > Users > Set Devices; if the Toon still sees everything, remove it from Local Networks. HANDLEIDING + its Domoticz screenshot updated.
- **Sim note**: the cookie jar lives in /var/volatile/tmp (exists on the Toon); WSL needed `mkdir -p /var/volatile/tmp`.

### 109. Domoticz selector switch on an Integratie tile: choose a level
- **Status**: Implemented (2026-11-29), sim-tested against a fake Domoticz selector (scratchpad dztest/fake_dz3.py, base64 LevelNames): tile shows "Midden", tap opens the levels with Midden marked, "Hoog" sends Set Level 30 and the tile shows "Hoog" at once. On .16 (Toon 2 build of the CR batch).
- **Request**: the tile showed a selector switch's state; switching it to a level was not possible.
- **What**: tile_ext_apply_dz() recognises SwitchType "Selector": LevelNames (plain "Off|Laag|.." or base64 in newer Domoticz), Level and LevelOffHidden; the value is the current level's name. tile_ext_tap() returns 2 for a selector; screen_home.c shows a card with a button per level (current one marked, Off left out when hidden, tap outside or X closes); tile_ext_set_level() -> domoticz_set_selector_async() (Set Level, no 0-100 clamp) and shows the new level at once. Sim: nav mode now starts Domoticz too (enable_domoticz + domoticz_host).
- **Not covered**: selector switches in the Apparaten hub / Verlichting tile (lights list) still toggle as on/off.

### 110. Outside temperature and feel temperature together
- **Status**: Implemented (2026-11-29), sim-rendered Toon 1 + 2 (home tile 4x2, 3x2, 2x2, 2x3; classic dim; dim grid).
- **Request**: show both the outside and the feel temperature; the existing switch decides which one is big.
- **What**: weather_other_temp_text() gives the temperature the big number does not show, as "voelt 3°" (big = real) or "echt 6°" (big = feel, Instellingen > Weer > Gevoelstemperatuur tonen). Weer nu tile: under the icon, or under the temperature when the caption would shrink the big number (2x2). Classic dim: right of the icon. Dim grid weather block: next to the icon. Sim: SIM_FEEL_TEMP.

### 111. Statistics: UI restart going from Dit jaar to another tab
- **Status**: Fixed (2026-11-29, 7ce6ca3); crash seen on .16 (free(): invalid pointer), not reproducible in the sim.
- **Cause**: LVGL 8.3 lv_chart_add_series() leaves x_points uninitialised on a non-scatter chart and lv_chart_remove_series() frees it. The Dit jaar view adds a second series and removes it when leaving the view. Fix: clear x_points right after adding. Affects 1.0.24.

### 112. Release 1.0.25: feel temperature, dim bar names, Domoticz selector/login, Dit jaar crash fix
- **Status**: Prepared (2026-11-29) in release_v1.0.25/ (built from the "chore(release): 1.0.25" commit, BUILD_VERSION=1.0.25, helpers, libttysniff.so and x11vnc copied from 1.0.24 as their sources are unchanged, index.* from web/build.sh). To publish: tag 1.0.25 on the release commit, publish non-prerelease with all files.
- **Contents**: #110 feel temperature, #111 Dit jaar crash (in 1.0.24), dim bar names, dim dial hot water, #106 Dim scherm altijd uit, wide Scherm window, #107 Domoticz list per filter, #108 Domoticz password + HTTP Basic first, #109 selector switches, empty filter, pin buttons removed, remote page round thermostat.

### 113. Omvormers: two inverters at the same time
- **Status**: Implemented (2026-11-29): core (this repo) + Omvormers 0.7.0 (freetoon-integrations). e2e in the sim with synthetic SolarEdge (system 1) and GoodWe SEMS+ (system 2) servers; on .16 with a second system pointing at an address where nothing listens (child started, posts as slot 2, stopped when the setting was removed). Not tested with two real inverters.
- **Request**: a user has a SolarEdge and a GoodWe installation and wants both read at the same time.
- **Core**: solar_app.c keeps a reading per system ("slot": 1 or 2 in the post, default 1) and answers `{"ok":true,"slots":2}`. Power and the Zon statistics add up both systems; system 1 keeps its accumulator id (`app:inverters:<brand>`), system 2 is `app:inverters#2:<brand>`. app_settings.c: manifest `"settings": {"instances": 2}` gives a second form stored in `<file>_2.<ext>` (inverters_2.conf, hidden `_inst=2`); the show/hide script is scoped per form. /solar shows both systems' status, the second form folded under "Omvormer 2 (tweede installatie)" until set up; its OAuth return address is /solar/callback2 (file oauth_callback_2).
- **App**: system 1 runs a copy of itself (INV_SLOT=2) while inverters_2.conf has a brand and the core answered "slots"; restarts it 30 s after it stops, stops it when the brand is cleared, and it dies with system 1 (PR_SET_PDEATHSIG). System 2's state files get `_2` (solaredge_2.state, oauth_callback_2, today_2.state, ...), its cookie jar `-2`. System 2 hands its tile part to system 1 through `inv-tile-2-inverters` in the tmp dir; the tile shows the sum, or "1: <reason>" / "2: <reason>" when one has no reading. With an older core system 2 stays off and the log says it needs 1.0.26.

### 114. Release 1.0.26: two inverters, faster radar, dim bars scale, flame follows modulation, dim Neerslag block
- **Status**: Prepared (2026-11-30) in release_v1.0.26/ (built from the "chore(release): 1.0.26" commit, BUILD_VERSION=1.0.26, helpers, libttysniff.so and x11vnc copied from 1.0.25 as their sources are unchanged, index.* from web/build.sh). To publish: tag 1.0.26 on the release commit, publish non-prerelease with all files.
- **Contents**: #113 two inverters at the same time (core part; Omvormers 0.7.0 already live), PR #23 Buienradar radar frames pre-scaled once (faster on Toon 1; frames freed when the screen closes; picture fills the rounded frame), PR #24 web UI on Toon 1 showed purple, doubled screen (RGB565 texture), PR #20 dim vertical usage bars and text scale with the block, PR #21 dim radiator/flame icon follows the OpenTherm modulation (+ 0 % while burning still shows it), PR #22 dim Neerslag block without overlapping text and with the Licht/Matig/Zwaar lines (+ title only from 200 px, middle time centred).

### 115. FreeToon on ReToon OS, Phase 1: platform switch, touch by name, boot script
- **Status**: Removed (2026-12-01). Not continued after talking with ReToon's author; the code was removed after the git tag `retoon-experiment`, and docs/RETOON.md keeps what we learned and how to restore it. Kept: touchscreen by name, the BoxTalk retry backoff, the waste fetch backoff. Was: implemented (2026-11-30). Sim-rendered (UI-modus window and dialog, stock and SIM_RETOON=1); builds sim/sim1/toon2/toon1, toon2 ABI OK; on .16 (stock) the touchscreen lookup opens /dev/input/event1 as before. Not yet run on ReToon with the boot script. Plan and Phase 0 results: docs/RETOON.md (replaces the strategy document).
- **What**: platform.c (`platform_is_retoon()`: /etc/retoon-version, sim SIM_RETOON=1; `platform_touch_device()`: first /sys/class/input/event*/device/name containing "ouchscreen", fallback EVDEV_NAME; `platform_exit_to_retoon()`). main.c/bootpick.c open the touchscreen found by name. On ReToon: the OpenTherm adapter mode switch and ketellog are refused (they would take /dev/ttymxc0 from toon-boilerd / hook happ_thermstat), and UI-modus offers "Terug naar ReToon" (no boot picker, no qt-gui logging). Waste fetch: a failing fetch now backs off 10 s, 20 s, ... 30 min instead of every 10 s (also on stock). Boot script scripts/retoon/99-freetoon.sh: /mnt/data read-write while FreeToon runs (pending agreement with ReToon), optional stock chroot, marketplace apps in respawn loops, FreeToon in a loop, back to ReToon on the marker /run/freetoon-to-retoon.
- **Open**: /mnt/data policy (strategy section 7 q1); marketplace install/remove on ReToon edits /etc/inittab, which lives in ReToon's RAM overlay, so a new app only starts after the next start; Phase 2 chroot script.
- **Update (2026-11-30, later)**: Run on .16 under ReToon via the boot script: FreeToon on event0, all 9 marketplace apps started, dim and home screens fine. Found: (1) a ReToon daemon remounts /mnt/data read-only about 11 s after the boot script made it read-write, so FreeToon cannot keep it writable without ReToon's cooperation (strategy doc q1); (2) BoxTalk retried :1337 every 2 s with a log line each time, now every 30 s after the first minute and logged once per 20 attempts. Added: on stock with the ReToon app installed, UI-modus has "Naar ReToon...", which hands "install" to the ReToon app exactly like its own button (/tmp/retoon.board, /tmp/retoon.request, external-retoon in /tmp/tsc.command) and shows the progress from /tmp/retoon.status until retoon.sh restarts the Toon. Sim: SIM_RETOON_APP=1.

### 116. FreeToon on ReToon: the thermostat over MQTT (retoon_bridge.c)
- **Status**: Removed (2026-12-01), with #115 (docs/RETOON.md, tag `retoon-experiment`). Was: implemented (2026-11-30). Sim e2e against a fake ReToon (minimal MQTT broker that applies commands like toon-boilerd): state shown (room 19.4, "naar 18.0", Thuis, burner icon), preset tap -> `preset comfort`, second tap -> `preset comfort lock`, +/- -> `target X`, + while locked -> `program resume` / `target X` / `hold lock` (stays locked). Toon 1 and Toon 2 build, Toon 2 ABI OK; on .16 (stock) it does not start. Not yet run against the real ReToon.
- **What**: retoon_bridge.c connects to 127.0.0.1:1883, reads retoon/boiler (target, preset, hold 0/1/2 + program -> program_state, heat, hw_active, mode, link, flow, next "HH:MM preset", raw OpenTherm id17/id25/id28/id18 as f8.8) and retoon/climate (temperature, humidity, temp_offset) into toon_state, and sends FreeToon's thermostat actions to retoon/boiler/set (prefix "@freetoon"): boxtalk_set_setpoint/program/manual/manual_preset/resume_schedule/set_boiler_type hand over to it on ReToon. Preset temperatures from /mnt/data/toon-os/config/thermostat.json (not on MQTT); changing them, temperature correction and pre-heating are not possible over MQTT and return "not possible" on ReToon. On ReToon: client mode off in memory (settings file keeps it), no otgw, no BoxTalk thermostat polling, BoxTalk does not set "connected". Sim: SIM_RETOON=1 RETOON_MQTT=host:port RETOON_THERMOSTAT_JSON=path.

### 117. Release 1.0.27: Domoticz log, place name on Weer nu and dim, "Naar ReToon"
- **Status**: Prepared (2026-12-01) in release_v1.0.27/ (built from the "chore(release): 1.0.27" commit, BUILD_VERSION=1.0.27, helpers, libttysniff.so and x11vnc copied from 1.0.26 as their sources are unchanged, index.* from web/build.sh). To publish: tag 1.0.27 on the release commit, publish non-prerelease with all files.
- **Contents**: Domoticz "Login successful" flood (no-auth probe: session login when not in the trusted networks; pushes coalesced to one refresh per 5 s; WebSocket without Basic when there is a session), Weer nu tile title = weather place, dim screen place (Instellingen > Weer, off by default), waste fetch backoff, quieter BoxTalk retry, UI-modus "Naar ReToon..." (with the ReToon app installed), FreeToon-on-ReToon groundwork (#115, #116: platform switch, touchscreen by name, thermostat over MQTT; boot script in scripts/retoon/, not part of the release files).

### 118. Release 1.0.28: radar tile, animated flame, thermostat look, clock colon, Z-Wave names
- **Status**: Prepared (2026-12-02) in release_v1.0.28/ (built from the "chore(release): 1.0.28" commit, BUILD_VERSION=1.0.28, helpers, libttysniff.so and x11vnc copied from 1.0.27 as their sources are unchanged, index.* from web/build.sh). To publish: tag 1.0.28 on the release commit, publish non-prerelease with all files.
- **Contents**: PRs by heinjanleliveld: #25 thermostat (centred decimal point, 116/96 px dim temperature, new status icons, GFT leaf), #26 radar frames kept + decoded in a thread, #27 animated flame, #28 clock colon in the middle; follow-ups: home thermostat tile redraws + "--.-°C" placeholder (655a53f), flame on the round thermostat (tile and dim block) and radiator centred in the icon row (bf9a8cc, 3d464ee). New: radar tile LT_RADAR and dim block DB_RADAR (radar_view.c; still / animated / animated when rain is expected, Instellingen > Weer). Fixed: renamed Z-Wave plugs keep their name after a UI restart (zwave_label), Klok Studio background "Tegel". Removed: FreeToon-on-ReToon support and "Naar ReToon" (docs/RETOON.md, tag retoon-experiment). Build version only from version tags.
- **Known**: on a client Toon (client mode) the Z-Wave list is the master's, so a Verlichting row set to the client's own plug shows "Z-Wave --" (pre-existing; to decide later whether a client should show its own plugs too).

### 119. Release 1.0.29: radar player, Camera tile, smoother drawing, client fixes
- **Status**: Published (2026-12-03, tag 1.0.29 on 7727c0f).
- **Contents**: PR #29 by heinjanleliveld (radar screen: 13 frames, slider with buffer bar, play/pause, tap to pause, exact size) + radar_view "now" = frame 0 (75fbde6); parts of PR #30 (full-screen draw buffer, sleep until the next LVGL timer; setpriority(-5) left out) with royka1; Camera tile (doorbell stream without a ring, go2rtc frames); Domoticz hidden devices; client fixes (state frames over 8 KB, own lists, daily bars, doorbell fields never mirrored).

### 120. Release 1.0.30: Boost / Vakantie, Kopieer dag, Verwarmingsinstallatie, client heating settings, web menu
- **Status**: Prepared (2026-12-03) in release_v1.0.30/ (built from 6e8cd68, BUILD_VERSION=1.0.30; quby_bridge + quby_bridge-toon1 REBUILT from 916573c (proxy code removed), the other helpers copied from 1.0.29). A second release on the same day, on purpose: the Omvormers 0.7.1 Domoticz fix needs this core.
- **Contents**: Boost +1° / Vakantie (idea Lourens Meek, PR #16; 1a81095); Kopieer dag (2e297f0); Verwarmingsinstallatie (GetChSettings / SetChSettings) and "Gevraagd" water temperature (4e2a989); client Toon changes the master's correction / voorverwarmen / installatie via /api/heating (445cae4); client master-login check (85bcc2a); web gear menu + /client page (0afcc08); :10081 after a UI restart (4ceeb66); brighter dim flame (9559fab); /api/v1/domoticz/device for Omvormers 0.7.1 (863b35e); day totals kept over a restart (6e8cd68). Fixed: client "Programma" put the master in manual (client_link resume / manual preset). PR #18 closed: its parity and install fixes were already covered (a5e0531, adcb532).
- **Open**: does happ_thermstat write OpenTherm DID 57 (max CH setpoint) with the Verwarmingsinstallatie? Check with a Ketel-log on .18.

### 122. Release 1.0.31: agenda colours, weather icons, small °C, doorbell without HA, less drawing
- **Status**: PUBLISHED 2026-12-05. Prepared in release_v1.0.31/ (built from 7cef2f8, BUILD_VERSION=1.0.31; helpers and libttysniff.so copied from 1.0.30, sources unchanged; index.* from web/build.sh). abi-check OK on both targets; ld.so --verify OK on .24 (Toon 1) and .16 (Toon 2).
- **Contents**: agenda colour per calendar + pages without scrolling (3d1e015, de502e2); dim clock centred setting; Toon 1 dim wake-ups (Arjan Waardenburg, PR #34); weather blocks and icons (Hein-Jan Leliveld, PR #35); small °C on dim screens and home tile (PRs #36-#38); LVGL patch 0004 (lv_obj_align_to only sets the align style on change: dim redraw -1/3); doorbell: picture fills the screen, any JPEG camera URL, POST /api/doorbell without HA (0d73bc0); adapters screen Online fix; dim clock fits its block; #121 step A history interface (all history reads/writes through hist.h; writes in-process, HomeWizard path tested on .16 with a fake P1 2026-12-05) and the shadow store (opt-in, off for users); clean stop on SIGTERM.

### 124. Release 1.0.32: HA key web page, doorbell camera https/Digest, dim centring on the ink
- **Status**: PUBLISHED 2026-12-06. Prepared in release_v1.0.32/ (built from 3472161, BUILD_VERSION=1.0.32; helpers and libttysniff.so copied from 1.0.31, sources unchanged; index.* from web/build.sh). abi-check OK on both targets; ld.so --verify OK on .24 (Toon 1) and .16 (Toon 2).
- **Contents**: /ha web page for the HA address and key (#123, 9ec4b6b) and HA status connected over the WebSocket (99de479); /tmp/fb0_blank for happ_thermstat's display correction (Arjan Waardenburg, PR #39, 2ad9f4e); doorbell camera URL with https (self-signed) and Digest login (1349372); dim "centre on the width" centres the ink, the degree sign hangs (3472161); #121 B4/B5 code behind switches, off for users (fd8e522, 14f50c8, 333cb3e).

### 123. Web page: enter the Home Assistant key (long-lived token) by copy/paste
- **Status**: DONE (9ec4b6b, 99de479), in release 1.0.32.
- **Why**: typing a ~180-character HA long-lived access token on the Toon's keyboard is error-prone; on a web page it can be pasted.
- **Idea**: a page in the :10081 gear menu (next to Clientmodus), behind the web login: HA host and token field (token write-only: never shown back, only "set" / "not set"), a "Test" button (GET /api/ with the token), and save to the existing token file + restart of the HA client (ha_start), as the Toon's own HA settings do.

### 121. FreeToon without Eneco software: ReToon kernel + own replacements (future)
- **Status (2026-12-18)**: DONE as planned. FreeToon runs on ReToon next to the original software ("Naar FreeToon op ReToon", released in 1.0.38-1.0.40): thermostat through ReToon (retoon_bridge.c, thermostat.json), own history store, own Z-Wave driver, messages without happ_usermsg, client mode, write-back to hcb_rrd on a return. Follow-ups have their own items (#134, #137-#140).
- **Status**: Inventory done (2026-12-04): **docs/ENECO-INVENTORY.md** (what runs, what FreeToon uses each Eneco part for, measured cost, replacement order, open questions). Thermostat out of scope: ReToon's own thermostat over MQTT. Step plan in section 6 of that document (A: interface layer, history first; B: own history store alongside hcb_rrd; C: Z-Wave research; D: Z-Wave simulator; E: questions for TheHogNL). Started 2026-12-04 with A (history). Follows #115 / #116 (stopped 2026-12-01, tag `retoon-experiment`, docs/RETOON.md).
- **Measured 2026-12-04**: hcb_rrd averages 12.4% CPU on the Toon 1 (.24), three times FreeToon itself; 0.04% on the Toon 2. hdrv_zwave ~3.5% on both.
- **Why reopen**: TheHogNL (ToonSoftwareCollective), asked by the user: write access for FreeToon "is really no problem". But hcb_rrd itself is heavy on disk and CPU, especially on a Toon 1. Suggested direction:
  1. the ReToon kernel (and OS);
  2. reverse engineer / replace the Eneco binaries FreeToon still needs;
  3. a better store for historical data than RRD;
  4. the FreeToon UI on top.
- **What FreeToon still uses from Eneco** (estimate 2026-12-03): happ_thermstat (thermostat control; ReToon's toon-boilerd could take over over MQTT, bridge in the tag), hdrv_zwave + happ_smartplug (Z-Wave plugs; ReToon has a raw Z-Wave pass-through on :6639, one client), hdrv_p1 / happ_pwrusage (meter adapter; ReToon publishes retoon/meter), hcb_rrd (statistics: to replace, see 3), hcb_netcon (WiFi; ReToon's toon-wifi). Rough effort with ReToon's thermostat: 2.5-4 months part-time; replacing happ_thermstat ourselves as well: 5-8 months.
- **History store (point 3)**: requirements: small and light on a Toon 1 (~12.7 MB free on the volume under ReToon, 123 MB RAM), few flash writes, the views FreeToon has today (hour / day / month / year per meter, solar, plugs), a one-time import of the existing hcb_rrd history, and export. Options to weigh: fixed-size binary ring files per meter and resolution (like RRD but only what we use), or SQLite with batched writes.
- **First step when picked up**: agree with TheHogNL / Igor on the writable FreeToon folder and on who drives Z-Wave; then the history store, as it is useful on the stock software too (it would also take load off hcb_rrd there).

### 125. Weekly program screen: refresh when the program changes elsewhere
- **Status**: DONE (2026-12-10), sim-tested (`toonui-sim schedrefresh master|retoon|client`, sim and sim1), not yet device-tested.
- **How**: the open screen's 1 s timer compares a fingerprint of the program in memory (schedule_signature(), FNV over at most 64 entries) with what it drew and redraws on a difference, keeping the selected day and the list's scroll position. Writers from other threads take a program over in one go and only when it differs (schedule_set_all): POST /api/schedule (a client Toon or the web page; an empty list is now refused with 400 instead of wiping the program in memory), the client's state frames (an empty "schedule" is ignored, as client_link_schedule_load already did) and a client's own load of the master's program (GET /api/schedule). ReToon master: while the screen is open, one stat() of thermostat.json per second (mtime incl. ns, size, inode, as toon-boilerd); a change from another tool is read again (a half-written file that does not parse leaves the program as it was). Nothing is polled when the screen is closed.
- **The user's own edits win**: no redraw while the edit or copy dialog is open or a finger is down; it follows on the first tick after. Save / Delete find the edited switch point again by its time (the index could point at another point after a change), on ReToon after re-reading thermostat.json first, so the edit goes on top of the newer program instead of writing the older one back. A point removed elsewhere meanwhile: Save adds the user's point, Delete does nothing.
- **Not covered**: a stock master's hcb_config changed by something other than FreeToon (Eneco app) is only seen when FreeToon loads it (screen opened, GET /api/schedule); there is no notification for it and polling hcb_config over HTTP from the UI thread was not worth it.
- An open Weekprogramma screen on a master does not show a change made from a client Toon (or the web app) until it is closed and opened again (seen 2026-12-09: .16 client saved Friday on .18, which had the screen open; .18 runs 1.0.32, so not new). The save itself lands correctly.
- Fix: when the master's program changes (POST /api/schedule, hcb_config notify, or on ReToon thermostat.json's mtime), an open schedule screen reloads its entries and redraws; a client's open screen the same when its master's state frames carry a new program.

### 126. ReToon -> original software: the ReToon period also in hcb_rrd
- **Status (2026-12-17)**: DONE in a different form than the idea below (1df49e5, b3fb225): on ReToon `freetoon_hist/retoon_pending` gets the ReToon boot time; back on the original software, after the import at start, every own-store value from then until this boot is written into hcb_rrd (overwriting, not only gaps: hcb_rrd's own values for that period are not real data), all series / plug counters / archives both have; empty bins and archives hcb_rrd lacks are skipped; retried 5 starts when hcb_rrd does not answer. No .rra backup. Host-tested (hist_own_test); device test pending (a Toon with live meter data going to ReToon and back; .16 and .24 run it on ReToon since 2026-12-17). Details in RETOON.md.
- FreeToon on the original software reads its own store after a return from ReToon (read_own, switched on by "Naar ReToon"; series that are new on ReToon are marked too since 2026-12-10), so FreeToon shows no gap. Eneco's own UI (qt-gui) and ToonStore apps that read hcb_rrd do: hcb_rrd has nothing for the time on ReToon.
- Idea: at the first start on the original software after a return, per series, write the bins that are empty in hcb_rrd but filled in the own store back with setRrdData (as rrd_repair.c does for a meter swap): the hour (5yrhours) and day (10yrdays) archives, plugs through the same uuid mapping as the import, the .rra files backed up first. Only fill gaps, never overwrite what hcb_rrd wrote since the boot. Watch a meter swap during the ReToon period (counter jumps).
- About a day of work including tests. Worth it once FreeToon on ReToon is released for everyone; not needed for FreeToon users themselves.

### 127. Sonos: "Audiobericht", have a speaker read out a text
- **Status (2026-12-11)**: the Sonos screen part is DONE in Sonos 1.1.0 (freetoon-integrations 83036ee): "Bericht" in the header, text / room or all rooms / volume / last 8 messages. Turned out simpler than planned: the local API also answers plain HTTPS on port 1443 (no WebSocket needed): `GET /api/v1/players/local/info` (player id = the RINCON uuid the topology already has) and `POST /api/v1/players/<id>/audioClip` with `{"name","appId","clipType":"CUSTOM","priority":"HIGH","streamUrl","volume"}` via curl. The speaker fetches Google Translate's TTS MP3 itself (tested on a Sonos One S2 from .16: works, sound good). Caution: a POST without streamUrl is accepted as the built-in CHIME and plays it.
- **Web API DONE (2026-12-11)**: `POST /api/sonos/say` {text, room | "all", volume}, same checks as /api/notify (notifications on, LAN, token), 10 a minute; documented in docs/NOTIFY.md. FreeToon's own copy (sonos_say.c), so it works without the Sonos screen having been opened: rooms from the speakers (UPnP ZoneGroupTopology, asked of settings.sonos_host or the app's speaker.ip), clip to each room's coordinator. Tested on .16: error paths, and one message to Keuken (200, played).
- **Telegram DONE (2026-12-19)**: `/zeg tekst` (the Sonos app's room), `/zeg_alle`, `/zeg_Keuken` (`_` for a space in the room name); English `/say`, `/say_all`; 10 a minute, as the API; docs/NOTIFY.md and HANDLEIDING. Rule action dropped (user: no rules engine; HA can call /api/sonos/say). Still open: S1 speakers (no port 1443): only an error message for now.
- **Request** (2026-12-10): send a typed text to a Sonos speaker (or all speakers) that reads it out loud, as "Audiobericht" did in the Sonos QML app.
- **How the QML app did it**: it did no speech itself. It called the node-sonos-http-api server: `GET /<zone>/say/<text>/nl-nl/<volume>` for one speaker and `/sayall/...` for all of them, with Dutch (nl-nl), a message volume of 20-100, and a time limit of 60 s; that server made the speech and played it. The app kept a list of saved texts, a speaker for messages and the message volume (MessageScreen.qml).
- **What FreeToon has**: the Sonos plugin (freetoon-integrations sonos, `sonos_daemon.c` / `screen_sonos.c`) talks UPnP/SOAP to the speakers directly, without node-sonos-http-api.
- **Route (user's choice 2026-12-10): the native local Sonos API.** S2 speakers have a local WebSocket API on port 1443 (`wss://<speaker>:1443/websocket/api`, subprotocol `v1.api.smartspeaker.audio`, header `X-Sonos-Api-Key` with the fixed key that Home Assistant's `sonos-websocket` library uses). Its `audioClip` command (the local form of the Control API's `loadAudioClip`) plays a clip OVER what is playing, at its own volume, and the music then simply continues: no saving and restoring of the speaker's state. This is what Home Assistant's "announce" uses.
  - Not documented by Sonos for local use: take the message format from `sonos-websocket` / Home Assistant's Sonos integration and test on a real S2 speaker. Self-signed TLS on 1443.
  - Speech: Sonos makes none; `audioClip` plays a URL. FreeToon fetches an MP3 of the text from a TTS service (free, no key, Dutch: to be chosen) and serves it on :10081 so the speaker can fetch it.
  - S1 speakers (no port 1443): fall back to UPnP (`SetAVTransportURI` + `Play`, then put the old state back) or say "needs an S2 speaker".
- **Where**: a "Bericht" button on the Sonos screen (text via the keyboard, a list of saved texts, speaker and volume), plus `POST /api/sonos/say` so Home Assistant / Telegram / rules can use it too.
- **Test setup** (looked up 2026-12-10 from .16): six Sonos One speakers, all S2 (swGen 2), port 1443 answers on each (403 without the API key, as expected): Keuken and Zolder are stereo pairs (two speakers each), plus Martin and Johan. FreeToon's Sonos app uses Keuken (192.168.2.25). In a stereo pair the clip goes to the pair's coordinator.
- **Open**: which TTS source (free, no key, Dutch); the exact audioClip message (from sonos-websocket); for other users' S1 speakers: UPnP fallback or "needs an S2 speaker"; how long a text may be.
- Sources: Sonos audioClip reference (docs.sonos.com/reference/audioclip); sonos-websocket (websocket.py); Home Assistant forum threads on Sonos announce and port 1443.

### 128. CI: build the WASM/web UI on every push
- **Status (2026-12-13)**: DONE, first run on GitHub green. New `web` job in ci.yml: setup-emsdk pinned to 6.0.12 (the release machine's version; bump both together), then `sh web/build.sh` (Toon 2 + Toon 1 bundles). web/build.sh now applies patches/lvgl-*.patch itself (`make lvgl-patches`): before, a fresh clone built the web UI from UNPATCHED LVGL (no €/³ glyphs, no-GCT radar) unless a make had run first. Tested on a fresh clone in WSL: patches applied, both bundles built in ~30 s.
- **Request** (2026-12-12, from an outside strategy review): ci.yml installs the toolchains with `SKIP_WASM=1` and never runs `web/build.sh`, so a C change that breaks only the web build (b8afbf9: `tile_family.c` missed `emscripten.h`) goes unnoticed until a release is built.
- Fix: a CI job that installs a pinned emsdk (cached) and runs `web/build.sh`; red on failure. Cheapest item of this review set and catches real bugs: do first.

### 129. Split pwa_server.c (after #104)
- pwa_server.c is ~240 KB (HTTP core, auth, /api/v1, SSE, the web config pages, logs/diagnostics, package installs), the largest file left once #104 finishes screen_home.c.
- Proposed modules: HTTP core + auth; /api/v1 + SSE; web config pages (/agenda, /solar, /postnl, /schema ...); diagnostics + logs. Same method as #104: one module per commit, behaviour unchanged, make targets AND web/build.sh after each step.

### 130. Crash-loop guard: fall back to the previous toonui, not only to qt-gui
- **Status (2026-12-23)**: DONE. toonui marks itself good after 150 s (/mnt/data/toonui.good, SHA-256 of its binary; toonui_good.c); install.sh keeps the running toonui as /mnt/data/toonui.prev before an update when it is the good one and there is room (since 1.0.49 a hard link, which replaces an older toonui.prev whatever the room; before that a copy that needed 2 x its size + 2 MB, so a Toon 1 with less than 10 MB free kept its first one forever) and writes the installed tag to toonui.tag; the guard (ui_launcher.sh on stock, and new: 99-freetoon.sh on ReToon, which had none) puts toonui.prev back after 3 fast exits and writes toonui_rollback; toonui reports it in the inbox and skips the failed version in Updates. A second crash loop: qt-gui (stock) / ReToon's screen. Device-tested on .24 (Toon 1 stock) and .16 (Toon 2 ReToon 1.119) with a fake failing toonui; host test lvgl_ui_recovered/tests/rollback_test.sh in CI.
- Today ui_launcher.sh's guard (3 exits within 120 s) forces qt-gui, so a bad update never leaves a dead screen, but the user loses FreeToon until the next update. STRATEGY.md "safe update" (2027).
- Idea: the updater keeps ONE last-known-good toonui (written by the updater only, after the new binary has run past the 120 s window); the guard first tries that, and only then qt-gui. This is an explicit exception to the "no toonui.bak-* on Toons" rule, which is about hand-made test copies. Think about: flash space on Toon 1, plugin ABI of the old binary vs installed plugins, telling the user (notification / web log) that it rolled back.

### 131. CI layout check from soft to blocking
- **Status**: Done (2026-12-18): `continue-on-error` removed from the layout job; main had two findings, both fixed first (Update screen: a long build version ran under its label, now beside it or under it, whole; Toon 1 home: the Energie watts under the floating devices button). Both sizes, NL/EN, dark/light clean.
- The layout check step in ci.yml has `continue-on-error: true`; scripts/ui_check_allow.txt has 12 entries. Make it blocking once a few releases in a row pass without new findings.

### 132. Docs: STRATEGY.md / README to 1.0.36, written release checklist
- **Status**: Done (2026-12-18): docs/RELEASE.md (the release recipe as one checklist, incl. the beta -> stable rule and what to do when a release breaks); README brought up to date (ReToon, the release contents and installer, the architecture with ReToon, CI, status). STRATEGY.md is a local document (not in git): updated there.
- STRATEGY.md and README.md still describe an older state; bring them to 1.0.36.
- Write the release recipe down as one checklist (now spread over the release items' status lines here: build from the chore(release) commit, helpers, index.* from web/build.sh, SHA256SUMS, abi-check, ld.so --verify on .24 and .16, tag, publish, freetoon-integrations min_toonui). Also a beta -> stable rule. Lowers the bus factor (STRATEGY "one maintainer").
- Not taken over from the review: "release_v* binaries committed to main" is wrong (release_*/ is in .gitignore, nothing in history; packed repo 14 MiB). Signing (review step 4) and plugin API v2 were already on the STRATEGY 2027 row.

### 133. Colour themes in the remaining full screens (news screen and others)
- **Status**: News done (2026-12-17): the news page (tile_news.c) and Instellingen > Nieuwslezer (settings_news.c) use the THEME_* colours; checked in the sim in all four themes on Toon 1 and Toon 2 (`win_news`, `news` with TOONUI_SIM_NEWS=full). The red remove and green add buttons keep their colour on purpose. **Done** (2026-12-17): the user walked through the other screens on a Toon in the themes and all show the right colours; nothing else to move.
- **Request** (user, 2026-12-17): the colour themes (Kleurthema: Donker / Licht / Kleurrijk / ...) also in screens that still have their own fixed colours, e.g. the news screen.
- First step: go through all full screens with each theme in the sim (`SIM_THEME=0..3`, `toonui-sim all <dir>`) and list the ones that keep fixed backgrounds / text colours; then move them to the theme colours (THEME_BG, theme_tile_bg, THEME_TEXT, THEME_TEXT_DIM) as the home and dim screens do. Check the light theme especially (dark text on light background). Also check marketplace plugin screens (they draw themselves; plugin_ui.h may need the theme colours).

### 134. ReToon: set the room temperature correction from FreeToon
- **Status (2026-12-17)**: DONE, together with Voorverwarmen. No MQTT command needed: ReToon keeps both in thermostat.json (`"temp_offset"`, -5..5 in tenths, missing = 0; `"preheat"`, true/false, missing = on; from ReToon's web app.js), and toon-sensord rereads the file: a temp_offset written by hand on .16 was applied within 10 s (retoon/climate temperature = uncorrected - 1.0). FreeToon writes them like the presets (schedule_retoon_set_key, splice keeps the rest of the file); the bridge reads `preheat` back from the file; the Verwarming slider (-5.0..5.0 on ReToon) and switch work there, and so do /api/heating and the web app. Verwarmingsinstallatie stays ReToon's.
- **Request** (user, 2026-12-17): on ReToon the room temperature showed 1 degree too high; the correction can only be set in ReToon's web interface (https://<toon>/, user admin, password under the (i) on ReToon's own screen, which means "Terug naar ReToon" and a restart, or `cat /run/toon/web-users` over SSH). Clumsy for a FreeToon user.
- Today FreeToon only reads it: `temp_offset` from `retoon/climate` (retoon_bridge.c), shown as "Geregeld door ReToon" in Instellingen > Verwarming.
- Wanted: the existing correction slider (Instellingen > Verwarming, 0.1 steps, +-6.0) also works on ReToon: write the value to ReToon and read it back from `retoon/climate`. Same for the web app's `temp_offset_centi` setting.
- **Open** (answered, see Status): which MQTT topic / payload ReToon accepts for the offset (like `@freetoon hvac heat` on `retoon/boiler/set` for the heating switch) - ask TheHogNL; and whether ReToon saves it (config/thermostat.json or climate config).

### 135. Tuya smart plugs directly (Marketplace app, local)
- **Request** (forum user, 2026-12-17): Tuya ("Smart Life") smart plugs at home, now controlled via Google Nest; can FreeToon use them? Today only through a hub FreeToon supports: Home Assistant (Tuya / Tuya Local integration), Homey (Tuya app) or Domoticz (Tuya plugin). The Marketplace "matter" app does not help: it is the Toon as a Matter bridge for Apple / Google Home, not a controller.
- Idea: a Marketplace app that talks to Tuya plugs on the LAN, without the Tuya cloud: discovery by UDP broadcast (ports 6666/6667), the Tuya local protocol (3.3 AES-ECB, 3.4 / 3.5 with session key negotiation), on/off and the power / energy data points; tiles via tile_slots like the other apps, switching from the Verlichting tile / Schakelschema.
- Hard part: every plug needs its "local key", which only the Tuya cloud hands out (Tuya IoT developer account + linked Smart Life app, or a helper such as tinytuya's wizard). Plan a one-time key fetch on the web page (cloud API id/secret entered once), then local only.
- Do only when more users ask: one request so far. Check protocol versions on real plugs first (3.5 is common on newer ones).

### 136. Statistics: power as a filled day curve (like the rain graph)
- **Status**: DONE (2026-12-19, user): in 1.0.41 and 1.0.42 and in use. Gas and water stay bars.
- First version built (2026-12-17), at the current chart size: Elektriciteit and Zon, period "Uren" (moved from "Nu" 2026-12-18, the same 24-hour window as the bars), a "Lijn" button switches between the bars and a whole day of 5-minute power (stats_curve.c; setting `stats_line` remembers the choice). Arrows step per day (up to 30 days back), tap = time + value, export below zero in green. Open: user test on .16/.18, redraw cost on a Toon 1, gas/water (still bars).
- **Request** (user, 2026-12-17, with a photo of a day chart: usage as a purple filled curve, production orange, 0:00 - 10:00 at fine resolution, kettle peaks visible): show the energy bars as nice lines, as the rain graph does.
- Plan: a filled curve for "Nu" / "Uren" - a whole day of 5-minute power (288 points from elec_flow 5min, 31 days in hcb_rrd and the own store), usage in the electricity colour, production orange (below zero when exporting), drawn like rain_graph.c; arrows step per day; tap = time + value tooltip as for the bars. Dagen and longer stay bars (totals). A Staaf / Lijn switch next to the period buttons.
- First step (agreed): a sim mock-up with real data from .18 (day curve next to today's bars, Toon 1 and Toon 2 sizes) for the user to judge. Then: redraw cost on a Toon 1 (full-width curve), the tooltip, gas (gas_flow is often empty: hourly fallback) and water.
- Estimate: half a day to a day.

### 137. VNC on ReToon
- **Status (2026-12-17)**: DONE (b4d8132): on ReToon FreeToon keeps x11vnc running itself (marker /mnt/data/toonvnc.on + its own respawn loop); in 1.0.41.
- **Report** (forum user, 2026-12-17, the one who switched to ReToon with 1.0.40): VNC does not work on ReToon.
- Cause: Instellingen > VNC runs `/mnt/data/toonvnc.sh enable`, which adds a `vncs:2345:respawn:/mnt/data/toonvnc.sh respawn` row to `/etc/inittab` (inittab_edit.sh). That is the original software only: on ReToon /etc/inittab is in the squashfs with a RAM overlay (lost at a restart) and init does not pick the row up. So VNC has never started on ReToon. The rest is there: toonvnc.sh and the static x11vnc in /mnt/data (shared partition); toonvnc.sh picks the touchscreen (event0 on ReToon) itself.
- Fix: on ReToon FreeToon starts VNC itself. Switching on writes a marker (e.g. /mnt/data/toonvnc.on) and starts a small loop (`toonvnc.sh respawn`, again after it stops, while the marker exists); at every FreeToon start on ReToon the loop is started when the marker exists; switching off removes the marker and kills x11vnc. No new boot script version needed. Settings path: settings.c (vnc enable/disable, ~line 1440).
- Test on .16 (Toon 2) and .24 (Toon 1: 16 bpp framebuffer, x11vnc-toon1 build). Estimate about an hour.

### 138. ReToon: the stock HTTP calls that external systems use
- **Status**: First version built (2026-12-17) for the Domoticz Toon plugin's calls: stock_api.c answers /happ_thermstat (getThermostatInfo, setSetpoint, changeSchemeState), /hcb_config thermostatStates, /hdrv_zwave getDevices.json (the meter as adapter sub-devices, Toon 1 and Toon 2 layout), /hcb_rrd (= /api/rrd), /boilerstatus/boilervalues.txt (live boiler values) and a stock 404 for /tsc/tscSettings.userSettings.json, on :10081. Off by default: Instellingen > Webtoegang > "Toon-API voor Domoticz e.d." (settings.stock_api); then no login, private IPv4 callers only. Formats checked against stock .24; read calls tested on .16 (ReToon client); write calls host-tested (tests/stock_api_test.c), not on a Toon (.16 is a client of production .18). Also fixed: /api/rrd with `from` but no `to` now reads up to now (was the whole series, ~400 KB). docs/API.md section 4. Open: a real Domoticz test (user), Home Assistant / Homey tools' calls (happ_pwrusage GetCurrentUsage etc.), on a client no meter totals (point the tool at the master).
- **Home Assistant** (2026-12-18): cyberjunky's toon_climate uses the same calls as the Domoticz plugin. toon_smartmeter reads getDevices.json by type name (HAE_METER_v2_<n>: 3/4/5/6 = delivered high / produced high / delivered low / produced low; v3/v4: 4/5/6/7) and lists / switches Z-Wave plugs (TargetStatus, POST /hdrv_zwave action=basicCommand&nodeID=&state=); toon_boilerstatus reads boilervalues.txt (boilerInTemp, boilerOutTemp, sampleTime, ...). Both check the Content-Type (aiohttp json(content_type=...)): stock lighttpd sends text/javascript; charset=utf-8 (text/plain for the .txt). Done: those content types, Toon 2 meter named HAE_METER_v4 (Toon 1 v2), the meter node avoids plug nodes, own plugs listed and switchable, both boiler key sets + sampleTime. Host-tested; read calls on .16.
- **Homey** (2026-12-18): no public local Homey app for a rooted Toon except "Open Toon" (StefanPostma/nl.vinceste.open-toon, fork oepi-loepi): getThermostatInfo, setSetpoint (Setpoint = temperature * 100 from JavaScript, e.g. 2010.0000000000002: now rounded instead of refused), changeSchemeState 0/1/2, happ_pwrusage GetCurrentUsage (powerUsage.value, dayUsage + dayLowUsage) and getDevices.json with dev_2.1 / dev_2.4 / dev_2.6 hard-coded (the Toon 2 layout on node 2). Address field = "<ip>:10081". Added GetCurrentUsage (stock shape; today all in dayUsage). Toon Water (oepi-loepi, Homey) is closed source: unknown, ask oepi-loepi. toonHomey is the other way round (Toon controls Homey). **Write calls tested on .24** (stock, FreeToon, no boiler, 2026-12-18): setSetpoint (incl. decimals), changeSchemeState 0/1/2 (program and manual)/3, each confirmed by happ_thermstat on :80; the meter took the real adapter node 6 (Toon 1 layout). Open: real tool tests (Domoticz, HA, Homey) by users.
- **Decision** (user, 2026-12-17): keep port 10081 and build the compatibility layer in FreeToon ourselves (no change to ReToon's port 80). Where a call is close to what /api/rrd (getRrdData) and the /api/v1 endpoints already give, that may be enough: only add stock-format paths where the existing ones differ too much for the tools.
- **Question** (user, 2026-12-17): Domoticz and other systems pulled a lot from the Toon through happ_thermstat, hcb_rrd etc. Did we break that, and are there alternatives?
- **Original software: not broken.** happ_thermstat, hcb_rrd and happ_pwrusage still run and answer on port 80 (the Toon's lighttpd) as before; FreeToon only replaces qt-gui. (hcb_rrd keeps recording also with read_own on.)
- **ReToon: gone.** No Eneco programs, and port 80 is ReToon's own web interface (redirect to https). Tools that call e.g. `/happ_thermstat?action=getThermostatInfo`, `setSetpoint`, `changeSchemeState`, `/happ_pwrusage?action=GetCurrentUsage` or `/hcb_rrd?action=getRrdData` stop working: the Domoticz Toon plugin, local Home Assistant Toon integrations, the Homey "Toon Water" app (seen in a requester's Homey, see #28), and similar.
- **What exists today:** FreeToon on :10081 - `/api/v1/state`, `/api/v1/thermostat`, `/api/v1/boiler`, `/api/v1/sensors`, `/api/setpoint`, `/api/program`, and `/api/rrd` in exactly hcb_rrd's getRrdData format (own store on ReToon); docs/API.md. ReToon itself: MQTT with Home Assistant discovery.
- **Idea: a compatibility layer.** FreeToon answers the stock paths on :10081 in the stock JSON (getThermostatInfo fields, setSetpoint / changeSchemeState with the stock parameters, GetCurrentUsage, getRrdData already there as /api/rrd). For port 80: ask TheHogNL whether ReToon's lighttpd can pass those paths to 127.0.0.1:10081 - then existing tools work unchanged; otherwise users change the port in their plugin. Login: the stock calls had none; with FreeToon's web login on, allow these from the LAN or with a token (as /api/notify).
- **Domoticz Toon plugin** (user, 2026-12-17: widely used; https://github.com/MadPatrick/Domoticz_Toon, plugin.py read the same day). Port is a plugin setting (default 80), so pointing it at :10081 needs no plugin change. Calls:
  - `/happ_thermstat?action=getThermostatInfo`, `setSetpoint&Setpoint=<x100>`, `changeSchemeState&state=<0|1|2>[&temperatureState=<0-3>]` (scene levels Comfort 0 / Thuis 1 / Slapen 2 / Weg 3);
  - `/hcb_config?action=getObjectConfigTree&package=happ_thermstat&internalAddress=thermostatStates` (the scene temperatures);
  - `/hdrv_zwave?action=getDevices.json` (P1 meter values; it detects the meter's internalAddress prefix itself, or takes 5 addresses by hand);
  - `/tsc/tscSettings.userSettings.json` (optional);
  - `/hcb_rrd?action=getRrdData&loggerName=thermstat_boilerChPressure|thermstat_boilerTemp|thermstat_boilerRetTemp&rra=30days&from=<t>` (boiler pressure / flow / return; the latter two only with the logger patch);
  - `/boilerstatus/boilervalues.txt` (the ToonStore boilerstatus app; on 404 it skips it for a day).
  So a FreeToon layer for this plugin needs: getThermostatInfo, setSetpoint, changeSchemeState, getObjectConfigTree (thermostatStates only), a getDevices.json with the P1 devices in stock shape, getRrdData under the /hcb_rrd path (= /api/rrd) and ideally boilervalues.txt. No login on any call.
- **First step:** list the calls the common tools really use (Domoticz Toon plugin source, the Home Assistant toon_climate / toon_boilerstatus custom components, Homey Toon Water) and their fields, then size it. Stock formats: the extracted qt-gui QML (Documents\_Toon_Root\qresource\...) and a stock Toon.

### 139. ReToon: Verwarmingsinstallatie from FreeToon
- **Status (2026-12-19)**: DONE. Working on .18 (ReToon, OpenTherm), confirmed by the user.
- **Request** (user, 2026-12-18): on .18 (ReToon) Instellingen > Verwarming > Verwarmingsinstallatie said "Geregeld door ReToon"; read and change it as on the original software (ReToon's web page has it).
- **Facts**: ReToon's web page (https, cgi-bin/api "thermostat") keeps it in thermostat.json: `max_flow_mode` boiler (the boiler's own limit, default) / fixed (`max_flow` 20..80) / curve (`max_flow_curve` {cold, cold_flow, warm, warm_flow} by outside temperature), `max_rate` 0.5..10 per hour (default 3). Missing keys = those defaults. The web API reads FreeToon's written values back (.16, 2026-12-18).
- **Status**: Built (2026-12-18). retoon_bridge.c reads the keys into toon_state.ch_* (CH_INST_CURVE for the curve, shown as "Stooklijn -10° > 45°, 15° > 30°"); thermostat.c writes them with schedule_retoon_set_key (now also string values); the dialog uses 20..80 on ReToon, Standaard = boiler + 3/h. Sim click-through OK. Open: on .18 (OpenTherm) see that toon-boilerd applies it (its state "max_flow_now" on the ReToon web page); a client of a ReToon master shows the old 6..90 range (the master clamps).

### 140. ReToon apps (cards) in FreeToon
- **Request** (user, 2026-12-18): show ReToon's cards / apps in the FreeToon UI too.
- **Facts** (read on .16, ReToon 1.108): ReToon's main screen is a Home Assistant style dashboard (cards tile / thermostat / entities / grid / custom:toon-clock on a retoon-grid with positions; api "dashboard"). Not worth copying: FreeToon has its own tiles and HA/Domoticz Integratie tiles. The apps are the interesting part: public catalogue ToonSoftwareCollective/ReToon-apps (releases/download/apps/index.json, tar.gz with sha256), 16 apps (Afvalkalender, Agenda, BuienradarWeer, Clock Studio, Entiteitstatus, F1 Race Center, Gastwifi, Verwarmingsstatus, Meter Studio, NL-Alert, Power flow, Regenradar, SnapshotCamera, Sonos, SpotEnergy, Stookwijzer). An app = manifest.json (id, version, "api" 7..18, tile height, settings fields: text / entity / entities lists, HA services used) + main.js. API seen in 6 apps: retoon.tile(draw) / screen(draw) / update / settings / onSettings / state / watch / call (HA services, ReToon's own HA link) / fetch / log; drawing el.text / box / icon ("mdi:...") / line / circle / flow, el.width / height.
- **Approach**: a helper process running the apps in QuickJS (already in the tree, used by wastefetch), drawing lists sent to toonui (as the Marketplace daemons post tile state); a "ReToon-app" tile type (home, pages 2/3, dim) and the app's full screen on a tap; state / watch / call through FreeToon's HA connection, fetch through its HTTP code; a settings form from the manifest (as /solar) with an HA entity picker; MDI icons need a font subset or a mapping.
- **Risks**: ReToon's app API is at version 18 and moving: ask Igor (TheHogNL) whether it is documented / can be shared as a spec. Many apps duplicate FreeToon built-ins; new value mainly F1 Race Center, NL-Alert, Stookwijzer, Meter Studio, Entiteitstatus, Verwarmingsstatus.
- **First step**: ask Igor about the API; then the host with one new app (NL-Alert or Stookwijzer). Estimate: several days for a first version.

### 141. Snow animation when it really snows
- **Request** (user, 2026-12-18): start the snow effect by itself when the weather is snow, not only on the calendar.
- **Today**: the seasonal overlay is calendar-only (anim_seasonal.c): snow on 2-5 January, Christmas flakes 24-26 December; otherwise snow only when chosen by hand (Instellingen > Animaties). No weather link.
- **Idea**: when the current weather is snow (weather_state.current_icon is a Buienradar snow code: i, t, u, v, w, as wxicon.c draws them; maybe also sleet), start the snow effect, and stop it some time after the snow stops (with a delay, so a short break does not switch it off and on). Only with Animaties and "Seizoenen en feestdagen" on, or a separate switch "Sneeuw bij sneeuwweer". A calendar effect (Christmas, fireworks) and an effect chosen by hand win over it. Toon 1: the lighter snow settings (92205d7) apply. Check the English weather (VM) gives the same icon codes.
- **Estimate**: a few hours, plus a sim test (fake weather state) and a seasonal-test case.
- **Status**: DONE (2026-12-19), sim-tested (seasonal-test 5b, sim and sim1). Under "Seizoenen en feestdagen" (no new switch): snow plays when the current hour's icon is snow or the next 3-hour slot has snow, and keeps playing until an hour after the last snow icon (anim_overlay.c snow_weather / seasonal_now). The calendar wins (Christmas has its own snow), an effect started by hand is not replaced, a stop by the user holds for the day, and a second shower the same day plays again. Snow on 2-5 January is gone (user: did not make sense).
- **Christmas** (user, same day): Kerst is now the Snow effect, snow that piles up included, with the lights, ornaments and toppers on top; its own small dots are gone (the Snow effect's dots and piles replace them). Same flake count as Snow (6, 4 on a Toon 1; was 8).

### 142. A character the font does not have: the middle dot (·)
- **Report** (user, 2026-12-18): on the weather screen an illegal character between "www.buienradar.nl" and "Translated by Google".
- **Cause**: U+00B7 "·" (`\xc2\xb7`); FreeToon's fonts are ASCII + ° + symbols only. Two places: screen_forecast.c:490 (the English credit line, "Source: www.buienradar.nl · Translated by Google") and screen_home.c:1974 (the thermostat as tile content from #104, "doel 20.5° · verwarmt").
- **Fix**: a character the font has (" - " or " | "), or add U+00B7 to the fonts. Also a check that catches this class: grep the UI strings for bytes >= 0x80 other than ° (and the known symbols), e.g. in scripts/check_settings_keys.sh or the static CI job.
- **Estimate**: under an hour including the check.
- **Status**: DONE 2026-12-19. Fixed: the two middle dots, an em dash on the Hue screen, "geïmporteerd" (now "toegevoegd"), and "m³" on the old-style home (its OpenSans fonts have Latin-1 but no ³). The Montserrat UI fonts do have ³, € and • (patches/lvgl-0002/0005). New CI check scripts/check_font_chars.py (static job): string literals in lvgl_ui_recovered/src with characters the fonts lack; log lines, telegram.c and pwa_server.c skipped, other lines can opt out with a "font-ok" comment.

### 143. Move freetoon-lvgl and freetoon-integrations to ToonSoftwareCollective
- **Request** (user, 2026-12-20): host both repos under the ToonSoftwareCollective organisation (the Freetoon app already lives there).
- **Way: GitHub "Transfer ownership"**, not a new repo. A transfer keeps history, tags, releases with their assets, issues, PRs and stars, and GitHub redirects the old URLs. A new repo would strand every Toon in the field: the repo name is compiled in (update_check.c: api.github.com/repos/ToonzDev/freetoon-lvgl/releases/latest; app_updates.c / screen_marketplace.c: the catalog on raw.githubusercontent.com; the Freetoon app's freetoon.sh: install.sh from ToonzDev/freetoon-lvgl), so old Toons would never see another update.
- **Steps**:
  1. The user may create repos in ToonSoftwareCollective (or an org owner accepts the transfer).
  2. Settings > Danger Zone > Transfer ownership, for freetoon-lvgl and freetoon-integrations.
  3. Right after: check with curl that the old URLs redirect (API releases/latest, release asset downloads, raw.githubusercontent.com files); GitHub Actions run in the org; repo secrets, branch protection and collaborators (Hein-Jan) are still in place.
  4. One commit that changes every `ToonzDev/freetoon…` (42 today, 2026-12-20): update_check.c, app_updates.c, screen_marketplace.c, install.sh (REPO default), scripts/integrations-install.sh, switch_to_freetoon.sh, toon-selfinstall.sh, README, HANDLEIDING(-RETOON); freetoon-integrations catalog/index.json (22 package URLs, live on push); the Freetoon app's freetoon.sh (new app version + ToonRepo.xml bump).
  5. Release 1.0.44 (or the next) with the new URLs; the redirects remain the safety net for Toons that have not updated.
  6. Local clones: `git remote set-url origin https://github.com/ToonSoftwareCollective/<repo>.git` (or GitHub Desktop > Repository settings).
- **Never afterwards**: create a repo named freetoon-lvgl / freetoon-integrations under ToonzDev, or delete the ToonzDev account. Both break the redirects that not-yet-updated Toons depend on.
- **Estimate**: the transfer is minutes (user); checks + URL commit + release about two hours (me).

### 144. Round thermostat tile on the home screen: one shared dial with the thermostat screen
- **Request** (user, 2026-12-26): the new full-screen thermostat (round dial, presets with pencils, boost, weekly schedule) should share one component with the home tile `LT_THERMO_DIAL` (`tile_dial.c`). Small tile: dial only. Wider tile: dial plus the preset buttons. Left out of the thermostat-screen work on purpose: too big a change in one go.
- **Differences to settle first**: the big number on the tile is the setpoint, on the new screen it is the room temperature; the tile has no modulation bar, no "cold water" state and no pre-heat target/time; the preset letters C/T/S/W on a narrow tile are unclear; no pencils on the home tile.
- **Chosen** (user, 2026-12-28, from mock-ups of two variants): on the tile the setpoint stays the big number, with the room temperature under it; the thermostat screen keeps the room temperature big.
- **Done** (2026-12-28): `thermo_ring.c` draws any number of rings (it was one, in statics): on the thermostat screen as it was (compared picture by picture, 13 states, both Toons), on the tile with `THERMO_RING_TILE`, where the sizes of the parts follow the ring. A change on one ring shows on the other. `tile_dial.c` only does the layout: wide = the stands in a column at the right, wide and low = the boiler and the program in words, tall = the stands under the ring (a row, or two by two), otherwise the ring alone with the running stand between the - and +. The stands have their full names; no pencils on the tile.
- **New on the tile**: the boiler states of the screen (flame with %, hot and cold water, pre-heating, not reachable), Handmatig / Vakantie / "Als zondag" in amber. During a holiday or "vandaag als" the stands are grey, as on the screen; a tap on what is locked opens the thermostat screen, which says why and has the Stop button. The ring takes a drag from the knob only (a tap on the ring used to send the setpoint there).
- **Lost**: a tile of 2 x 3 has no stands any more (they were the letters C T S W): full names do not fit. It shows the running stand under the ring.
- **Found on the way, fixed on both**: a stand tapped within 5 seconds after - or + kept showing the old setpoint until those seconds were over.
- Tests: `dial-tile-test` (real taps and drags, two rings at once), the dial sizes in `scripts/ui_check_matrix.sh`.
- **Status**: done, in 1.0.51.

### 145. Boiler "Alle velden" (screen_heater_advanced.c): OTGW API v2 and a better layout
- **Request** (user, 2026-12-27): parked for later.
- **Found**: the screen asks `/api/v1/otgw/otmonitor` and reads `{"name":..,"value":..,"unit":..}` triples. OTGW-firmware 1.2.0 and later removed v0/v1 (HTTP 410) and answers `/api/v2/otgw/otmonitor` as `{"otmonitor": {"flamestatus": {"value","unit","lastupdated"}, ...}}`. With a new OTGW the screen stays empty. Poll at most once per 1.5 s (the gateway answers 429 over that).
- **Which fields**: never fully known. It depends on what the boiler answers, the OTGW firmware version, and a field only exists after its message was seen once. So: a table of known names (Dutch label + block), everything else in a block "Overig".
- **Layout** (mock-ups round 100): the user liked option B (blocks: Status, Tellers, Temperaturen, Druk en modulatie, all on one page with rows of 26 px, no scrolling); "Overig" scrolls only when it has many fields.
- **Status**: built (2026-12-28, branch otgw-alle-velden): `otgw_api.c` reads v2 with v1 / v0 as fallback (also used by the telemetry poller `otgw.c`, the health check and `quby_bridge`); the page has the blocks Status, Meldingen, Tellers, Temperaturen, Druk en modulatie, and "Overig (n)" as a button with a popup (the popup may scroll). Simulator: `SIM_OTGW_DATA=<scenario>` or `echo <scenario> > /tmp/sim_otgw_data` (scenarios in `otgw_api.c`), or `scripts/fake_otgw.py`. Merged on 2026-12-29 (PR #153), in 1.0.50.
- **The check in Ketel > Verbinding** (2026-12-29): asks v2, then v1, then v0 (`otgw_probe_request()`), shows a wrong user or password as such, and also looks at port 25238. `quby_bridge` sends the heat demand there, and OTGW-firmware 1.5 and later has that port off until the user turns it on: before this, FreeToon said "OTGW-kastje antwoordt" and the boiler stayed off. Toepassen now stays off until the port is open.
- **Found on the way**: v0 never had a command call (the firmware read "command" as message id 0), so the "OT=" command `quby_bridge` sent there next to port 25238 never arrived. On v2 it would have arrived, as an outside temperature. Taken out.
- **Still open**: `scripts/ot_mode_switch.sh` sets GW=1 / GW=2 through v0 only. The command never arrived; the setting "otgwcommands" does arrive on firmware before 1.2, and replaces what the user had there. Left as it is on purpose: to decide with a real OTGW. **Nothing of this is tested on a real OTGW.**

### 146. Statistics: consumption and solar production in one day chart
- **Request** (forum user, 2026-12-28): as on the original Toon, the current usage and the solar production plotted together as lines, instead of bars.
- **Today**: Statistieken > Elektriciteit > Uren > **Lijn** (#136) draws grid import up and export down; solar production is its own curve on the Zon tab. Nothing shows the two together, and with solar panels the grid import is not what the house uses.
- **Idea**: with a solar source (`energy_have_solar()`), the Elektriciteit curve gets the house's own usage (import + solar - export, per 5 minutes) as the filled curve, with the solar production as an orange line over it. Where the orange line is above the usage, power goes to the grid. Without a solar source it stays as it is now.
- **How**: the data is there: `elec_flow`, `elec_solar_flow` and `elec_produ_flow`, "5min" archive, about 30 days back (`curve_fetch()` in screen_stats.c). stats_curve.c needs a second series that is a line over the fill (now: one up, one down), the tooltip both values, and a legend. Points missing in one series: no usage value there, never a guess.
- **Watch out**: net power below 0 in `elec_flow` (meter adapter on ReToon) already counts as export; a short clock difference between inverter and meter can give a small negative usage, so clamp at 0. App Omvormers reads some portals only every few minutes: the usage then gets steps. Home battery: leave out at first.
- **First step**: a sim mock-up with made-up data, Toon 1 and Toon 2, dark and light, for the user to judge. Three variants (area + line, two lines, split area); the user chose the split area (2026-12-28).
- **Done** (2026-12-28): the use of the house as an area, the part the sun covered in orange and the part from the grid in purple, with the production as an orange line over it (`sc_set_sun`), a key under the hours and the totals of the 24 hours at the left, with how much of the sun was used at home. The sum and its rules are in `use_sun.h`: the panels at night count as 0, a gap of ten minutes in the solar values is filled in, other missing values give no use. As before without panels, with a home battery (a client Toon hears that from its master: `home_batt`), and when the meter does not measure the export (then the grid power stands at exactly 0 while the sun shines).
- **Found on the way, fixed**: for a HomeWizard, ESPHome or Home Assistant meter FreeToon wrote one reading per 5 minutes to `elec_flow`, while hcb_rrd and our own store keep the average, as `elec_solar_flow` does. With clouds the two did not belong together. Now it is the average (`flow_avg.h`). Older days keep the single readings. Also: the text on the Lijn button and the grid lines in the light theme.
- Tests: `make test-use-sun`, `test-energy-rrd`, `stats-sun-test`. **Not tested on a real house with solar panels**: ours have none.
- **Status**: done, in 1.0.50.

### 147. The house's own electricity use today (solar included), and today's solar total in sight
- **Request** (forum user, 2026-12-28): totals are missed: how much did the panels make today, and how much did the house use apart from the solar panels? Now the Energie tile shows only the net power, and the solar total needs the statistics.
- **Today**: the tile Energiestroom (tile_eflow.c) shows the house's real power now, and its full page "Vandaag: x kWh" for the sun. No screen shows the house's use over the whole day.
- **Idea**: own use today = grid import + solar production - export, all since midnight. Show it (a) on the Energiestroom page under "Huis", next to the sun's "Vandaag", and (b) on the Energie tile as an optional line, for example "Vandaag: huis 8,4 kWh, zon 5,1 kWh". The line only with a solar source, off by default or only when the tile is big enough: the tile already has the price, the gas and the hour bars.
- **How**: day totals from the counters: `elec_quantity_nt` + `_lt`, `elec_solar_quantity`, `elec_quantity_nt_produ` + `_lt_produ`. `sun_today_thread` in tile_eflow.c already reads the solar one every 5 minutes in the background; read the others there too. All three must be known, else show nothing: a missing export counter would make the use too high.
- **Done** (2026-12-28): `day_totals.c` (sum and rules in `day_balance.h`) takes all counters at the same moment just after midnight and keeps them in `freetoon_daytotals.txt`; today = the live counters minus those. Not from the history alone: that gets the solar counter only once an hour, so on a sunny day the house came out too low. Without the file (first day, off at midnight) the values at 00:00 come from the history, when all are there. An inverter app gives a new counter only every few minutes: between two of those the house total does not go down (`day_house_hold`). Shown on the Energiestroom page under "Huis" (with an EV charger: "met EV") and, with `energy_tile_totals` (Scherm > Verbruik > "Totaal vandaag: huis en zon", off by default), on the Energie tile when there is room; on a low tile the hour bars give way. No house total with a home battery, when a counter is not known, or when another meter answers than at midnight. A client Toon gets both from its master (`day_solar`, `day_house`). Tests: `make test-day-balance`, `day-totals-test`.
- **Not tested on a real house with solar panels**: ours have none.
- **Found on the way**: (a) with a P1 meter (HomeWizard, ESPHome) nothing writes the export counters (`elec_quantity_nt_produ`, `_lt_produ`) to the history, so Statistieken has no export from those, and the house total starts the day after the update. (b) On ReToon or with our own Z-Wave driver a solar meter that is only on the meter adapter seems not to be written to `elec_solar_quantity` (`have_own_source()` in solar_rrd.c leaves it out and nothing else feeds it): then no Zon history and no totals. Read in the code, not checked on a device.
- **Later, maybe**: the share of the solar power used in the house (own use of solar = production - export), and the same total in Statistieken > Dagen; (a) and (b) above.
- **Status**: done, in 1.0.50.

### 148. Philips Hue screen: the "Tegel" button does nothing visible, and rooms are hard to find for the Apparaten tile
- **Report** (forum user, 2026-12-28): "I can tick Tegel at a room, but nothing happens, and only one room at a time"; the user wants rooms on a tile instead of lamps.
- **Cause**: "Tegel" (`on_group_tile`, screen_hue.c) picks the one room for the separate Philips Hue tile (`settings.hue_tile_group`). Without that tile on the home screen nothing changes and nothing says so. The Apparaten tile can hold up to 8 rooms (`"hg:"` refs), but only through a long press on that tile: in the Apparaten screen only single lamps have a **+**.
- **Idea**: the button in the Hue screen does the same as the **+** in Apparaten: `tl_pin("hg:<id>")`, with the number of the place on it, several rooms possible, a second tap takes it off. No free place: say so, as Apparaten does (screen_devices.c). No Apparaten tile on the home screen: a short message where to add it (Instellingen > Indeling > + Tegel).
- **The room of the Hue tile** then needs another place: a long press on the Hue tile, or a choice in Instellingen > Tegels. Existing choices (`hue_tile_group`) must stay as they are.
- **Also**: update the manual, section 8 (it names lamps and plugs, not Hue rooms and zones, and still says "Verlichting-tegel" at the Bliksem-knop; that button also disappears with a Slimme stekker tile).
- **Done** (2026-12-28): the Hue screen has the same place button as Apparaten (+ or the place number) at every room and zone; a full tile, or no Apparaten tile at all, gives a message. The room of the Hue tile is chosen in Tegelinhoud, under "Philips Hue" (Vast and Wisselen); a long press on the Hue tile now opens that window (it opened the Hue screen, as a tap does). Existing choices stay. Both screens share the button and the message (`tl_btn_tap`, `tl_btn_set`, `ui_page_toast`). Test: `hue-tile-test`. Manual updated.
- **Maybe later**: list the Hue rooms in the Apparaten screen itself too; the single lamps in the Hue screen have no + (they do in Apparaten).
- **Status**: done, in 1.0.50.

### 149. ReToon: no CO2 / TVOC in Binnenklimaat, and the air-quality word is not shown
- **Report** (forum user, 2026-12-28): CO2 and TVOC no longer come through on a Toon 2, Binnenklimaat shows no values. Asked whether that Toon runs ReToon or the original software.
- **Original software**: works. The air history (`freetoon_airhist.bin`) of .18 has values up to 17 December and of .16 up to 24 December, the days they went to ReToon; boxtalk.c / sensors.c did not change for this from 1.0.46 to 1.0.49.
- **ReToon, on purpose**: its docs/status.md lists "Air quality in ppm (eCO2/TVOC): the sensor gives a relative value only". The sensor is a CCS801 (heated metal-oxide gas sensor), read by the Cortex-M4; toon-m4d turns the resistance into a word (good / fair / moderate / poor) against the cleanest air of the last 24 hours, on `retoon/voc`. retoon_bridge.c stores it (`toon_state.voc_quality`, `voc_index`); nothing shows it.
- **Found in the ReToon source**: `sensor_log2r()` in toon-m4d.c keeps the resistance at 1.6 MOhm above 2.93 V, which is raw 3636 of 4095. Our two Toon 2s read raw 4025-4059 all the time, so always the cap: index 0, "good". .16's stored history (config/air-quality) counts 11,226 minutes (old ones weigh less, so in fact more), all in the first bin, and all 24 hourly maxima are exactly the cap. The word can never change there.
- **How the original did it** (hdrv_sensory 1.235, read 2026-12-28): one raw value a second from the M4; the same resistance formula and the same cap (1.6 MOhm above 2.93 V) as ReToon; then the sensor maker's library (ccs801lib): a correction for temperature and humidity (from temperatureHumidityPrimary; about +0.055 halvings per degree and +0.0085 per % RH around 25 C / 50 %; ReToon has 0 for both), a baseline (the highest corrected resistance, kept in config_hdrv_sensory.xml as `<snapshot>`), and with d = halvings below the baseline: eCO2 = 400 x 2^(4.3 d), TVOC = 0.152 x (eCO2 - 400) (other lines above 1500 ppm and 1000 ppb); the mean of 10 values. The TVOC formula fits our stored history within 2 ppb. So "CO2" was never measured: both numbers come from one gas sensor.
- **On our Toons those numbers were probably not air quality either**: .16's saved baseline is 21158 (1024 = one halving), 54 above the cap (21104), so the sensor was at the cap there too when the air was cleanest. All stored values (.18: 402-758 ppm in a week, .16: 446-617) are in the range that the temperature and humidity correction alone gives for a sensor at the cap. Not proven: no humidity history from those days. That makes a worn or insensitive sensor as likely as the heater.
- **Next**: a test on .16 or .18: something with alcohol near the Toon while `raw` on `retoon/voc` is logged. Raw goes below 3636: the sensor works. Then FreeToon could even compute eCO2 / TVOC as the original did, from `lr`, `tempC` and `rh` on `retoon/voc`. Raw stays at 4025-4059: no numbers and no word, they would mean nothing. Also Igor's answer. Showing the word now would always say "Goed", so not before the reading moves. Then: on ReToon the word in the Binnenklimaat tile, the dim block and the dim line instead of "CO2 --  TVOC --" ("warmup" = "Meten..."), and leave out CO2 / TVOC where nothing delivers them.
- **Done**: the ReToon manual and the tile list in the manual say that CO2 and TVOC are not there on ReToon (2026-12-28). Where nothing delivers CO2 / TVOC, the Binnenklimaat tile, the dim block and the line on the dim screen leave them out instead of showing "--" (2026-12-30, in 1.0.51; `cl_air_text()`).
- **Alcohol test** (2026-12-31, .16 on the original software, eCO2 and TVOC logged from its own messages): a tissue with 70 % alcohol moved round the Toon, then left under it for about two minutes. No reaction: 614 to 645 ppm and 32 to 37 ppb, before it 624 to 642 and 33 to 36. The temperature and humidity correction alone gives the same values within about 5 ppm (fitted offset, 20 values). In the 17 minutes after it eCO2 rose to 693 while the room got cooler and drier; the same formula, with the offset from the first minutes, follows that too (93 values, mean error 5 ppm, at most 13). So on this Toon the gas sensor adds nothing and the numbers follow the humidity. Not known: where the sensor sits in the case, why it does not react (worn, or its heater is off), and whether other Toon 2s are the same.
- **The same on .18** (2026-12-31, ReToon, `raw` on `retoon/voc` every 2 to 3 seconds): the tissue held under the bottom edge for about a minute and a half: raw 4055 to 4060 before and during, 1600 kOhm, index 0. So two Toons, two kinds of software, no reaction. That makes a cause both share more likely (the sensor aged, or its heater does not get warm) than one broken part.
- **So**: CO2 / TVOC stay left out on ReToon. Open: the question to Igor (did `raw` ever go below 3636 on a Toon 2, and where is the sensor). Answered by Igor (2026-12-31): ReToon heats the sensor exactly as the Eneco software does. So the way ReToon drives it is not the cause; whether the heater in our sensors still gets warm is not known.
- **Status**: open, waiting for Igor.

### 150. Window "Ketel": heating settings and boiler connection in one place
- **Request** (user, 2026-12-28): Instellingen > Verwarming (pre-heating, boiler type) and Aansluitingen > Keteladapter overlapped. Mock-ups rounds 111 to 119; the user chose option A (tabs), the tile in Thermostaat, the line under the title "Ketel en verwarming van deze Toon" and the tile text "verbinding & aansturing".
- **Built** (branch ketel-samenvoegen): window Ketel with the tabs Verbinding, Regeling, Comfort (settings_ketel.c, settings_heating.c); Aansluitingen holds the meter adapters only; the window Verwarming and its Verwarmingsinstallatie dialog are gone (the installation is now Standaard / Aangepast on tab Regeling, sent 1 s after the last tap, no Opslaan). New ui_form parts: `ui_form_dialog_terms()` (the explaining popup) and `ui_form_stepper_big()`.
- **Read from happ_thermstat on a Toon 1** (/HCBv2/sbin/happ_thermstat, not stripped, ARM; objdump of the binary): `SetChSettings` stores maxHeaterTemp and maxHeatingRate in its config (+0x2c, +0x30). maxHeaterTemp is used in `actThermostat` (the output is the demand divided by (max water temperature minus a reference): a scale, not a hard limit) and in the pre-heating time in `findInternalSetpoint` (with the measured heating factor, `MeasuredHeatingFactor`, `DeadTime`; the start is limited by maxPreheatTime, 0 = off). No calculation that reads maxHeatingRate was found (only storing and GetChSettings); an incomplete search. OpenTherm id 57 (`MaxTSet`) is named in the binary, where it is written was not checked.
- **OTGW** (quby_bridge.c): quby_bridge shows happ_thermstat a working OpenTherm master and forwards only CH enable (id 0), control setpoint (1), room setpoint (16), room temperature (24) and DHW setpoint (56) to the OTGW; id 57 is not forwarded. So with an OTGW the boiler type is always OpenTherm (the Aan/Uit button is dim) and the maximum water temperature is not passed on separately (amber note). Untested on a real OTGW (the user has none).
- **Open**: try on a real Toon 1 with a boiler (set the water maximum to 50 and read what the boiler gets); read-only client with a FreeToon master; ReToon (curve text, thermostat switch on tab Comfort) not tried on a device; the handleiding screenshots of the old windows.
- **Tests**: `formstest` (ketel_checks in sim.c, NL and EN, Toon 1 and Toon 2), gallery checks of the new parts.
- **After the review** (2026-12-28): a stepper change is sent when the window closes within the second after the tap (it was lost); the correction switch and value stay as chosen for 30 s after a change (ReToon reports the old correction for about 10 s, the switch jumped back on); Aangepast to Standaard, and leaving ReToon's heating curve, ask first; with ReToon's curve neither choice is lit (Standaard was, and could not be chosen); the English question says On/Off.
- **Meter adapter** (PR #152): it moved from Aansluitingen to Stroom en gas. After the review: with more than one adapter the card has a button "Adapters (2)..." to the page with a card for each (the second one could not be reached), Meter toevoegen offers "Nog een Toon-meteradapter", the remove popup names the adapter when there are more.
- **Tested** (2026-12-29): by the user on .18 (Toon 2, ReToon, real boiler, meter adapter v3): the three tabs, the questions, the correction with the window closed at once, Stroom en gas with Ingangen and the add popup. Not tested on the original software with a boiler, with an OTGW, or with two meter adapters.
- **Status**: done, in 1.0.50.

### 151. ReToon: quick taps on + or - of the thermostat, some do not count
- **Seen** (2026-12-29, log of .18 during the test of #150; older than that change): seven taps on + within a second sent 21.5, 22.0, 22.5, 23.0, 23.5 and then 22.0, 22.5 instead of 24.0, 24.5.
- **Cause, probably**: each tap sends `toon_state.setpoint` + 0.5 (thermostat.c). ReToon's answer to an earlier tap arrives in between and puts the older setpoint back (retoon_bridge.c, `target`).
- **Fix**: our own last change counts for 4 seconds; a report that comes in that time is kept aside, and the last one shows when the time is over (setpoint_hold.c). The same code now serves ReToon, the original software, a client Toon and the web page: the last two could lose steps in the same way, because an older state of the other Toon can come in after a tap. Test: `make test-setpoint-hold` replays the log above.
- **Status**: done, in 1.0.50.

### 152. Update screen: an error from GitHub looked like "no update"
- **Seen** (2026-12-29, a few hours after 1.0.50 came out; read in the code, not seen on a Toon): for about four minutes GitHub's release pages answered 504 with a page of HTML, for other projects too; its status page showed nothing. A Toon that asks at such a moment says "Gecontroleerd vandaag 16:29" and offers nothing.
- **Cause**: for curl an error page is a success, and the code took any answer for a release. It also forgot an update that an earlier check had found, and emptied the version history. "API rate limit exceeded" (60 questions an hour for one address) did the same. Without any answer, the check counted as good as long as the internet worked.
- **Fix**: an answer without a release is a failed check: what was found before stays. The screen says "GitHub antwoordt niet, probeer het later", or "Controle mislukt - geen internet" when that is the reason, and the newest version is "onbekend" instead of the running one. `last_check_ok` in `GET /api/update/status` is 0 in both cases.
- Tests: `make test-update` (five kinds of bad answers, both channels), `updtest`.
- **Status**: done, in 1.0.51.

### 153. Sluipverbruik: what the house uses at night, and a message when it rises
- **Request** (idea, chosen by the user on a mock-up, 2026-12-29): Statistieken > Elektriciteit gets a third button, in the place where Gas has Per graaddag.
- **A night** = the lowest hourly rise of the meter (`elec_quantity_nt` + `elec_quantity_lt`, "5yrhours") between 0:00 and 6:00 local time, called after its morning. With solar panels or export until 5:00, all year: in summer the sun is up before six. An hour of exactly 0 is no reading (a meter that is not read stands still; so does one with a home battery); at most one hour may be missing.
- **Normal** = the highest of the medians of the last three blocks of 28 nights. The highest, because with one block every holiday is followed by a false alarm.
- **Quick check**: the last four nights all more than 15 % and 25 W above normal. **Slow check**: the last 28 nights, and the last 14 of them, more than 10 % and 25 W above the three blocks before them. The slow one was added after a replay on five years of a real house: the quick one gave three messages there, and missed a rise of 13 % that stayed. With it there is exactly one more, two weeks after that rise. One block fewer, or 8 %, gave a message for every autumn.
- **Message**: every morning after seven (`snight_start`), key `energy` / `night_use`, once in 28 days (slow: 56). It goes when the last four nights are back at what was normal then. Not on a client: its master tells it. A tap on it in Berichten opens the chart. Switch: Instellingen > Meldingen, `night_check`, on by default; `night_told_day` and `night_told_w` remember the last one.
- **Files**: `nightuse.c` (the calculation, whole numbers), `stats_night.c` (worker thread: the last 150 nights first, then the years before them, 100 nights per question), `screen_stats_sl.inc` (the view, shares the third button, the "?" and the text over the chart with `screen_stats_dd.inc`).
- **Costs per year** = W x 8.76 x the fixed rate; with a dynamic contract the average all-in price of the last 28 days, all hours alike.
- **Known limits**: a car that charges the whole night, a heat pump and a home battery (said in the "?" text). Away for more than seven weeks: the first normal nights after it can give a message.
- **Also changed**: Instellingen > Meldingen was full, so the text about info / normal / urgent moved to a popup behind the button "Soorten melding", and the header switch is called "Van buiten"; at Elektriciteit only the rate of electricity is shown (as Gas did already with its own); in Berichten a message of two lines fits on a Toon 1.
- Tests: `make test-nightuse`, `make test-stats-night` (and with ThreadSanitizer), `night-test` (real taps).
- **Status**: done, in 1.0.51.

### 154. Cameras: the picture on the tile, and up to four of them
- **Request** (forum, 2026-12-29): the Camera tile only had an icon, and there was one camera. ReToon shows the picture on its tile.
- **Built**: four cameras (`camera.h`). Camera 1 is the doorbell's, with the settings it always had (`doorbell_camera`, `doorbell_stream_url`, `doorbell_start`); cameras 2 to 4 have their own (`cam_entity_2`, `cam_url_2`, `cam_start_2` ...). Each has a name and its own tile (LT_CAMERA, LT_CAMERA2..4), on any of the three pages. Window Instellingen > Smart home > Camera's (`settings_camera.c`); in the Home Assistant window only what rings the doorbell is left.
- **The picture** (`tile_camera.c`): one thread fetches for all tiles, one after another, every 5 s to 1 minute (`cam_tile_secs_N`, 0 = only the icon). Only while the tile is on show: not on a dimmed screen, on another page or under another screen. A picture that took long to make is followed by a pause of three times that, so a Toon 1 keeps time for the rest (measured there: 0.4 to 0.6 s for a drawn 1280x720 JPEG).
- **Small pictures**: go2rtc gets `w=` and Home Assistant `width=`; what is still too large is halved by the JPEG decoder and then averaged (`cam_pic.c`, no floats). It fills the tile when that cuts off at most a third, else it is shown whole (an upright doorbell picture in a wide tile).
- **Cameras that stream on request** (Eufy with go2rtc: an empty answer until an automation in Home Assistant has started it): with "Ook starten voor de tegel" (`cam_tile_start_N`, off by default because of batteries) the tile starts it when there is no picture, once a minute at most.
- **An old picture does not pass for a new one**: when the feed stops the tile says "Geen beeld sinds 20:36" with the icon instead of the last picture (asked for by the maintainer after trying it with a Eufy). Not at the first request that fails: 10 s after a new picture was due, 30 s for a camera that the tile may start again ("Camera wordt gestart"); the first three failures are tried again after 4 s. A picture older than a minute without a failure (the screen was dimmed) has its time in yellow. With go2rtc there is no fall-back to Home Assistant's picture (for a Eufy that is the last ring). The full-screen view no longer starts with the last frame of an earlier time.
- **A false message**: every start of the camera gave "HA niet bereikbaar - actie niet uitgevoerd". HA answers when the automation is done, later than the 6 s the Toon waits. A request that was sent and got no answer in time now counts as carried out, for every HA action (`call_result()`, homeassistant.c).
- **Not in the browser version**: there the tiles show the icon; the addresses of the cameras stay on the Toon.
- **Known limits**: baseline JPEG only (the decoder in LVGL), no video on the tile.
- Tests: `make test-camera` (addresses, streams, scaling, damaged files, both colour depths), `scripts/camera_tile_test.sh` (tiles, window, full screen, with a fake go2rtc and Home Assistant).
- **Status**: done, in 1.0.51. Works with a real Eufy doorbell (go2rtc).

### 155. More home screens: every tile on every page, and quick switching between saved layouts
- **Request** (a user, 2026-12-29): more "homescreens"; pages 2 and 3 only take a few of the tiles of page 1. Idea of the maintainer: save several layout files and switch between them quickly.
- **What there is**: saved layouts exist (the button Indelingen in the layout editor, `layout_load_named()`, `settings.active_layout`), but only there. Pages 2 and 3 take Integratie, Neerslag, Energiestroom and the cameras (`layout_type_fits_page()`).
- **Proposal, step 1**: every tile on every page, and pages 4 and 5 (`LAYOUT_PAGES`). The tiles are built on the screen of page 1; Energiestroom and the cameras are then moved onto the overlay of their page (`lv_obj_set_parent`, screen_home.c). Do that for all of them, with an overlay for page 1 too: then `home_show_page()` shows one page and hides the others, instead of the block per tile it has now. Each tile exists once (one set of pointers per tile); the same tile on two pages is a job of its own.
- **Step 2**: quick switching between saved layouts, for example by holding the page dots; later perhaps by itself (Weg, Slapen, a time, Home Assistant). A switch builds the home screen again. What an Integratie tile shows is in the settings, not in the layout file: decide whether it goes along.
- **To check first**: the memory and the time the home screen takes with five full pages on a Toon 1; tiles that refresh while their page is hidden; the page 1 parts that are no tile (gear, envelope, update banner); the web version; Tegelinhoud (`tm_tab`) and the editor's tabs with five pages.
- **Asked again** (several users, 2027-01-01): pages 2 and 3 should do the same as page 1. The maintainer: maybe the way the screen is set up needs an overhaul.
- **What is different now**: page 1 takes every kind of tile, pages 2 and 3 only the four above, and every kind except Integratie can be there once. Pages 2 and 3 are overlays with "Integratie" tiles; what such a tile shows is kept in the settings by its number, a list per page, not with the tile in the layout. Without a layout of its own page 2 is a fixed block of 2x2 next to the thermostat, and page 3 does not exist. Setting up happens in three places: Tegelindeling (where), Tegelinhoud (what, and taking turns) and a tap or a long press on the tile itself.
- **Overhaul, to decide**: one model for every page. A tile is a place, a size, a kind and its content, together in the layout, and a page is a list of tiles; page 1 is not special any more. Then step 1 (every tile everywhere, more pages) and step 2 (saved layouts that bring their content along) follow from it, and one editor can do all: choose a page, tap a tile, choose what it shows, drag it.
- **Decided** (maintainer, 2027-01-01): the same tile may be on more than one page; at most 5 pages; the old Toon style (its own four pages of 2x2) stays as it is.
- **Also decided** (maintainer, 2027-01-01): the same tile may have another size on another page.
- **The same tile on several pages, two ways**: (1) one tile that moves along: only one page is on show at a time, so the tile is put in its place on that page when the page changes; nearly no extra memory or processor time, also for the radar and the cameras, and the tiles need not be rebuilt to exist more than once. With another size on that page the tile has to be built again at the change, or learn to resize. (2) every kind of tile made so that it can exist more than once (now one set of pointers per kind in screen_home.c and the tile_*.c files): any size, a fast change, but the most work and risk, and a picture in memory per copy for the radar and the cameras.
- **Proposal**: (1), and build a tile again only when its size differs from the page before; (2) only for the kinds where that turns out too slow. Not checked yet: whether every kind can be moved and built again on its own.
- **Order**: (a) measure on a Toon 1 (.24): a page change with tiles that only move, and with tiles that are built again (thermostat, weather, radar, camera, Energiestroom), and list what each kind needs; then choose per kind; (b) every tile on every page, 5 pages (`LAYOUT_PAGES`, `LAYOUT_MAX_TILES`), one overlay per page, page 1 too, and the layout file keeps a place and a size per page; the same tile twice on one page is not possible (Integratie is); a layout of today loads as it is; (c) a mock-up of the one editor for the maintainer to judge, then build it; (d) content into the layout file, with a one-time move of what people have now (a backup first, and nobody's screen may change by the update); (e) quick switching between saved layouts.
- **Measured** on the Toon 1 .24 (2027-01-01, every kind at 3x3 and 6x5 cells, the middle of 5 runs; most tiles with example data):
  - building a tile: 2 to 45 ms; the most for Lampen en scenes (50), the thermostat (57 to 86) and Weer (76 to 89). Deleting it: at most 1.6 ms.
  - drawing a tile: 12 to 92 ms, the larger the slower; needed in every case.
  - memory: at most 11 KB per tile, without the pictures of the radar and the cameras.
  - a page change today: 96 to 122 ms, nearly all of it drawing. The whole home screen built again: 337 ms, and 104 ms to draw it.
- **Chosen** (follows from the numbers): each page is an overlay that keeps its own tiles, as pages 2 and 3 now, so a page change stays about 0.1 s. Only a kind that is on more than one page exists once: at the page change it is deleted and built at its place and size on the new page. That costs 2 to 90 ms per such tile. Two ways to handle it ("only moved" and "built again") are not needed, and neither are more copies per kind.
- **What the kinds need**: most have a build, an update and a forget function of their own (tile_*.c), ready to be built one by one. Still inside `screen_home_create()`: the thermostat, Weer, Lampen en scenes, Agenda and Neerslag, and the four tiles that can show an app as well (Energie, Ventilatie, Familie, Water: also their overlays and rotation dots). Each gets one function "build this tile on this page at this place"; `home_show_page()` then needs no block per tile any more. The places where `layout_find()` takes the only tile of a kind have to ask for the tile on the page on show.
- **Watch out**: only tiles on the page on show are drawn, refreshed and kept moving.
- **Built, step (b)** (2027-01-01): five pages, every kind on every page, the same kind on several pages with its own place and size on each (once per page; Integratie more often). Pages 4 and 5 have 12 Integratie slots each (tile slots 36..59, `tile_slot_p4_<n>`, `tile_slot_p5_<n>`). Layout files start with `pages=5`; a file without that line is from before, and lines in it that were never shown (a kind a page could not have, a second one of a kind) are still left out. In the editor an Integratie tile now takes its device and colour along when a tile before it is deleted (only the app and the rotation did). Test: `toonui-sim pages-test`.
- **Page changes measured on the Toon 1 .24** with five pages: 0.1 to 0.3 s when the pages share no tiles; a page with 6 tiles that are also on another page 0.75 s, and 0.6 s back (about 0.08 s per shared tile).
- **Built, step (c)** (2027-01-01): one editor for everything. The switch at the top has a third position, **Inhoud**: the grid gets smaller and a panel at the right says what the chosen tile shows (Vast / Wisselen, the list, a Home Assistant, Domoticz or Homey device with its colour, WiFi-QR, a Hue room, "Andere tegel..."). The dim editor has the same panel. The windows Tegelinhoud (`settings_tiles.c`) and the button "Dim indeling" in Instellingen are gone; a long press on a tile, or a tap on an empty one, opens the editor with that tile chosen.
  - Nothing changes before Opslaan (it did at once in Tegelinhoud). When only content changed, Opslaan needs no restart. An editor without changes closes when the screen dims or goes back to the home screen; one with changes stays.
  - "Kopieer pagina 1 -> 2" copies the real tiles and what they show. Page 2 without tiles is still the fixed block of four beside the thermostat; a long press there makes four tiles of it.
  - The gear is on every page, in place of the pencil; Tegelindeling opens on the page you came from. Tiles in that corner keep their buttons out of it (Neerslag, the round thermostat, HA-favorieten). Two cases left: the digits of Klok Studio's digital clock, and the round thermostat of 3 rows high on a Toon 1 (too low to move its stands).
  - Fixed: since step (b) the dim editor lit the button "4" instead of "Dimscherm".
  - Code: `tile_content.c` (what one tile shows, as a working copy, and the panel), `layout_edit_ui.c` (shared by both editors). Tests: `pages-test`, `layouttest`, `hue-tile-test`.
- **Built, step (e)** (2027-01-01): hold the page dots of the home screen for the window "Indeling kiezen" with the saved layouts; a tap shows another one. No restart: `layout_use()` (`layout_pick.c`) stores the one that goes, loads the other (`lc_switch()`) and builds the home screen again (`ui_refresh_home()`). **Gebruik** in the editor does the same; it only restarts when blocks of the dim screen moved as well. Opslaan and Standaard terugzetten still restart. Test: `pages-test`, twelve switches between two layouts with every kind of tile, no timer or memory left behind.
  - **Later, perhaps**: a switch by itself (Weg, Slapen, a time, Home Assistant); Opslaan without a restart too.
- **Found on the way**: the web version leaves out Integratie tiles of page 1 that were placed in the editor (pwa_server.c uses the slot number in the layout file, which the editor does not fill; `layout_tile_slot()` knows it), and its page has no name for a tile with a device ("local:ext").
- **Built, step (d)** (2027-01-01), another way than planned: the settings stay the place of what the tiles of the layout in use show, and a layout file has a copy. The copy is made when a layout is saved and when another one takes its place; the one that comes back puts its copy into the settings (`layout_content.c`, `lc_switch()`). So nothing is converted at the update, no backup is needed and nobody's screen changes; an older FreeToon skips the new lines. A file from before has no content: switching to it leaves the places as they are (as until now), and from then on it has its own.
  - In the file: `content=1`, and after an Integratie tile its `c.bind`, `c.ext`, `c.name`, `c.color` and `c.rot.*` lines; `slot=0..3` for Energie, Familie, Ventilatie and Water, `slot=4..7` for the fixed places of a page 2 without tiles. An app that was removed meanwhile is left out.
  - Not in it: the dim screen (one for all layouts), the room of the Hue tile, and the lists of Lampen en scenes and HA-favorieten (one list each).
  - "Bewerk" and "Opslaan als nieuwe" no longer change which layout is in use before Opslaan (Bewerk and then the X did, at the next start). The layout in use cannot be removed.
  - Layout files are written beside the old one first: a power cut while saving no longer leaves an empty file.
  - Test: `pages-test` (`pt_saved()`).
- **Status**: (a) to (d) done (2027-01-01), for 1.0.55; (e) is next: a quick way to switch, and without a restart if that can be done (`lc_switch()` is there; the home screen has to be built again).

### 156. A smaller notice for a new version
- **Request** (forum, 2026-12-29): the green update bar covers the top of the tile under it (the waste calendar) and the people at home do not dare to touch it; a red number on the gear would do.
- **A fault of ours**: until 1.0.36 closing the Update screen folded the bar into a small green icon beside the gear. The full-screen Update screen (1.0.37) closes through `ui_page`, and nothing set `s_update_minimized` any more, so the bar stayed until the version was installed or skipped. The X does it again (`ui_page_set_on_close`).
- **Built**: a switch in the Update screen, "Grote melding op beginscherm" (`update_banner`, on by default). Off: no bar, no icon, and the Update screen does not open by itself; the gear gets a red number (FreeToon and the apps with an update together). In both cases Instellingen shows the numbers: on the group and on the tiles Update ("1.0.51 beschikbaar") and Marketplace. Opening the Marketplace counts as seen for the app updates, as a tap on the bar did.
- `ui_count_badge()` (`ui_state.c`) is the red number, also on the envelope; `update_modal_offered()` is the one place that says whether a release is news.
- Test: `update-notice-test` (home screen, Update screen, Instellingen, real taps).
- **Status**: done, in 1.0.51.

### 157. Zon and Water under AANSLUITINGEN, out of Integraties
- **Request** (user, 2026-12-29, mock-ups zw_round140 to zw_round145): after Stroom en gas, also solar and water get their own Settings tile under AANSLUITINGEN, next to Stroom en gas, with the same look: a card per meter with value cells, a blue frame for what is in use. Integraties keeps Stekkers and Overig.
- **Water** (`settings_zonwater.c`): one card for the meter that is read, "Andere bron..." opens "Waar komt water vandaan?" (Automatisch / HomeWizard / ToonWater, Terug at the bottom right); HomeWizard and ToonWater ask the address in a popup with a status line (HomeWizard is asked first, as the kWh meters). A tap on Meterstand or Verbruik vandaag puts that value on the tile. Under the cells the sum Sensor + Correctie = Tegel in small columns, and "Corrigeren..." opens the reading popup (Behoud / Correctie uit / Bewaar nieuwe stand).
- **Zon**: a card per source (kWh meter 1 and 2, the Home Assistant sensor, an inverter app, the Toon meter adapter's solar input) with "Zon nu" and a switch "Telt mee". `settings.solar_off` (one bit per source, 0 = all count as before) leaves a source out of `energy_solar_w()`, `energy_have_solar()`, the Zon statistics (`solar_rrd.c`: it is still read, what it adds is taken off again, so switched on later it does not bring the time it was off) and the web page's source line. "Bron toevoegen..." offers a kWh meter (up to two) and the Home Assistant sensor (the Energie tab of the Home Assistant window). "ZON OP DE TEGEL" names what counts, with the sum.
- **Simulator**: mock HomeWizard devices at 192.168.99.x answer without a network (`homewizard.c`, `sim_mock()`: .40-.49 water, .60-.69 kWh, others no answer). `SIM_ZW_DATA=1` (or a file `/tmp/sim_zonwater`, read when Zon or Water opens) sets up two kWh meters, the Home Assistant sensor and a water meter; `SIM_ZW_ADAPTER=1` adds a meter adapter with a solar input. `scripts/sim_gui_mac.sh` passes `SIM_*` variables on: `SIM_ZW_DATA=1 scripts/sim_gui_mac.sh`.
- Tests: formstest (Water, Zon, Integraties with two tabs; the switch changes `energy_solar_w()`; the bin at Home Assistant empties only the solar entities).
- On a client Toon, Water shows the values of the master Toon (which of the two is on the tile can be chosen there), and a kWh meter says "niet gelezen": only the master Toon reads those.
- **Known limit**: with the Toon meter adapter as the only source, "Telt mee" off empties the tile, but the statistics go on (hcb_rrd reads the adapter itself).
- **Status**: done, in 1.0.51 (made by Hein-Jan, pull request 156).

### 158. A pulse meter on ReToon shows 0 W, and the old Toon style does not show that the boiler heats
- **Report** (forum, 2026-12-29; Toon 1 with ReToon, meter adapter v3 with only a pulse meter): 0 W, after a while "Initialiseren..." in letters too big for the tile. And in the old Toon style the flame stays off, with an arrow down before a target above the room temperature.
- **Pulse meter**: our Z-Wave driver asks the smart meter's endpoints at its start, also when nothing is connected there. They read 0.000 kWh and 0 W, and that zero hid the pulse meter: 0 W for 10 minutes, then nothing. A smart meter with both import counters at 0 no longer counts when the analog input has counted something (`smart_counts()`, `meteradapter_own.c`). Reproduced with the numbers of the user's capture; that this adapter really answers 0 there was not in the capture (hdrv_zwave does not ask).
- **Energie tile**: a text in the place of the watts gets a size that fits.
- **Old Toon style**: the radiator in the header is lit while the boiler heats (it was a fixed grey picture), the arrow points up when it has to get warmer, down when the room is warmer, and to the right when the two are the same, as on the Original Toon (it follows the temperatures, not the boiler). The heating itself was never different: both styles send the same commands.
- Tests: `make test-zwave-own`, `home-switch-test`.
- **The pencil** (Ingangen instellen): the user could not open the number pad on a Toon 1 whose touchscreen is a bit off (2026-12-31). It works in the sim, but it is 40 px big there, at the edge of the screen. Now the whole cell opens it: the number, the pencil and what is next to it. `ingangtest` taps it for real. In the light theme the choices and the number pad had dark text on dark buttons: white now. For 1.0.54.
- **Status**: done, in 1.0.51; works on the user's real pulse meter (2026-12-31). A change shows after about 14 s: the adapter reports every ~10 s and FreeToon looks every 10 s; fine for the user.

### 159. "Tegel toevoegen": a window with the free places, five tabs and pictures of the real tiles
- Made by Hein-Jan (pull request 157): `ui_tile_add.c` (map of the free places, five tabs, step 2 "Kies de grootte"), `tile_preview.c` (a small picture of each tile, drawn by the tile's own code, nothing stored in the binary) and the test `tiletest` (every tile at every size, and the home screen stays whole).
- New names: the lamps tile is **Lampen en scenes** (was Apparaten), the pinned tile is **HA-favorieten** (was Vastgepind).
- Fixed in the merge: a picture of a small Energie tile changed the letter size of the watts on the home screen (together with #158); the pictures stayed in memory after the window closed, so the next time showed old values and, after another style, old colours; the frame of the chosen size ran through its text; Radar had an empty picture (its map is built in steps), now an icon with its name.
- **The big Thermostaat tile** has a picture too (2026-12-30): its code in `screen_home.c` moved into `thermo_tile_build()` / `thermo_tile_refresh()`, and `home_thermostat_preview()` draws it with the real values.
- **Still open**: the Dimscherm editor keeps its old "Tegel toevoegen" popup.
- **Status**: done, in 1.0.51 (made by Hein-Jan, pull request 157).

### 161. Integraties falls apart: Stekkers and Ventilatie tiles, the camera switch in Camera's
- **Request** (user, 2026-12-30, mock-ups round143 and round144): Integraties had two tabs left. HomeWizard sockets become the Settings tile **Stekkers** (`open_stekkers_modal`), ventilation the tile **Ventilatie** (`open_ventilatie_modal`: two blocks, the Itho WiFi module with a switch and the address, and ventilation via Homey with its status and "Instellen..."). Both in `settings_integ.c`. The tile Integraties is gone.
- **Home Assistant** "Inschakelen" is gone from the old Integraties; it is the header switch of the Home Assistant window.
- **Camera button switch** (`video_enabled`): the fifth tab **Hoofdscherm** of the Camera's window (`settings_camera.c`), "Camera-knop tonen", acts at once. Toon 1 only: a Toon 2 does not get the tab.
- Tests: formstest (Stekkers, Ventilatie, nested Ventilatie > Home Assistant).
- Changed in the merge: the Home Assistant switch works at once, on and off (it asked for a restart, and that line would have come up under Ventilatie); "Staat aan" of ventilation via Homey follows its own window; the lights screen no longer sends you to Integraties.
- **Status**: done, in 1.0.51 (made by Hein-Jan, pull request 158).

### 162. Todo: one word for the home screen
- STYLEGUIDE says **hoofdscherm** (not Startscherm, Beginscherm, Thuisscherm). The app still has about 16 texts with "startscherm" and the layout editor has the tab "Beginscherm" (`layout_edit_ui.c`); HANDLEIDING also has "startscherm" and "beginscherm" in a few places. Change them all to "hoofdscherm" (EN: "home screen") in one commit, with the formstest checks that match the texts.
- **Status**: done (2026-12-30), in 1.0.51. The messages that still said "Apparaten-tegel" now name the tile as it is called since 1.0.51: Lampen en scenes.

### 163. Marktplaats: a choice per category at the left, and the question "Naar de Originele Toon?"
- Made by Hein-Jan (pull requests 159 and 160). Marktplaats: the apps by category (field `category` in the catalog, freetoon-integrations pull request 7), Info... with the whole text, the list of last time while the new one is fetched. The question before leaving for the Original Toon is a standard dialog now.
- Changed in the merge: opened again while a fetch runs that then fails, Marktplaats was empty; the kept list is there at once and no longer shares its buffer with the running fetch; a choice builds the list once. The question says again that holding the top right works while the Original Toon starts; "Bezig met overschakelen" has no button that does nothing.
- **Status**: done, in 1.0.51.

### 164. A monthly report on one A4
- **Request** (user, 2026-12-30): first "send a print of the screen to a network printer", then a monthly report instead. Printing from the Toon itself is dropped: the browser prints.
- **Page** `/maand` on the Toon's web server (`month_report.c`), in the gear menu of the web page: use and costs next to the month before and the same month last year, gas corrected for the weather, bars per day with the outdoor temperature, what stood out, meter readings, and a Print button. One A4, also with everything on it.
- Nothing is stored: it reads what the Toon keeps (`hist.h`, `daytemp.h`, `energy_prices.h`, `stats_night.h`). A month runs from 00:00 UTC, as in Statistieken: the same numbers.
- **Dynamic contract**: each day at the prices of that day, weighted by the hours of use. Prices come in on their own thread; the page waits 5 s at most, then shows what there is and refreshes itself (12 times at most).
- **Not in it**: how long the boiler ran and the room temperature (the Toon keeps those for a day only), fixed charges, the payment for delivering back.
- Test: `make test-month-report` (made-up house; `MONTH_HTML=<folder>` keeps the pages to look at).
- **After the first full month** (user, 2027-01-01): gas for the weather is told from 5 % on (was more than 10 %), and under the standby use, when it went up by more than 10 % and 25 W, how much and what that costs in a year at the average price of the month (rounded to 5 euro). Print: with solar panels, water and a dynamic contract together it took two pages; the spacing is a little tighter now. For 1.0.55.
- **Perhaps later**: a message on the 1st, "Je maandoverzicht staat klaar", with a switch.
- **Status**: done, in 1.0.51.

### 165. A picture behind the dim screen (a gallery on GitHub, or your own photo)
- **Request** (user, 2026-12-30): choose wallpapers from GitHub for the dim screen and / or the home screen. Only an idea, nothing decided.
- **How**: a repository with about ten pictures and an index with small previews, like the app catalog; the Toon downloads only the picture chosen, to `/mnt/data`. Your own photo goes through the Toon's web page and stays on the Toon. JPEG and PNG decoders are in the app.
- **Dim screen first**: much empty space, only the clock is redrawn. Needs a "darker" setting so that the clock stays readable and the room dark at night. On the home screen the tiles cover nearly everything; see-through tiles cost reading ease and drawing time, most on a Toon 1.
- **Cost, estimated**: the decoded picture in memory while it is in use (about 2.4 MB on a Toon 2, 1.5 MB on a Toon 1; `LV_IMG_CACHE_DEF_SIZE` is 0, so decode it once ourselves), 100 to 200 KB on flash per picture.
- **Watch out**: only our own pictures or ones with a free licence in a public gallery.
- **Built** (2026-12-31): Scherm > Dimscherm > "Foto achter het dimscherm". 28 photos and paintings (NASA, NOAA, NPS, old paintings: public domain; StockSnap: CC0) in `freetoon-integrations/wallpapers`, ready made in 1024x600 and 800x480; `wallpaper.c` fetches only the chosen one, keeps it in `/mnt/data/freetoon_wall/` and darkens it (Donker, Normaal, Licht: at least 95 % of the photo is no lighter than 50, 80 or 120 of 255). The own photo comes through `/foto`: the browser cuts and shrinks it, so any format and size works. Only the dim screen, not the home screen.
- **Measured** on the test Toons: reading and darkening 0.3 to 0.45 s on a Toon 2 and 1.3 to 2.1 s on a Toon 1, in the background; memory 2.4 MB and 0.8 MB while a photo is chosen. Processor use of the dimmed Toon 1: 1.5 to 1.9 % without a photo, 1.9 to 2.8 % with one (20 s each, a peak of 7 % when data is refreshed); the backlight is the same, so no extra heat.
- **The previews stay in RAM** (about 60 KB) until the Toon restarts (user, 2026-12-31): the next time the window shows them at once, and fetches only the list; only new and changed photos (`"v"` in the index) are fetched, removed ones go. Without internet they still show.
- **A new photo in the gallery**: `freetoon-integrations/wallpapers/README.md`; no new FreeToon version is needed.
- Tests: `scripts/dim_photo_test.sh` (window, gallery, failures, upload, dim screen in the four themes), `make test-camera`, `make test-backup`.
- Another photo after sunset, and the weather over the photo: see 181.
- **Status**: done, for 1.0.54.

### 166. "Verbruik nu" drops from 250 W to under 10 W and back
- **Report** (forum, 2026-12-30): the use now jumps far more than on the original software: steady at 250 W there, on FreeToon often under 10 W.
- **Cause**: on the original software with a meter adapter FreeToon took every `ElectricityFlowMeter` notify as the power of the house. Every channel of the adapter sends one (normal, low, the two for delivering back; the one not in use says 0) and so does every smart plug that measures. The stock tile shows happ_pwrusage's combined value.
- **Fix**: a notify only says that there is something new; the value comes from happ_pwrusage's `GetCurrentUsage`, asked at most every 2 s. Only while that does not answer at all does the notify's own value count (`meteradapter_on_notify()`). No filter or average: a kettle still shows at once.
- The history was right all along: the Toon's own logger listens to one channel.
- Test: `make test-meter-notify`.
- **Status**: done, in 1.0.51; found in the code, no such meter here: waits for the user's test.

### 167. Telegram on the styleguide, a web page for the bot token, and all Western accents
- Made by Hein-Jan (pull requests 161 and 162): the Settings window Telegram with three tabs (Koppel Bot, Chats, Meldingen), a QR code to the new web page `/telegram` where the token can be pasted, and the Western accents in the Montserrat fonts 12 to 24 (patches `lvgl-0007` and `lvgl-0008`; 48 KB). A name such as "Renée" showed an empty box before.
- Fixed in the merge: the window on the Toon did not follow what was set on the phone (it kept saying "Nog geen token ingesteld", with the switch off); a name or text cut in the middle of an accent in "Laatste berichten"; white letters on the green "Opslaan" in the light theme; `/telegram` in the gear menu of the web page, the manual and docs/API.md.
- Test: `formstest` (telegram_checks in `sim.c`).
- **Still open**: the numbers fonts from 28 up have no accents (they show no names).
- **Status**: done, in 1.0.51 (made by Hein-Jan).

### 168. Nieuwslezer and the news screen on the styleguide
- Made by Hein-Jan (pull request 163): the window with the tabs Feeds and Snelheid ticker, up to 12 feeds (was 8), a switch per feed, 33 known feeds in categories, a test before a feed is added; the news screen with a page per article and a QR code to read it on a phone. `scripts/check_news_feeds.py` checks the known feeds every week on GitHub.
- Fixed in the merge: a test started right after "Stoppen" stayed on "Testen..."; a test of the add window could change the feed that was being edited; on a Toon where the news was off the feeds showed as on (they now show as off, `news_enabled` 0); a name stayed with its place in the list instead of its address, and came only after opening the window again; the list jumped to its top after a switch; an address with a & was refused; the text of greyed buttons could not be read in the light theme (`ui_form_button_usable()`); the layout check on GitHub (`ui_check.c` now leaves out a page that lies under another page).
- Test: `formstest`.
- **Status**: done, in 1.0.51 (made by Hein-Jan).

### 169. The old copy of the whole UI for the browser (/ui) is gone
- **What it was**: the UI compiled to WebAssembly (`web/`), 5.4 MB in every update and in /mnt/data/pwa/ui. toonui has answered "Not Found" for it since 0.9.75 (2026-10-25); the web page on :10081 is another page (`remote/index.html`, compiled into toonui).
- **Found on the way**: that copy sent its factory settings to the Toon as soon as it started (`settings_save()` on the first start posted them to /api/settings): MQTT, weather location, brightness, PIN. Harmless now (it could not be opened), and one more reason not to bring it back as it was.
- **Removed**: `web/`, the `WASM_BUILD` parts of 29 source files (the preprocessed sources for Toon 1, Toon 2 and the sim were identical before and after), the CI job (#128), emsdk in `setup-toolchains.sh`, `build-env.sh`, the three release files. `install.sh` deletes FreeToon's own files in /mnt/data/pwa before it copies the new toonui (`drop_old_web_copy`), files of the user stay.
- **Kept**: the API calls it used (docs/API.md) and the `wasm` choice of `toon_setup.sh` (the original screen plus FreeToon's web page).
- The manual said that everything can be set in the browser: corrected.
- Test: `install_sums_test.sh`.
- **Status**: done, in 1.0.51.

### 170. `/api/settings`: broken JSON with more than one news feed or calendar link
- **Found** (2026-12-30, while checking the old browser copy): GET `/api/settings` puts the line breaks between the feeds (`news_feeds`) and the calendar links in the JSON as they are, so a strict reader refuses it; POST glues the lines together into one address.
- **Who notices**: only scripts that use this call. The web pages (/agenda and so on) have their own calls and work.
- **To do**: escape the line breaks in GET, read `\n` in POST, a test with two feeds.
- **Status**: open.

### 171. The only meter could not be used after the Toon meter adapter was removed
- **User report** (2026-12-30): Home Assistant linked, the meter adapter removed; the gas was right, the power stayed at 1105 W in Statistieken and the Energie tile said "Initialiseren..." for ever.
- **Cause**: the power still came from the removed adapter. "<meter> voor alles" and "Meters mengen..." only showed with two or more meters, so with Home Assistant (or a P1) as the only one there was no way to choose it; in every release from 1.0.46. The 1105 W was the last stored 5 minutes, shown as "Huidig".
- **Done**: the only meter has a button "Gebruiken" while not everything it has is in use; a meter that is added (or a sensor in the Home Assistant window) gets the values of a meter that is not there; removing the last adapter moves its values to the meter that is left; "Huidig" of the electricity is the power now or "--"; the tile says "Geen meter gekozen" after a minute without an adapter.
- Nothing moves by itself while an adapter is linked, in the first minute after a start, or on a client Toon.
- Test: `formstest` (only_meter_checks), `home-switch-test`, `make test-energy-mix`.
- **Status**: done, for 1.0.52.

### 172. The power from Home Assistant stays on the screen when Home Assistant is off
- **Found** in the code while working on #171: `ha_state.have_power` is never cleared, so with Home Assistant down (or the sensor "unavailable") the last watts stay on the tile and go into the history as if they were new.
- **To do**: no value after about two minutes without a connection ("HA offline" on the tile, a gap in the chart), and the same for "unavailable"; a sensor that simply does not change is fine and must stay.
- **Also found**: a Home Assistant whose machine loses its power or network never closed the connection, and FreeToon waited on it for ever (it did not look whether its own pings were answered). Everything from Home Assistant then stood still, also after it was back.
- **Built** (`homeassistant.c`):
  - power and solar power go after 2 minutes without a sign of life of Home Assistant, or 2 minutes "unavailable" / "unknown"; a restart of Home Assistant is not seen on the screen. The counters (kWh, gas) keep their last reading;
  - no answer to a ping for 40 s: connect again. Connecting has a limit of 15 s;
  - a solar sensor that is "unavailable" at night is 0 W (inverters that sleep);
  - the tile says "HA offline", or "Geen waarde" when only the sensor has nothing; the Energie tile in the original style and on an Integratie tile say "--" for every meter that is away (they kept the last watts);
  - the hour bars no longer take the export of the meter for the production while the panels' own source is away.
- Test: `make test-ha-gone` (the real client against a small Home Assistant).
- **Status**: done, for 1.0.53.

### 173. Afval: choose which kinds of waste you want to see
- **Asked by the user** (2026-12-30): the calendar of an address also holds kinds you do not have (no paper bin, no garden waste). You then get the icon on the dim screen while there is nothing to put out.
- **Idea**: Instellingen > Apps > Afval gets a list "Welke bakken heb je?" with the kinds that are in your own calendar, each with its icon and a switch; all on by default. A kind that is off is left out everywhere: the dim screen, the Afval tile, the home screens, the Afval screen and the web page.
- **To settle when building**:
  - filter where the dates are read (`wastecollection.c`), not per screen: there are only four places for the kinds (`WASTE_TYPES`), so a hidden kind must not take one;
  - two kinds on one day: only the kinds that are on, no icon when all of them are off;
  - remember the kinds by the name in the calendar, not by icon: an unknown name gets the icon of Restafval, and switching that off must not hide the real one;
  - a new kind in the calendar (Kerstbomen in January) starts on, so nothing is missed;
  - a client Toon that shows the dates of its main Toon follows the choice there.
- **Also in the ToonStore app** (user, 2026-12-30): the same choice in the app `wastecollection` for the original screen (github.com/ToonSoftwareCollective/wastecollection, QML), with its own settings screen, a new version and its line in ToonRepo.xml. Not looked at yet; there is no local clone.
- **Built in FreeToon** (2026-12-31): tab "Mijn bakken" in the Afval window, with every kind of the calendar, its icon, its next date and a switch.
  - The whole calendar is kept in `wastecollection.c`; `waste_state` is made from it with only the kinds that are on (`waste_kinds.c`), so no screen needed a change. A switch works at once, without fetching again.
  - Stored: the names that are off (`waste_hidden` in toonui.cfg). A client Toon without an address of its own shows a line that the choice is made on the main Toon.
  - The four places now go to the kinds that come first, not to the first four in the file: with five or more kinds one could be missing until the others had gone by.
  - A fetch that gives no dates to come no longer empties the screens, and after a failed fetch the days that went by drop out.
  - Tests: `tests/waste_kinds_test.c`, `tests/waste_calendar_test.c` (`make test-waste`, now also part of `make test`), formstest.
- **Built in the ToonStore app** (2026-12-31, version 5.6.0, based on 5.5.3): screen "Welke bakken heb je?" behind a button on the configuration screen. The filter sits where the dates file is read (`readCollectedWasteDates`), so it covers the tile, the icons and the list; stored as `VerborgenSoorten` in wastecollection.userSettings.json. The ICS file for the calendar app is written by the provider scripts and still holds all types. Tested in Qt with stand-ins for the Toon's own components, and by the user on .16 (Toon 2, original firmware).
- **Status**: FreeToon built, for 1.0.54. ToonStore app: done, 5.6.0 published 2026-12-31 (update through the ToonStore tested on .16).

### 174. Matter Bridge: the marketplace app installs the bridge itself
- **Reported** (2026-12-30, .16 with ReToon): app installed, tile placed, "Matter Bridge niet gevonden". The app was only the screen; the bridge came from the ToonStore app, which cannot be installed on ReToon. A forum user has the ToonStore bridge and sees "Matter Bridge staat uit": version 0.2.1 stops by itself (their log not seen).
- **App 1.1.0** (freetoon-integrations): installs the bridge on a Toon 2 with either firmware, repairs the ToonStore's, own pairing code per Toon, no open web page on port 8283, reasons on the screen. A Toon 1 cannot run it.
- **FreeToon** (needed by the app, so `min_toonui` 1.0.53):
  - removing an app runs its `uninstall.sh` (`integrations-install.sh`);
  - the Toon API answers programs on the Toon itself, also with the switch off;
  - an app installed on ReToon gets its row in inittab after a switch to the original firmware (checked 90 s after a start);
  - catalog field `only_toon`: the Marketplace on the other Toon shows "Vereist Toon 2" instead of Installeren (user: why build it for a Toon 1?); also for the Toon 1 app `camera`;
  - `gasUsage.value` of the Toon API gave the day total where there is no rate (a client Toon): now null.
- **Found on the way**: "Koppeling wissen" never worked (also in 1.0.0): the `--reset` of Matterbridge says "done" but leaves the pairing on disk. The app now deletes it itself.
- **Tested on .16**: installed, removed, installed again, ToonStore version repaired, paired with a test controller (matter.js) that read the temperature and the power, pairing removed.
- **App 1.1.1** (2026-12-30, found by the test on the original firmware):
  - after a restart the bridge could keep stopping: "Storage is locked by another process". The lock file of before the restart held a process number that now belonged to `hcb_comm`. Can happen after any restart or power cut; the start script removes such a lock;
  - the figures come from FreeToon first, from the original firmware (port 80) only when FreeToon has not answered for a minute. Port 80 gave 0 W and the wrong target on a client Toon, and would do so for power from a HomeWizard or Home Assistant.
- **Tested on .16 with the original firmware**: inittab row made 90 s after the start, bridge starts by itself, the pairing made on ReToon still works, 325 MB of memory left without swap, figures as on the screen.
- **Not tested**: Apple Home / Google Home, setting a temperature.
- Test: `install_sums_test.sh` (uninstall.sh), `make test` in the app.
- **Status**: built, for 1.0.53. Publish the app together with that release.

### 175. Humidity jumps between two values (stock firmware)
- **Reported** (2026-12-30, forum user on 1.0.52): the humidity "keeps dancing between 2 values".
- **Cause**: Eneco's `hdrv_sensory` reports the humidity of its two chips (`temperatureHumidityPrimary`, `temperatureHumidityCompensation`), and FreeToon showed whichever came last. Measured on .16 with the original firmware: 45 % and 36 %, each every 5 to 10 seconds. Its third device, `temperatureHumidityAmbient` (the estimate for the room), reports only a temperature. happ_thermstat, and so Eneco's own tile, passes on the first chip's 45 %. Not on ReToon: one source there.
- **Fix** (`sensors.c`): the first chip's humidity, restated for the room temperature on the screen, as ReToon does: the chip is warmer than the room (24.9 against 20.4 C), so its own figure is too low. The other sources are ranked and only used when a better one has been silent for 10 minutes: happ_thermstat, a chip as it is, the MQTT input.
- **For the release notes**: on the original firmware the humidity is now about 10 points higher than on Eneco's own screen.
- **Tested**: `make test-humidity`; the code with the live messages on .16 (original firmware): a steady 58 %. Not on a master Toon's screen with the original firmware: .16 is a client and shows the master's value.
- **Status**: built, for 1.0.53.

### 176. News: a button to the next source
- **Request** (user, 2026-12-30): right of the title a button that goes straight to the next source (NOS Nieuws > NOS Sport > Tweakers > NOS Nieuws), for less scrolling.
- **Built** (`tile_news.c`): the news screen shows one source at a time, its name as the title; it was one long list with a small heading per source. The button has the same place and width for every source, so tapping on goes through them all. A source without articles is skipped; with one source there is no button. The article page has it too: the first article of the next source, and the list behind it follows. "Bijgewerkt" moved from the right of the header to the line under the title of the list.
- **Test**: `formstest` (news); scenes `news_src`, `news_long`, `news_artsrc`.
- **Status**: built, for 1.0.53.

### 177. Monthly report: how much of your own solar power you used yourself
- **Request** (forum user, 2026-12-31): the own use of the solar power in the monthly report, "that is what you want to encourage".
- **Built** (`month_report.c`): a row "Zonnestroom zelf gebruikt" in the table, and a sentence at the top: the share of the solar power that was used at home (last year next to it) and the share of all electricity in the house. Production minus delivered, from the meter readings of the month: exact, no five-minute values needed.
- Not shown when a day is missing, when nothing at all was delivered in the month (more likely a meter that does not tell), or when more was delivered than made (panels that are not measured). With a home battery the charging counts as used at home.
- Test: `make test-month-report`. Still one A4.
- **Status**: built, for 1.0.54.

### 178. Clicks over VNC are missed (Toon 2)
- **Report** (forum user, 2026-12-31): over VNC the picture is fine, but many clicks do nothing.
- **Cause**: x11vnc handles the mouse events that came in while it was reading the screen all at once, so press and release often arrive together. The touchscreen is read every 30 ms and LVGL's own reader keeps only the last state of what is waiting: released, so no click. A finger is slower than that. The Toon 1 had this fixed already (`toon1_touch.c`).
- **Built** (`touch_tap.c`, `toon2_touch.c`): reading stops at each press and each release, the rest follows on the next pass. Also in the boot picker. At the start the last position is asked from the kernel: it only sends a position that changed, so the first tap after a restart, at the same place as the last one, landed in the top left corner.
- Test: `make test-touch-tap`. On .16 with a VNC client that sends press and release together: 0 of 15 clicks before, 15 of 15 now (held for 0.2 s: 15 of 15 in both).
- **Status**: built, for 1.0.54.

### 179. Back to ReToon without installing it again
- **Question** (forum user, 2026-12-31): why does going from FreeToon on the Eneco software to ReToon install ReToon again, when it is on the Toon already?
- **Cause**: FreeToon always ran ReToon's installer, which replaces every file that differs from the newest release. ReToon has a new release every few days (15 since 21 December) and does not update itself under FreeToon, so that was nearly always a full download.
- **Built**: when ReToon is on the Toon, "Start ReToon (beta)" asks one question: **Starten** (restart into the one that is here, nothing downloaded or updated), **Bijwerken en starten** (as before) or Annuleren. The first time: the explanation and the install, as before. `freetoon-retoon.sh start-retoon`, see docs/RETOON.md.
- Tests: `make test-retoon-start`, formstest.
- On the test Toons (2026-12-31), from the tap on Starten to FreeToon on ReToon: Toon 2 53 s, Toon 1 about 2 minutes. The ReToon image on both was unchanged (same SHA-256), nothing was downloaded, and a restart went back to the Eneco software.
- **Status**: built, for 1.0.54.

### 180. ReToon, Toon 1: the default home screen after a start
- **Found** while testing #179 on .24: FreeToon came up on ReToon with the default home screen instead of the own one. The layout file was there and complete.
- **Cause**: a ReToon daemon makes `/mnt/data` read-only after it saved its state; the boot script makes it writable again at most 20 s later. FreeToon took `/mnt/data` as its folder only when it was writable at that moment. The settings were not affected (`settings.c` had its own check), but the home and dim layouts, the clock style, energy prices, Telegram chats, Z-Wave names, day temperatures and the app update notes were.
- **Fixed**: `data_dir.h`, used in all these places: read-only for now is still the data folder. Test: `make test-data-dir`.
- **Status**: built, for 1.0.54.

### 181. Dim screen photo: another one after sunset, and the weather over it
- **Request** (user, 2026-12-31): different photos after sunset; the current weather moving over the photo (clouds, fog, wind, sun, moon, snow). "Maybe I am getting too excited."
- **After sunset**: built (2026-12-31). A switch "Andere foto na zonsondergang" with a choice of its own, "Geen" (black) too; the brightness and the own photo are shared. Both photos are on the Toon, so the swap needs no internet. Sunrise and sunset: `is_daytime_now()`, for the middle of the Netherlands. Test: `scripts/dim_photo_test.sh`.
- **Weather, the cheap way**: the photo follows the weather: a snow photo when it snows, a misty one in fog. Needs photos per kind of weather in the gallery (a `weather` field in `index.json`), no drawing time.
- **Weather, moving**: a trial first. `anim_overlay.c` already draws snow and rain, but the dim screen is on all day and every moving part means that a piece of the full-screen photo is copied again. Measure the CPU use on a Toon 2 and a Toon 1 with a few large, slow clouds; stop when it is more than a few percent. Perhaps only for a minute now and then.
- **Status**: after sunset done, for 1.0.54; the weather is an idea (user, 2026-12-31: do not build the weather effects yet).

### 182. Dim screen photo: several photos in turn
- **Request** (user, 2026-12-31): rotate a number of photos you picked from the gallery.
- **Built**: a switch "Foto's wisselen" at the top of the gallery window: every tap adds or removes a photo (at most 10, the own one too), every 15 minutes, hour or day. By day and after sunset each have their own list. All of them are kept in `/mnt/data/freetoon_wall` (at most about 1 MB per list on a Toon 2); one that could not be fetched is skipped and tried again after 10 minutes. Which one is on follows from the clock, so nothing is saved at a change. A photo that was taken out of the gallery leaves the lists when the window opens (it could not be tapped away, and kept one of the 10 places; 2027-01-01).
- Test: `scripts/dim_photo_test.sh`.
- **Status**: built, for 1.0.54.

### 183. Gas of today 80 m3 too high after a power cut
- **Report** (user, 2026-12-31): after a short power cut the tile of a Toon 2 and of its client showed more than 80 m3 of gas for today; the statistics were right.
- **Cause**: that Toon ran ReToon, and started the original software after the cut. There the meter adapter still had the gas reading of the day it went to ReToon (17 December, 79.8 m3 lower). Electricity gets a new reading within seconds, gas only now and then, so the old one was stored for an hour. `hist_delta()` adds up the rises of the day: the way back up to the real reading counted as use. (Worked out from the hourly values in the client's log and the readings of both histories; the log of the Toon itself was not read. A test with such values gives 86.3 instead of 6.3.)
- **Fix**: a drop that comes back up to where it was is not a new meter; counting goes on from the reading before it. A real new meter (the reading stays low) works as before. Test: `make test-hist`.
- **Not changed**: the old reading still gets stored for that hour. "Controleer statistieken" repairs such a day, but spreads its use evenly over the hours.
- **Also seen**: in the Eneco history of that Toon the days 18 to 31 December had the old gas reading (electricity and gas per hour were right), so the Eneco screen shows all that gas on one day. FreeToon's own history is right. The Eneco software does not run on ReToon; FreeToon fills its gap after the return (`writeback_retoon()`). Probably hcb_rrd repeats its old value over the gap when the first new gas reading comes, after the gap was filled; not proven.
- **Fix for that** (user, 2027-01-01): the period is compared 1, 3, 6, 12 and 24 hours after it was written back, and what differs is written again (`wb_check()`, docs/RETOON.md). The day of the switch to ReToon is now written back too; it was left out. Tested on the real hcb_rrd of a Toon 2: 6 spoiled days of gas repaired, 123 hours left alone. For the Toon of the report: put the start of the period back in `retoon_pending` once, before its next start on the Eneco software.
- **Status**: fixed, for 1.0.54.

### 184. Toon 2: a long press on the gear dims, and the Toon wakes again at once
- **Report** (user, 2027-01-01): a long press on the gear does not start the dim screen immediately any more.
- **Cause**: it did dim, 8 times out of 8 in the log of .16, and woke again 0.6 to 1 second later. After a dim by hand touches are ignored for 600 ms; a finger that was still on the gear after that counted as a new touch. That rule and the handling of a held finger are the same in 1.0.52; why it shows now is not known (perhaps the finger stays longer because the photo is drawn a little later).
- **Fixed**: while dimmed only the press itself wakes the Toon, not a finger that was there already (`touch_tap_activity()`), as on a Toon 1. Test: `make test-touch-tap`.
- **Status**: fixed, for 1.0.54.


### 185. Dim screen photo: categories in the gallery
- **Question** (user, 2027-01-01): how many photos can the gallery on GitHub hold, before asking the community for more?
- **Now**: 28 photos, at most 40 (`WALL_MAX`). The number does not matter for the dim screen: only the chosen photos are fetched. The gallery window loads every preview at once. Calculated, not measured, while it is open: 28 photos about 1 MB on a Toon 1 and 3 MB on a Toon 2, 40: 1.3 and 4.5 MB, 100: 3.3 and 11.5 MB.
- **Proposal**: a category per photo in `index.json` and a tab per category in the window, which loads only the previews of the open tab (subfolders alone do not help). Then 100 to 200 photos are fine. Also raise `WALL_MAX` and the limit of 16,384 bytes for `index.json` (now 2,948). FreeToon 1.0.54 must still be able to read the list: it takes the first 40, and no more than 16,384 bytes (about 155 photos at the length of a line now).
- **Then** ask the community, only for photos people made themselves and release for free use.
- **Built** (2027-01-02), for 1.0.55: the first tab Mijn keuze (Geen, Eigen foto, Foto's wisselen and the chosen photos), then a tab per category: Dieren, Natuur, Aarde, Ruimte, Kunst. The categories and their names are in `index.json` (`cats`, and `cat` per photo), so a new one needs no FreeToon release; at most 24 (with more than six the strip scrolls sideways), a photo without one is under Overig. Only the previews of the open tab are in memory. `WALL_MAX` is 200, `index.json` may be 64 KB. Tried in the simulator with 200 photos; the reader of 1.0.54 takes the new list.
- **Gallery filled** (2027-01-02, in freetoon-integrations): 110 photos in 16 categories, chosen by the maintainer: Landschap (was Natuur), Bloemen, Bos, Strand, Dieren, Lente, Zomer, Herfst, Winter, Steden, Eten, Verjaardag, Techniek, Aarde, Ruimte, Kunst. Sources: StockSnap and older CC0 photos on Wikimedia Commons. The 28 photos of 1.0.54 stay first in the list, so 1.0.54 still shows them. `index.json` is 15.2 KB; 1.0.54 reads 16 KB.
- **Next**: more photos for Techniek (3 now), ask the community, and perhaps the categories Nederland and Feestdagen.

### 186. Ready-made pages by topic, and filling the gaps of a page
- **Idea** (maintainer, 2027-01-01): a layout wizard that makes a whole page for the user, or fills the free places with other tiles; each page about one topic, feeling or intention. Or are the preferences of users too different?
- **Proposal**: no wizard with questions, but ready-made pages to start from, in the layout editor: on an empty page "Kies een voorbeeldpagina", each with a small picture (`tile_preview.c` draws the tiles already). The user changes what they like afterwards; nothing is kept before Opslaan.
- **Topics, first list**: Ochtend (clock, Weer nu, Neerslag, Agenda, Afval, Nieuws), Energie (Energiestroom, Energie, Water, Slimme stekker), Huis (round thermostat, Lampen en scenes, Ventilatie, Binnenklimaat), Camera's, Rust (a big clock, the thermostat, the weather).
- **Only what works here**: a tile without a source (no camera, no calendar, no solar panels) is left out and another one of the topic takes its place, or the tile next to it gets bigger. A topic with too little left is not offered.
- **Filling gaps**: a button "Vul lege plekken": tiles of the same topic as the page that are not on it yet and fit the free places (the editor knows those). Shown as a proposal: Opslaan keeps it, and there must be one tap to take it back.
- **Order**: after step (d) of 155, when a page carries its content along. Then a page is one small file, and users could share theirs in the Marketplace later (without addresses, devices or names in it).
- **Built** (2027-01-01), for 1.0.55: the window Voorbeeldpagina's (from + Tegel, and in the middle of an empty page) with Ochtend, Weer, Energie, Huis, Camera's and Rust, and Vul lege plekken in + Tegel. An example is a fixed arrangement of places; each place has a list of kinds, the first that has something to show on this Toon gets it, so a page is always full. Both change only the working copy of the editor, with Ongedaan maken. A page that would leave the layout without a thermostat gets one. Code: `page_examples.c` (data and rules), `ui_page_examples.c` (the window). Test: `pages-test`.
- **Seen on the way**: on page 1 the devices button (lightning) covers part of the 3u / 24u button of a Neerslag tile in the top right corner; the examples avoid it, a layout of the user can have it.
- **Later, perhaps**: pages of other users in the Marketplace.

### 188. The tests asked the real GitHub for updates
- **Seen** (2027-01-02): the Update screen of the Toons said "GitHub antwoordt niet". GitHub answers a house 60 times an hour, and one full local test run asked over 24 times.
- **Fixed**, for 1.0.55: the simulator asks GitHub only with `SIM_UPDATE_NET` set. When GitHub refuses because of the limit, the screen says "GitHub-limiet, probeer het over een uur".

### 189. What happened today, on the dim screen and in Energiestroom, and a yearly report
- **Request** (a user with solar panels on the forum, 2027-01-02): the dim screen shows 0 while delivering back; no water and no panels of today; the original Toon had a line on the bar for what is normal; Net in Energiestroom shows the same power twice; a year like the monthly report.
- **Built**, for 1.0.55:
  - "Stroom nu" on the dim screen goes below 0, in the green of Statistieken, on the same scale.
  - Two dim blocks, hidden until added: Zon vandaag (`DB_SDAY`) and Water vandaag (`DB_WATER`). A full bar is twice a normal day, as on the original Toon. The six bars share one piece of code in `screen_dim_grid.c`.
  - The line for a normal day (`day_avg.c`): the average of the last 14 days in the history, from 3 days on; a new meter or an impossible jump does not count. Read every three hours, a client reads its master's. When it is more than the full bar of Schalen, the bar gets longer.
  - Energiestroom, Net: what was bought and delivered today (`day_totals.h`; state frame `day_in`, `day_out`). Without panels: what was bought.
  - `/jaar` (`year_report_html()` in `month_report.c`): a year per month next to the year before, with own solar use. Twelve months from the same readings as `/maand`, so the months add up to the year.
- Tests: `dim-bars-test` in the simulator, `make test-day-avg`, `test-day-balance`, `test-month-report` (`MONTH_HTML=<folder>` keeps the pages).
- **Not in it**: export of a house whose panels the Toon does not measure.

### 190. Update channel: Stabiel as the default
- **Idea** (maintainer, 2027-01-02): Beta is the default since v0.9.6, so everybody who never chose gets the pre-releases.
- **Built**, for 1.0.56: `update_channel` is 0 for a new Toon. Every settings file holds a 1 already, so an existing Toon goes to Stabiel once (`update_channel_v2=1` says it was done); Beta chosen after that stays. A first installation (`install.sh` without `FREETOON_TAG`) takes the newest full release instead of the newest of all.
- **Tests**: `updtest` in the simulator, with a settings file of its own. With `TOONUI_DATA_DIR` set, `settings_load()` no longer falls back to `/mnt/data/toonui.cfg`.
- **Watch out**: a 1.0.56 that starts as a pre-release still reaches every Toon on Beta. Tell the testers in the release notes and on the forum.
- **With it**: the User-Agent for the map tiles in `pwa_server.c` named the repository under ToonSoftwareCollective; it is under ToonzDev.

### 191. A message when the monthly report is ready
- **Why**: `/maand` and `/jaar` are on the web page only; who does not know them never sees them.
- **Built**, for 1.0.56: in the first week of the month, from eight in the morning, a message in Berichten ("Je maandoverzicht van december staat klaar"), once, when last month has at least ten days of electricity or gas in the history. In January it names the yearly report too. A tap opens the address as a QR code; the address comes from the text, so a client opens the page of its master. Switch: Meldingen, "Als het maandoverzicht klaar is" (`month_note`, default on; `month_told` is the last month told). Code: `month_note.c`, `month_report_days()`; the QR window is in `screen_inbox.c`.
- **Tests**: `make test-month-note`, `night-test` in the simulator.

### 192. A restart that waited for another Toon
- **Seen** (2027-01-02, on the client .16 while the Wi-Fi was away for a moment): "Indeling wordt toegepast" stayed on the screen for 2 min 39 s after Opslaan.
- **Cause**: `fflush(NULL)` before the restart takes the lock of every open file, and the thread that listens to the master sat waiting in `fgets()` with such a lock. In FreeToon since June 2026.
- **With it**: a client now gives up a silent line to its master after about 45 s (it was up to ten minutes, with old values on the screen) and connects again.
- **Fixed**, for 1.0.56: `quit_now.h` writes out the log only. `make test-quit-now` does the same with a silent command, and refuses a new `fflush(NULL)`.

### 193. "+ Tegel" of the dim screen put a tile on another one
- **Seen** (2027-01-02, on .16): the standing Stroom bar of 1 by 4 removed, Gas added; it came as 1 by 1 at the top left, on a tile that was there.
- **Cause**: the dim editor tried 3 by 2, then the smallest size only, in the first free cell; and with no free cell at all it took the top left corner, whatever was there.
- **Fixed**, for 1.0.56: a bar gets exactly the place of the bar that was just removed, as does the same block again. Another block gets the largest size that fits, first in the place that came free. With no room nothing is placed, and the line at the top says so.
- **Tests**: `layouttest` in the simulator ("dim add").

### 194. The step of - and +: a tenth, a half or a whole degree
- **Request** (2027-01-02): choose whether the temperature changes by 1, 0.5 or 0.1 degree by hand.
- **Built**, for 1.0.56: Ketel, Comfort, "Thermostaat: stap van - en +" (`setpoint_step`, tenths, default 5). For - and + on every tile and on the thermostat screen, and for the ring. A tap goes to the next multiple of the step (20.5 in steps of 1: 21 or 20), so a whole degree never stays on a half. Each Toon has its own, also a client. The web pages, Telegram and Home Assistant send a temperature, not a step: no change there.
- **Tests**: `dial-tile-test` ("step"), `formstest` (Comfort).

### 195. The knob of the ring at 6 and 30 degrees
- **Seen** in the simulator (2027-01-02): with the setpoint at the end of the range a drag from the middle of the knob does not move it; it counts as a tap on the - or + button, whose touch area (`ext_click_area`) is larger than the button and lies over half of the knob there. Not urgent: 6 and 30 are hardly used, and the other button works.
- **Idea**: a hit test on the two buttons that leaves a touch outside the button itself to the knob.

### 196. The chart repair did not work on an older Toon 1
- **Seen** (a forum user with a Toon 1, 2027-01-02): "Reservekopie mislukt", nothing repaired, and no reason in the log.
- **Cause**: the history files of an older Toon 1 are not named after a uuid but `eneco-001-123456:hcb_config_6154C701849` (also on .24). `rrd_logger_uuid()` took only 0-9, a-f and `-`, so there was no file name to copy. In FreeToon since the repair exists; "Sluit de grafiek aan" had it too.
- **Fixed**, for 1.0.56: `id_ok()` in `rrd_push.c` also takes letters, `_` and `:`, for the devices of the loggers too. The log says when a repair starts, and why a file name cannot be used.
- **Tests**: `make test-rrd-uuid`. On .24 (2027-01-02) with one wrong hourly gas value: found, backup made, repaired.
- **Idea**: a day with more than 50 kWh in a house that uses little (an electric car on the charger) counts as a jump. A jump back is always wrong, a jump up may be real.
- **Open**: in the history of that user a third counter is mixed into both normal and low tariff, which gives 12 and 5 jumps in 120 days; the repair leaves several jumps alone. What writes it is not known. On the same Toon `elec_solar_quantity` and `elec_solar_flow` are switched off every 10 minutes, and the config keeps the old device.

### 197. "Buienradar (weer) niet bereikbaar" while the Wi-Fi was away
- **Seen** (2027-01-02): a message about Buienradar on .18, twice in a day. All three Toons lost the network from 17:23 to 17:28.
- **Decided** (maintainer): no message about the internet before it was away for 30 minutes.
- **Built**, for 1.0.56: "Geen internet" comes after 30 minutes, as do Buienradar's own message and the "niet verbonden met internet" of the Eneco software (it was 3, 3 and 10 minutes). Without internet there is no message about Buienradar, and that time does not count for it. Home Assistant, the OpenTherm Gateway and the other devices in the house: after about 3 minutes, as before.
- **Tests**: `make test-healthcheck` (`healthcheck_step.h`).

### 198. The line for a normal day on the dim screen is a choice
- **Seen** (the forum, 2027-01-02): a lively discussion about the white line of #189; some like it very much, others not at all.
- **Decided** (maintainer): a choice, off by default. Also off on a Toon that had it since 1.0.55.
- **Built**, for 1.0.56: Scherm, Verbruik, "Streepje voor het gemiddelde" (`dim_avg_mark`, default 0), for gas, electricity, panels and water. Without the line the full bar is always what was chosen in Schalen (with it, a normal day above that makes the scale longer). A full bar of the panels and the water is still twice a normal day.
- **Tests**: `dim-bars-test`, `formstest` (display).

### 199. The electricity price of the coming hours on the dim screen
- **Request** (a user with a dynamic contract, 2027-01-02): see the rates of the coming hours on the dim screen.
- **Built**, for 1.0.56: the dim block Stroomprijs (`DB_PRICES`, `dim_prices.c`), hidden until added, and offered in "+ Tegel" only with a dynamic electricity contract. The all-in price now, a bar per hour from this hour on (12 to 36, by the width and what is known) and the start of the cheapest two hours. Colours and rules as on Energieprijzen: cheap and expensive against the quartiles of the day of that hour (`ep_quartiles_at()`). A price below zero hangs under a line at zero. Nothing extra is fetched: the prices were there already.
- **Not in it**: gas (one price a day), and the same block on the home screen (the Energie tile shows the price of now and the cheapest hour).
- **Tests**: `dim-price-test` in the simulator.

### 187. App tiles and dim blocks, with Klok Studio as the first app
- **Status**: step 1 (app tiles on the home screen) and the SDK with an example built on 2027-01-02, for 1.0.55. Step 2 (dim blocks) and the label in the Marktplaats built the same day, for 1.0.56; Klok Studio as an app is still to do. Measured with the example as a whole page, rain and smoke all the time: 21 % CPU on a Toon 2 (10 to 20 steps a second), 26 % on a Toon 1 (7 to 9), memory about the same as without. As a dim block on a Toon 1, with rain: 1 to 2 % CPU, no more than FreeToon uses on the home screen. To do: a tile that calls itself without end is not caught by the guard (the crash handler has no stack of its own; `sigaltstack` is not in the ABI baseline); let Hein-Jan and the maker of the "house with weather" try it before the contract is fixed.
- **What**: an app from the Marktplaats can bring its own tile and dim block. Klok Studio moves out of FreeToon and becomes the first one. Design of the tiles: `docs/TILE-PLUGIN-PLAN.md`.
- **Why**: new clock faces without waiting for a FreeToon release, and Hein-Jan could maintain it himself; others can make their own tiles (the "house with weather" of the Tweakers forum). Not for the space: Klok Studio is 25 to 35 KB of a 4.3 to 4.5 MB `toonui`.
- **There already** (PR #167): two files (`clock_studio.c` the faces, `clock_studio_ui.c` the window) and `cs_installed()`, which decides whether the tile under Apps is offered (always 1 now). The Marktplaats installs `.so` screens for both Toons, with the check of `plugin_abi.h`.
- **Steps**:
  1. App tiles on the home screen: the loader, the descriptor, and the guard that skips an app that crashed FreeToon.
  2. The same for a dim block, with the lower tick rate.
  3. Klok Studio as an app in freetoon-integrations. `LT_CLOCKSTUDIO` and `DB_CLOCKSTUDIO` keep their numbers and point to the app, so saved layouts stay valid; `toonui_clockstudio.cfg` stays where it is.
- **In the Marktplaats** (decided 2027-01-02): no category of its own for apps with a tile. A category says what an app is about, and an older FreeToon would show a new one as "Overige". Instead a small label "Eigen tegel" on the app in the list, from a field in the catalog, and a line in the Info window on how to add the tile. Built for 1.0.56: the catalog field `own_tile` ("home", "dim" or "home,dim"); an installed app with a tile gets the label without it. An app with a tile only (no `binary`) needs `min_toonui` 1.0.55, or 1.0.56 for a dim block alone. The first one is the example of the plugin-sdk, "Huis met weer" (`voorbeeldweer`, 2027-01-02).
- **Nobody loses their clock**: at the first start after the update FreeToon installs the app itself when a saved layout has the tile or the block. Until it is there (no internet), the tile keeps its place and says "App ontbreekt". Also on a Toon in client mode: the app has to be on that Toon itself.
- **Watch out**: the faces need little of FreeToon (fonts, `settings.home_light_mode`, the language, `calendar_state`), but the window uses about 30 of its functions (`ui_form_*`, `modal_*`, `layout_find()`). Those then belong to the contract with apps and cannot change freely; decide first which ones are offered. `cs_close_settings()` is called from `ui_stack.c` when the screen dims, `cs_create()` also from `tile_preview.c`.
