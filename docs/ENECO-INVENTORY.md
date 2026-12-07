# FreeToon without Eneco software: inventory (backlog #121)

**Status: inventory, 2026-12-04.** Nothing is being replaced yet. This document lists every part of Eneco's software (the "HCBv2" processes) that still runs under FreeToon. For each part it gives what FreeToon uses it for, what it costs, and how it could be replaced. It is the starting point for #121: the ReToon kernel and OS, with our own replacements on top.

**Out of scope: the thermostat.** happ_thermstat, the boiler side and the OpenTherm link stay out of this plan. ReToon's kernel has its own thermostat (`toon-boilerd`, over MQTT; see docs/RETOON.md, section 4.3). Section 4 only lists what FreeToon will need from it.

Measured on the test Toons: .16 (Toon 2, a client of .24) and .24 (Toon 1, standalone), both running FreeToon 1.0.30-11.

---

## 1. What runs, and what it costs

CPU is the average over 5 minutes, measured on 2026-12-04 at about 14:55 (100% = one full CPU core).

| Process | Toon 2 (.16) | Toon 1 (.24) | Used by FreeToon? |
|---|---|---|---|
| **hcb_rrd** (statistics) | 0.04% | **12.4%** | yes, heavily |
| toonui (FreeToon itself) | 4.7% | 4.4% | n/a |
| **hdrv_zwave** (Z-Wave) | 3.3% | 3.5% | yes |
| hdrv_sensory (Toon 2 sensors) | 1.0% | n/a | yes, indirectly |
| happ_thermstat | 0.6% | 0.7% | yes (out of scope) |
| lighttpd (:80 / :10080) | 0.1% | 0.7% | yes |
| all other HCBv2 processes | < 0.2% each | < 0.4% each | see section 2 |

- **hcb_rrd on the Toon 1 is the biggest cost**: about three times FreeToon's own CPU. A single snapshot even showed it at 75%. It works in bursts. On the Toon 2 it hardly registers, which matches TheHogNL's remark that it hurts "especially on a Toon 1". Part of the Toon 1 load may come from .16, which as a client reads its statistics from .24. That still has to be checked with .16 switched off.
- **Why only the Toon 1 suffers (measured again on 2026-12-04, 10 minutes):** hcb_rrd stays at 11.7-12.4% on .24 with or without a meter adapter linked, and with no client reading from it. So this is its own baseline, not caused by meter data or by clients. Both Toons keep the same kinds of archives (the Toon 2 even has more), and on both 7-9 files are rewritten every few minutes. The difference is the processor. The Toon 1 has an ARM926EJ-S at about 200 MHz with **no floating-point unit**, so RRD's floating-point consolidation is done in software. The Toon 2 has a much faster Cortex-A9 with a floating-point unit. **Our own history store should therefore use integer arithmetic** (for example Wh, litres, 0.01 °C) and append small records, rather than rewrite large files.
- **Store on .24:** 25 loggers in 67 files, 5.5 MB. Eight loggers keep a 345 KB file of 30 days of minute data that is rewritten every minute. Others keep 5-minute files for a day or a week, hourly files for 5 or 10 years, and daily files for 10 years. On .16 the store is 6.9 MB in 84 files.
- **Memory:** the Toon 1 has 123 MB of RAM, with about 52 MB free while everything runs. Each HCBv2 process keeps 17 to 40 MB of address space mapped (VSZ). hcb_comm maps 302 MB, which is mostly virtual.
- **Disk:** the Toon 1's root filesystem is 88% full, with 12.4 MB free.

## 2. Each Eneco part: what FreeToon uses it for

"Master" means a standalone or master Toon. A client Toon gets these from its master. Source files are in `lvgl_ui_recovered/src`.

| Eneco part | What FreeToon uses it for | Where in FreeToon | Weight |
|---|---|---|---|
| **hcb_comm** (BoxTalk bus, 127.0.0.1:1337) | The transport for everything in this table. In client mode FreeToon also connects to the master's :1337. | boxtalk.c, tile_slots.c, schedule.c | core; goes away when the parts below are gone |
| **lighttpd :10080 / :80** | Serves the `/happ_thermstat`, `/hcb_rrd`, `/hcb_config`, `/happ_pwrusage` and `/hdrv_zwave` endpoints. Client Toons use the master's port 80. The web app's `/api/rrd` is proxied to `/hcb_rrd`. | boxtalk.c, stats.c, client_link.c, pwa_server.c | core; goes away with its backends |
| **hcb_rrd** | Reads history (getRrdData): gas, electricity (normal and low tariff, flow), water, CH pressure, Z-Wave plug and solar loggers. Writes samples (setRrdData) when the data comes from HomeWizard P1, ESPHome P1, HA or solar. Repairs history after a meter switch. Reads `config_hcb_rrd.xml`. | stats.c, energy.c, meteradapter.c, energy_prices.c, rrd_push.c, rrd_repair.c, plugs.c, homewizard.c, solar_rrd.c | **core** (Stats, Energy) |
| **hcb_config** | `SetObjectConfig` for the weekly program (thermostat side), for creating counter loggers (HomeWizard plugs, solar), and for repointing the meter loggers. | boxtalk.c, schedule.c, rrd_push.c, solar_rrd.c | the logger work goes away with our own history store |
| **happ_pwrusage** | Live power and gas usage. FreeToon subscribes to the `powerUsage` / `gasUsage` datasets and polls `GetCurrentUsage`. | boxtalk.c, meteradapter.c, client_link.c | **core** for the default energy source (Eneco meter adapter) |
| **hdrv_p1** (meter adapter) | Reads and sets the meter adapter's sensor and meter configuration (`usageDevicesInfo`, Get/SetSensorConfiguration, SetMeterConfiguration). | ma_admin.c, screen_meteradapters.c | feature (master only) |
| **hdrv_zwave** | Z-Wave network: list devices, heal, rename, include and exclude (meter adapter or plug). Switches plugs on and off. Reads plug names and live watts. | boxtalk.c, ma_admin.c, screen_zwave.c, plugs.c, screen_adapters.c | feature. **Also carries the meter adapter**, which talks Z-Wave to the Toon |
| **happ_smartplug** | `EnableDevice`, so the plug gets its loggers. Plug names from `config_happ_smartplug.xml`. | ma_admin.c, screen_zwave.c, plugs.c | minor |
| **hcb_netcon** | WiFi: current network, scan, connect, reset. The WiFi QR tile reads `config_hcb_netcon.xml`. | boxtalk.c, screen_wifi.c, screen_settings.c, tile_wifiqr.c | **core** (WiFi setup) |
| **happ_usermsg** | The inbox (`notifications` dataset), plus creating and deleting FreeToon's own messages (health check, package updates, notify_ext). | inbox.c, notify.c, screen_home.c | feature |
| **hdrv_sensory** (Toon 2) | Humidity, eCO2 and TVOC, through the HumiditySensor and vocSensor services. FreeToon keeps its own eCO2/TVOC history (airhist.c). Light comes straight from the ltr303 sensor, not from Eneco. | boxtalk.c, airhist.c, backlight.c | feature (Toon 2) |
| **hdrv_hue** | Only `config_hdrv_hue.xml`, read once to seed the Hue bridge address and user. After that FreeToon talks to the bridge directly. | settings.c | minor |
| happ_thermstat | Out of scope; see section 4. | | |

**Running, but not used by FreeToon:** happ_eventmgr, happ_scsync, hcb_watchdog, hcb_bxtproxy (Eneco cloud), and on the Toon 2 also happ_hvac, happ_kpi and happ_weather. (Weather comes from Buienradar and other online sources.)

**Eneco files FreeToon writes directly:** a backup copy of `config_happ_thermstat.xml` after a program change (thermostat side), and `cp` backups of `hcb_rrd` files before a history repair. FreeToon's own temperature log sits in `/mnt/data/qmf/var` in the old temperaturelogger format. There is also `/etc/inittab`, which is a system file rather than an Eneco one.

**tsc** (ToonSoftwareCollective helper): FreeToon only reads `/mnt/data/tsc/water_userSettings.json`.

## 3. Replacements, in a proposed order

The order runs from the most gain with the least risk to the hardest part. Each step is useful on its own, and most also help on today's stock software.

| # | Replace | With | What ReToon already has | Effort (rough) | Risk |
|---|---|---|---|---|---|
| 1 | **hcb_rrd** + the `/hcb_rrd` web endpoint | FreeToon's own history store; client Toons and the web app read it through :10081. Plus a one-time import of the existing `.rra` files. | nothing | 3-5 weeks | low; stock hcb_rrd can keep running alongside until the store is trusted |
| 2 | **happ_usermsg** | FreeToon's own inbox store (most messages are FreeToon's own already) | nothing needed | 1 week | low |
| 3 | **hcb_config** (logger part) | goes away with step 1 | n/a | included in step 1 | low |
| 4 | **hdrv_hue** | nothing: the seed from its config is only needed once | n/a | hours | none |
| 5 | **hcb_netcon** (WiFi) | ReToon's `toon-wifi` | yes; already worked in the `retoon-experiment` tag (`retoon_wifi.c`) | 1 week | low |
| 6 | **hdrv_sensory** (Toon 2) | ReToon's `retoon/climate` (humidity) and `retoon/voc` | yes; the exact eCO2/TVOC format still has to be checked | 1 week | low |
| 7 | **happ_pwrusage + hdrv_p1** (meter adapter) | ReToon's `retoon/meter`; or HomeWizard / ESPHome P1, which FreeToon already supports | partly: `retoon/meter` publishes only while `toon-zwaved` runs | 2-4 weeks | medium: energy figures are what most users look at |
| 8 | **hdrv_zwave + happ_smartplug** (Z-Wave: meter adapter and plugs) | **our own Z-Wave Serial API client** (decided 2026-12-04: our users have no Home Assistant), talking to the chip directly or through ReToon's `toon-zwaved` on :6639 | raw pass-through only, one client at a time | 2-3 months | high |
| 9 | **hcb_comm + lighttpd** | nothing; they go once 1-8 are done. Client mode moves fully to FreeToon-to-FreeToon over :10081 (that path already exists for FreeToon masters). | n/a | 1-2 weeks | medium: client mode has to be retested |

Without the thermostat this comes to roughly **2.5-4 months part-time**, in line with the 2026-12-03 estimate in #121. The span depends almost entirely on step 8, our own Z-Wave client.

**Steps that can run in parallel** (several agents): 1 (store and import), 2, 5 and 6 touch separate code. 7 and 8 both depend on how the meter adapter reaches the Toon (Z-Wave), so they belong together. 9 comes last.

## 4. The thermostat (out of scope): what FreeToon needs from ReToon

So that the ReToon side can be checked against it, this is what FreeToon uses happ_thermstat for today:
- **Reading:** room temperature (calibrated), setpoint, program state, burner and modulation, preheat, CH pressure, and flow and return temperature.
- **Controlling:** setpoint, program on/off and hold (presets), the weekly program, temperature correction, preheat, boiler type, and the installation settings (heating type, maximum water temperature).
- **Features built on top:** Boost, Vakantie (holiday), copy day, and a client Toon controlling its master.

ReToon's MQTT currently offers `retoon/boiler` and `retoon/boiler/set`. The **presets and the weekly program are not on MQTT**; they sit in `toon-boilerd`'s `thermostat.json` (RETOON.md, section 4.3). That is the open point on the ReToon side: FreeToon needs a supported way to read and change them.

**Answer from Igor (2026-12-06):** the weekly program is in `/mnt/data/toon-os/config/thermostat.json`, and FreeToon may simply overwrite that file itself. So no MQTT topic is needed for it. (Still to check: does `toon-boilerd` notice the change itself, or does it need a restart or a signal?)

## 5. Open questions before starting

1. **The meter adapter:** how does it reach the Toon under ReToon? Is `retoon/meter` complete (electricity normal and low tariff, gas, water) and always available, or only while `toon-zwaved` runs?
2. **Z-Wave: decided 2026-12-04, we build our own client** (our users have no Home Assistant). Still open with TheHogNL / Igor: does our client use the chip directly, with `toon-zwaved` off, or go through `toon-zwaved`? And can the existing network (HomeID, included meter adapters and plugs) be taken over without pairing everything again? **Igor (2026-12-06):** if we build our own native Z-Wave daemon, `toon-zwaved` is best switched off: our client talks to the chip directly.
3. ~~hcb_rrd load on the Toon 1: own load or caused by clients?~~ Answered 2026-12-04: its own load, from floating point without an FPU (see section 1).
4. **The writable FreeToon folder under ReToon**, and how much room it has. The history store has to fit in the roughly 12.7 MB free on a Toon 1.
5. **Import:** the `.rra` format is Eneco's own. Reading it back via getRrdData before the switch, then writing it into our own store, avoids having to understand the files themselves.

## 6. Step plan (agreed 2026-12-04)

Preparation that works on today's stock software, so the switch to ReToon later is small. Steps A to C don't depend on each other or on ReToon.

**A. A layer between FreeToon and Eneco.** Each Eneco function gets a small FreeToon interface, with Eneco as its first implementation: history (`hist_*`), meter readings, WiFi, messages, sensors. Replacing a part then means writing a second implementation behind the interface, not searching the whole code. This is done one part at a time, and users notice nothing. **History first.**

**B. Our own history store, alongside hcb_rrd ("shadow mode").**
1. A format based on what FreeToon shows (hour / day / month / year per meter), in whole numbers (Wh, litres, 0.01 °C) and appended in small records. Floating point is slow on the Toon 1, which has no FPU (section 1).
2. Store and feed run next to hcb_rrd on the test Toons, compared every day.
3. Import of the existing history via getRrdData.
4. CPU and flash writes measured on the Toon 1.
5. FreeToon reads from its own store; hcb_rrd only keeps feeding it. Later hcb_rrd goes.

**C. Z-Wave research, read-only.**
1. Listen in on the serial line between hdrv_zwave and the chip (Toon 1: `/dev/ttymxc2`; Toon 2: to be found) while including, reading the meter adapter and switching a plug.
2. The meter adapter (HAE_METER_v2) reports standard Z-Wave meter classes (0x32, 0x3c-0x3e, Multi Channel 0x60) and no encryption.
3. Check on a test Toon that the network (HomeID, nodes) can be taken over without pairing again. A Serial API controller keeps its node table in the chip.

**D. A Z-Wave simulator in the sim** (a fake meter adapter and plug), to develop our own client without a real network.

**What stays of ReToon (Igor, 2026-12-06):** probably only the MQTT broker, `toon-sensord` and `toon-boilerd`. The rest (including `toon-zwaved`) can be replaced by FreeToon.

**E. Questions for TheHogNL**, in one go: the writable folder and its size; the Z-Wave chip directly or through `toon-zwaved`; presets and the weekly program on MQTT; whether `retoon/meter` is complete and stable.

### Progress
- 2026-12-04: step plan agreed; started on A (history interface).
- 2026-12-04: **A for history done.** `hist.h` (hist_read / hist_last / hist_delta / hist_value_at / hist_newest / hist_write / hist_put), with `hist_eneco.c` on hcb_rrd as the only implementation. Every read and write of measured history goes through it (Stats screen, current values, today's use, day baselines, energy prices, Telegram, HomeWizard / solar pushes, history repair). Only the web app's `/api/rrd` proxy still passes requests to hcb_rrd as they are. Writes are now sent in-process in batches instead of one curl process per sample. Commits ecb629d, b1f70d8, d2de36d, cf0e0db.
- 2026-12-04: test data: .18's history (686,000 values) copied into .16 through getRrdData / setRrdData, a first version of the step B import. .16's own history is saved in `/mnt/data/hcb_rrd.bak-pre-import-18`.
- 2026-12-04: **B1 done:** `hist_store.c`, the store itself, with host tests (`make test-hist`, under ASan/UBSan). On the Toon 1 (.24, in RAM): a day of live data for 15 series costs 0.4 s of CPU, against roughly 10,000 s a day for hcb_rrd; a 5-year hourly import takes 3-4.5 s; reading 5 years thinned to 512 points takes 20-60 ms. A 5-year hourly + 10-year daily counter takes 186 KB. Not fed yet; that is B2. Commit 582cbb7.
- 2026-12-04: **B2 running:** `hist_shadow.c`, opt-in with `/mnt/data/freetoon_hist/enabled`; on .16, .24 and (since 19:22) .18 with real meters and boiler. First comparison on .24: the hourly meter counters equal to hcb_rrd. Two fixes from it (meter adapter values only while one is linked; the day-archive window). Dimmed Toon 1: FreeToon 4.57% CPU in total, all threads besides the screen thread together 0.60%; hcb_rrd 12.17%. Commits f902dd9, 8d30030.
- 2026-12-04: **B3 done:** one-time import per series, 5 minutes after start, read back and compared before the marker `<series>.imported` is written. .16 (Toon 2, 5 years of .18 data): 8 series, ~280,000 values, 2 minutes, all equal. .24 (Toon 1): 5 series, ~46,000 values, 16-23 s per series, all equal. Plug counters not yet. Commit 2f2083b.
- 2026-12-05/06: **B5 prepared behind a switch** (`/mnt/data/freetoon_hist/read_own`, read at start): `hist_read` serves local reads of imported series from the own store; `HIST_ENECO` forces hcb_rrd (comparison, import). Plug counters imported too; free-space check before an import. On .16 since 2026-12-06. A first version showed shifted Stats bars: `hs_read` now uses hcb_rrd's exact range and thinning rules (bins starting at or after `from`, the open bin empty, every g-th bin ending at the newest). After that the Stats tabs on .16 look the same as with hcb_rrd. Commits fd8e522, 14f50c8, 333cb3e.
- 2026-12-06: **B4 on the Toon 1 (.24), 4 hours:** the store wrote 848 bytes an hour in 8 `pwrite` calls, with no fsync (the kernel writes the dirty pages back; a power cut loses at most the last 10-minute flush). Every thread of FreeToon except the screen thread used at most 0.17% CPU each; hcb_rrd used 14.9% over the same uptime. Caveat: .24's meter adapter reports frozen counters and no power, so only 4 hourly counters were fed; .16 has no live data at all (0 writes). A real installation also feeds the 5-minute flows and the boiler minutes, estimated at ~100 writes and ~20 KB an hour. Even at a pessimistic 4 KB of UBIFS flash writes per `pwrite` that is ~10 MB a day, about 30 full rewrites a year of .24's 118 MB of flash (950 eraseblocks, wear-levelled by UBI). Next: the real number from .18 (Toon 2, live meters) once it runs this build.
- 2026-12-06: **B4 on .18 (Toon 2, live meters and boiler, 1.0.32):** in steady state the store wrote 7.7 KB an hour in 242 writes (18:29 line), about 185 KB a day. The first hour also had the plug import (1109 values: 17 KB in 1355 writes), as every bin had its own 4-byte write. Since afc087b, bins that follow each other go out in one write. FreeToon's busiest thread besides the screen thread: 0.4% CPU. That settles B4: the store's cost is negligible next to hcb_rrd.
- 2026-12-06 18:38: **B5 live on .18** (production Toon 2): `read_own` on; the Stats tabs look the same as with hcb_rrd (checked by the user). hcb_rrd keeps being fed in parallel, so switching back loses nothing. Step B is done apart from "hcb_rrd goes", which waits for the ReToon phase.
- 2026-12-06: **A for meter readings, first part:** `energy.h` already chose the energy source for live power, gas and "today"; now also the meter's registers through `energy_readings()` (electricity normal / low, production normal / low, gas). The Meterstanden pop-up, the Stats "Huidig" value and the web API use it instead of reading the HomeWizard or meter-adapter state themselves. A ReToon or own Z-Wave meter source is then one more branch in `energy.c`. Still reading the sources directly: the client link (a client Toon copies the master's values into the meter-adapter and HomeWizard state), the HomeWizard water meter (Eneco did build a water reader for its meter adapter, deployed only in Belgium as the "Engie Boxx"; on .18 the water history comes from such an Eneco device), the solar meter and the adapter screens (Eneco-specific on purpose). Commit 39a0a6b.
- 2026-12-06: **A for meter readings, client link:** a client Toon's master is now its own energy source in `energy.c` (`energy_master_*`); the client link no longer writes the master's values into the meter-adapter and HomeWizard state (which made the client's own adapter look online). Commit 746b187.
- 2026-12-06: **A for WiFi:** `wifi.h` (request status / scan, connect, disconnect, poll for parsed results) with `wifi_eneco.c` on hcb_netcon as the first implementation. The WiFi screen and the guest-network picker (WiFi QR) use it; the hcb_netcon XML parsing, which both screens had their own copy of, is now in one place. ReToon's `toon-wifi` (tried in the `retoon-experiment` tag as `retoon_wifi.c`) would be a second implementation.
- 2026-12-06/07: **WiFi fixes found on the way** (user tests on .16): the scan answer was overwritten by the status answer (own buffer now); connecting never worked, as FreeToon sent `<SSID>` / `<EncryptionKey>` instead of the stock format (type, iface, essid, enc, auth, bssid, key from the scan entry); passwords lost `< > & " '`; the list is sorted, and with two routers on one name only the one it is connected to shows as connected (hcb_netcon's status gives the router as `<Connected_to_b0>ac:d2:61:9c:63 ...`). Commits ae987df, 140d60d, 594ca46, cb30f14.
- 2026-12-07: **A for messages:** `msgstore.h` (raise / remove a message; the store hands its whole list to `inbox_set_all()`) with `msg_eneco.c` on happ_usermsg: the CreateNotification / DeleteNotification requests and the parsing of the notifications dataset, with the filters for stock notices. `inbox.c` keeps the list, read state and the held-back "no internet" notices; `notify_show` / `notify_clear` and the inbox functions are unchanged for their callers. On .16 a test message raised in happ_usermsg reached the inbox and went again when removed. Without Eneco, FreeToon keeping the messages itself (a file in /mnt/data) is the second implementation. Commit d6be07b.
- 2026-12-07: **A for sensors (step A complete):** `sensors.h` (`sensors_humidity()`, `sensors_air()`: range check, `toon_state`, a log line per source) takes the readings of the HumiditySensor and vocSensor services and of happ_thermstat (dataset and HTTP poll); screens and history keep reading `toon_state`. ReToon's `retoon/climate` and `retoon/voc` would call the same two functions. On .16 all three sources arrived through it. Commit 2e205b7.
- 2026-12-07: **Review of `freetoon_zwave/`** (an own Z-Wave daemon written by another agent, untracked): Serial API framing and checksum right, no SetDefault / NVM writes; not yet fit to replace hdrv_zwave: no guard against running next to hdrv_zwave on the same port and BoxTalk UUID, include/exclude never stopped (no timeout, no STOP after done), meter adapter not handled (no Multi Channel 0x60, no 0x3C-0x3E, meter type / rate / scale ignored), BoxTalk interface differs from what FreeToon uses (SwitchPower, getDevices.json, device UUIDs `dev_N`), the Toon 1 binary keeps the Linux 4.1.0 ABI tag. Usable only as a read-only probe on .24 with hdrv_zwave stopped (step C).
- 2026-12-07: **`freetoon_zwave/` taken over and fixed** (commit 3acf7a1 and the CRC-16 follow-up): refuses to run next to hdrv_zwave, TIOCEXCL, no fallback port; include / exclude with a time limit and STOP; heal one node at a time; switching counts after the transmit status; meter reports decoded properly (Multi Channel, type, rate, scale, precision); safe store writes; read-only probe by default, the BoxTalk front only with `--bxt`; Toon 1 build without the ABI note, abi-check. Self-test with a mock chip (also under ASan). See `freetoon_zwave/README.md`. Route chosen: FreeToon talks to this driver directly (a `zwave.h` with hdrv_zwave and this driver as implementations) rather than imitating hdrv_zwave on BoxTalk.
- 2026-12-07: **C started: hdrv_zwave's serial line captured on .24** (`libttysniff.so` built for the Toon 1, loaded into hdrv_zwave only via the RAM hook `/tmp/etc-default-HCBv2`, port `/dev/ttymxc2` at 115200 8N1). Findings:
  - Start-up: GetVersion ("Z-Wave 3.67", static controller), MemoryGetId (HomeID FDC92B0B, node 1), GetInitData (nodes 1, 5, 6), node info (5 = binary switch, a plug; 6 = meter, the meter adapter). Then it writes the controller's node information (SetApplicationNodeInformation) and makes itself SUC (EnableSUC, SetSUCNodeID): steps an own driver has to repeat once it replaces hdrv_zwave.
  - **The meter adapter wraps all its traffic in CRC-16 Encapsulation (CC 0x56)**, around Multi Channel. hdrv_zwave asks its six endpoints for their **Meter Table Monitor (CC 0x3D) capability** at start: the readings very likely come through Meter Table Monitor, not the plain Meter CC. It answers Manufacturer Specific / Device Specific (serial numbers) and CC 0x7A (firmware update metadata).
  - A radio test: a Powerlevel Set and dozens of NOPs to node 6 a few minutes after start.
  - .24's meter adapter sends no readings (its counters have been frozen for a long time), so the reading format still has to be captured on a Toon with a live meter adapter (.18) or a working one on .24.
  - Added to the driver: CRC-16 decapsulation with CRC check (checked against two captured frames).
- 2026-12-07: **C on .18 (live meter adapter; tap installed by the user, RAM only):** Toon 2 Z-Wave port `/dev/ttymxc1`, chip SDK 6.1, HomeID D48B470E; node 4 = meter adapter, node 10 = a plug. **The meter adapter's readings are Meter Table Monitor Current Data Reports (CC 0x3D, command 0x0D)**, inside CRC-16 and Multi Channel, sent unasked every ~10 s (and on hdrv_zwave's Current Data Get). Endpoints, checked against hcb_rrd on .18: **1 = gas** (m3 + flow m3/h; 9482.591 = `gas_quantity` 9482591), **4 = electricity normal tariff import** (kWh + kW; 7587.046 between `elec_quantity_nt` 7586961 and 7587068), **6 = electricity low tariff import** (7499.868 = `elec_quantity_lt` 7499868), **5 / 7 = export** for the two tariffs (0, no panels), 2 / 3 / 8 = the analog sensor inputs and probably water (capabilities only). Report layout: reports to follow, rate (bits 1-0), a 3-byte dataset bitmask (bit 0 counter, bit 4 electric power, bit 1 gas flow), a time stamp (wrong on .18: a year ahead and running fast), then per dataset bit precision/scale and a 4-byte value. At start hdrv_zwave asks every endpoint for its capability, reads the meters with Meter Get, the serial numbers, Version, sets one Configuration parameter (5 = 1), and polls Status (command 0x09). The plug (node 10) uses the plain Meter CC (68.26 kWh, 0 W). The driver now decodes these reports (tested with the .18 frames).
- 2026-12-07: **A for Z-Wave:** `zwave.h` (device list, status of every node with switch state and watts, switch / rename / heal / remove a device; `zwave_read_status_master` for the master's network on a client Toon) with `zwave_eneco.c` on hdrv_zwave: the GetDevices XML and getDevices.json parsers moved there unchanged (nodes only, not endpoints). The Z-Wave screen, the Adapters screen, the web switch call, the plug list for Stats (`plugs.c`) and the plug check after adding (`ma_admin.c`) use it; checked with real answers from .16 (a plug) and .24 (the meter adapter). Add / remove with the device (hdrv_zwave's Administration service, with its replies) stays in `ma_admin.c` for now, together with the meter adapter's configuration (hdrv_p1). `freetoon_zwave/` is meant to become the second implementation. Commits 24a42c2 and the follow-up.
- 2026-12-07: **Own Z-Wave driver connected to FreeToon (opt-in):** `freetoon_zwave --driver` does hdrv_zwave's start-up (node information, SUC; with `--meter-adapter N` the meter adapter's parameter 5 and a first data request; the frames equal hdrv_zwave's on .18 byte for byte) and `--api` serves FreeToon on 127.0.0.1:10082 (`/nodes`, `/meters`, switch / rename / heal / include / exclude in driver mode only). In FreeToon `zwave.c` picks the implementation: hdrv_zwave, or the own driver (`zwave_own.c`) when `/mnt/data/freetoon_zwave_use` exists at start. Tested live on .24, read-only (hdrv_zwave held off with a RAM hook for a minute or two each time): the driver refuses while hdrv_zwave runs, reads the controller and nodes as the capture shows, its API lists the nodes, refuses a switch in the probe (403) and is not reachable from the LAN; FreeToon's parser reads that answer. Not done yet: the energy screens reading the meter adapter's values from the driver (`/meters`) instead of happ_pwrusage, and a first write test in driver mode (needs a working meter adapter or plug on a test Toon).
- 2026-12-07: **Own driver, the rest of the route:** add / remove from FreeToon's screens go to the own driver when it is active (`ma_admin.c` uses `zwave_mgmt` / `zwave_mgmt_result`, same outcomes as hdrv_zwave's replies; no EnableDevice to happ_smartplug). The meter adapter's values come from the driver's `/meters` into `meter_state` (`meteradapter_own.c`, endpoints 1 gas, 4 / 6 tariffs, 5 / 7 export; power = import minus export), so the energy screens and the own history store work without happ_pwrusage. **First write test, on .16** (hdrv_zwave held off for 35 s, `--driver --no-setup`): plug node 8 switched off and on through the API, both delivered, its state followed; its meter reports decoded (236.38 V, 0 A, 0.030 kWh, 0 W); hdrv_zwave afterwards showed the plug unchanged. Found and fixed: a report during start-up gave the node a uuid with HomeID 0. Still open: a test of add / remove and of the meter adapter in driver mode (on a test Toon with a working adapter), and the controller setup on a real chip.
- 2026-12-07: **A for the thermostat, and ReToon back:** `thermostat.h` (setpoint, program and presets, installation settings) with happ_thermstat as the first implementation; all eleven callers use it. The ReToon code from the `retoon-experiment` tag is back (`platform.c`, `retoon_bridge.c`, `retoon_wifi.c`, the boot script), now as second implementations: `thermostat.c` sends to toon-boilerd over MQTT on ReToon, WiFi goes through toon-wifi, humidity from `retoon/climate` through `sensors.h` (`retoon/voc` has only an index and a quality word, no eCO2 / TVOC). On .16 (ReToon 1.101, `/mnt/data` ext4 read-write): the bridge connected to the broker and received the thermostat state, humidity arrived. Not restored yet: the UI-modus buttons to switch between ReToon and the stock software. Commits 4e79cc7, 1f1a02e.

## 7. Step B: our own history store (design, 2026-12-04)

**What it must hold** (what FreeToon reads today; names stay hcb_rrd's so the switch is transparent):

| Series | Kind | Unit stored | Archives |
|---|---|---|---|
| elec_quantity_nt / _lt, elec_quantity_nt_produ / _lt_produ, elec_quantity, gas_quantity, elec_solar_quantity | counter (last) | Wh / dm3 | hour × 5 years, day × 10 years |
| water_quantity | counter (last) | litres | hour × 10 years |
| elec_flow, elec_produ_flow, elec_solar_flow, gas_flow, water_flow | gauge (average) | W, dm3/h, 0.01 l/min | 5 min × 31 days |
| thermstat_boilerChPressure, thermstat_boilerTemp, thermstat_boilerRetTemp | gauge (last) | 0.01 bar, 0.01 °C | minute × 30 days; the temperatures also hour × 1 year (average) |
| plug counters (HomeWizard sockets, Z-Wave plugs) | counter (last) | Wh | hour × 31 days, day × 1 year |

The thermostat minute series that only Eneco's own apps use (setpoint, program state, ...) are left out. FreeToon keeps its own temperature log.

**Format.** One file per series in `/mnt/data/freetoon_hist/`: a small header (format version, scale, and per archive its bin length, bin count, consolidation and newest bin), then one 32-bit whole number per bin (`INT32_MIN` = no data). The value is stored as a whole number in the unit above, so a Toon 1 without an FPU computes nothing in floating point when storing. Bins are aligned to the epoch and labelled with their end time, as hcb_rrd does (its day bins also run from 00:00 UTC). A bin's place in the file is `bin % bins`, a ring as in RRD. Bins skipped after a pause are emptied when the newest bin moves on.

**Writing.** The open bin is consolidated in RAM (last value, or sum and count for an average). Closed bins are written every 10 minutes, as a few bytes in place (`pwrite`) plus the header, never the whole file. A power cut loses at most those 10 minutes; the open bin of a counter is restored by the next reading anyway.

**Size.** About 2.5 MB for everything above, against 5.5-7 MB for hcb_rrd (which stores 8-byte doubles and archives FreeToon doesn't use). That fits the roughly 12.7 MB free on a Toon 1 under ReToon.

**Reading** answers as hcb_rrd does (a sample per bin, end time, NaN for none, including the open bin). When more bins are asked than `max`, groups of bins are combined: the last value for a counter, the average for an average.

**Order:** B1 the store (`hist_store.c`) with host tests; B2 a meter-readings interface (all counters as doubles, whatever the source: meter adapter, HomeWizard, ESPHome P1, HA), then the store fed from it in shadow mode next to hcb_rrd on .16 and .24, compared daily; B3 import from hcb_rrd (as done for .18 → .16); B4 CPU and flash writes measured on the Toon 1; B5 `hist_read` from our own store.
