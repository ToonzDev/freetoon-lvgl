# FreeToon on ReToon OS: what we tried, and why we stopped

**Status: stopped (2026-12-01).** FreeToon does not run on ReToon OS. The code was removed after the git tag **`retoon-experiment`**, which marks the last commit with everything in place. This document keeps what we learned, so the work can be picked up again.

[ReToon](https://github.com/ToonSoftwareCollective/ReToon) is a replacement operating system for the Toon 1 and Toon 2 by Igor (ToonSoftwareCollective). It is a smart display and thermostat for Home Assistant.

**Update 2026-12-09:** picked up again as backlog #121 (FreeToon on ReToon without Eneco software, docs/ENECO-INVENTORY.md). The section below describes how it is installed; the rest of this document is the history of the first attempt.

---

## Installing FreeToon for ReToon

**Dormant for now (2026-12-09):** on the original software FreeToon offers "Naar ReToon" (Instellingen > UI-modus) only when `/mnt/data/freetoon_retoon_enable` exists, so a release does not put the switch in front of every user with the ReToon app. Testers: `touch /mnt/data/freetoon_retoon_enable` and restart the UI. Everything else for ReToon only runs on ReToon itself.

The route: install FreeToon on the original software, then switch to ReToon from FreeToon. ReToon keeps the original data partition as `/mnt/data`, so FreeToon's files there are used by both systems.

**What `install.sh` (and the self-update) puts in `/mnt/data`, on both systems:**

| File | Used by |
|---|---|
| `toonui`, helpers, `pwa/ui` | FreeToon on both systems (as before) |
| `freetoon_zwave` | the own Z-Wave driver, the build for this Toon (release asset `freetoon_zwave` or `freetoon_zwave-toon1`). On the original software nothing starts it (only the opt-in `freetoon_zwave_use`) |
| `freetoon-retoon/99-freetoon.sh` | the boot script, parked |
| `freetoon-retoon/freetoon-retoon.sh` | the helper that places the boot script (`place`), or removes it (`remove`) |

`freetoon-retoon.sh place` copies the parked boot script to `/mnt/data/toon-os/bootscripts/99-freetoon.sh`, where ReToon's `S90toon-bootscripts` starts it at every start. Rules:
- An installed boot script is only replaced by a newer one (the line `# freetoon-bootscript-version: N`; none counts as 0). Raise that number with every change to `99-freetoon.sh`.
- One switched off with `chmod -x` stays off, also when it is replaced. Deleting it switches FreeToon on ReToon off as well: FreeToon on the original software only updates an existing boot script and never creates one; only "Naar ReToon" does.
- Written as a non-executable temporary file next to its place, synced, then renamed; `/mnt/data` is remounted read-write first on ReToon.

**When it is placed:**
1. `install.sh` on the original software: when `/mnt/data/toon-os` exists (ReToon was installed here before).
2. `ui_launcher.sh`, at every FreeToon start on the original software: the same, so a missing or older boot script comes back.
3. **"Naar ReToon"** (Instellingen > UI-modus, with the ReToon app installed): after `hist_ready_for_retoon()`, and right before the request goes to the ReToon app, `place --enable` (creates the folder; switches a disabled boot script on). If that fails, or `/mnt/data/freetoon_zwave` is missing, ReToon is not started and the dialog says to update FreeToon first.
4. `install.sh` on ReToon (the self-update).

**Why before the hand-over works:** the ReToon app's `retoon.sh` (ToonSoftwareCollective/ReToon, read 2026-12-09) writes only `toon-os/rootfs.squashfs`, `boot.scr`, `uImage-toon1-flash` / `vendor-uImage` (Toon 1), `config/` (WiFi, thermostat, Z-Wave keys), `firmware/` and a temporary `download/`. It never creates, empties or removes `toon-os/bootscripts/`. A fresh ReToon has no such folder (seen on .24), so FreeToon creates it. Assumption, to confirm with Igor: ReToon's own updates leave `bootscripts/` alone as well.

**Self-update on ReToon:** the update window and the nightly auto-update run the release's `install.sh` as on the original software. It recognises ReToon (`/etc/retoon-version`; Toon 1 by "Toon 1" in `/proc/device-tree/model`, else `uname -m` armv5), downloads into RAM (`/var/volatile/tmp`), remounts `/mnt/data` read-write when needed and replaces every FreeToon file in `/mnt/data` atomically, including the original software's helpers there (plain files that only the original software runs; they must match the new `toonui`, which the original software would otherwise not offer to update). Nothing outside `/mnt/data` is touched: no inittab, `/qmf`, firewall, tsc, OT bridge or qt-gui, and no `ui_choice` / `toonui.cfg` seeding. Then it places the boot script, stops `freetoon_zwave` and `toonui` with SIGTERM (FreeToon writes its history store first; SIGKILL after 10 s) and the boot script's loops start the new ones. The boot script that runs keeps its old version until the next start. `install.sh --uninstall` refuses on ReToon, and so does `install.sh` from a PC against a ReToon Toon.

**Uninstall** (original software) removes the boot script from `toon-os/bootscripts/`, `freetoon-retoon/` and `freetoon_zwave`; ReToon then starts its own UI. The driver's store (`freetoon_zwave.cfg`) and the history stay, like other data. For plain ReToon without uninstalling: `chmod -x /mnt/data/toon-os/bootscripts/99-freetoon.sh`.

**Release recipe:** besides the usual assets, `freetoon_zwave` and `freetoon_zwave-toon1` (`make -C freetoon_zwave TARGET=toon2` / `TARGET=toon1`, from the release commit; both do the ABI check), in `SHA256SUMS`. The two scripts come from `scripts/retoon/` at the release tag, like the other helpers. A release without the driver assets still updates `toonui`; the driver then keeps its old version.

---

## 1. Decision

We agreed with Igor not to go ahead. The two projects aim at different users:

- **ReToon** is a display and thermostat for Home Assistant. It keeps its data partition read-only on purpose, and leaves energy history, Z-Wave devices and so on to Home Assistant.
- **FreeToon** users usually have no Home Assistant. FreeToon must keep its own settings, statistics, Z-Wave devices and meter-adapter history on the Toon.

FreeToon on ReToon would therefore need two things that go against ReToon's design:

- a writable `/mnt/data` while FreeToon runs;
- the original Eneco programs (`hcb_rrd`, `hdrv_zwave` and others) running next to ReToon.

What a user would gain is small. The only new function would be ReToon's speaker, and that turned out to be too quiet to be useful (section 6).

---

## 2. What worked

Tested on a Toon 2 (ReToon 1.85 to 1.89) and a Toon 1 (ReToon 1.87):

- **The existing FreeToon binary runs unchanged.** ReToon uses glibc 2.41, and FreeToon's binaries (built for glibc 2.21) load as they are. No separate build was needed.
- **Starting and stopping.** A boot script in `/mnt/data/toon-os/bootscripts/` stopped ReToon's UI and started FreeToon. "Terug naar ReToon" in FreeToon handed the screen back.
- **Start-up picture.** ReToon's logo stayed up until FreeToon's first frame.
- **Time zone.** The local time was correct.
- **Thermostat.** It worked through ReToon's MQTT interface: room temperature, setpoint, presets, program on and off, and lock. Tested live on both Toons.
- **WiFi.** It worked through ReToon's `toon-wifi`.
- **"Naar ReToon".** From FreeToon on the original software, this started ReToon in the same way as ReToon's own app.
- **The original statistics service ran in a chroot** on ReToon's kernel, with the full existing history (section 4).
- **The original Z-Wave driver ran in a chroot** on a Toon 1 (section 4).

## 3. What blocked it

1. **`/mnt/data` is read-only on both Toons.** ReToon's daemons remount it read-write only while they save, then read-only again. When FreeToon made it read-write, a ReToon daemon made it read-only again about 11 seconds later. FreeToon could not save settings, schedules, the waste calendar and so on. Our proposal was a hold file, which ReToon's save routines would respect (section 7.1).
2. **No statistics, Z-Wave or meter adapter without the original programs.** ReToon has no equivalent of `hcb_rrd` (history), `hdrv_zwave` (plugs, switches, meter adapter) or `happ_pwrusage`. Rebuilding them in FreeToon is a lot of work. It would also make going back to the original software harder without losing data.

---

## 4. Facts measured on the Toons

### 4.1 System

| | Toon 2 | Toon 1 |
|---|---|---|
| ReToon | 1.85 to 1.89 | 1.87 |
| Kernel | 6.6.23 | 6.12.73 (armv5te) |
| C library | glibc 2.41, `/lib/ld-linux-armhf.so.3` | glibc 2.41, `/lib/ld-linux.so.3` |
| Touchscreen | `/dev/input/event0` (Solomon SSD2543); stock: `event1` | `/dev/input/event0` (TSC2007) |
| Display | 1024×600, 32 bpp | 800×480, 16 bpp |
| Memory | 500 MB, about 430 MB free | 123 MB, about 90 MB available |
| Original software | Intact on p2 (ext3); ReToon does not mount it | Read-only at `/mnt/ubi` (same UBI volume as `/mnt/data`) |
| `/mnt/data` | p4 ext4, the same partition as stock, **read-only** | `ubi0:rootfs`, **read-only** (ReToon's docs say read-write; outdated) |
| ReToon itself | `/mnt/data/toon-os/rootfs.squashfs`, overlay root in RAM | The same; about 12.7 MB free left on the volume |

### 4.2 Ports and start-up

- **Ports:**
  - `127.0.0.1:1883`: mosquitto, no password;
  - `80`/`443`: ReToon's web server, user `admin`, password in `/run/toon/web-users`;
  - `22`: dropbear, root/toon;
  - `6638`;
  - `6639`: `toon-zwaved`.
- **Start hook:** `/etc/init.d/S90toon-bootscripts` runs every executable in `/mnt/data/toon-os/bootscripts/` once, after the network. A script that exits is not restarted.
- **Start-up picture:** `S50toon-ui stop` starts `toon-splash --stop`. When it gets SIGTERM it fills its bar and draws the picture again. So it must be ended right before FreeToon's first frame (`killall toon-splash`, then wait until it is gone), not while FreeToon starts.
- **Time zone:** ReToon keeps the clock in UTC. Programs get the time zone from `/etc/profile.d/timezone.sh` (`export TZ="CET-1CEST,M3.5.0,M10.5.0/3"`), which a boot script must source.
- **Restart:** a restart returns the Toon to the original software, unless "Altijd ReToon starten" is set in ReToon.
- **Original software → ReToon, as ReToon's app does it:**
  1. write `toon1` or `toon2` to `/tmp/retoon.board`;
  2. write `install` to `/tmp/retoon.request`;
  3. write `external-retoon` to `/tmp/tsc.command`.

  tsc then runs `/qmf/qml/apps/retoon/retoon.sh`, which reports progress as JSON in `/tmp/retoon.status`.

### 4.3 MQTT interface (127.0.0.1:1883)

- **`retoon/boiler`** (retained JSON):
  - `target`, `preset`, `hold` (0/1/2), `program`, `program_enabled`;
  - `heat`, `hw_active`, `mode`, `ot`, `link` ("ok" or "down"), `flow`;
  - `next` ("HH:MM preset"), `room`, `preheat`, `eff_target`.
  - OpenTherm values only as raw `id<N>` entries, "type hex", f8.8: `id17` modulation, `id25` flow, `id28` return, `id18` water pressure.
- **`retoon/climate`** (retained JSON): `temperature`, `humidity` (Toon 2 only), `illuminance`, `temp_offset`.
- **`retoon/boiler/set`** (commands, one per line, not retained):
  - `target 20.5`;
  - `preset comfort|home|sleep|away [lock]`;
  - `program on|off|resume`;
  - `hold lock`;
  - `hvac heat|off`;
  - `mode ot|onoff`;
  - `max_flow`, `hot_water`, `hot_water_keep_warm`.
  - A temporary setpoint while locked: `program resume`, then `target X`, then `hold lock`.
- **Preset temperatures and the weekly program** are not on MQTT. They are in `/mnt/data/toon-os/config/thermostat.json`, owned by `toon-boilerd`.
- **Other topics:** `retoon/display` {on, brightness}, `retoon/m4`, `retoon/motion`, `retoon/voc`, `retoon/zwave`, `retoon/meter` (`n<node>_<what>=value`, only while `toon-zwaved` runs), `retoon/meters`, `retoon/status`.

### 4.4 WiFi

`/usr/bin/toon-wifi scan|link|connect SSID [PASS]`. It remounts `/mnt/data` itself, and has no disconnect.

### 4.5 Original programs in a chroot (tested, undone afterwards)

**Statistics (Toon 2):**
1. Mount p2 read-only.
2. Bind-mount `/proc`, `/sys`, `/dev`, `/dev/pts` and `/mnt/data`, and put RAM filesystems on `run` and `var/volatile`.
3. Start each program with `chroot <p2> /etc/init.d/HCBv2 inittabwrap hcb_comm|hcb_config|hcb_rrd`.

Result: `hcb_rrd` returned the existing history (1,591 daily values since June 2022). Two catches:
- **`hcb_rrd` crashes when its data folder is read-only.** The test used a RAM copy bind-mounted over `/mnt/data/qmf/var/hcb_rrd`.
- **The original lighttpd ignores `-f` and also binds port 80.** A copy of its config with `server.port` moved, bind-mounted over the original, fixes that; `:10080/hcb_rrd` then works.

**Z-Wave (Toon 1):** the original `hdrv_zwave` found the chip on `/dev/ttymxc2` (the boiler is on `ttymxc1`), with HomeID, SIS and firmware 3.67, and initialised fully. FreeToon's BoxTalk connected. It needs `toon-zwaved` off (ReToon's Z-Wave switch off, the default) and a writable `qmf/var/hdrv_zwave`.

**Memory per program on a Toon 1:**

| Program | Memory |
|---|---|
| `hcb_comm` | 2.1 MB |
| `hcb_config` | 3.7 MB |
| `hdrv_zwave` | 2.3 MB |
| `hcb_rrd` + lighttpd | about 4 MB (estimated) |

### 4.6 Z-Wave in ReToon

ReToon does not control Z-Wave devices itself. `toon-zwaved` is a raw Serial API passthrough on TCP 6639 (one client) for Z-Wave JS, for example in Home Assistant. It is off by default. It publishes meter-adapter readings on `retoon/meter` only while it runs.

How it is switched (measured on .16, ReToon 1.103, 2026-12-09):
- `/etc/init.d/S61toon-zwaved` starts it only when `/mnt/data/toon-os/config/zwave.conf` has `mode=remote` or `mode=local` (the Z-Wave switch in ReToon's web interface). Without that file it stays off and publishes `state=off` with `toon-bus put zwave`.
- Port: `/dev/ttymxc1` on a Toon 2, `/dev/ttymxc2` when `/proc/device-tree/model` contains "Toon 1". On a Toon 2 `toon-boilerd` has `/dev/ttymxc0`.
- It runs under `start-stop-daemon` with the pidfile `/var/run/toon-zwaved.pid`.
- At install ReToon copies the original software's Z-Wave keys (S0/S2, `/qmf/var/hdrv_zwave/s2keystore.xml`) to `/mnt/data/toon-os/config/zwave-keys.xml`, for Z-Wave JS.

**FreeToon on ReToon (2026-12-09):** FreeToon drives the chip with its own driver, `freetoon_zwave` (no Eneco software). The boot script `99-freetoon.sh`:
- starts it as `freetoon_zwave --driver --api --meter-adapter auto --import -d <port>` in a respawn loop, before FreeToon;
- stops `toon-zwaved` first if it runs, with `S61toon-zwaved stop`. ReToon's setting is not changed, and it is never killed. If it does not stop, FreeToon's driver is not started;
- on "Terug naar ReToon" stops the driver (SIGTERM) and starts `toon-zwaved` again if it had stopped it;
- leaves Z-Wave to ReToon when `/mnt/data/freetoon_zwave_off` exists.

The chip keeps the network (HomeID, nodes), so the meter adapter and plugs carry over. Names and which node is the meter adapter are imported once from the original software's `config_hdrv_zwave.xml` and `config_happ_smartplug.xml` (readable in `/mnt/data/qmf/config`) and FreeToon's `toonui_zwave_names.cfg`. See `freetoon_zwave/README.md`.

---

## 5. What was built (and removed again)

| Commit | What |
|---|---|
| `f604f01` | Strategy document with the Phase 0 results |
| `09687be` | Platform switch (`platform_is_retoon()`: `/etc/retoon-version`, sim `SIM_RETOON=1`), touchscreen by name, boot script `scripts/retoon/99-freetoon.sh`, ReToon guards in the settings screens |
| `5e2e258` | "Naar ReToon..." on the original software (through ReToon's app), quieter BoxTalk retry |
| `44d5aa2`, `5ac1c6b` | Boot script: end the splash after stopping ReToon's UI; load the time zone |
| `3a0fcb7` | `retoon_bridge.c`: the thermostat over MQTT (BACKLOG #116) |
| `53877b9` | From ReToon's logo straight to FreeToon's home screen (no framebuffer clear, splash ended right before the first frame) |
| `e87dee5` | `retoon_wifi.c`: WiFi through `toon-wifi`, answered in `hcb_netcon`'s XML |
| `fa65332` | Strategy document: Toon 1 Phase 0 and smoke test |

The removal commit follows the tag `retoon-experiment`. These improvements came out of the work and were **kept**, because they help on the original software too:
- the touchscreen is found by name (`platform_touch_device()` in `platform.c`);
- BoxTalk retries every 2 s for the first minute, then every 30 s, and logs only once per 20 attempts;
- a failing waste-calendar fetch backs off from 10 s to 30 min;
- the larger touch area for "Bediening aan" on the Z-Wave screen.

The Phase 2 chroot script was never committed; it is in the appendix.

## 6. Sound

The speaker only works with ReToon's kernel; the original kernel has no sound driver on either Toon.

- **Command on both Toons:** `toon-sound [-v 0..100] play FILE.wav | tone HZ MS | beep | test`.
  - Plays PCM WAV only, 8 or 16 bit.
  - Uses a lock file, `/run/toon/sound.lock`.
  - Reads its volume from `/mnt/data/toon-os/config/sound.conf`.
  - Hangs when run over ssh without arguments, so always wrap it in `timeout`.
- **Toon 1:** an ALSA card (TLV320AIC3111 class-D output, set up by `S03toon-audio`; `aplay -D hw:0,0`). The test Toon 1 has no speaker fitted.
- **Toon 2:** no ALSA card. A small buzzer on the board is driven by the Cortex-M4 co-processor (`toon-m4d`, firmware 2.4 or later).
- **Result on a Toon 2, at volume 100:** beeps and a chime sounded clear but faint. Speech was not understandable. With any noise in the room you cannot hear it. Not useful in practice.

---

## 7. If we ever pick this up again

### 7.1 Restoring the code

```sh
git log --oneline retoon-experiment..main     # the removal commit is the first one
git revert <removal commit>                    # brings back all of section 5
```

Then also:
- install `scripts/retoon/99-freetoon.sh` as `/mnt/data/toon-os/bootscripts/99-freetoon.sh` (executable);
- use the chroot script in the appendix for the statistics.

Check first whether ReToon's MQTT topics, `toon-wifi` and the start-up picture still behave as in section 4.

### 7.2 What ReToon would need to offer

- **A writable `/mnt/data` while an add-on runs.** Our proposal: the boot script makes `/mnt/data` read-write and creates `/run/toon/data-rw.hold`. ReToon's save routines skip their final `remount,ro` while that file exists:

  ```sh
  [ -e /run/toon/data-rw.hold ] || mount -o remount,ro /mnt/data
  ```

  "Terug naar ReToon" removes the file and makes `/mnt/data` read-only again. The file lives in `/run` (RAM), so after a restart ReToon always starts read-only. Without FreeToon nothing changes.
- **Acceptance of the original programs in a chroot:**
  - which programs: `hcb_comm`, `hcb_config`, `hcb_rrd` + lighttpd, `hdrv_zwave`, maybe `happ_pwrusage`;
  - ports: only `127.0.0.1:1337` and `:10080`; lighttpd moved off port 80;
  - Z-Wave: one owner, decided by ReToon's Z-Wave switch.
- **A stable `retoon/*` interface,** and a way for an add-on to change the weekly program.

### 7.3 Option not tried: the original software on ReToon's kernel

Idea (2026-12-01): boot ReToon's kernel but run the whole original Eneco suite plus FreeToon on it, without ReToon's own programs. That would give the newer kernel with Bluetooth, Zigbee/Thread (Toon 2: the gp711 radio) and the speaker.

- **Known:** original programs and FreeToon run on that kernel (section 4.5).
- **Unknown:**
  - whether the original `hdrv_sensory` works with ReToon's M4 firmware. This is the Toon 2's room temperature, humidity and light, so it is a blocker if it fails;
  - whether `happ_thermstat` drives the boiler on that kernel;
  - whether `hcb_netcon` works with ReToon's WiFi driver (brcmfmac);
  - how to boot ReToon's kernel with the original root filesystem. This is ReToon's boot chain, so it would need Igor's cooperation.
- **Cheap first test:** on a Toon 2 under ReToon, stop ReToon's daemons and run the full original suite in a chroot. Include `happ_thermstat` on the boiler port and `hdrv_sensory`.
- **Gain:** small, unless FreeToon also gets Bluetooth or Zigbee support, which is a large project of its own. The speaker is too quiet (section 6).

---

## Appendix: Phase 2 chroot script (never committed)

The script below was used for Phase 2 on a Toon 2. It was installed as `/mnt/data/freetoon-stock-chroot.sh`; the boot script started and stopped it. It still has its original comment, which points to the replaced strategy document.

```sh
#!/bin/sh
# FreeToon on ReToon OS - the stock statistics stack in a chroot
# (docs/RE-FREETOON_STRATEGY.md, section 2.1, Phase 2).
#
#   freetoon-stock-chroot.sh start | stop | sync | status
#
# Installed as /mnt/data/freetoon-stock-chroot.sh; 99-freetoon.sh starts it
# before FreeToon and stops it on "Terug naar ReToon".
#
# Runs hcb_comm (BoxTalk :1337), hcb_config, hcb_rrd and the stock lighttpd
# (:10080 /hcb_rrd) from the original software's root filesystem (Toon 2:
# /dev/mmcblk3p2, mounted read-only) on ReToon's kernel. Nothing of the stock
# software is copied or changed; it runs from the Toon's own partition.
#
# hcb_rrd needs a writable data folder (it crashes on a read-only one), and
# ReToon keeps /mnt/data read-only. So hcb_rrd works on a copy in RAM, which
# is saved back to /mnt/data/qmf/var/hcb_rrd every hour, on "sync", and on
# stop / shutdown (only changed files; each via a temporary file and a
# rename; /mnt/data remounted read-write just for that, as ReToon's own
# daemons do). A power cut loses at most an hour of statistics.
#
# Stock lighttpd also listens on :80, which ReToon's web server has: it gets
# a copy of its config with the main port moved to 10079 (:10080 stays).

DISK=/dev/mmcblk3p2
R=/run/freetoon-stock                 # the stock root filesystem
RRD=/mnt/data/qmf/var/hcb_rrd         # statistics on the data partition
RAM=/run/freetoon-rrd                 # hcb_rrd's working copy
LCONF=/run/freetoon-stock-lighttpd.conf
PIDF=/run/freetoon-stock.pid          # the supervisor
LOG=/var/volatile/tmp/freetoon-stock.log
DAEMONS="hcb_comm hcb_config hcb_rrd lighttpd"
SYNC_EVERY=3600

log() { echo "$(date '+%Y-%m-%d %H:%M:%S') [stock] $*" >> "$LOG"; }

running() {      # running <daemon>
    case "$1" in
        lighttpd) ps w | grep -v grep | grep -q "/qmf/etc/lighttpd/lighttpd.conf" ;;
        *)        ps w | grep -v grep | grep -q "{$1}" ;;
    esac
}

pids_of() {      # pids_of <daemon>
    case "$1" in
        lighttpd) ps w | grep -v grep | grep "/qmf/etc/lighttpd/lighttpd.conf" | awk '{print $1}' ;;
        *)        ps w | grep -v grep | grep "{$1}" | awk '{print $1}' ;;
    esac
}

start_daemon() {
    log "starting $1"
    chroot "$R" /etc/init.d/HCBv2 inittabwrap "$1" > /dev/null 2>&1 < /dev/null &
}

# Save the RAM copy to the data partition: changed files only, each through
# a .tmp file and a rename, so a power cut never leaves a half file.
sync_rrd() {
    [ -d "$RAM" ] || return 0
    changed=""
    for f in "$RAM"/*; do
        [ -f "$f" ] || continue
        cmp -s "$f" "$RRD/$(basename "$f")" || changed="$changed $f"
    done
    [ -n "$changed" ] || return 0
    was_ro=0
    grep -q " /mnt/data [^ ]* ro[, ]" /proc/mounts && was_ro=1
    [ $was_ro = 1 ] && { mount -o remount,rw /mnt/data || { log "sync: /mnt/data not writable"; return 1; }; }
    n=0; bad=0
    for f in $changed; do
        b=$(basename "$f")
        if cp -p "$f" "$RRD/$b.tmp" && mv -f "$RRD/$b.tmp" "$RRD/$b"; then n=$((n + 1)); else bad=$((bad + 1)); rm -f "$RRD/$b.tmp"; fi
    done
    sync
    [ $was_ro = 1 ] && mount -o remount,ro /mnt/data 2>/dev/null
    if [ $bad = 0 ]; then log "sync: $n file(s) saved"; else log "sync: $n file(s) saved, $bad failed"; fi
    [ $bad = 0 ]
}

supervise() {
    trap 'log "supervisor: stopping (final save)"; sync_rrd; exit 0' TERM INT
    t=0
    while :; do
        sleep 30 & wait $!
        for d in $DAEMONS; do running "$d" || start_daemon "$d"; done
        t=$((t + 30))
        if [ $t -ge $SYNC_EVERY ]; then t=0; sync_rrd; fi
    done
}

do_start() {
    [ -e /etc/retoon-version ] || { echo "not ReToon"; exit 0; }
    [ -b "$DISK" ] || { echo "no $DISK (Toon 1 not supported yet)"; exit 0; }
    if [ -f "$PIDF" ] && kill -0 "$(cat "$PIDF")" 2>/dev/null; then echo "already running"; exit 0; fi
    mkdir -p /var/volatile/tmp "$R" "$RAM"

    grep -q " $R " /proc/mounts || mount -o ro,noload "$DISK" "$R" 2>/dev/null || mount -o ro "$DISK" "$R" || { log "cannot mount $DISK"; exit 1; }
    [ -x "$R/HCBv2/sbin/hcb_rrd" ] || { log "no stock software on $DISK"; umount "$R"; exit 1; }
    for m in proc sys dev; do grep -q " $R/$m " /proc/mounts || mount --bind /$m "$R/$m"; done
    grep -q " $R/dev/pts " /proc/mounts || mount --bind /dev/pts "$R/dev/pts"
    grep -q " $R/mnt/data " /proc/mounts || mount --bind /mnt/data "$R/mnt/data"
    grep -q " $R/run " /proc/mounts || mount -t tmpfs tmpfs "$R/run"
    grep -q " $R/var/volatile " /proc/mounts || mount -t tmpfs tmpfs "$R/var/volatile"
    mkdir -p "$R/var/volatile/tmp" "$R/var/volatile/log" "$R/run/lock"

    # hcb_rrd's working copy in RAM, in place of its folder
    if ! grep -q " $R$RRD " /proc/mounts; then
        cp -a "$RRD/." "$RAM/" && mount --bind "$RAM" "$R$RRD" || { log "cannot set up the RAM copy"; exit 1; }
    fi
    # lighttpd: main port off :80 (ReToon's web server), :10080 unchanged
    if ! grep -q " $R/qmf/etc/lighttpd/lighttpd.conf " /proc/mounts; then
        sed 's/^server.port *= *80$/server.port = 10079/' "$R/qmf/etc/lighttpd/lighttpd.conf" > "$LCONF"
        mount --bind "$LCONF" "$R/qmf/etc/lighttpd/lighttpd.conf"
    fi

    for d in $DAEMONS; do
        running "$d" || { start_daemon "$d"; sleep 3; }
    done
    supervise > /dev/null 2>&1 < /dev/null &
    echo $! > "$PIDF"
    log "started (data $(du -s "$RAM" | cut -f1) KB in RAM)"
}

do_stop() {
    if [ -f "$PIDF" ]; then
        kill "$(cat "$PIDF")" 2>/dev/null          # the supervisor saves once more
        for i in 1 2 3 4 5 6 7 8 9 10; do kill -0 "$(cat "$PIDF")" 2>/dev/null || break; sleep 1; done
        rm -f "$PIDF"
    fi
    # hcb_rrd last-but-one: on SIGTERM it writes its state (.dat) first
    for d in lighttpd hcb_rrd hcb_config hcb_comm; do
        p=$(pids_of "$d"); [ -n "$p" ] && kill $p 2>/dev/null
        for i in 1 2 3 4 5; do running "$d" || break; sleep 1; done
        p=$(pids_of "$d"); [ -n "$p" ] && kill -9 $p 2>/dev/null
    done
    sync_rrd
    for m in "$R/qmf/etc/lighttpd/lighttpd.conf" "$R$RRD" "$R/mnt/data" "$R/var/volatile" "$R/run" "$R/dev/pts" "$R/dev" "$R/sys" "$R/proc" "$R"; do
        grep -q " $m " /proc/mounts && umount "$m" 2>/dev/null
    done
    rm -rf "$RAM" "$LCONF"
    log "stopped"
}

case "$1" in
    start)  do_start ;;
    stop)   do_stop ;;
    sync)   sync_rrd ;;
    status) for d in $DAEMONS; do printf '%-10s %s\n' "$d" "$(running "$d" && echo running || echo stopped)"; done
            grep -q " $R " /proc/mounts && echo "chroot mounted at $R" ;;
    *)      echo "usage: $0 start|stop|sync|status"; exit 1 ;;
esac
```
