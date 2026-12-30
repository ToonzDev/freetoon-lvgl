#!/bin/sh
# Layout checker over the matrix language (nl, en) x theme (dark, light).
# Usage: scripts/ui_check_matrix.sh <toonui-sim binary> [out_dir]
# Needs a sim build (TARGET=sim or sim1). Prints one count line per combination.
# Exit 1 when a finding is not in scripts/ui_check_allow.txt (if that file exists).
#
# A finding is compared by screen + kind + text, not by position or size, so a label that
# moves a pixel does not break the check. Allow-list lines are written in the same form:
#   [check] <screen> <KIND> "<text>"
# Lines starting with # and empty lines are ignored.
#
# The clock tiles show the wall-clock minutes, and some digit pairs ("00", "08") do not fit
# their box, so the result used to depend on the time of day. The sim runs under libfaketime
# with a frozen clock (CHECK_TIME, default 2026-12-01 12:34:56) when `faketime` is installed
# (apt install faketime). Without it a note is printed and the result varies with the time.
BIN=$1; OUT=${2:-/tmp/ui_check}; mkdir -p "$OUT"
CHECK_TIME=${CHECK_TIME:-2026-12-01 12:34:56}
if command -v faketime >/dev/null 2>&1; then
  frozen() { faketime -f "@$CHECK_TIME" "$@"; }
else
  frozen() { "$@"; }
  echo "[matrix] note: faketime not installed, clock tiles use the real time (result may vary)"
fi
HERE=$(cd "$(dirname "$0")" && pwd)
# Data modes (SIM_DATA in sim.c): normal full empty long extreme. Default is normal only, as in CI.
#   DATA_MODES="normal full empty long extreme" sh scripts/ui_check_matrix.sh <bin>
# normal uses scripts/ui_check_allow.txt; another mode uses that file plus
# scripts/ui_check_allow_<mode>.txt when it exists (known findings of that mode, same
# format, may only shrink).
DATA_MODES=${DATA_MODES:-normal}
# [check] <screen> <KIND> "<text>" x,y WxH  detail   ->   [check] <screen> <KIND> "<text>"
norm() { sed -E 's/^(.*") -?[0-9]+,-?[0-9]+ [0-9]+x[0-9]+ .*$/\1/' | sed -E 's/  +/ /g'; }
fail=0
for data in $DATA_MODES; do
ALLOW="$HERE/ui_check_allow.txt"
ALLOW_MODE=/dev/null
[ "$data" != normal ] && [ -f "$HERE/ui_check_allow_$data.txt" ] && ALLOW_MODE="$HERE/ui_check_allow_$data.txt"
for lang in nl en; do
  for light in 0 1; do
    tag="$lang-light$light"
    [ "$data" != normal ] && tag="$data-$tag"
    mkdir -p "$OUT/$tag"
    frozen env SIM_DATA=$data SIM_ANIM=0 SIM_CHECK=1 SIM_LANG=$lang SIM_LIGHT=$light "$BIN" all "$OUT/$tag" 2>/dev/null \
      | grep '^\[check\]' > "$OUT/$tag.txt"
    n=$(wc -l < "$OUT/$tag.txt" | tr -d ' ')
    new=$n
    if [ -f "$ALLOW" ]; then
      cat "$ALLOW" "$ALLOW_MODE" | grep -v -e '^#' -e '^$' | sed -E 's/  +/ /g' > "$OUT/allow.norm"
      norm < "$OUT/$tag.txt" | grep -v -x -F -f "$OUT/allow.norm" > "$OUT/$tag.new" || true
      new=$(wc -l < "$OUT/$tag.new" | tr -d ' ')
      [ "$new" -gt 0 ] && { echo "[matrix] NEW findings (data=$data $tag):"; sed 's/^/    /' "$OUT/$tag.new"; }
    fi
    echo "[matrix] data=$data $tag: $n findings, $new not in allow-list"
    [ "$new" -gt 0 ] && fail=1
  done
done
done
# Agenda scenario: the agenda tile alone in a custom layout, filled with many events
# (SIM_CAL_MANY: three a day, all-day ones too, long titles), at the sizes users pick,
# plus the full-screen agenda. The default mock has no events, so the normal run only
# sees "Agenda uit"; a time that did not fit its column ("08:3" cut off on Toon 1 after
# the font step) was missed. Findings are named agenda_<W>x<H> / calendar, and compared
# with the same allow-list.
AGENDA_SIZES=${AGENDA_SIZES:-2x2 3x2 3x4 4x3 6x4}
ALLOW_AG=/dev/null
[ -f "$HERE/ui_check_allow.txt" ] && ALLOW_AG="$HERE/ui_check_allow.txt"
grep -v -e '^#' -e '^$' "$ALLOW_AG" | sed -E 's/  +/ /g' > "$OUT/allow_agenda.norm"
for lang in nl en; do
  for light in 0 1; do
    tag="agenda-$lang-light$light"
    # English runs with three calendars (SIM_CAL_FEEDS: colour bars on), Dutch with one
    FEEDS=; [ $lang = en ] && FEEDS=SIM_CAL_FEEDS=1
    mkdir -p "$OUT/$tag"
    : > "$OUT/$tag.txt"
    for S in $AGENDA_SIZES; do
      W=${S%x*}; H=${S#*x}
      LD="$OUT/$tag/layout_$S"; mkdir -p "$LD"
      # LT_CALENDAR is tile number 5 in layout.h (tile=<LT>,page,col,row,w,h,visible,slot);
      # column 6, row 2: right of the home thermostat block and below the top-right buttons
      echo "tile=5,0,6,2,$W,$H,1,-1" > "$LD/toonui_layout.cfg"
      frozen env $FEEDS SIM_DEMO=1 SIM_CAL=1 SIM_CAL_MANY=1 SIM_ANIM=0 SIM_CHECK=1 SIM_CHECK_NAME=agenda_$S \
        SIM_LANG=$lang SIM_LIGHT=$light TOONUI_SIM_CUSTOM_LAYOUT=1 TOONUI_DATA_DIR="$LD" \
        "$BIN" home "$OUT/$tag/agenda_$S.ppm" 2>/dev/null | grep '^\[check\]' >> "$OUT/$tag.txt"
    done
    frozen env $FEEDS SIM_DEMO=1 SIM_CAL=1 SIM_CAL_MANY=1 SIM_ANIM=0 SIM_CHECK=1 SIM_LANG=$lang SIM_LIGHT=$light \
      "$BIN" calendar "$OUT/$tag/calendar.ppm" 2>/dev/null | grep '^\[check\]' >> "$OUT/$tag.txt"
    n=$(wc -l < "$OUT/$tag.txt" | tr -d ' ')
    norm < "$OUT/$tag.txt" | grep -v -x -F -f "$OUT/allow_agenda.norm" > "$OUT/$tag.new" || true
    new=$(wc -l < "$OUT/$tag.new" | tr -d ' ')
    [ "$new" -gt 0 ] && { echo "[matrix] NEW findings ($tag):"; sed 's/^/    /' "$OUT/$tag.new"; }
    echo "[matrix] $tag: $n findings, $new not in allow-list"
    [ "$new" -gt 0 ] && fail=1
  done
done
# Marktplaats with all apps of tests/fixtures/marketplace (SIM_CATALOG, no network): the list, the "Overige" filter
# and the Info... popup of an app with a long text. The normal run has no catalog and sees an empty list.
# The taps are in design px (1024x600) and scaled to this binary's screen.
ALLOW_MK=/dev/null
[ -f "$HERE/ui_check_allow.txt" ] && ALLOW_MK="$HERE/ui_check_allow.txt"
grep -v -e '^#' -e '^$' "$ALLOW_MK" | sed -E 's/  +/ /g' > "$OUT/allow_market.norm"
MKF="$HERE/../lvgl_ui_recovered/tests/fixtures/marketplace"
case "$BIN" in *sim1*) MS=0.78125;; *) MS=1;; esac
pt() { awk -v x="$1" -v y="$2" -v s="$MS" 'BEGIN{printf "%d,%d", x*s, y*s}'; }
for lang in nl en; do
  for light in 0 1; do
    tag="marktplaats-$lang-light$light"
    mkdir -p "$OUT/$tag"
    : > "$OUT/$tag.txt"
    rm -rf "$OUT/$tag/integ"; sh "$MKF/make-integrations.sh" "$OUT/$tag/integ"
    run_mk() {   # name, then the steps
      nm=$1; shift
      frozen env SIM_CATALOG="$MKF/catalog.json" TOONUI_INTEG_ROOT="$OUT/$tag/integ" TOONUI_INSTALL_HELPER="$MKF/fake-install.sh" \
        SIM_ANIM=0 SIM_CHECK=1 SIM_CHECK_NAME=marktplaats_$nm SIM_LANG=$lang SIM_LIGHT=$light \
        "$BIN" marketplace "$OUT/$tag/$nm.ppm" wait:1500 "$@" wait:200 2>/dev/null | grep '^\[check\]' >> "$OUT/$tag.txt"
    }
    run_mk alles
    run_mk overige "$(pt 147 502)"
    run_mk geinstalleerd "$(pt 147 158)"
    run_mk info "$(pt 764 107)"
    run_mk vraag "$(pt 147 158)" "$(pt 910 239)"      # Geinstalleerd, then Verwijderen... of the third app (Agenda)
    n=$(wc -l < "$OUT/$tag.txt" | tr -d ' ')
    norm < "$OUT/$tag.txt" | grep -v -x -F -f "$OUT/allow_market.norm" > "$OUT/$tag.new" || true
    new=$(wc -l < "$OUT/$tag.new" | tr -d ' ')
    [ "$new" -gt 0 ] && { echo "[matrix] NEW findings ($tag):"; sed 's/^/    /' "$OUT/$tag.new"; }
    echo "[matrix] $tag: $n findings, $new not in allow-list"
    [ "$new" -gt 0 ] && fail=1
  done
done
# Settings: each group of the sidebar page on its own (the normal run only sees the first one),
# including the pane of every group at both languages and themes. Same allow-list.
ALLOW_ST=/dev/null
[ -f "$HERE/ui_check_allow.txt" ] && ALLOW_ST="$HERE/ui_check_allow.txt"
grep -v -e '^#' -e '^$' "$ALLOW_ST" | sed -E 's/  +/ /g' > "$OUT/allow_settings.norm"
for lang in nl en; do
  for light in 0 1; do
    tag="settings-$lang-light$light"
    mkdir -p "$OUT/$tag"
    : > "$OUT/$tag.txt"
    for G in 0 1 2 3 4; do
      frozen env SIM_ANIM=0 SIM_CHECK=1 SIM_CHECK_NAME=settings_g$G SIM_SETTINGS_GROUP=$G \
        SIM_LANG=$lang SIM_LIGHT=$light "$BIN" settings "$OUT/$tag/g$G.ppm" 2>/dev/null | grep '^\[check\]' >> "$OUT/$tag.txt"
    done
    n=$(wc -l < "$OUT/$tag.txt" | tr -d ' ')
    norm < "$OUT/$tag.txt" | grep -v -x -F -f "$OUT/allow_settings.norm" > "$OUT/$tag.new" || true
    new=$(wc -l < "$OUT/$tag.new" | tr -d ' ')
    [ "$new" -gt 0 ] && { echo "[matrix] NEW findings ($tag):"; sed 's/^/    /' "$OUT/$tag.new"; }
    echo "[matrix] $tag: $n findings, $new not in allow-list"
    [ "$new" -gt 0 ] && fail=1
  done
done
# Thermostat screen in every state that changes its texts: the week schedule with the longest switch text
# (Comfort at 07:00), "vandaag als" / "morgen als" running, holiday, Handmatig, and the day popup (SIM_DAYAS,
# SIM_SCHED_COMFORT, SIM_HOLIDAY, SIM_MANUAL in sim.c). The normal run only sees the thermostat at rest.
ALLOW_TH=/dev/null
[ -f "$HERE/ui_check_allow.txt" ] && ALLOW_TH="$HERE/ui_check_allow.txt"
grep -v -e '^#' -e '^$' "$ALLOW_TH" | sed -E 's/  +/ /g' > "$OUT/allow_thermo.norm"
# "Vandaag en morgen" in the popup, for this binary's screen (the steps are in pixels of the Toon)
case "$BIN" in *sim1*) BOTH=580,34;; *) BOTH=742,42;; esac
for lang in nl en; do
  for light in 0 1; do
    tag="thermostat-$lang-light$light"
    mkdir -p "$OUT/$tag"
    : > "$OUT/$tag.txt"
    run_th() {   # name, env..., then the steps after "--"
      nm=$1; shift; envs=""; while [ "$1" != "--" ]; do envs="$envs $1"; shift; done; shift
      frozen env $envs SIM_SCHED_COMFORT=1 SIM_ANIM=0 SIM_CHECK=1 SIM_CHECK_NAME=thermostat_$nm SIM_LANG=$lang SIM_LIGHT=$light \
        "$BIN" thermostat "$OUT/$tag/$nm.ppm" "$@" 2>/dev/null | grep '^\[check\]' >> "$OUT/$tag.txt"
    }
    run_th rest A=1 --
    run_th vandaag_als SIM_DAYAS=t5 --
    run_th morgen_als SIM_DAYAS=m6 --
    run_th beide_als SIM_DAYAS=b3 --
    run_th vakantie SIM_HOLIDAY=3 --
    run_th handmatig SIM_MANUAL=1 --
    run_th popup A=1 -- 336,430
    run_th popup_loopt SIM_DAYAS=m6 -- 336,430
    run_th popup_beide A=1 -- 336,430 $BOTH
    n=$(wc -l < "$OUT/$tag.txt" | tr -d ' ')
    norm < "$OUT/$tag.txt" | grep -v -x -F -f "$OUT/allow_thermo.norm" > "$OUT/$tag.new" || true
    new=$(wc -l < "$OUT/$tag.new" | tr -d ' ')
    [ "$new" -gt 0 ] && { echo "[matrix] NEW findings ($tag):"; sed 's/^/    /' "$OUT/$tag.new"; }
    echo "[matrix] $tag: $n findings, $new not in allow-list"
    [ "$new" -gt 0 ] && fail=1
  done
done
# Boiler "Alle velden" (OTGW): every scenario of the simulator's made-up values (otgw_api.c), and the Overig popup.
# The values arrive from a worker thread, so the page is filmed for a while before the check looks at it.
ALLOW_OG=/dev/null
[ -f "$HERE/ui_check_allow.txt" ] && ALLOW_OG="$HERE/ui_check_allow.txt"
grep -v -e '^#' -e '^$' "$ALLOW_OG" | sed -E 's/  +/ /g' > "$OUT/allow_otgw.norm"
for lang in nl en; do
  for light in 0 1; do
    tag="otgw-$lang-light$light"
    mkdir -p "$OUT/$tag"
    : > "$OUT/$tag.txt"
    for sc in normaal meldingen zonder_tellers veel geen_overig oud geen_otmonitor wachten; do
      frozen env SIM_OTGW_DATA=$sc SIM_ANIM=0 SIM_CHECK=1 SIM_CHECK_NAME=otgw_$sc SIM_LANG=$lang SIM_LIGHT=$light \
        "$BIN" heater "$OUT/$tag/$sc.ppm" film:"$OUT/$tag/f_$sc":60 2>/dev/null | grep '^\[check\]' >> "$OUT/$tag.txt"
    done
    frozen env SIM_OTGW_DATA=veel SIM_ANIM=0 SIM_CHECK=1 SIM_CHECK_NAME=otgw_popup SIM_LANG=$lang SIM_LIGHT=$light \
      "$BIN" heater "$OUT/$tag/popup.ppm" film:"$OUT/$tag/f_p":60 648,32 film:"$OUT/$tag/f_q":20 2>/dev/null | grep '^\[check\]' >> "$OUT/$tag.txt"
    frozen env SIM_OTGW_DATA=meldingen SIM_ANIM=0 SIM_CHECK=1 SIM_CHECK_NAME=otgw_meldingen_popup SIM_LANG=$lang SIM_LIGHT=$light \
      "$BIN" heater "$OUT/$tag/mpopup.ppm" film:"$OUT/$tag/f_m":60 200,316 film:"$OUT/$tag/f_n":20 2>/dev/null | grep '^\[check\]' >> "$OUT/$tag.txt"
    n=$(wc -l < "$OUT/$tag.txt" | tr -d ' ')
    norm < "$OUT/$tag.txt" | grep -v -x -F -f "$OUT/allow_otgw.norm" > "$OUT/$tag.new" || true
    new=$(wc -l < "$OUT/$tag.new" | tr -d ' ')
    [ "$new" -gt 0 ] && { echo "[matrix] NEW findings ($tag):"; sed 's/^/    /' "$OUT/$tag.new"; }
    echo "[matrix] $tag: $n findings, $new not in allow-list"
    [ "$new" -gt 0 ] && fail=1
  done
done
# The round thermostat tile (tile_dial.c) at every size that has a layout of its own, in the states that change its
# texts: heating with a percentage, pre-heating, Handmatig, "vandaag als donderdag" (the longest day) and no answer from
# the boiler. Five at a time. Findings are named dial_<W>x<H>_<state>.
DIAL_SIZES=${DIAL_SIZES:-2x2 3x2 4x2 2x3 3x3 4x3 2x4 3x4 4x4 6x4 3x5}
ALLOW_DI=/dev/null
[ -f "$HERE/ui_check_allow.txt" ] && ALLOW_DI="$HERE/ui_check_allow.txt"
grep -v -e '^#' -e '^$' "$ALLOW_DI" | sed -E 's/  +/ /g' > "$OUT/allow_dial.norm"
for lang in nl en; do
  for light in 0 1; do
    tag="dial-$lang-light$light"
    mkdir -p "$OUT/$tag"
    for S in $DIAL_SIZES; do
      for st in "heat SIM_OT=1 SIM_MOD=45" "pre SIM_PREHEAT=2" "manual SIM_MANUAL=1" "als SIM_DAYAS=t3" "off SIM_OFFLINE=1"; do
        nm=${S}_${st%% *}; LD="$OUT/$tag/layout_$nm"; mkdir -p "$LD"
        echo "tile=20,0,0,0,${S%x*},${S#*x},1,-1" > "$LD/toonui_layout.cfg"      # LT_THERMO_DIAL in layout.h
        { frozen env ${st#* } SIM_ANIM=0 SIM_CHECK=1 SIM_CHECK_NAME=dial_$nm SIM_LANG=$lang SIM_LIGHT=$light \
            TOONUI_SIM_CUSTOM_LAYOUT=1 TOONUI_DATA_DIR="$LD" "$BIN" home "$OUT/$tag/$nm.ppm" > "$OUT/$tag/$nm.txt" 2>/dev/null
          [ -s "$OUT/$tag/$nm.ppm" ] || echo "[check] dial_$nm NOPICTURE \"the simulator made no picture\" 0,0 0x0 -" >> "$OUT/$tag/$nm.txt"; } &
      done
      wait
    done
    cat "$OUT/$tag"/*.txt | grep '^\[check\]' > "$OUT/$tag.txt" || true
    n=$(wc -l < "$OUT/$tag.txt" | tr -d ' ')
    norm < "$OUT/$tag.txt" | grep -v -x -F -f "$OUT/allow_dial.norm" > "$OUT/$tag.new" || true
    new=$(wc -l < "$OUT/$tag.new" | tr -d ' ')
    [ "$new" -gt 0 ] && { echo "[matrix] NEW findings ($tag):"; sed 's/^/    /' "$OUT/$tag.new"; }
    echo "[matrix] $tag: $n findings, $new not in allow-list"
    [ "$new" -gt 0 ] && fail=1
  done
done
exit $fail
