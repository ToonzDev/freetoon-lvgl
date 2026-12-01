# Re-FreeToon Strategy: Running `freetoon-lvgl` on ReToon OS

Draft: 2026-11-30, updated the same day with the Phase 0 results from a test Toon 2.

Feasibility and migration plan for running `freetoon-lvgl` on **ReToon OS** ([ToonSoftwareCollective/ReToon](https://github.com/ToonSoftwareCollective/ReToon) / [ReToon-images](https://github.com/ToonSoftwareCollective/ReToon-images)), while keeping full support for **Stock Toon OS**.

---

## 1. Summary

**FreeToon can run on ReToon OS, and the first part already works.** On a Toon 2 running ReToon 1.85:

- **The FreeToon 1.0.26 binary runs unmodified.** ReToon uses glibc 2.41, and the existing `toonui` (built for glibc 2.21) loads without a separate build. It showed its full home screen, and its web page on `:10081` came up.
- **The stock statistics service runs too.** `hcb_comm`, `hcb_config` and `hcb_rrd` from the stock partition run in a chroot on ReToon's kernel. Through the stock web server on `:10080` they serve the existing statistics history in the format FreeToon already reads.

So FreeToon does not need a new statistics store, and users keep their history.

**What remains:**
- the thermostat, through ReToon's MQTT interface;
- meter readings from ReToon;
- a way to save on ReToon's read-only data partition;
- detecting the touchscreen device;
- a start script.

**Recommended approach:** one codebase and one binary per Toon generation for both operating systems. A runtime switch (`platform.c`) picks the stock or the ReToon path; the stock path stays unchanged.

**Estimate:** about 9–14 working days (section 6).

---

## 2. What was measured (Toon 2, ReToon 1.85, 2026-11-30)

All tests were run by hand and undone afterwards. The data partition stayed read-only throughout.

| Item | Result |
|---|---|
| System | Kernel 6.6.23, Buildroot 2025.02.12, **glibc 2.41**. Loader `/lib/ld-linux-armhf.so.3`, the same path as stock. |
| FreeToon binary | `ld.so --verify` passes. It needs only libc, libm, librt, libdl and libpthread. |
| Touchscreen | `/dev/input/event0` (Solomon SSD2543). FreeToon hardcodes `event1`. |
| Display | `/dev/fb0`, 1024×600, 32 bpp, backlight `mp3309c`. Same as stock. |
| Memory | 500 MB, about 430 MB free. |
| Partitions | **p1:** stock kernel and device tree.<br>**p2:** the **stock root filesystem, intact** (`/HCBv2/sbin`: `hcb_comm`, `hcb_config`, `hcb_rrd`, all `happ_*`, lighttpd, `qt-gui`).<br>**p3:** recovery and ReToon boot files.<br>**p4:** `/mnt/data`, **the same data partition as under stock**, mounted read-only. FreeToon's binary, settings and history are already there.<br>**p5:** small `etc`. |
| ReToon itself | `/mnt/data/toon-os/rootfs.squashfs`, with an overlay root in RAM. |
| Ports in use | `127.0.0.1:1883` (mosquitto), `80`/`443` (ReToon's web server), `22` (dropbear), `6638`. FreeToon's `10081` and stock's `10080` are free. |
| Start hook | `/etc/init.d/S90toon-bootscripts` runs every executable in `/mnt/data/toon-os/bootscripts/` in the background at every start, after the network, and stops it at shutdown. A script that exits is not restarted. |
| Return to stock | A restart returns the Toon to stock (FreeToon), unless "Always start ReToon" is set. |

### 2.1 Stock statistics stack in a chroot

What it takes:

1. Mount p2 read-only. Bind-mount `/proc`, `/sys`, `/dev`, `/dev/pts` and `/mnt/data` into it. Put RAM filesystems on `/run` and `/var/volatile`.
2. Start `chroot <p2> /etc/init.d/HCBv2 inittabwrap hcb_comm`, then `hcb_config` and `hcb_rrd`. This is the same command stock inittab uses.
3. **`hcb_rrd` needs a writable data folder** (`/mnt/data/qmf/var/hcb_rrd`, about 7 MB). With a read-only folder it fails to open its files (errno 30) and then crashes. The test used a RAM copy bind-mounted over the folder.
4. **The stock lighttpd also binds port 80**, which ReToon's web server already uses. Quby's build ignores `-f`, so a copy of `/qmf/etc/lighttpd/lighttpd.conf` with `server.port` moved is bind-mounted over the original. `:10080` then serves `/hcb_rrd`.
5. Result: `hcb_comm` reports "[OK] [4 clients]", and `hcb_rrd` reports "[OK]". `getRrdData` for `boiler_burner_minutes` / `10yrdays` returned 1,591 daily values from June 2022 to the day before the test.
6. On start, `hcb_rrd` drops archives (`year`) that its current config no longer lists. Stock does the same on its own next start, so this is not ReToon-specific.

The stock binaries are run from the user's own device. They are never copied or distributed.

### 2.2 FreeToon on ReToon

1. Stop ReToon's UI: `/etc/init.d/S50toon-ui stop`, and unbind `vtcon1`.
2. Add a temporary link from `/dev/input/event1` to `event0`.
3. Start `/mnt/data/toonui` by hand.

Result:
- **Works:**
  - The full home screen rendered, and `:10081` listened.
  - BoxTalk connected to the chroot `hcb_comm` on `127.0.0.1:1337`.
  - Weather, rain, agenda, news, Home Assistant, Domoticz and Telegram all worked.
- **Not tested:** the test Toon is a FreeToon client of another Toon, so the thermostat on screen was the master's. ReToon's own thermostat has not been tried yet.
- **Problem:** with `/mnt/data` read-only, FreeToon cannot save. The waste-calendar fetch could not write its file and retried every ~11 seconds, which also hits the provider. Saving must be solved before longer runs (section 4.4).

### 2.3 Toon 1 (ReToon 1.87, 2026-12-01)

Phase 0 and a smoke test on a test Toon 1:

| Item | Result |
|---|---|
| System | Kernel 6.12.73 (armv5te), Buildroot 2025.02.12, **glibc 2.41** (`/lib/ld-linux.so.3`). |
| FreeToon binary | The 1.0.27 Toon 1 binary passes `ld.so --verify` and runs unchanged. |
| Touchscreen | `/dev/input/event0` (TSC2007), which FreeToon's Toon 1 touch driver already opens. |
| Display | 800×480, 16 bpp, the same as stock Toon 1. |
| Memory | 123 MB, about 90 MB available; about 88 MB with FreeToon running. |
| Storage | The stock root filesystem and `/mnt/data` are one UBI volume (`ubi0:rootfs`). ReToon mounts it **read-only** at `/mnt/ubi` (the stock root) and at `/mnt/data`, and remounts it read-write only while saving, as on the Toon 2. ReToon's documentation, which says the Toon 1 keeps it read-write, is outdated. About 12.7 MB is free after ReToon's own files. |
| Stock software | Reachable read-only at `/mnt/ubi`: `hcb_comm`, `hcb_config`, `hcb_rrd` and lighttpd are there and their libraries resolve, so the chroot approach of section 2.1 applies. |
| Thermostat | `toon-boilerd` on `/dev/ttymxc1`, the same MQTT topics and fields; `retoon/climate` has no humidity (a Toon 1 has no humidity sensor). |

Smoke test with the boot script (section 5): FreeToon 1.0.27 started on top of ReToon with the local time zone, no splash bar, the marketplace apps running, and the thermostat bridge connected within a second.

---

## 3. Stock Toon OS vs. ReToon OS

| Subsystem | Stock Toon OS (FreeToon today) | ReToon OS | Work |
|---|---|---|---|
| **Display, backlight** | `/dev/fb0`, `/sys/class/backlight` | The same | None. |
| **Touchscreen** | Hardcoded `/dev/input/event1` | `event0` on Toon 2 (ReToon's own UI looks up the device named "…ouchscreen") | **Small:** look up the touchscreen by name in `/sys/class/input/event*/device/name`. |
| **C library** | glibc 2.21 era | glibc 2.41 on both Toons | **None:** the existing binaries load. |
| **HTTP / TLS** | `/usr/bin/curl` | `/usr/bin/curl` + OpenSSL | None. |
| **Storage** | `/mnt/data` read-write | `/mnt/data` read-only on **both** Toons. ReToon's daemons remount read-write only while saving. | **Needed:** a writable area agreed with ReToon (section 4.4). |
| **Statistics history** | `hcb_rrd` on `:10080` | **Stock `hcb_rrd` in a chroot of p2** (section 2.1) | **Small–medium:** make the chroot setup permanent; `hcb_rrd` needs a writable data folder. |
| **Thermostat, boiler** | `happ_thermstat` over BoxTalk | `toon-boilerd` (owns the boiler serial port) over local MQTT | **Large:** MQTT bridge (section 4.2). Running stock `happ_thermstat` is not an option, because it would compete with `toon-boilerd` for the boiler. |
| **Room sensors** | BoxTalk | `retoon/climate` (temperature, humidity, illuminance, temp_offset) | Part of the bridge. |
| **Energy meter** | `happ_pwrusage` / `hdrv_p1` | ReToon reads the **Quby meter adapter over Z-Wave** and publishes `retoon/meter` / `retoon/meters`. The P1 port is not supported yet (ReToon `docs/status.md`). | **Medium:** feed meter readings into `hcb_rrd` and the live tiles (section 4.3). |
| **Schedule** | `happ_thermstat` / `hcb_config` | `toon-boilerd`, weekly program in `/mnt/data/toon-os/config/thermostat.json` | **Medium:** show and edit the program (section 4.2). |
| **WiFi** | `hcb_netcon` over BoxTalk | `/usr/bin/toon-wifi` (script), `/mnt/data/toon-os/config/wpa_supplicant.conf` | **Small:** use `toon-wifi`, or leave WiFi to ReToon. |
| **Start / respawn** | `/etc/inittab`, `ui_launcher.sh`, `bootpick.c` | SysVinit, `S50toon-ui`, `bootscripts/` | **Small:** a boot script (section 5). |

---

## 4. Architecture

### 4.1 Runtime platform switch (`platform.c`)

```c
typedef enum {
    PLATFORM_STOCK  = 0,   /* Quby rootfs: BoxTalk :1337, lighttpd :10080, happ_* */
    PLATFORM_RETOON = 1    /* ReToon: /etc/retoon-version, MQTT 127.0.0.1:1883 */
} ft_platform_t;
ft_platform_t platform_get(void);   /* access("/etc/retoon-version", F_OK) == 0 */
```

All stock paths stay as they are when `platform_get() == PLATFORM_STOCK`.

On ReToon, BoxTalk and `:10080` are not removed, because the chroot provides `hcb_comm` and `hcb_rrd`. Only the services the chroot does not run are guarded: `happ_thermstat`, `happ_pwrusage`, `hcb_netcon` and `quby_bridge`. This keeps the platform layer smaller than first planned: FreeToon calls BoxTalk from 26 source files and `hcb_rrd` from 19, and most of those calls keep working.

### 4.2 Thermostat bridge (`retoon_bridge.c`)

On `PLATFORM_RETOON`, connect FreeToon's existing MQTT client (`mqtt_client.c`) to `127.0.0.1:1883`. The broker needs no password there.

**Read**, all retained JSON:
- **`retoon/climate`:** `temperature` → indoor temperature; `humidity`; `temp_offset`; `illuminance`.
- **`retoon/boiler`:**
  - `target` → setpoint;
  - `heat` → burner on;
  - `hw_active` → hot water (only with OpenTherm and a boiler with hot water);
  - `ot` (1 = OpenTherm, 0 = on/off) and `mode`;
  - `link` ("ok" or "down") → boiler communication error;
  - `room`, `preset`, `program`, `program_enabled`, `hold`, `preheat`, `eff_target`, `flow`, `hw_setpoint`, `hw_temp`, `outside`, `message`.
- **OpenTherm values:** these are only available as raw entries `id<N>` in `retoon/boiler`. **Modulation is `id17`**; there is no `modulation` field. `retoon/opentherm` carries text values (`value|unit|device class|state class|name`), one per OpenTherm item.
- **`retoon/display`:** `{on, brightness}`.

**Write** to `retoon/boiler/set` (not retained; retained commands are ignored):
- `target 20.5`
- `preset comfort|home|sleep|away`
- `program resume`
- `hvac heat|off`
- `mode ot|onoff`
- `max_flow 45`
- `hot_water 60`
- `hot_water_keep_warm on|off`

Route these from the existing `boxtalk_set_setpoint()`, `boxtalk_set_program()` and `boxtalk_resume_schedule()` when on ReToon.

**Program:** the weekly program lives in `thermostat.json` (key `program`: seven days, Monday first, `[time, preset]` steps) and is owned by `toon-boilerd`. FreeToon should show it, and change it only through a command or an agreed method, never by writing the file behind `toon-boilerd`'s back. To discuss with Igor.

**FreeToon features to map:** the thermostat screens are built on `happ_thermstat` (programs, holiday, pre-heating, boiler data and errors). Some will map one-to-one; others need a ReToon equivalent or must be hidden on ReToon.

### 4.3 Energy

`retoon/meter` and `retoon/meters` carry the meter adapter's values per Z-Wave node. These include gas, pulse import/export, import/export tariff 1/2, heat and water, plus power (kW) and flow.

Map these into FreeToon's live energy state (tiles, dim bars). Write them into the chroot `hcb_rrd` loggers, so that statistics continue in the existing history; FreeToon already writes solar into `hcb_rrd` (`rrd_push.c`).

A P1 meter on the Toon's own P1 port is not supported by ReToon yet.

### 4.4 Saving on a read-only `/mnt/data` (Toon 2)

ReToon keeps p4 read-only on purpose (ext4 on eMMC; power-cut safety). Its daemons remount read-write, write, sync and remount read-only.

Two places need writes:
- **FreeToon's own saves:** settings, layout, history files, waste dates and so on. Wrap them in `platform_rw_begin()` / `platform_rw_end()`, the same pattern ReToon's daemons use. Batch them so the remount does not happen constantly.
- **`hcb_rrd`:** writes every 5 minutes and per archive. Options:
  - keep its folder in RAM and copy it to p4 periodically and at shutdown, with the same remount pattern;
  - or have ReToon offer a writable area for add-ons.

To agree with Igor (section 7).

Until this is in place, anything that retries on a failed save must not hammer outside services (seen with the waste calendar).

### 4.5 Touchscreen

Look up the touchscreen by name (`/sys/class/input/event*/device/name` containing "ouchscreen", as ReToon's UI does) instead of the fixed `EVDEV_NAME`. This also works on stock, so no platform check is needed.

---

## 5. Start hook on ReToon

The script is [scripts/retoon/99-freetoon.sh](../scripts/retoon/99-freetoon.sh), installed as `/mnt/data/toon-os/bootscripts/99-freetoon.sh` (executable). It:

1. does nothing on the original software (no `/etc/retoon-version`) or without `/mnt/data/toonui`;
2. remounts `/mnt/data` read-write while FreeToon runs. This is pending agreement with ReToon (section 7, question 1);
3. starts the stock statistics stack when `/mnt/data/freetoon-stock-chroot.sh` exists (Phase 2);
4. starts every installed marketplace app in its own respawn loop, as its inittab row does on stock;
5. stops ReToon's UI (`S50toon-ui stop`) and runs FreeToon in a loop, so "UI herstarten" works. S90 does not restart a script that exits.

"Terug naar ReToon" in FreeToon (Instellingen > UI-modus) leaves the marker `/run/freetoon-to-retoon` and exits. The script then stops the apps and the stock stack, makes `/mnt/data` read-only again and starts ReToon's UI.

Removing the script, or `chmod -x`, gives plain ReToon at the next start. A restart without "Always start ReToon" returns to stock FreeToon.

**On ReToon, FreeToon itself** (Phase 1):
- finds the touchscreen by name, on both platforms;
- refuses the OpenTherm adapter mode switch (`quby_bridge` would take the boiler port from `toon-boilerd`) and the boiler sniffer (`ketellog`);
- replaces "Naar standaard qt-gui" with "Terug naar ReToon".

---

## 6. Phases and estimate

Estimates are in full working days. The tests in section 2 already cover most of Phase 0 and the risky part of the statistics work.

| Phase | Goal | Work | Days |
|---|---|---|---|
| 0 | ABI and feasibility | **Done on both Toons** (sections 2 and 2.3). | - |
| 1 | UI and web page on ReToon | `platform.c`, touchscreen lookup, save wrapper, boot script, no retry storms on failed saves | 1–2 |
| 2 | Statistics history | Chroot script for `hcb_comm`, `hcb_config`, `hcb_rrd` and lighttpd; writable `hcb_rrd` folder per section 4.4 | 1–2 |
| 3 | Energy | `retoon/meter` → live tiles and `hcb_rrd` loggers | 2–3 |
| 4 | Thermostat | MQTT bridge (section 4.2), mapping of the thermostat screens | 3–5 |
| 5 | Program, WiFi | Show and edit the weekly program through `toon-boilerd`; WiFi through `toon-wifi` | 2–3 |
| | **Total** | | **about 9–14** |

On top of this comes ongoing work: features must be tested on both stock and ReToon, and the thermostat must be tested on a real boiler by a ReToon user.

---

## 7. Questions for Igor (ReToon)

1. **Writable area:** may `/mnt/data` (or a subfolder such as `qmf/var/hcb_rrd` and FreeToon's own files) be read-write while FreeToon runs? Or does ReToon prefer a supported writable area for add-ons? Seen on the test Toon: the boot script remounted `/mnt/data` read-write, and about 11 seconds later a ReToon daemon finished its own save with an unconditional remount read-only. FreeToon cannot keep it writable on its own; ReToon would need to leave it read-write while an add-on asks for it (for example a hold file or a counter in its save helper).
2. **Stock daemons:** is it acceptable to run `hcb_comm`, `hcb_config`, `hcb_rrd` and the stock lighttpd (moved off port 80) from p2 in a chroot alongside ReToon?
3. **Stable interface:** can the `retoon/*` topics and the `retoon/boiler/set` commands be treated as a stable interface?
4. **Weekly program:** how should an add-on change the program: through a command on `retoon/boiler/set`, or by another agreed method?
5. **Modulation:** would ReToon publish modulation as a named field, instead of only `id17`?
6. ~~**Toon 1:** is the stock root filesystem also intact and reachable on a Toon 1 running ReToon?~~ Answered: yes, read-only at `/mnt/ubi` (section 2.3). On the Toon 1 it is the same UBI volume as `/mnt/data`, so question 1 applies there too.
