#!/bin/sh
# Run the simulator with a window you can click in, on a Mac (or any host with Docker),
# without installing XQuartz: the simulator draws on a virtual screen inside the container
# and a VNC server shows it; open it with the Screen Sharing app.
#
#   scripts/sim_gui_mac.sh [sim1|sim] [data_dir]
#
#   sim1 = Toon 1 (800x480, default)   sim = Toon 2 (1024x600)
#   data_dir: a folder with a toonui.cfg (and toonui_layout.cfg) to start from, relative to
#             lvgl_ui_recovered/ (default: .gui-data, made empty on first use).
#
# Then: Finder > Go > Connect to Server > vnc://localhost:5901  (password: freetoon).
# The port is only open on this Mac (127.0.0.1). Stop with Ctrl-C here, or: docker stop freetoon-sim-gui
# The first run installs a VNC server in the container (needs internet, about a minute).
# SIM_* variables are passed on to the simulator, for example mock solar and water meters:
#   SIM_ZW_DATA=1 scripts/sim_gui_mac.sh        (or later: docker exec freetoon-sim-gui touch /tmp/sim_zonwater)
set -eu
T=${1:-sim1}
DATA=${2:-.gui-data}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
PARENT=$(dirname "$ROOT"); NAME=$(basename "$ROOT")
case $T in
  sim1) B=build-sim1/toonui-sim1; RES=800x480;;
  *)    B=build-sim/toonui-sim;   RES=1024x600; T=sim;;
esac
mkdir -p "$ROOT/lvgl_ui_recovered/$DATA"
# build first (same as the other simulator scripts); stays quiet unless it fails
sh "$ROOT/scripts/sim_docker.sh" "$T" "test -x $B && echo built" >/dev/null || true
docker rm -f freetoon-sim-gui >/dev/null 2>&1 || true
SIMENV=""
for v in $(env | sed -n 's/^\(SIM_[A-Za-z0-9_]*\)=.*/\1/p'); do SIMENV="$SIMENV -e $v"; done
echo "Starting the $T simulator ($RES). Open vnc://localhost:5901 (Finder > Go > Connect to Server)."
docker run --rm --name freetoon-sim-gui -p 127.0.0.1:5901:5901 \
  -v "$PARENT":/h -w "/h/$NAME/lvgl_ui_recovered" \
  -e "TOONUI_DATA_DIR=/h/$NAME/lvgl_ui_recovered/$DATA" $SIMENV freetoon-sim:1 sh -c "
    export DEBIAN_FRONTEND=noninteractive
    command -v xdotool >/dev/null || { apt-get update -qq && apt-get install -y -qq xvfb x11vnc xdotool >/dev/null; }
    Xvfb :1 -screen 0 ${RES}x24 >/dev/null 2>&1 &
    sleep 1
    x11vnc -display :1 -forever -passwd freetoon -rfbport 5901 -quiet -noxdamage -wait 20 -defer 20 -nap >/dev/null 2>&1 &
    ( sleep 4; DISPLAY=:1 xdotool search --name 'FreeToon Simulator' windowmove 0 0 ) &   # the window opens at +100+100: cut off on this screen
    # exit code 42 = the sim asks for a UI restart (e.g. after saving a layout): start it again
    while :; do ( sleep 4; DISPLAY=:1 xdotool search --name 'FreeToon Simulator' windowmove 0 0 ) & DISPLAY=:1 $B gui; rc=\$?; [ \$rc -eq 42 ] || exit \$rc; echo '[sim] restarting'; done" 2>&1 | grep -v 'WARNING: Error loading config'
