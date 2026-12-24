# FreeToon

A new, open screen for the **Eneco Toon 1 and Toon 2** thermostats.
It replaces the original Qt interface with a fast LVGL app that runs on the Toon itself: no cloud, no Quby login and no subscription needed.
The thermostat control, the boiler link and the meter adapter stay the original Toon software, so you can always switch back to the Original Toon.
FreeToon also runs on [ReToon](https://github.com/ToonSoftwareCollective), the open kernel and system for the Toon by TheHogNL, next to the original software (Settings > System > Style and system > "Start ReToon (beta)"; manual: [docs/HANDLEIDING-RETOON.md](docs/HANDLEIDING-RETOON.md)).

Dutch user manual with every screen and setting: **[docs/HANDLEIDING.md](docs/HANDLEIDING.md)**.

## Why

Eneco discontinued cloud support for the original Toon: no more app, no more weather, no more package tracking and no more software updates.
The device itself is a perfectly capable box (Toon 2: i.MX6 SoloX with a 1024x600 touchscreen; Toon 1: i.MX27 with 800x480) with a boiler module, a meter adapter and a temperature / humidity sensor, so it would be a shame to let it end up on a shelf.

FreeToon keeps the thermostat doing what it is good at (running OpenTherm, modulating the boiler, reading the room) and replaces the parts that needed a server somewhere:

| Lost piece          | Replacement                                              |
|---------------------|----------------------------------------------------------|
| Eneco cloud UI      | LVGL app on the framebuffer, with an LVGL "dim" screen   |
| Mobile app          | The same UI as WebAssembly in any browser, from the Toon |
| Weather forecast    | Direct Buienradar pull, with radar and 14-day forecast   |
| Energy graphs       | Meter adapter or P1 dongle, statistics and prices on the Toon |
| Package tracking    | PostNL & DHL Marketplace app, tile on the home screen   |
| Ventilation control | Itho Wifi add-on REST API integration                    |
| Schedule editor     | Native LVGL screen, also in the browser                  |

## What it looks like

Screenshots below come from the simulator, which runs the real UI code on a Toon 2 (1024x600) with example data.
A Toon 1 (800x480) looks the same, only smaller (see [Toon 1](#toon-1)).

### Home

Tiles for clock, thermostat, waste pickup, energy, family, vent and water, with the next hours of weather underneath.
You can choose, resize and reorder tiles, and add tiles from the Marketplace.

<img src="docs/screenshots/home.png" alt="Home" width="640">

### Themes

**Settings -> Appearance -> Screen -> Colour theme** has four themes: Blue, Light, Dark and Colourful.
In Colourful every tile gets its own colour.

<img src="docs/screenshots/theme-blue.png" alt="Blue theme" width="640">

*Blue*

<img src="docs/screenshots/theme-light.png" alt="Light theme" width="640">

*Light*

<img src="docs/screenshots/theme-dark.png" alt="Dark theme" width="640">

*Dark*

<img src="docs/screenshots/theme-colourful.png" alt="Colourful theme" width="640">

*Colourful*

### Dim screen

After the idle timeout the screen dims to a black clock screen: time, room temperature, flame when the boiler heats, vent speed, outdoor temperature, energy and the next days of weather.
This is the screen you see most of the time.
It is built from blocks: in **Settings -> Dim layout** you move, resize, add and hide them.

<img src="docs/screenshots/dim.png" alt="Default dim screen" width="640">

*Default dim screen*

### Rain radar and weather

Live Buienradar rain radar with play/pause and a time slider, the weather report and the next hours.
The **14 days** button opens the 14-day forecast: temperature lines, rain in mm and chance of rain per day.

<img src="docs/screenshots/rain-radar.png" alt="Rain radar" width="640">

*Rain radar*

<img src="docs/screenshots/forecast-14-days.png" alt="14-day forecast" width="640">

*14-day forecast*

### Thermostat and schedule

Set the temperature, pick Comfort / Home / Sleep / Away, see flow and return water and boiler modulation.
The weekly schedule is edited on the Toon (or in a browser).

<img src="docs/screenshots/thermostat.png" alt="Thermostat" width="640">

*Thermostat*

<img src="docs/screenshots/schedule.png" alt="Schedule" width="640">

*Weekly schedule*

### Devices, settings and choice screen

Lights, covers, switches and scripts (Home Assistant, Homey, Domoticz, Hue, Z-Wave).
Settings has 40+ pages, grouped in a sidebar (Appearance, Thermostat & energy, Apps, Smart home, System).
The update screen checks for a new FreeToon version and for app updates.
At every boot a 10-second choice screen lets you pick **Tile style**, [**Old Toon style**](#old-toon-style-a-separate-home-screen) or the **Original Toon** (Eneco).

<img src="docs/screenshots/devices.png" alt="Devices" width="640">

*Devices*

<img src="docs/screenshots/settings-thermostat.png" alt="Settings: Thermostat & energy" width="640">

*Settings: Thermostat & energy*

<img src="docs/screenshots/settings-appearance.png" alt="Settings: Appearance" width="640">

*Settings: Appearance*

<img src="docs/screenshots/settings-apps.png" alt="Settings: Apps" width="640">

*Settings: Apps*

<img src="docs/screenshots/settings-smarthome.png" alt="Settings: Smart home" width="640">

*Settings: Smart home*

<img src="docs/screenshots/settings-system.png" alt="Settings: System" width="640">

*Settings: System*

<img src="docs/screenshots/update.png" alt="Update screen" width="640">

*Update screen: current and latest version, release notes, channel, auto-update and Skip*

<img src="docs/screenshots/choice-screen.png" alt="Choice screen at start-up" width="640">

*Choice screen at start-up: Tile style, Old Toon style and Original Toon; the first two are FreeToon, the third is Eneco's software*

<img src="docs/screenshots/style-window.png" alt="Style and operating system" width="640">

*Settings -> System -> Style and system: the same three screens, and the switch for the choice screen*

### Marketplace

**Settings -> Marketplace** lists the integrations from [freetoon-integrations](https://github.com/ToonzDev/freetoon-integrations), with a one-tap **Install**.
Each integration is a small daemon that publishes its data over BoxTalk.
FreeToon picks it up and **Settings -> Tiles** binds it to any home tile.
Examples: Sonos, Home Assistant, Domoticz, Itho ventilation, solar inverters (Enphase, Solis and more), NOS Teletekst, NL-Alert, traffic, parcels (PostNL, DHL), Daikin, crypto and shares.

<img src="docs/screenshots/marketplace.png" alt="Marketplace" width="640">

Want to build one?
See **[docs/INTEGRATIONS.md](docs/INTEGRATIONS.md)**: manifest format, the BoxTalk publish protocol, a minimal C daemon, cross-compiling and how to publish to the catalog.

### Toon 1

<img src="docs/screenshots/toon1-home.png" alt="Toon 1 home" width="500">

*Home*

<img src="docs/screenshots/toon1-rain-radar.png" alt="Toon 1 rain radar" width="500">

*Rain radar*

More screens: statistics (hour to year, gas, water, solar), energy prices, vent control, calendar, news, crypto, Telegram and push notifications, Z-Wave, BLE sensors.
See the [manual](docs/HANDLEIDING.md).

## Old Toon style: a separate home screen

FreeToon has three screen styles.
**Tile style** is the home with tiles shown above.
**Old Toon style** is a second FreeToon home screen that looks like the original Toon: light cards in four pages, with the thermostat panel on the right.
**Original Toon** is Eneco's own software (on ReToon: the ReToon screen), not FreeToon.
Old Toon style is a separate screen with its own tiles and its own layout.
The tile layout editor and the light/dark tile mode do not apply to it: you change a card with a long press on it.
The dim screen and every other screen (thermostat, weather, devices, settings) are the same for both FreeToon styles.

Switch with **Settings -> System -> Style and system**, or pick *Old Toon style* in the choice screen.
Going back to Tile style brings your own colour theme back.

<img src="docs/screenshots/old-toon-style.png" alt="Old Toon style home screen" width="640">

*Old Toon style*

Old Toon style is still FreeToon.
The original Eneco software is a separate, third choice: *Original Toon* in the choice screen (see below).

## Switching back and uninstalling

FreeToon never locks you in.
The original Eneco software stays untouched on the Toon.

* **Switch back and forth:** at every boot a 10-second choice screen offers *Tile style*, *Old Toon style* and *Original Toon*.
  Inside FreeToon, **Settings -> System -> Style and system** switches without SSH, and has a switch to turn the choice screen off.
  Your choice is stored in `/mnt/data/ui_choice`.
* **Safety net:** after three failed starts the Toon falls back to the Original Toon by itself.
* **Uninstall:** tap **Uninstall Freetoon** in the FreeToon app from the ToonStore, or run `install.sh --uninstall` (see below).
  It stops FreeToon, puts the original `qt-gui` rows back in `/etc/inittab` and removes FreeToon and its files, the choice screen included.
  The original software keeps running as before.
  Choosing *Original Toon* in the choice screen or in Settings only switches the screen; FreeToon and the choice screen stay.

  `install.sh` is not kept on the Toon, so over SSH download it first:

  ```bash
  cd /var/volatile/tmp
  curl -fsSL -o install.sh https://raw.githubusercontent.com/ToonzDev/freetoon-lvgl/main/install.sh
  sh install.sh --uninstall
  ```

  From a PC with this repository: `TOON_HOST=<ip> ./install.sh --uninstall`.

Uninstall deletes FreeToon's programs, scripts, Marketplace apps, downloads and logs from `/mnt/data`.
Files of the original software and of the Toon Software Collective (`/mnt/data/tsc`) are not touched.
Your settings and data stay, both with the app and with `install.sh`, so a reinstall comes back as it was:

* settings: `toonui.cfg`, `toonui_layout.cfg` (layouts), `ha.cfg`, `mqtt.cfg`, `homey.key`, `doorbell.token`, the bridge and device configs (`*.conf`) and the Telegram chats;
* `/mnt/data/freetoon_hist`: FreeToon's own statistics history;
* `/mnt/data/freetoon_zwave.cfg`: the devices paired with FreeToon's own Z-Wave driver;
* `/mnt/data/freetoon_rrd_backup`: copies of the Toon's own statistics files from before FreeToon repaired them.

To remove everything, delete these by hand after the uninstall:

```bash
cd /mnt/data && rm -rf toonui.cfg toonui_layout.cfg ha.cfg mqtt.cfg homey.key doorbell.token \
  p1bridge.conf vent.conf ha_lights.conf ha_devices.conf toonui_telegram_chats.txt toonui_inbox.txt \
  freetoon_* touch_linear
```

## Install

Needs a rooted Toon 1 or Toon 2 with SSH.

* **ToonStore:** install the app **FreeToon** and start the install from the app.
* **SSH:** log in to the Toon as `root` and run this on the Toon:

  ```bash
  curl -fsSL https://raw.githubusercontent.com/ToonzDev/freetoon-lvgl/main/scripts/toon-selfinstall.sh | sh
  ```

* **From a PC** (in a clone of this repository): `TOON_HOST=<ip> ./install.sh` (re-run to update).
  `TOON_HOST=<ip> ./install.sh --uninstall` brings back the Original Toon.

`install.sh` detects Toon 1 or Toon 2, edits `/etc/inittab` with a backup (`/etc/inittab.bak`) and sets up the choice screen.
All integrations (HomeWizard, Itho, Home Assistant, MQTT) are disabled until you enable them in Settings.

### More install detail

#### Prerequisites

* A rooted Toon 1 or Toon 2 with SSH (default login `root` / `toon`).
* For the install from a PC: a Linux (or WSL / macOS) host with `sh`, `ssh`, `scp` and `sshpass`.
* Nothing else is required. Integrations are optional and set up later on the Toon or on the web page (port 10081): a Home Assistant key goes in through `http://<toon-ip>:10081/ha`, an MQTT broker under Settings.

#### What a release contains

Every [release](https://github.com/ToonzDev/freetoon-lvgl/releases) has its files side by side, with a `SHA256SUMS`:

```
toonui, toonui-toon1                 the UI (Toon 2, Toon 1)
index.html, index.js, index.wasm     the same UI in the browser (port 10081)
wastefetch(-toon1)                   waste calendar helper
freetoon_zwave(-toon1)               FreeToon's own Z-Wave driver (used on ReToon)
p1bridge(-toon1), quby_bridge(-toon1), libttysniff.so, fbvnc_input, x11vnc(-toon1)
RELEASE_NOTES_<version>.md
```

`install.sh` (and the Update screen on the Toon) downloads the newest release over HTTPS, skips files whose `SHA256SUMS` entry matches the installed copy (on the Toon itself), and takes its own helper scripts from the same release tag, never from `main`.
On the Toon itself: `install.sh` is not kept there, so download it to `/var/volatile/tmp` first (see [Switching back and uninstalling](#switching-back-and-uninstalling)), then `sh install.sh` (or `--download` to force a fresh download); from a PC: `TOON_HOST=<ip> ./install.sh`.
Re-running it updates; `--uninstall` brings back the Original Toon.
How a release is made: [docs/RELEASE.md](docs/RELEASE.md).

### Build from source

Use this if you want to modify the UI or the bridges.
(Toon 1: use `TARGET=toon1`; both targets are built and ABI-checked in CI.)

1. Clone the repo and grab the LVGL submodule:

   ```bash
   git clone https://github.com/ToonzDev/freetoon-lvgl.git
   cd freetoon-lvgl
   git submodule update --init --recursive
   ```

2. Fetch the cross toolchains — once.
   They land in `~/toolchains` (override with `TC_ROOT`), which is where every Makefile looks by default.

   ```bash
   ./scripts/setup-toolchains.sh
   ```

   That pulls the Linaro armhf compiler (Toon 2), the Bootlin armv5 soft-float one (Toon 1), and — only if you want the browser/PWA bundle — emsdk.
   It's idempotent, so re-running is harmless.

3. Cross-compile for ARMv7 hardfloat.

   ```bash
   make -C lvgl_ui_recovered/src              # → lvgl_ui_recovered/build/toonui
   make -C lvgl_ui_recovered/src abi-check    # ALWAYS: see below
   make -C p1bridge                           # produces p1bridge/p1bridge
   make -C quby_bridge                        # produces quby_bridge/quby_bridge (optional)
   ```

   **Run `abi-check`.** The Toon's glibc is 2.21 and the toolchains are much newer, so it is easy to link something the device cannot load — the binary builds cleanly and then dies at startup.
   `abi-check` fails the build if any glibc symbol newer than 2.21, or any symbol missing from the Toon 1's firmware, is imported.
   It is the thing that makes a different-but-equivalent toolchain safe to use.

   For the browser/PWA (WASM) bundle:

   ```bash
   web/build.sh     # sources scripts/build-env.sh itself if emcc isn't on PATH
   ```

   Native desktop build with the SDL2 driver is also wired up — useful for previewing UI changes without a Toon on the desk.
   See `lvgl_ui_recovered/src/Makefile` for the `sdl` target.

4. Deploy with the same script — it picks the in-tree build paths automatically:

   ```bash
   TOON_HOST=192.168.3.212 P1_TOKEN=… ./install.sh
   ```

   Edit `lvgl_ui_recovered/src/settings.c` defaults or `/mnt/data/toonui.cfg` on-device to point at your own IPs.

### Try a change in the simulator

The simulator runs the real UI code on your computer, with example data, so you can see a change without a Toon.
It is built in Docker (Linux headers are needed), native arm64 on an Apple Silicon Mac.
`sim1` is the Toon 1 screen (800x480), `sim` the Toon 2 screen (1024x600).

**Click in it yourself (Mac, or any host with Docker).**
The simulator draws on a virtual screen and a VNC server shows it, so no XQuartz is needed:

```bash
scripts/sim_gui_mac.sh          # Toon 1;  `scripts/sim_gui_mac.sh sim` for Toon 2
```

Then open `vnc://localhost:5901` (Finder > Go > Connect to Server, password `freetoon`; the port is only open on your own machine).
The first start builds the simulator and installs the VNC server, which takes a few minutes.
The screen starts like a real Toon: after 10 seconds without a tap it dims, and a tap wakes it.
Give it your own settings with a folder under `lvgl_ui_recovered/` that holds a `toonui.cfg` (and a `toonui_layout.cfg` for your own home layout): `scripts/sim_gui_mac.sh sim1 my-folder`.
On Windows, `run-toon1-sim.bat` (or `run-toon2-sim.bat`) opens a window through WSL.

**A screenshot of a screen, or of some taps (no window).**
This is what the CI layout check and the sheets for a pull request use:

```bash
scripts/sim_docker.sh sim1 "build-sim1/toonui-sim1 settings .out/a.ppm"                      # a screen
scripts/sim_docker.sh sim1 "build-sim1/toonui-sim1 win_tile_slots .out/b.ppm 294,359 wait:300"   # then tap x,y
python3 scripts/ppm_to_png.py lvgl_ui_recovered/.out                                          # .ppm to .png (the .ppm goes)
```

The screen names are the `SCREENS[]` table in `lvgl_ui_recovered/src/sim.c` (`toonui-sim1 --help` lists the commands).
`TOONUI_DATA_DIR=<folder>` points the simulator at your own `toonui.cfg`; with `TOONUI_SIM_CUSTOM_LAYOUT=1` it also reads `toonui_layout.cfg` from there.
`scripts/sim_sheets.py` renders an OLD and a NEW tree side by side for a pull request (see its `--help`), and `scripts/ui_check_matrix.sh` runs the layout check that CI runs.

What the simulator does not show: a real Toon's touch screen, its sensors and its network.
Check the binary with `abi-check` and, when you can, on a Toon.

## Technical overview

```
 original Eneco software                                            +--------------+
+---------------------------+                 +--------------+  -->|   /dev/fb0   |
| happ_thermstat, hcb_rrd,  |<-- BoxTalk ---->|              |     +--------------+
| happ_pwrusage, hdrv_zwave |    HTTP :10080  |              |
+---------------------------+                 |    toonui    |     +-----------------------+
            or                                |  one LVGL    |---->| web UI + API  :10081  |
 ReToon                                       |  process     |     +-----------------------+
+---------------------------+                 |              |
| toon-boilerd, toon-sensord|<--- MQTT ------>|              |
| + FreeToon's own Z-Wave   |  thermostat.json|              |
|   driver and history      |                 +--------------+
+---------------------------+                        |
                                                     |  HTTP, MQTT, WebSocket
                                                     v
                 +-------------------------------------------------------------------+
                 | Buienradar | HomeWizard | Home Assistant | Domoticz | Homey | MQTT |
                 +-------------------------------------------------------------------+
```

`toonui` is the only long-running FreeToon process (plus the Marketplace apps and, on ReToon, FreeToon's Z-Wave driver).
On the original software, `qt-gui` is replaced in `inittab` by a launcher (`ui_launcher.sh`) that starts `toonui` or the original UI, depending on the choice-screen choice (`/mnt/data/ui_choice`); the thermostat, statistics and meter stay Eneco's programs.
On ReToon a boot script starts FreeToon; the thermostat is ReToon's, statistics and Z-Wave are FreeToon's own.
`quby_bridge` is only used for the optional "Via OTGW" boiler link.
Config is `/mnt/data/toonui.cfg`, the log is `/var/volatile/tmp/toonui.log`.

| Target | Device               | CPU / ABI                   | Screen   |
|--------|----------------------|-----------------------------|----------|
| toon2  | Toon 2               | ARMv7 hard-float            | 1024x600 |
| toon1  | Toon 1               | ARMv5TE soft-float (i.MX27) | 800x480  |
| sim    | host (Linux/Docker)  | simulator on the host       | 1024x600 |
| sim1   | host (Linux/Docker)  | simulator on the host       | 800x480  |

The device runs glibc 2.21, much older than the cross compilers.
`make abi-check` fails the build when the binary imports a newer symbol, so run it for every device build.

```
lvgl_ui_recovered/src/   the app (C, LVGL 8): screen_*.c, tiles, weather, radar,
                         energy, integrations, HTTP/SSE server, settings
lvgl_ui_recovered/tests/ host tests and fixtures
quby_bridge/             Quby-protocol bridge to keteladapter
p1bridge/                HomeWizard P1 readings into the Toon's RRD files
boxtalk_proxy/           BoxTalk proxy
integrations/            example Marketplace integration
web/                     the UI compiled to WebAssembly (browser, port 10081)
scripts/                 install, toolchains, simulator, UI check, CI helpers
docs/                    manual (Dutch), integration guide, notes
```

### CI

GitHub Actions (`.github/workflows/ci.yml`) runs on every push and pull request:
- static checks (settings keys loaded = saved, shell syntax of the installer and scripts);
- ARM builds for Toon 1 and Toon 2 with the ABI check;
- all unit tests under ASan and UBSan (the updater also under ThreadSanitizer);
- a simulator soak under ASan, the settings, update and form self-tests, and the seasonal animations;
- an idle redraw budget for both screen sizes;
- the web (WebAssembly) build;
- a layout check per screen size (text must not overlap or be cut off, in Dutch and English, dark and light). A new finding makes CI red.

Nothing in CI runs on a real Toon: changes are tried on test Toons before a release ([docs/RELEASE.md](docs/RELEASE.md)).

### Extending

Integrations (Marketplace apps) are small daemons next to `toonui` that post their values to FreeToon (`POST /api/v1/marketplace/apps/<id>/state` on port 10081, the only route on ReToon; on the original software BoxTalk works too) and show up as tiles.
See [docs/INTEGRATIONS.md](docs/INTEGRATIONS.md) and the apps in [freetoon-integrations](https://github.com/ToonSoftwareCollective/freetoon-integrations).

## Status

FreeToon is in daily use on Toon 1 and Toon 2, on the original software and on ReToon.
Releases come every few days; the Update screen on the Toon installs them.
What is open and planned is in [docs/BACKLOG.md](docs/BACKLOG.md).
Questions and reports: the forum topic, or an issue on GitHub.

## Acknowledgements

FreeToon is an independent alternative UI by **Ierlandfan**, built on the Toon platform by **Quby / Eneco** and the BoxTalk / Quby protocol work of the Toon community (Tweakers threads, hacktoon, Toon Software Collective).

* **OTGW**: Robert van den Breemen's OpenTherm Gateway firmware
* **Itho Wifi**: Arjen Hiemstra's add-on and REST API
* **HomeWizard**: open local API on the P1 and water meters
* **Buienradar**: weather and rain radar
* **LVGL** (MIT, Copyright LVGL Kft), **QR-Code-generator** (Project Nayuki, MIT), **LodePNG** (Lode Vandevenne, zlib)

## License

MIT, see [LICENSE](LICENSE).
No Eneco / Quby code is included or modified; the original Toon software stays their property.
Bundled third-party code keeps its own license.
