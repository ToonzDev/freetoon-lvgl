# Cross-compile the LVGL UI for a Toon.
#
#   make                 # Toon 2 (default): i.MX6 SoloX, ARMv7-A hardfloat+NEON, 1024x600
#   make TARGET=toon1    # Toon 1: i.MX27 ARM926EJ-S, ARMv5TE soft-float, 800x480
#
# Both Toons run glibc 2.21 (kernel 2.6.32 on Toon 2, 2.6.36 on Toon 1) and the
# same HCB/BoxTalk stack. The Toon 1 binary is built with a self-contained
# buildroot armv5 soft-float toolchain (glibc 2.26 headers/crt) but linked
# dynamically against the standard /lib/ld-linux.so.3 the device ships — so the
# device's own glibc 2.21 resolves it at runtime. `make abi-check` verifies the
# binary references no glibc symbol newer than 2.21 (would fail to load on-device).

# Device builds use main.c + the fbdev/evdev drivers; the headless `sim` builds
# swap in sim.c (offscreen framebuffer → PPM) and drop the hardware drivers.
ENTRY      := main.c
LVDRV_SRC  := fbdev.c lv_drivers/indev/evdev.c
EXTRA      :=
# (EXTRA is set per-target in the branches below; it needs BUILDDIR.)

# glibc-2.21 compat (TOON1 only): the buildroot 2.38 toolchain stamps 2.34+
# symbol versions into the binary; these wrap/downgrade them so it loads
# against the Toon 1's glibc 2.21. Empty for toon2/sim (they don't need it).
GLIBC_CFLAGS  :=
GLIBC_LDFLAGS :=
GLIBC_SRC     :=

TARGET ?= toon2

# Cross toolchains. These used to be hardcoded under /tmp/qt_rebuild, which is
# wiped on reboot — and then no release can be built until they're re-fetched.
# Default to a persistent location; override with `make TC_ROOT=/path ...`.
#   toon2: Linaro armhf   (gcc-linaro-*-x86_64_arm-linux-gnueabihf)
#   toon1: Bootlin        (armv5-eabi--glibc--stable, arm926ej-s soft-float)
# `make TARGET=<t> abi-check` is what actually guarantees the binary loads on the
# device's glibc 2.21 — run it after changing toolchain, not just `make`.
TC_ROOT ?= $(HOME)/toolchains

ifeq ($(TARGET),toon1)
  CROSS      := $(TC_ROOT)/toon1-toolchain/bin/arm-linux-
  SYSROOT    := $(TC_ROOT)/toon1-toolchain/arm-buildroot-linux-gnueabi/sysroot
  SYSROOTFLAG:= --sysroot=$(SYSROOT)
  ARCHFLAGS  := -march=armv5te -marm -mfloat-abi=soft
  TARGET_DEF := -DTOON1
  GLIBC_CFLAGS  := -include glibc_compat.h
  GLIBC_LDFLAGS := -Wl,--wrap=stat -Wl,--wrap=fstat -Wl,--wrap=lstat \
                   -Wl,--wrap=__libc_start_main \
                   -Wl,--wrap=strcasecmp -Wl,--wrap=fputc -Wl,--wrap=pthread_attr_destroy \
                   -Wl,--no-as-needed,-lpthread,--as-needed
  GLIBC_SRC     := glibc_compat_wrap.c glibc_compat_missing.c
  OUT        := toonui-toon1
  BUILDDIR   := ../build-toon1
  EXTRA      := $(BUILDDIR)/fbvnc_input $(BUILDDIR)/wastefetch $(BUILDDIR)/doorbell_daemon
  WF_POST    := $(CROSS)objcopy --remove-section .note.ABI-tag $(BUILDDIR)/wastefetch && $(CROSS)strip $(BUILDDIR)/wastefetch
  # The buildroot toolchain stamps an NT_GNU_ABI_TAG of "Linux 4.1.0" into the
  # binary. The device's ld-2.21 checks that note against its running kernel
  # (2.6.36) and aborts with "FATAL: kernel too old" — so drop the note. Then
  # strip, for the Toon 1's small flash. (Symbols ARE only glibc 2.21; see
  # abi-check.)
  POSTLINK   := $(CROSS)objcopy --remove-section .note.ABI-tag $(BUILDDIR)/$(OUT) && \
                $(CROSS)strip $(BUILDDIR)/$(OUT)
else ifeq ($(TARGET),toon2)
  CROSS      := $(TC_ROOT)/linaro/bin/arm-linux-gnueabihf-
  SYSROOT    := $(TC_ROOT)/linaro/arm-linux-gnueabihf/libc
  SYSROOTFLAG:= --sysroot=$(SYSROOT)
  ARCHFLAGS  :=
  TARGET_DEF :=
  OUT        := toonui
  BUILDDIR   := ../build
  EXTRA      := $(BUILDDIR)/fbvnc_input $(BUILDDIR)/wastefetch
  WF_POST    := :
  POSTLINK   := :
  # Downgrade fcntl@GLIBC_2.28 → GLIBC_2.4 (see glibc_compat_toon2.c). Also wrap
  # strcasecmp/fputc/pthread_attr_destroy: no Toon 2 report, but v0.9.56's Toon 2
  # binary imported the same three @GLIBC_2.4 symbols that crash-looped Toon 1,
  # and .212 is offline to confirm — so close the latent gap here too.
  GLIBC_SRC     := glibc_compat_toon2.c glibc_compat_missing.c
  GLIBC_LDFLAGS := -Wl,--wrap=fcntl \
                   -Wl,--wrap=strcasecmp -Wl,--wrap=fputc -Wl,--wrap=pthread_attr_destroy
else ifeq ($(TARGET),sim)
  # Host build — render UI to a window (X11/WSLg) or PPM. 1024x600.
  CROSS      :=
  SYSROOTFLAG:=
  ARCHFLAGS  :=
  TARGET_DEF := -DSIM
  OUT        := toonui-sim
  BUILDDIR   := ../build-sim
  POSTLINK   := :
  ENTRY      := sim.c
  EXTRA      :=
  GLIBC_LDFLAGS := -lX11
else ifeq ($(TARGET),sim1)
  # Host build at the Toon 1 geometry (800x480).
  CROSS      :=
  SYSROOTFLAG:=
  ARCHFLAGS  :=
  TARGET_DEF := -DSIM -DTOON1
  OUT        := toonui-sim1
  BUILDDIR   := ../build-sim1
  POSTLINK   := :
  ENTRY      := sim.c
  EXTRA      :=
  GLIBC_LDFLAGS := -lX11
else
  $(error Unknown TARGET '$(TARGET)' — use toon1, toon2, sim or sim1)
endif

CC         := $(CROSS)gcc
LD         := $(CROSS)gcc

# Build-time version stamp — `git describe --tags` from the repo root.
# Falls back to "dev" when there's no git directory (release tarball, etc.).
# Update-check polls GitHub and compares against this. Only version tags
# (1.0.x, v0.9.x) count: another tag (e.g. retoon-experiment) would else
# become the version of every build after it.
BUILD_VERSION := $(shell cd ../.. && git describe --tags --match '[0-9]*' --match 'v[0-9]*' --always --dirty 2>/dev/null || echo dev)

# LVGL needs LV_CONF_INCLUDE_SIMPLE so it picks up lv_conf.h from current dir
CFLAGS  := $(SYSROOTFLAG) $(ARCHFLAGS) -O2 -Wall -Wextra -Wno-unused-parameter -Wno-unused-function \
           -DLV_CONF_INCLUDE_SIMPLE -DLV_LVGL_H_INCLUDE_SIMPLE $(TARGET_DEF) \
           -DBUILD_VERSION=\"$(BUILD_VERSION)\" \
           -I. -Ilvgl -Ilv_drivers -pthread $(GLIBC_CFLAGS) \
           -MMD -MP
LDFLAGS := $(SYSROOTFLAG) $(ARCHFLAGS) -pthread -lm -lrt -ldl -rdynamic $(GLIBC_LDFLAGS) -Wl,--no-keep-memory

# Optional extra flags for host (sim) debug builds, e.g. the screen soak test
# under AddressSanitizer (separate build dir so objects don't mix):
#   make TARGET=sim SAN="-fsanitize=address -fno-omit-frame-pointer -g" \
#        BUILDDIR=../build-sim-asan OUT=toonui-sim-asan
#   ../build-sim-asan/toonui-sim-asan soak 30
SAN ?=
CFLAGS  += $(SAN)
LDFLAGS += $(SAN)

# Local patches to the read-only lvgl submodule, reapplied idempotently here so a
# fresh `git submodule update` / clone doesn't silently revert them. Currently:
# the no-global-color-table GIF fix the buienradar radar map depends on (without
# it lv_gif_set_src fails and the radar tile is blank).
$(shell grep -q has_gct lvgl/src/extra/libs/gif/gifdec.c 2>/dev/null || (cd lvgl && patch -p1 < ../patches/lvgl-gifdec-nogct.patch >/dev/null 2>&1))

# Sources
LVGL_SRC      := $(shell find lvgl/src -name '*.c')
APP_SRC       := $(ENTRY) $(GLIBC_SRC) boxtalk.c ui_stack.c screen_home.c screen_home_stock.c screen_thermostat.c \
                 screen_dim.c screen_settings.c settings_notify.c settings_telegram.c settings_ketel.c settings_calendar.c settings_integrations.c settings_integ.c settings_camera.c settings_meters.c settings_zonwater.c tile_content.c settings_uimode.c settings_devices.c settings_clients.c settings_news.c settings_anim.c settings_mqtt.c settings_access.c settings_vnc.c clock_studio_ui.c settings_info.c sysinfo.c devoverlay.c settings_waste.c settings_wallpaper.c settings_wifiguest.c waste_providers.c settings_display.c settings_heating.c screen_schedule.c \
                 screen_stats.c screen_forecast.c rain_graph.c stats_curve.c wxblock.c wxicon.c wastekind.c wasteicon.c screen_weather_hourly.c screen_weather14.c screen_inbox.c \
                 screen_heater_advanced.c screen_boiler.c screen_vacation.c thermo_ring.c \
                 screen_vent_remote.c screen_vent_advanced.c \
                 screen_lights.c screen_devices.c screen_marketplace.c screen_zwave.c screen_wifi.c wifi_eneco.c msgstore.c msg_eneco.c msg_local.c sensors.c zwave.c zwave_eneco.c zwave_own.c meteradapter_own.c thermostat.c setpoint_hold.c retoon_bridge.c retoon_hvac_ui.c retoon_wifi.c schedule_retoon.c \
                 ketellog.c homey.c homey_parse.c screen_homey.c tile_lights.c screen_tile_lights.c tile_flows.c tile_dial.c tile_wifiqr.c tile_water.c tile_energy.c hourbars.c tile_family.c tile_vent.c tile_waste.c tile_climate.c tile_wxnow.c tile_eflow.c tile_camera.c cam_pic.c wallpaper.c camera.c tile_smartplug.c tile_sonos.c tile_clock.c tile_news.c tile_pinned.c radar_view.c radar_player.c radar_math.c notify_ext.c backup.c sonos_say.c sound.c vent_homey.c logstamp.c switch_sched_core.c switch_schedule.c screen_switch_schedule.c boiler_remote.c minijson.c platform.c solar_app.c solar_acc.c solar_rrd.c day_totals.c day_avg.c app_settings.c screen_meteradapters.c ma_admin.c plugs.c screen_domoticz.c screen_hue.c screen_calendar.c screen_layout_editor.c layout_edit_ui.c screen_efanlamp.c \
                 screen_dim_layout_editor.c screen_dim_grid.c dim_prices.c flame_anim.c thermo_quick.c thermo_bar.c \
                 screen_crypto_picker.c screen_crypto.c screen_ha_picker.c screen_ha_devices.c ui_page.c ui_state.c ui_form.c ui_thumbs.c hostparse.c layout_move.c \
                 screen_chart_24h.c screen_waste.c plugin_loader.c \
                 stats.c hist.c hist_eneco.c hist_store.c hist_shadow.c airhist.c degday.c daytemp.c stats_degday.c nightuse.c stats_night.c month_report.c month_note.c preset_temps.c homewizard.c p1esphome.c energy_rrd.c energy.c meteradapter.c domoticz.c hue.c weather.c buienradar_rain.c otgw.c otgw_api.c http.c bgjob.c fetchcache.c inbox.c rrd_push.c rrd_repair.c energy_check.c templogger.c toonui_good.c \
                 wastecollection.c waste_kinds.c ventilation.c homeassistant.c ha_mqtt.c efanlamp.c monocypher.c sha2.c \
                 notify.c healthcheck.c pwa_server.c stock_api.c canonical_state.c packages.c mqtt_client.c \
                 schedule.c icons.c backlight.c settings.c bootpick.c update_check.c app_updates.c telegram.c \
                 tile_slots.c tile_app.c tile_preview.c ui_tile_add.c tile_rot.c tile_ext.c client_link.c news.c doorbell.c calendar.c layout.c layout_content.c layout_pick.c page_examples.c ui_page_examples.c \
                 toon1_touch.c toon2_touch.c touch_tap.c pin_modal.c update_modal.c update_view.c video.c ui_cmd.c anim_overlay.c anim_seasonal.c clock_studio.c energy_prices.c screen_prices.c \
                 ble_decode.c ble_events.c blesens.c screen_ble.c loopstat.c \
                 lv_font_montserrat_96_custom.c lv_font_montserrat_64_custom.c lv_font_montserrat_76_bold.c \
                 lv_font_montserrat_96_thin.c lv_font_montserrat_76_thin.c \
                 lv_font_montserrat_116_bold.c lv_font_montserrat_116_thin.c \
                 lv_font_montserrat_56_unit.c lv_font_montserrat_72_unit.c lv_font_montserrat_12_tnum.c lv_font_montserrat_16_tnum.c lv_font_montserrat_18_tnum.c \
                 lv_font_montserrat_16_bold.c lv_font_montserrat_18_bold.c lv_font_montserrat_24_bold.c lv_font_montserrat_28_bold.c lv_font_montserrat_32_bold.c \
                 lv_font_montserrat_40_bold.c lv_font_montserrat_48_bold.c lv_font_montserrat_56_bold.c \
                 lv_font_montserrat_64_bold.c \
                 lv_font_os_light_30.c lv_font_os_light_40.c lv_font_os_light_50.c lv_font_os_light_90.c \
                 lv_font_os_reg_13.c lv_font_os_reg_14.c lv_font_os_reg_15.c \
                 lv_font_os_reg_16.c lv_font_os_reg_18.c lv_font_os_reg_20.c \
                 lv_font_os_reg_24.c lv_font_os_reg_30.c lv_font_os_semi_28.c
# Layout checker: simulator only (SIM_CHECK=1 toonui-sim all <dir>)
ifneq (,$(filter sim sim1,$(TARGET)))
APP_SRC += ui_check.c
endif
ALL_SRC       := $(APP_SRC) $(LVGL_SRC) $(LVDRV_SRC)
OBJ           := $(patsubst %.c,$(BUILDDIR)/%.o,$(ALL_SRC))

# Make doesn't track -D flag changes, so changing BUILD_VERSION alone won't
# recompile the files that bake it in (update_check.c, screen_home.c) — that
# produced mismatched version stamps in a binary. Stamp the value into a file
# that's rewritten only when it changes, and make those objects depend on it.
VERFILE := $(BUILDDIR)/.buildver
$(shell mkdir -p $(BUILDDIR); [ "$$(cat $(VERFILE) 2>/dev/null)" = "$(BUILD_VERSION)" ] || printf '%s' "$(BUILD_VERSION)" > $(VERFILE))

# --- vendored-LVGL patches -------------------------------------------------
# The lvgl submodule tracks upstream lvgl/lvgl, so our fixes can't be committed
# into it and a fresh `clone --recursive` would come up without them — silently,
# with a broken Buienradar radar image. Apply patches/lvgl-*.patch here instead.
#
# Done at parse time (not as a prerequisite of `all`) so it is guaranteed to
# finish before any recipe runs: as a phony prereq it could race the -j4 compile
# of the very file it patches. `apply --check --reverse` succeeds when a patch is
# already applied, which makes this idempotent.
LVGL_PATCHES := $(sort $(wildcard ../../patches/lvgl-*.patch))
ifneq ($(wildcard lvgl/.git),)
# A patch can sit on top of an earlier one (0006 adds a glyph to fonts that 0002 and 0005 changed): then the earlier
# one no longer reverses cleanly, but a later patch that does reverse cleanly proves it is applied.
LVGL_PATCH_ERR := $(shell abs() { echo "$$(cd $$(dirname $$1) && pwd)/$$(basename $$1)"; }; \
  set -- $(LVGL_PATCHES); \
  while [ $$# -gt 0 ]; do \
    p=$$1; shift; a=$$(abs $$p); \
    git -C lvgl apply --check --reverse "$$a" >/dev/null 2>&1 && continue; \
    git -C lvgl apply "$$a" >/dev/null 2>&1 && continue; \
    for q in "$$@"; do git -C lvgl apply --check --reverse "$$(abs $$q)" >/dev/null 2>&1 && continue 2; done; \
    echo "$$(basename $$p)"; \
  done)
ifneq ($(strip $(LVGL_PATCH_ERR)),)
$(error LVGL patch failed to apply: $(LVGL_PATCH_ERR) — the submodule has \
        diverged. See patches/README.md; do not build an unpatched tree)
endif
endif

.PHONY: all clean abi-check lvgl-patches
all: $(BUILDDIR)/$(OUT) $(EXTRA)

# Manual/explicit application (the parse-time block above already did it).
lvgl-patches:
	@echo "LVGL patches applied: $(notdir $(LVGL_PATCHES))"

# The remote-control web page (remote/index.html, served on :10081) is built
# into the binary as a byte array, so there is nothing extra to install. `od`
# instead of a C-string conversion: no escaping of quotes/backslashes needed.
REMOTE_PAGE_H := $(BUILDDIR)/remote_page.h
CFLAGS += -I$(BUILDDIR)
$(REMOTE_PAGE_H): remote/index.html
	@mkdir -p $(dir $@)
	@{ echo '/* generated from remote/index.html by the Makefile - do not edit */'; \
	  echo 'static const char REMOTE_PAGE[] = {'; \
	  od -An -v -tx1 $< | sed 's/ \([0-9a-f][0-9a-f]\)/0x\1,/g'; \
	  echo '0x00};'; } > $@.tmp && mv $@.tmp $@
$(BUILDDIR)/pwa_server.o: $(REMOTE_PAGE_H)

# Recompile the version-bearing objects whenever BUILD_VERSION changes
# (placed after `all` so it doesn't hijack the default goal).
$(BUILDDIR)/update_check.o $(BUILDDIR)/app_updates.o $(BUILDDIR)/screen_home.o $(BUILDDIR)/update_modal.o $(BUILDDIR)/canonical_state.o $(BUILDDIR)/pwa_server.o $(BUILDDIR)/toonui_good.o $(BUILDDIR)/sim.o: $(VERFILE)

# The libc-replacement wrappers must NOT be built with builtins: at -O2 GCC
# would fold __wrap_fputc's fwrite(&c,1,1,f) straight back into fputc — the very
# symbol we're removing — and self-recurse. Overrides the generic rule below.
$(BUILDDIR)/glibc_compat_missing.o: glibc_compat_missing.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -fno-builtin -c $< -o $@

$(BUILDDIR)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILDDIR)/$(OUT): $(OBJ)
	@mkdir -p $(dir $@)
	$(LD) $^ -o $@ $(LDFLAGS)
	@$(POSTLINK)

# Guard rail for the Toon 1 build: the binary is compiled against a newer glibc
# (2.26) but must load against the device's glibc 2.21. Fail loudly if anything
# pulled in a symbol version > 2.21 (those would be unresolvable on-device).
abi-check: $(BUILDDIR)/$(OUT)
	@echo "ABI check: glibc symbol versions required by $(OUT)"
	@bad=$$($(CROSS)readelf -V $(BUILDDIR)/$(OUT) 2>/dev/null \
	        | grep -oE 'GLIBC_2\.[0-9]+' | sort -uV \
	        | awk -F. '$$2+0 > 21 {print}'); \
	if [ -n "$$bad" ]; then \
	  echo "  FAIL — needs newer-than-2.21 symbols:"; echo "$$bad" | sed 's/^/    /'; \
	  echo "  (would fail to load on the Toon's glibc 2.21 — avoid those APIs)"; exit 1; \
	else echo "  OK — nothing newer than GLIBC_2.21 required"; fi
	@# Symbol denylist: APIs that exist in the build toolchain's glibc but are
	@# absent on the Toon 1's ancient firmware glibc (so they pass the version
	@# check above yet still abort the binary at load with a blank-symbol
	@# "version GLIBC_2.4 not defined" relocation error). getifaddrs/freeifaddrs
	@# are WEAK and not exported on-device — they broke Toon 1 in v0.9.47.
	@deny=$$($(CROSS)readelf --dyn-syms $(BUILDDIR)/$(OUT) 2>/dev/null \
	        | awk '$$7=="UND"{print $$8}' | sed 's/@.*//' \
	        | grep -xE 'getifaddrs|freeifaddrs' | sort -u); \
	if [ -n "$$deny" ]; then \
	  echo "  FAIL — imports symbols not available on Toon 1 firmware glibc:"; echo "$$deny" | sed 's/^/    /'; \
	  echo "  (these load fine on the build glibc but abort on-device — use a fallback)"; exit 1; \
	else echo "  OK — no denylisted symbols imported"; fi
	@# Baseline subset check. The denylist above only knows symbols that ALREADY
	@# bit us; this catches the NEXT one before it ships. abi-baseline-$(TARGET).txt
	@# is the UND symbol set of the last release known to load on-device (v0.9.54).
	@# Any import not in it is a new on-device dependency that must be proven to
	@# resolve on the firmware glibc (or routed through glibc_compat_missing.c) and
	@# then re-baselined. This is what would have caught v0.9.56's strcasecmp/fputc.
	@base=abi-baseline-$(TARGET).txt; \
	if [ -f "$$base" ]; then \
	  cur=$$($(CROSS)readelf --dyn-syms $(BUILDDIR)/$(OUT) 2>/dev/null \
	         | awk '$$7=="UND" && ($$4=="FUNC"||$$4=="OBJECT"){print $$8}' | sort -u); \
	  new=$$(printf '%s\n' "$$cur" | grep -vxF -f "$$base" || true); \
	  if [ -n "$$new" ]; then \
	    echo "  FAIL — imports NOT in $$base (new on-device dependency):"; echo "$$new" | sed 's/^/    /'; \
	    echo "  Confirm each resolves on the device glibc or wrap it in"; \
	    echo "  glibc_compat_missing.c, then refresh the baseline:"; \
	    echo "    make TARGET=$(TARGET) abi-baseline"; exit 1; \
	  else echo "  OK — no imports beyond the $$(wc -l < $$base | tr -d ' ')-symbol v0.9.54 baseline"; fi \
	else echo "  (no baseline for $(TARGET) — skipping subset check)"; fi

# Refresh the on-device import baseline from the current binary. Run ONLY after
# confirming the new imports actually resolve on the device (or are wrapped).
.PHONY: abi-baseline
abi-baseline: $(BUILDDIR)/$(OUT)
	@$(CROSS)readelf --dyn-syms $(BUILDDIR)/$(OUT) 2>/dev/null \
	  | awk '$$7=="UND" && ($$4=="FUNC"||$$4=="OBJECT"){print $$8}' | sort -u > abi-baseline-$(TARGET).txt
	@echo "wrote abi-baseline-$(TARGET).txt ($$(wc -l < abi-baseline-$(TARGET).txt | tr -d ' ') symbols)"

# Standalone VNC touch-injection bridge (no LVGL deps). Shipped alongside
# toonui so VNC gives full control on the multi-touch screen.
$(BUILDDIR)/fbvnc_input: fbvnc_input.c
	@mkdir -p $(dir $@)
	$(CC) --sysroot=$(SYSROOT) -O2 -Wall -Wextra -o $@ $<
	$(CROSS)strip $@

# Standalone HA-doorbell HTTP shim (Toon 1): POST /show /hide on :8765 ->
# /tmp/toonui.cmd -> video_open/close. No LVGL deps.
$(BUILDDIR)/doorbell_daemon: doorbell_daemon.c $(GLIBC_SRC)
	@mkdir -p $(dir $@)
	$(CC) $(SYSROOTFLAG) $(ARCHFLAGS) $(TARGET_DEF) $(GLIBC_CFLAGS) -O2 -Wall -Wextra \
	      -o $@ doorbell_daemon.c $(GLIBC_SRC) $(GLIBC_LDFLAGS)
	$(CROSS)objcopy --remove-section .note.ABI-tag $@
	$(if $(GLIBC_SRC),patchelf --add-needed libpthread.so.0 $@)
	$(CROSS)strip $@

# wastefetch — QuickJS host that runs the ToonSoftwareCollective provider
# scripts (full stock-app mimic). QuickJS is vendored under quickjs/.
# Built for size: it runs one short script every few hours and waits on curl, so speed does
# not matter. -Os plus unused-section removal: Toon 1 645 KB -> 477 KB (stripped), and a
# provider run takes the same time on the device.
WF_SIZE := -Os -ffunction-sections -fdata-sections
QJS_OBJ := $(addprefix $(BUILDDIR)/quickjs/,quickjs.o cutils.o libregexp.o libunicode.o libbf.o)
$(BUILDDIR)/quickjs/%.o: quickjs/%.c
	@mkdir -p $(dir $@)
	$(CC) $(SYSROOTFLAG) $(ARCHFLAGS) $(WF_SIZE) -w -DCONFIG_VERSION='"2024-01-13"' -D_GNU_SOURCE -Iquickjs -c $< -o $@
$(BUILDDIR)/wastefetch: wastefetch.c $(QJS_OBJ)
	@mkdir -p $(dir $@)
	$(CC) $(SYSROOTFLAG) $(ARCHFLAGS) $(WF_SIZE) -Wl,--gc-sections -Iquickjs -o $@ wastefetch.c $(QJS_OBJ) -lm -lpthread
	@$(WF_POST)

# Pull in header-dep files (.d) emitted by -MMD so changes to .h trigger rebuild.
-include $(OBJ:.o=.d)

clean:
	rm -rf $(BUILDDIR)

# Host-side test of FreeToon's side of its own Z-Wave driver (#121): the
# driver's answers (canned) through zwave_own.c and meteradapter_own.c.
.PHONY: test-zwave-own
test-zwave-own:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -o ../build-test/zwave_own_test ../tests/zwave_own_test.c zwave_own.c meteradapter_own.c -lm -lpthread
	../build-test/zwave_own_test

# Host-side unit test for the waste icon kinds (wastekind.c): label -> kind and colour.
.PHONY: test-waste
test-waste:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -o ../build-test/wastekind_test ../tests/wastekind_test.c wastekind.c
	../build-test/wastekind_test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -o ../build-test/waste_kinds_test ../tests/waste_kinds_test.c waste_kinds.c
	../build-test/waste_kinds_test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -o ../build-test/waste_calendar_test ../tests/waste_calendar_test.c waste_kinds.c -lpthread
	../build-test/waste_calendar_test

# Host-side test of wastefetch (headers, HTTP status, key/value store, POST body) and of the
# Utrecht provider scripts in ../../plugins, with a fake curl and made-up fixtures (no network).
# QuickJS at -O2 as in the real build: without CONFIG_BIGNUM, gcc at -O1 keeps a dead call to
# bfdec_normalize_and_round in libbf.c and the link fails.
WF_TEST_QJS := quickjs cutils libregexp libunicode libbf
.PHONY: test-wastefetch
test-wastefetch:
	@mkdir -p ../build-test/qjs
	for f in $(WF_TEST_QJS); do \
	  [ -f ../build-test/qjs/$$f.o ] || gcc -O2 -w -DCONFIG_VERSION='"2024-01-13"' -D_GNU_SOURCE -Iquickjs \
	    -c quickjs/$$f.c -o ../build-test/qjs/$$f.o || exit 1; done
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer -Iquickjs \
	    -o ../build-test/wastefetch_test_bin wastefetch.c $(addprefix ../build-test/qjs/,$(addsuffix .o,$(WF_TEST_QJS))) -lm -lpthread
	sh ../tests/wastefetch_test.sh ../build-test/wastefetch_test_bin ../tests ../../plugins

# Host-side unit test for the Homey parser (BACKLOG #28). Synthetic fixtures
# only; uses the host gcc whatever TARGET is set to, with ASan/UBSan.
.PHONY: test-homey
test-homey:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -o ../build-test/homey_parse_test ../tests/homey_parse_test.c homey_parse.c -lm
	../build-test/homey_parse_test ../tests/fixtures

# Host-side unit test for the radar's arithmetic (radar_math.c): frame window,
# scrubber clamp, play order, new-GIF detection. The fixture GIF has 20 frames.
.PHONY: test-radar
test-radar:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -o ../build-test/radar_math_test ../tests/radar_math_test.c radar_math.c
	../build-test/radar_math_test ../tests/fixtures

# Host-side unit test for the cameras (BACKLOG 154): addresses, a JPEG in a stream, a picture made to fit a tile, in
# the colour depth of both Toons. The pictures in the fixtures are drawn.
.PHONY: test-camera
test-camera:
	@mkdir -p ../build-test
	for d in "" "-DTOON1"; do \
	    gcc -O1 -g -Wall -Wextra -Wno-unused-parameter -fsanitize=address,undefined -fno-omit-frame-pointer $$d -DSIM -DLV_CONF_INCLUDE_SIMPLE -I. -Ilvgl \
	        -o ../build-test/camera_test ../tests/camera_test.c cam_pic.c lvgl/src/extra/libs/sjpg/tjpgd.c -lm -lpthread && \
	    ../build-test/camera_test ../tests/fixtures || exit 1; \
	done

# Host-side unit test for the solar accumulator (BACKLOG #60). Synthetic values.
.PHONY: test-solar
test-solar:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -o ../build-test/solar_acc_test ../tests/solar_acc_test.c solar_acc.c -lm
	../build-test/solar_acc_test

# Host-side unit test for the house's own use of today (day_balance.h, day_totals.c). Synthetic values, a fake clock.
.PHONY: test-day-balance
test-day-balance:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -I. -o ../build-test/day_balance_test ../tests/day_balance_test.c -lm -lpthread
	../build-test/day_balance_test

# day_avg.c: what is normal for a day (the line on the day bars of the dim screen). Made-up history.
.PHONY: test-day-avg
test-day-avg:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -I. -o ../build-test/day_avg_test ../tests/day_avg_test.c -lm -lpthread
	../build-test/day_avg_test

# Host-side unit test for the house's own use from five-minute power (use_sun.h) and the average of it (flow_avg.h).
.PHONY: test-use-sun
test-use-sun:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -I. -o ../build-test/use_sun_test ../tests/use_sun_test.c -lm
	../build-test/use_sun_test

# Host-side unit test for the delayed hourly gas write (gas_rewrite.h). Synthetic times.
.PHONY: test-gas-rewrite
test-gas-rewrite:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -o ../build-test/gas_rewrite_test ../tests/gas_rewrite_test.c
	../build-test/gas_rewrite_test

# Host-side unit test for which meter loggers FreeToon takes over (energy_loggers.h).
.PHONY: test-energy-loggers
test-energy-loggers:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -o ../build-test/energy_loggers_test ../tests/energy_loggers_test.c
	../build-test/energy_loggers_test

# Host-side unit test for Stroom en gas (energy_mix.h): every combination of meters and choices, each value from
# exactly one meter and each history logger written by exactly one side; and the shift of rrd_repair.c.
.PHONY: test-energy-mix
test-energy-mix:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer -DRRD_REPAIR_CORE_ONLY \
	    -I. -o ../build-test/energy_mix_test ../tests/energy_mix_test.c rrd_repair.c -lm
	../build-test/energy_mix_test

# Home Assistant away, "unavailable" or silent (BACKLOG 172): the real client (homeassistant.c) against a small Home
# Assistant in the test, with short times. About 15 s; needs /usr/bin/curl.
.PHONY: test-ha-gone
test-ha-gone:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -Wno-unused-parameter -Wno-format-truncation -fsanitize=address,undefined -fno-omit-frame-pointer -DSIM -DLV_CONF_INCLUDE_SIMPLE -I. -Ilvgl \
	    -o ../build-test/ha_gone_test ../tests/ha_gone_test.c -lm -lpthread
	../build-test/ha_gone_test

# Host-side unit test for the history of an ESPHome P1 / Home Assistant source (energy_rrd.c), on a fake clock.
.PHONY: test-energy-rrd
test-energy-rrd:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -o ../build-test/energy_rrd_test ../tests/energy_rrd_test.c -lpthread
	../build-test/energy_rrd_test

# Host-side unit test for a start later in the hour or day: stored readings stay (hist_late.h).
.PHONY: test-hist-late
test-hist-late:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -o ../build-test/hist_late_test ../tests/hist_late_test.c
	../build-test/hist_late_test

# Host-side unit test for trying a refused history write again (hist_retry.h).
.PHONY: test-hist-retry
test-hist-retry:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -o ../build-test/hist_retry_test ../tests/hist_retry_test.c
	../build-test/hist_retry_test

# Host-side unit test for the number next to the Statistics "Nu" graph (stats_now.h).
.PHONY: test-stats-now
test-stats-now:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -o ../build-test/stats_now_test ../tests/stats_now_test.c -lm
	../build-test/stats_now_test

# Host-side unit test for the 5-minute gas flow from P1 readings (gas_flow.h). Synthetic data.
.PHONY: test-gas-flow
test-gas-flow:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -o ../build-test/gas_flow_test ../tests/gas_flow_test.c -lm
	../build-test/gas_flow_test

# Host-side unit test for the schakelschema core. Synthetic data.
.PHONY: test-schedule
test-schedule:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -o ../build-test/switch_sched_test ../tests/switch_sched_test.c switch_sched_core.c minijson.c -lm
	../build-test/switch_sched_test

# Host-side unit test for the weekly program and preset temperatures in
# ReToon's thermostat.json (#121). Synthetic data, a temp file.
.PHONY: test-retoon-json
test-retoon-json:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -o ../build-test/schedule_retoon_test ../tests/schedule_retoon_test.c schedule_retoon.c minijson.c -lpthread -lm
	../build-test/schedule_retoon_test

# touch_tap.c: taps on a Toon 2 whose press and release arrive together, as a click over VNC does (#178).
.PHONY: test-touch-tap
test-touch-tap:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -o ../build-test/touch_tap_test ../tests/touch_tap_test.c touch_tap.c
	../build-test/touch_tap_test

# scripts/retoon/freetoon-retoon.sh: start the ReToon that is on the Toon, or install the newest (#179).
.PHONY: test-retoon-start
test-retoon-start:
	sh ../tests/retoon_start_test.sh

# data_dir.h: /mnt/data stays the data folder while it is read-only for a moment (#180).
.PHONY: test-data-dir
test-data-dir:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -o ../build-test/data_dir_test ../tests/data_dir_test.c
	../build-test/data_dir_test

# quit_now.h: a restart does not wait for a thread that reads from a silent command (a client Toon without network).
.PHONY: test-quit-now
test-quit-now:
	@mkdir -p ../build-test
	@! grep -n "fflush(NULL)" *.c || { echo "FAIL fflush(NULL) waits for every open FILE: use quit_now.h"; exit 1; }
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -pthread -o ../build-test/quit_now_test ../tests/quit_now_test.c
	../build-test/quit_now_test

# healthcheck_step.h: when "Geen internet" and "X niet bereikbaar" come and go (#197).
.PHONY: test-healthcheck
test-healthcheck:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -o ../build-test/healthcheck_test ../tests/healthcheck_test.c
	../build-test/healthcheck_test

# rrd_push.c: the file names of the history, also with the ids of an older Toon 1 (#196).
.PHONY: test-rrd-uuid
test-rrd-uuid:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -I. -Ilvgl -ffunction-sections -Wl,--gc-sections -DRRD_CFG_PATH='"../build-test/rrd_uuid.xml"' \
	    -o ../build-test/rrd_uuid_test ../tests/rrd_uuid_test.c -pthread
	../build-test/rrd_uuid_test

# setpoint_hold.c: quick taps on + and - while the reports of earlier taps still come in (#151).
.PHONY: test-setpoint-hold
test-setpoint-hold:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer -I. -Ilvgl \
	    -o ../build-test/setpoint_hold_test ../tests/setpoint_hold_test.c minijson.c -lpthread -lm
	../build-test/setpoint_hold_test

# Host-side unit tests for the history interface and our own store (#121).
.PHONY: test-hist
test-hist:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -o ../build-test/hist_store_test ../tests/hist_store_test.c hist_store.c -lm -lpthread
	../build-test/hist_store_test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -o ../build-test/hist_eneco_test ../tests/hist_eneco_test.c hist.c hist_eneco.c ../tests/hist_shadow_stub.c -lm -lpthread
	../build-test/hist_eneco_test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -o ../build-test/hist_calc_test ../tests/hist_calc_test.c hist.c hist_eneco.c ../tests/hist_shadow_stub.c -lm -lpthread
	../build-test/hist_calc_test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -o ../build-test/hist_own_test ../tests/hist_own_test.c hist.c hist_eneco.c hist_store.c hist_shadow.c -lm -lpthread
	../build-test/hist_own_test

# Host-side unit test for the marketplace tile registry: each app's tile shows
# only its own value (state.json seed, posts, rescans). Fake apps in a temp dir.
.PHONY: test-tile-rot
test-tile-rot:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -o ../build-test/tile_rot_test ../tests/tile_rot_test.c -lpthread
	../build-test/tile_rot_test

.PHONY: test-tiles
test-tiles:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -o ../build-test/tile_slots_test ../tests/tile_slots_test.c homey_parse.c -lm -lpthread
	../build-test/tile_slots_test

# Host-side unit test for the local message store (#121, ReToon) with inbox.c.
.PHONY: test-msgs
test-msgs:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -o ../build-test/msg_local_test ../tests/msg_local_test.c inbox.c msgstore.c msg_eneco.c notify.c minijson.c sound.c -lpthread
	../build-test/msg_local_test

# Host-side unit test for the ReToon notification sounds (sound.c): the
# rules, the queue, new-message detection and the toon-sound runner against
# a fake toon-sound (also one that hangs).
.PHONY: test-sound
test-sound:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -o ../build-test/sound_test ../tests/sound_test.c -lpthread
	../build-test/sound_test

# Host-side unit test for the BLE sensor decoders (ble_decode.c): spec and
# synthetic frames, real non-sensor frames from a capture, a fuzz loop.
# BLE_DUMP=<hcidump --raw capture> also classifies every report in it.
.PHONY: test-ble
test-ble:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -o ../build-test/ble_decode_test ../tests/ble_decode_test.c ble_decode.c ble_events.c -lm
	../build-test/ble_decode_test $(BLE_DUMP)

# Host-side unit test for minijson.c, the JSON reader behind every device and web reply.
.PHONY: test-minijson
# Host-side unit test for the stock HTTP calls on :10081 (#138), with stub
# thermostat / energy functions. Synthetic values.
.PHONY: test-quby-otm
# Host-side test for the otmonitor reader of quby_bridge (the "Via OTGW" bridge).
test-quby-otm:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -fsanitize=address,undefined -o ../build-test/quby_otm_test ../tests/quby_otm_test.c -lpthread
	../build-test/quby_otm_test

.PHONY: test-otgw-api
# Host-side unit test for the OTGW REST client (otgw_api.c): API v2 / v1 / v0 parsers and the fallback.
test-otgw-api:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -o ../build-test/otgw_api_test ../tests/otgw_api_test.c -lpthread
	../build-test/otgw_api_test

.PHONY: test-thermo-sunday
test-thermo-sunday:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer -Dtime=fake_time \
	    -o ../build-test/thermo_sunday_test ../tests/thermo_sunday_test.c -lm
	../build-test/thermo_sunday_test

.PHONY: test-stock-api
test-stock-api:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer -I. \
	    -o ../build-test/stock_api_test ../tests/stock_api_test.c stock_api.c -lm
	../build-test/stock_api_test

# sonos_say.c: topology parsing, the audioClip JSON, the speech URL (#127)
test-sonos-say:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer -I. \
	    -o ../build-test/sonos_say_test ../tests/sonos_say_test.c sonos_say.c
	../build-test/sonos_say_test

.PHONY: test-fetchcache
# fetchcache.c: a saved answer comes back only for its own key; damaged files are ignored
test-fetchcache:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -DSIM \
	    -o ../build-test/fetchcache_test ../tests/fetchcache_test.c fetchcache.c
	../build-test/fetchcache_test

# hostparse.c: an address stored as one string, shown as IP / port / protocol fields
.PHONY: test-hostparse
# Host-side unit test for the backup's contents and the HTTP Basic check of its download (backup.c).
.PHONY: test-backup
test-backup:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -o ../build-test/backup_test ../tests/backup_test.c backup.c
	../build-test/backup_test

test-hostparse:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -o ../build-test/hostparse_test ../tests/hostparse_test.c hostparse.c
	../build-test/hostparse_test

test-minijson:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -o ../build-test/minijson_test ../tests/minijson_test.c minijson.c -lm
	../build-test/minijson_test

# Host-side unit test for the update checker's version, tag and release-JSON helpers.
# It includes update_check.c and stubs the network, settings and UI calls.
.PHONY: test-update
test-update:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -o ../build-test/update_check_test ../tests/update_check_test.c -lm -pthread
	../build-test/update_check_test

# The same under ThreadSanitizer: update_check_async() and the shared update state are used by two threads.
.PHONY: test-update-tsan
test-update-tsan:
	@mkdir -p ../build-test
	gcc -O1 -g -fsanitize=thread -o ../build-test/update_check_tsan ../tests/update_check_test.c -lm -pthread
	../build-test/update_check_tsan

# Host-side unit test for the Update screen's decisions (buttons, status text, install log, notes).
.PHONY: test-update-view
test-update-view:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -o ../build-test/update_view_test ../tests/update_view_test.c update_view.c
	../build-test/update_view_test

# sysinfo.c: what the Info screen and the developer strip show (processor load, memory, sizes, durations).
.PHONY: test-sysinfo
test-sysinfo:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -o ../build-test/sysinfo_test ../tests/sysinfo_test.c sysinfo.c
	../build-test/sysinfo_test

# degday.c: gas use corrected for the weather, m3 per degree day (docs/DEGREE-DAYS-PLAN.md). Synthetic data.
.PHONY: test-degday
test-degday:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -o ../build-test/degday_test ../tests/degday_test.c degday.c -lm
	../build-test/degday_test

# nightuse.c: what a house uses at night, from the electricity counters; when it is more than normal. Made-up house.
.PHONY: test-nightuse
test-nightuse:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -o ../build-test/nightuse_test ../tests/nightuse_test.c nightuse.c degday.c -lm
	../build-test/nightuse_test

# meteradapter.c: the power of the house is happ_pwrusage's, not that of a plug or of one channel of the meter.
.PHONY: test-meter-notify
test-meter-notify:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover -fno-omit-frame-pointer -I. -Ilvgl \
	    -o ../build-test/meter_notify_test ../tests/meter_notify_test.c -lm -pthread
	../build-test/meter_notify_test

# month_report.c: the web page /maand. Made-up house, clock, weather and prices. MONTH_HTML=<folder> keeps the pages.
.PHONY: test-month-report
test-month-report:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover -fno-omit-frame-pointer -Dtime=fake_time -Dusleep=fake_usleep -I. -Ilvgl \
	    -o ../build-test/month_report_test ../tests/month_report_test.c nightuse.c degday.c -lm
	../build-test/month_report_test

# stats_night.c: reading the nights from the history on a worker thread, and the message in the morning. Made-up meter and clock.
.PHONY: test-stats-night test-stats-night-tsan
test-stats-night:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer -Dtime=fake_time -I. -Ilvgl \
	    -o ../build-test/stats_night_test ../tests/stats_night_test.c nightuse.c degday.c -lm -pthread
	../build-test/stats_night_test
test-stats-night-tsan:
	@mkdir -p ../build-test
	gcc -O1 -g -fsanitize=thread -Dtime=fake_time -I. -Ilvgl \
	    -o ../build-test/stats_night_tsan ../tests/stats_night_test.c nightuse.c degday.c -lm -pthread
	$(shell setarch -R true 2>/dev/null && echo setarch -R) ../build-test/stats_night_tsan

# month_note.c: the message that the monthly report is ready. Made-up history and clock.
.PHONY: test-month-note test-month-note-tsan
test-month-note:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer -Dtime=fake_time -I. -Ilvgl \
	    -o ../build-test/month_note_test ../tests/month_note_test.c -pthread
	../build-test/month_note_test
test-month-note-tsan:
	@mkdir -p ../build-test
	gcc -O1 -g -fsanitize=thread -Dtime=fake_time -I. -Ilvgl -o ../build-test/month_note_tsan ../tests/month_note_test.c -pthread
	$(shell setarch -R true 2>/dev/null && echo setarch -R) ../build-test/month_note_tsan

# The server's script that collects the daily temperatures for it, with a made-up KNMI (no network).
.PHONY: test-daytemp
test-daytemp:
	python3 ../../server/daytemp/test_daytemp.py

# daytemp.c: the Toon's side of it: which station, fetching, checking, the copy on flash. Made-up server and clock.
.PHONY: test-daytemp-toon test-daytemp-toon-tsan
test-daytemp-toon:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer -DSIM -Dtime=fake_time -I. -Ilvgl \
	    -o ../build-test/daytemp_toon_test ../tests/daytemp_toon_test.c degday.c -lm -pthread
	../build-test/daytemp_toon_test
test-daytemp-toon-tsan:
	@mkdir -p ../build-test
	gcc -O1 -g -fsanitize=thread -DSIM -Dtime=fake_time -I. -Ilvgl \
	    -o ../build-test/daytemp_toon_tsan ../tests/daytemp_toon_test.c degday.c -lm -pthread
	$(shell setarch -R true 2>/dev/null && echo setarch -R) ../build-test/daytemp_toon_tsan

# preset_temps.c: the stands' temperatures for the thermostat screen, read in the background; a slow thermostat.
.PHONY: test-preset-temps
test-preset-temps:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=thread -Dtime=fake_time -I. -Ilvgl \
	    -o ../build-test/preset_temps_test ../tests/preset_temps_test.c -pthread
	$(shell setarch -R true 2>/dev/null && echo setarch -R) ../build-test/preset_temps_test

# sensors.c: one humidity source at a time (stock firmware has three that differ).
.PHONY: test-humidity
test-humidity:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -Dfopen=fopen_test -D_GNU_SOURCE -o ../build-test/humidity_test ../tests/humidity_test.c sensors.c -lm
	../build-test/humidity_test

# waterpress.h: the water pressure at rest, for the Ketel page.
.PHONY: test-waterpress
test-waterpress:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -o ../build-test/waterpress_test ../tests/waterpress_test.c -lm
	../build-test/waterpress_test

# layout_move.c: where a tile can go in the layout editors (steps and jumps)
.PHONY: test-layoutmove
test-layoutmove:
	@mkdir -p ../build-test
	gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -o ../build-test/layout_move_test ../tests/layout_move_test.c layout_move.c
	../build-test/layout_move_test

# Every host-side unit test, under ASan and UBSan. CI runs this in the "unit" job.
.PHONY: test
test: test-quby-otm test-otgw-api test-thermo-sunday test-humidity test-waterpress test-preset-temps test-degday test-nightuse test-month-report test-meter-notify test-stats-night test-stats-night-tsan test-month-note test-month-note-tsan test-daytemp test-daytemp-toon test-daytemp-toon-tsan test-waste test-wastefetch test-fetchcache test-homey test-solar test-day-balance test-day-avg test-use-sun test-gas-rewrite test-gas-flow test-stats-now test-energy-loggers test-energy-mix test-energy-rrd test-ha-gone test-hist-retry test-hist-late test-schedule test-hist test-zwave-own test-retoon-json test-setpoint-hold test-touch-tap test-retoon-start test-data-dir test-quit-now test-healthcheck test-rrd-uuid test-tiles test-tile-rot test-msgs test-sound test-minijson test-update test-update-tsan test-update-view test-sysinfo test-ble test-radar test-camera test-sonos-say test-stock-api test-hostparse test-backup test-layoutmove
