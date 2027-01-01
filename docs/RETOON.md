# FreeToon on ReToon OS: what we tried, and why we stopped

**Status: stopped (2026-12-01).** FreeToon does not run on ReToon OS. The code was removed after the git tag **`retoon-experiment`**, which marks the last commit with everything in place. This document keeps what we learned, so the work can be picked up again.

[ReToon](https://github.com/ToonSoftwareCollective/ReToon) is a replacement operating system for the Toon 1 and Toon 2 by Igor (ToonSoftwareCollective). It is a smart display and thermostat for Home Assistant.

**Update 2026-12-09:** picked up again as backlog #121 (FreeToon on ReToon without Eneco software, docs/ENECO-INVENTORY.md). It works on both Toons; release 1.0.33 has it, dormant. The first sections describe how it is installed and what must be done before it is released for everyone; user documentation (Dutch) is in [HANDLEIDING-RETOON.md](HANDLEIDING-RETOON.md). From section 1 on, this document is the history of the first attempt.

---

## Installing FreeToon for ReToon

**Beta for everyone (2026-12-17, for 1.0.38):** on the original software Instellingen > UI-modus has **Naar FreeToon op ReToon...** for every user; the switch file `/mnt/data/freetoon_retoon_enable` and the ReToon app from the ToonStore are no longer needed. The button opens an information screen (beta; Toon 2: speaker and Bluetooth; Toon 1: about 15% less CPU; heating off after the install; ReToon's own thermostat learns; what is not on ReToon), then **ReToon installeren?**. A client Toon stays a client: the opt-in file is written before the switch (decision C1, option 2, from 1.0.40).

**The installer:** `freetoon-retoon.sh install-retoon toon1|toon2`, started by FreeToon in the background after `place --enable`. It downloads ReToon's own installer (`retoon.sh`, `thermostat.awk`, `images.url`) from `raw.githubusercontent.com/ToonSoftwareCollective/ReToon/<RT_TAG>/` into `/var/volatile/tmp/freetoon-retoon-app`, checks each against the SHA-256 in the helper, and execs `retoon.sh install`. That is the same script the ReToon app runs through tsc; it writes `/tmp/retoon.status`, which FreeToon's dialog polls (the helper writes its own first step and its errors in the same format). Pinned to 1.0.19 (7da3e09). **A new ReToon installer release:** set `RT_TAG` and the three checksums in `scripts/retoon/freetoon-retoon.sh`, test on both Toons, release FreeToon. Log: `/var/volatile/tmp/toonui_retoon.log`.

**Back to a ReToon that is here already (#179, 1.0.54):** `freetoon-retoon.sh start-retoon toon1|toon2` restarts into it and downloads or updates nothing. It runs the same pinned `retoon.sh install`, without `images.url` and with a `files-<board>.sha256` made from the files on the Toon (Toon 2: `rootfs.squashfs`, `boot.scr` and the three files on p3; Toon 1: `rootfs.squashfs`, `uImage-toon1-flash`). `retoon.sh` then finds everything in place and only does what starts ReToon (`boot.scr` on p1, or the kernel partition when needed and the U-Boot settings), so the boot parts are still written by ReToon's own script. The installer files are kept in `/mnt/data/freetoon-retoon/installer/` (SHA-256 checked at every use), so the next start works without internet. FreeToon offers it when `platform_retoon_present()`; "Bijwerken en starten" is `install-retoon`. Test: `make test-retoon-start`.

**The ReToon period back into hcb_rrd (2026-12-17):** hcb_rrd does not run on ReToon, so the Eneco interface (qt-gui) would miss that period. On ReToon the own store writes `freetoon_hist/retoon_pending` ("start <time> tries 0") once, at its first feed; the start is the moment the Toon started up on ReToon (`/proc/uptime`), so a Toon that was on ReToon before this FreeToon version is covered from its current ReToon run on (earlier runs, with 'Always start ReToon', are not). Back on the original software, after the import at start, `writeback_retoon()` (hist_shadow.c) writes every value the own store has from that start until this boot into hcb_rrd (`setRrdData`, overwriting), all series and plug counters, every archive both have; empty bins are skipped, archives hcb_rrd lacks are skipped. hcb_rrd not answering: retried at the next start, at most 5 times. Log lines `[hist-wb]`. Host test: `tests/hist_own_test.c`.

**Checked afterwards (2027-01-01, #183):** on the first real Toon that came back (17 to 31 December) the gas per day had the old reading for every day, the rest was right. So the file stays, as "start S tries T end E wrote W checks C", and 1, 3, 6, 12 and 24 hours after the write-back the hours and days of the meters and plugs are compared with the own store; what differs is written again. After the last check the file goes. Back on ReToon before that: the end goes, and the whole period is written back the next time. To write a period back again: on ReToon, or just before a restart on the original software, put `start <unix time> tries 0` in `freetoon_hist/retoon_pending`.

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
3. **"Naar FreeToon op ReToon"** (Instellingen > UI-modus): after `hist_ready_for_retoon()`, and right before `install-retoon` starts, `place --enable` (creates the folder; switches a disabled boot script on). If that fails, or `/mnt/data/freetoon_zwave` is missing, ReToon is not started and the dialog says to update FreeToon first.
4. `install.sh` on ReToon (the self-update).

**Why before the hand-over works:** the ReToon app's `retoon.sh` (ToonSoftwareCollective/ReToon, read 2026-12-09) writes only `toon-os/rootfs.squashfs`, `boot.scr`, `uImage-toon1-flash` / `vendor-uImage` (Toon 1), `config/` (WiFi, thermostat, Z-Wave keys), `firmware/` and a temporary `download/`. It never creates, empties or removes `toon-os/bootscripts/`. A fresh ReToon has no such folder (seen on .24), so FreeToon creates it. Assumption, to confirm with Igor: ReToon's own updates leave `bootscripts/` alone as well.

**Self-update on ReToon:** the update window and the nightly auto-update run the release's `install.sh` as on the original software. It recognises ReToon (`/etc/retoon-version`; Toon 1 by "Toon 1" in `/proc/device-tree/model`, else `uname -m` armv5), downloads into RAM (`/var/volatile/tmp`), remounts `/mnt/data` read-write when needed and replaces every FreeToon file in `/mnt/data` atomically, including the original software's helpers there (plain files that only the original software runs; they must match the new `toonui`, which the original software would otherwise not offer to update). Nothing outside `/mnt/data` is touched: no inittab, `/qmf`, firewall, tsc, OT bridge or qt-gui, and no `ui_choice` / `toonui.cfg` seeding. Then it places the boot script, stops `freetoon_zwave` and `toonui` with SIGTERM (FreeToon writes its history store first; SIGKILL after 10 s) and the boot script's loops start the new ones. The boot script that runs keeps its old version until the next start. `install.sh --uninstall` refuses on ReToon, and so does `install.sh` from a PC against a ReToon Toon.

**Uninstall** (original software) removes the boot script from `toon-os/bootscripts/`, `freetoon-retoon/` and `freetoon_zwave`; ReToon then starts its own UI. The driver's store (`freetoon_zwave.cfg`) and the history stay, like other data. For plain ReToon without uninstalling: `chmod -x /mnt/data/toon-os/bootscripts/99-freetoon.sh`.

**Release recipe:** besides the usual assets, `freetoon_zwave` and `freetoon_zwave-toon1` (`make -C freetoon_zwave TARGET=toon2` / `TARGET=toon1`, from the release commit; both do the ABI check), in `SHA256SUMS`. The two scripts come from `scripts/retoon/` at the release tag, like the other helpers. A release without the driver assets still updates `toonui`; the driver then keeps its old version.

---

## Checklist: releasing FreeToon on ReToon for everyone

Prepared 2026-12-10, after 1.0.33 (the first release with the driver assets; "Naar ReToon" dormant). Everything below must be ticked, or consciously decided, before the dormant switch goes. Test Toons: .16 (Toon 2), .24 (Toon 1).

### A. Answers from Igor (ReToon)

- [ ] **`/mnt/data` writable while FreeToon runs.** Today the boot script remounts it read-write at start, and (boot script v2) a watcher makes it writable again every 20 s, skipping while `/run/toon/update.lock` exists. On .24 (Toon 1) `toon-boilerd` made it read-only once, after saving at start; in 10 h overnight the watcher never had to act. Needed: his OK for this, or the mechanism he prefers (the hold file `/run/toon/data-rw.hold` of section 7.2, or a save helper). Any change means a new boot script version (4 or later; 3 is the header comment fix).
- [ ] **The boot script hook.** That `toon-os/bootscripts/` with `S90toon-bootscripts` is a supported way to start FreeToon; that ReToon's own updates leave the folder alone; that S90 skips a non-executable file (our "off" switch is `chmod -x`). If he splits ReToon OS and ReToon UI: how an add-on takes the screen (today the boot script calls `S50toon-ui stop` / `start`).
- [ ] **Heating off after the install.** ReToon's README: "the heating itself stays off until you switch it on". Does that hold in 1.103, also when the ReToon app runs again on a Toon that ran ReToon before? See C. (ReToon's source, toon-boilerd.c: "A new unit starts with the thermostat off; after that it comes back the way it was left", kept in `config/thermostat.state`.) Less urgent now: FreeToon warns either way (C).
- [ ] **Leaving ReToon for good.** Is there a supported way to remove ReToon (Toon 1: the kernel partition, about 15 MB in `toon-os/`)? The user documentation now only says "restart, and switch off Always start ReToon".

### B. Tests on both Toons, with the release candidate

| Test | Toon 2 (.16) | Toon 1 (.24) |
|---|---|---|
| "Naar ReToon" from the button, end to end (history check, boot script, app download, restart, FreeToon up) | [ ] (switched by hand so far) | [x] 2026-12-09 |
| The same with a large history (a copy of .18's, about 690,000 values): import time, space used, the "probeer het opnieuw" messages | [ ] | [ ] |
| Too little space on a Toon 1: what the ReToon app reports, and that FreeToon's dialog shows it | n/a | [ ] |
| Thermostat with a **real boiler**: setpoint, presets, program, pre-heat, the boiler really heats. ReToon itself has been heating homes on many Toons for a while (user, 2026-12-17; its README's "not yet tested with a real boiler" is outdated); this row is about FreeToon driving it | [ ] | [ ] |
| Meter adapter: live readings into the Stats screen on ReToon (.16 has no meter source; .24's v2 sends no readings) | [ ] | [ ] |
| Meter adapter settings on the own driver (device test: the driver's steps and rollback; .24's adapter still has P0 = 1 / gas 108 from the 12-09 capture) | [ ] | [ ] |
| Plugs on/off, include and exclude on the own driver | [x] on/off 2026-12-09 | [ ] |
| "Terug naar ReToon", then restart: original software with FreeToon, hdrv_zwave, statistics | [ ] | [ ] |
| Back to ReToon a second time (does the app overwrite ReToon's program and presets with the original software's?) | [ ] | [ ] |
| "Always start ReToon" on: a restart comes back in FreeToon on ReToon | [ ] | [ ] |
| Self-update on ReToon (install.sh's ReToon branch) | [ ] | [x] 2026-12-10 |
| A release that raises the boot script version: placed by the update, active after the next start | [ ] | [ ] |
| 24 h soak: CPU, memory, number of re-remounts, history writes | [ ] | [ ] |
| Sim renders of the new dialog texts (F), Toon 1 and Toon 2 sizes | [ ] | [ ] |

### C. Decisions

- [x] **Client mode on ReToon.** Done 2026-12-17 (for 1.0.40), option 2: client mode on ReToon tested on .16 (client of .18) with the opt-in file and works. Now switching client mode on in FreeToon on ReToon (Clientmodus, /client, /api/settings) creates `/mnt/data/freetoon_retoon_client`, off removes it (`platform_retoon_client_set`), and "Naar FreeToon op ReToon" writes it for a client before the switch instead of refusing. (Earlier the same day, option 1 had been chosen: refuse.) Before: opt-in with `/mnt/data/freetoon_retoon_client`; without it a client Toon becomes its own thermostat on ReToon (`hist_ready_for_retoon()` lets a client through). Options: (1) refuse "Naar ReToon" while `settings.client_mode` is on, with a message; (2) create the flag file during "Naar ReToon" when `client_mode` is on, so a client stays a client; (3) keep it as it is (the user documentation says "not yet" for a second Toon). Option 2 needs a device test with a client on ReToon, and a ReToon master with a stock client is not device-tested either.
- [ ] **`boiler_remote` ("Ketel via Toon") on ReToon.** Hidden today (needs happ_thermstat on :80). Release without it (documented) or port it.
- [x] **Heating off after the install** (A). Done (branch wt-retoon-hvac, 2026-12-10): `retoon_bridge.c` reads `hvac` (and `season`) from `retoon/boiler`. While it is `off`, the classic heater tile, the round thermostat tile, the classic Toon home and the thermostat screen show a red "Verwarming staat uit in ReToon" with "Verwarming aanzetten" (confirm dialog, PIN gate, then `@freetoon hvac heat` on `retoon/boiler/set`); Instellingen > Verwarming has a "Verwarming (ReToon)" switch (also with a confirm dialog). Not in client mode (the master decides). `/api/state` carries `rt_hvac`, `rt_season`, `rt_heating_off`; the remote page shows the warning with a button (`POST /api/hvac {"on":1}`). Device test on .16 / .24 still open (B).
- [x] **Statistics after going back to the original software.** The period on ReToon is only in FreeToon's own store; FreeToon on the original software reads hcb_rrd unless `freetoon_hist/read_own` exists, so that period shows empty there. Proposal: write `read_own` when "Naar ReToon" passes `hist_ready_for_retoon()` (every series is imported by then, and the store keeps being fed on the original software). Then update section 5 of the user documentation. Done (branch wt-retoon-hvac): `hist_ready_for_retoon()` writes `read_own` when it passes; section 5 updated. Device test (B: "Terug naar ReToon, then restart") still open.
- [ ] **Marketplace apps that publish over BoxTalk** (`tile_slots.c`) show nothing on ReToon. Fix, or name them in the documentation.
- [ ] **ToonStore app FreeToon:** its uninstall (`freetoon.sh`, step 7) should also remove the ReToon pieces, as `install.sh --uninstall` does.
- [ ] **Burner minutes** have no series on ReToon. Accept (documented) or add one later.
- [ ] **ReToon's own automatic update** (`toon-autoupdate`, `config/update.conf` "auto=": hourly / nightly ~3:00 / weekly; off by default, no file on .16 2026-12-10). Its 30-second countdown before the restart (with "restart now" / "cancel") and the banner afterwards are shown by ReToon's own screen (toon-ui), which is stopped while FreeToon runs: with auto-update on, a FreeToon user gets a restart without warning (FreeToon comes back by itself if the update leaves `toon-os/bootscripts/` alone: question A2). Options: FreeToon shows those messages itself (they come over MQTT, `retoon/notify/set`; check with the ReToon developer which topic and format the countdown uses, and how to cancel), or the user documentation says to leave ReToon's auto-update off. Note: "Naar ReToon" always installs the newest ReToon (the ReToon app fetches `releases/latest` of ReToon-images and compares checksums: a first install, only the changed files, or nothing when it is already the newest; .24 went 1.87 -> 1.103 that way on 2026-12-09).

### D. Update path

- [x] Self-update on ReToon, .24, 2026-12-10.
- [ ] The same on .16 (Toon 2), and the nightly auto-update on one of them.

### E. Rollback

- **A user:** restart the Toon; it comes back on the original software with FreeToon (unless "Always start ReToon" is on: switch it off in ReToon's web interface first). For ReToon without FreeToon: `chmod -x /mnt/data/toon-os/bootscripts/99-freetoon.sh`. Both are in section 5 of the user documentation.
- **The release:** if something serious shows up, the next release puts the check back (the lines in F). Toons already on ReToon keep running FreeToon there until the user restarts; a restart takes them to the original software, so no Toon is stuck on ReToon.
- **In the release notes:** the exact versions tested (FreeToon tag, ReToon version, boot script version).

### F. The code change

**Done 2026-12-17** in a different form: the switch file and the ReToon-app check are gone (`platform_retoon_install_available()`), FreeToon runs ReToon's installer itself, and the button became "Naar FreeToon op ReToon" with an information screen. Kept below as the original plan.

Remove the dormant check (`platform_retoon_app_available()` is the only reader of the switch file):

```diff
--- a/lvgl_ui_recovered/src/platform.c
+++ b/lvgl_ui_recovered/src/platform.c
 int platform_retoon_app_available(void) {
     if (getenv("SIM_RETOON_APP")) return !platform_is_retoon();     /* sim: pretend the app is there */
-    /* Dormant until FreeToon on ReToon is released for everyone: "Naar
-     * ReToon" only shows with the switch file (testers). */
-    if (access(PLATFORM_RETOON_ENABLE, F_OK) != 0) return 0;
     return !platform_is_retoon() && access(PLATFORM_RETOON_APP, R_OK) == 0 &&
            access("/usr/bin/tsc", X_OK) == 0;
 }
--- a/lvgl_ui_recovered/src/platform.h
+++ b/lvgl_ui_recovered/src/platform.h
 #define PLATFORM_RETOON_APP "/qmf/qml/apps/retoon/retoon.sh"
-/* While FreeToon on ReToon is not released for everyone, "Naar ReToon" is
- * offered only when this file exists (testers: touch it, restart the UI). */
-#define PLATFORM_RETOON_ENABLE "/mnt/data/freetoon_retoon_enable"
 #define PLATFORM_RETOON_HELPER "/mnt/data/freetoon-retoon/freetoon-retoon.sh"
```

Testers' leftover `/mnt/data/freetoon_retoon_enable` files do no harm. Also rewrite the "Dormant for now" paragraph at the top of "Installing FreeToon for ReToon".

**The dialog texts** (`screen_settings.c`: `uimode_dialog_open()` and `uimode_yes_to_retoon()`). The flow stays: confirm, history check, `platform_start_retoon()`, the app's progress. Only the texts change; `<N>` is the measured time of a first switch (B). Check that the body still fits the 760 x 380 dialog on a Toon 1; else make it taller.

- Body of "Overschakelen naar ReToon?" (`UIM_TO_RETOON`), three paragraphs:

  > FreeToon gaat verder op ReToon, het open systeem van Igor (ToonSoftwareCollective), zonder Eneco-software: ReToon regelt de ketel, FreeToon de statistieken en Z-Wave. Je geschiedenis gaat mee.
  >
  > De ReToon-app installeert ReToon naast de originele software en herstart de Toon. De eerste keer duurt dat ongeveer `<N>` minuten. Haal in die tijd de stroom er niet af.
  >
  > Terug naar de originele software: herstart de Toon (tenzij 'Always start ReToon' aan staat in ReToon). Meer in de handleiding: FreeToon op ReToon.

  English: "FreeToon carries on on ReToon, the open system by Igor (ToonSoftwareCollective), without Eneco software: ReToon drives the boiler, FreeToon keeps the statistics and Z-Wave. Your history comes along. / The ReToon app installs ReToon next to the original software and restarts the Toon. The first time this takes about `<N>` minutes. Do not unplug the Toon meanwhile. / Back to the original software: restart the Toon (unless 'Always start ReToon' is on in ReToon). More in the manual: FreeToon on ReToon."

- The progress line after "Naar ReToon" (now "ReToon wordt gestart... De Toon herstart vanzelf."):

  > ReToon wordt gestart... De Toon herstart vanzelf. Haal de stroom er niet af.

  English: "Starting ReToon... The Toon restarts by itself. Do not unplug it."

- Body of "Terug naar ReToon?" (`UIM_BACK_TO_RETOON`):

  > FreeToon sluit af en het eigen scherm van ReToon neemt het over. Onder de (i) staan daar het adres en het wachtwoord van de webinterface van ReToon. ReToon blijft de ketel regelen. Terug naar FreeToon: herstart de Toon.

  English: "FreeToon exits and ReToon's own screen takes over. Its (i) shows the address and password of ReToon's web interface. ReToon keeps driving the boiler. Back to FreeToon: restart the Toon."

- ReToon's start-up setting: the code says 'Altijd ReToon starten', ReToon's README 'Always start ReToon' (Settings, System, Starting up). Use the label that ReToon 1.103's web interface really shows, in the code and in HANDLEIDING-RETOON.md.

### G. Documentation at release

- [ ] Link [HANDLEIDING-RETOON.md](HANDLEIDING-RETOON.md) from HANDLEIDING.md: the table of contents, section 1 (after "Terug naar de originele Eneco-interface"), the UI-modus row in section 14 ("FreeToon, de Eneco-interface of ReToon"), and a row in section 15.
- [ ] In HANDLEIDING-RETOON.md: remove the "Nog niet voor iedereen" note and the "nog niet vrijgegeven" answer in the FAQ; fill in the decisions from C.
- [ ] Screenshots for HANDLEIDING-RETOON.md from the sim (`SIM_RETOON=1`, `SIM_RETOON_APP=1`): the UI-modus screen on both systems, and the dialog.
- [ ] Release notes: what it is, credit to Igor and ReToon, the prerequisites, the link to the user documentation.
- [x] `scripts/retoon/99-freetoon.sh`'s header still says deleting the boot script "is not enough: FreeToon on the original software puts it back"; `freetoon-retoon.sh` (`--if-toon-os` never creates one) and this document say deleting does switch it off. Fix the header comment with the next boot script change. Done in boot script version 3 (comment only).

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
  - `hvac heat|off` (the thermostat on / off; `retoon/boiler` then has `"hvac":"heat"` or `"off"`, the only two values toon-boilerd writes; `season` is `heat` or `cool`. Off = no heat request, only frost protection; hot water keeps working. A fresh ReToon starts off. Source: ReToon-images `docs/mqtt.md` and `source/retoon/toon-boiler/src/thermostat.c`);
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
- **Toon 1:** an ALSA card (TLV320AIC3111 class-D output, set up by `S03toon-audio`; `aplay -D hw:0,0`), but no speaker on the board (user, 2026-12-10): FreeToon offers no sound on a Toon 1.
- **Toon 2:** no ALSA card. A small buzzer on the board is driven by the Cortex-M4 co-processor (`toon-m4d`, firmware 2.4 or later).
- **Result on a Toon 2, at volume 100:** beeps and a chime sounded clear but faint. Speech was not understandable. With any noise in the room you cannot hear it. Not useful in practice.

### 6.1 Notification sounds in FreeToon (sound.c)

Short tone sequences, opt-in, for the things a faint buzzer is still good for.

- **Only on ReToon.** `sound_available()` = `platform_is_retoon()` and `/usr/bin/toon-sound` is executable. On stock every call returns at once: no thread, no fork. The tile **Instellingen → Geluid** only shows when sound is available.
- **How it plays.** One worker thread, started at the first sound. One `toon-sound -v VOL tone HZ MS` process per tone, no shell, stdin/stdout/stderr on `/dev/null`, other descriptors closed. Each run has a hard limit of the tone length + 2.5 s; then SIGTERM, then SIGKILL. After 3 hung sounds in a row sound is off until FreeToon restarts (the Test button tries again). The worker also waits out the tone itself, should `toon-sound` return early.
- **One sound at a time.** While one plays, at most one waits; a more important one replaces the waiting one (doorbell > urgent > test > normal > message > info).
- **The sounds** (C7 2093 Hz and E7 2637 Hz: of 2093 / 2637 / 3136 / 4000 Hz these two were the loudest on .16, 2026-12-10; default volume 35, as 100 is loud):

  | Kind | Sequence (Hz/ms) |
  |---|---|
  | new message | 2093/110, pause 40, 2637/170 |
  | notification info | 2637/100 |
  | notification normal | 2637/140, pause 90, 2637/140 |
  | notification urgent | 2637/180, 2093/180, 2637/180, 2093/180 (pauses 80), three times, 600 ms apart |
  | doorbell | 2637/350, pause 100, 2093/650 (ding-dong) |
  | test | message, normal, urgent once, doorbell, 800 ms apart |

- **Hooks.**
  - Inbox (`inbox.c`, own store: `msg_local.c` on ReToon): every list goes to `sound_inbox_list(0, ...)`. The first list is the starting point (no sound). After that a uuid not seen before, unread, at most 10 minutes old (by its creation time) and not of type `extern` sounds once.
  - Client (`client_link.c`): the master's list goes to `sound_inbox_list(1, ...)`, with its own starting point; the client's own store is not followed then. The sync every few seconds sends the same uuids, so it stays quiet.
  - Notification cards (`notify_ext.c`): when a card is built, by priority, key `id@received`. A card that is not shown (info on a dark screen) makes no sound. The card's inbox copy (`extern`) does not sound a second time.
  - Doorbell (`homeassistant.c`, `apply_doorbell`): the off-to-on edge of the ring entity. The Camera tile opens the same overlay but makes no sound.
- **Rules** (`settings.sound_*` in toonui.cfg): master switch (default off), per kind (messages, notifications, doorbell; default on), volume 0..100 (default 80, passed as `-v`), the same key never twice (last 32 keys), the same kind not within 10 s, quiet hours (default on, 23-07, whole hours, from == to: none) with urgent and doorbell allowed through by `sound_quiet_urgent` (default on).
- **Sim:** `SIM_SOUND=1` makes sound available and logs `[sound] would play ...` instead of playing; `smodal:sound` opens the settings, `smodal:soundtest` presses Test.
- **Test:** `make test-sound` (in src/): the rules, the queue, new-message detection and the runner against a fake `toon-sound`, including one that hangs. `SOUND_CMD` points FreeToon at another program with the same interface.
- No WAV files and nothing in install.sh: tone sequences are enough on a buzzer. Not in `/api/settings` or the PWA (yet).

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
