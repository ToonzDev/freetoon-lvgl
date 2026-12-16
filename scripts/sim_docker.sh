#!/bin/sh
# Build the simulator in the freetoon-sim:1 Docker image and run a command with it.
# Usage: scripts/sim_docker.sh <sim|sim1> [command run in the repo root, in the container]
# e.g.   scripts/sim_docker.sh sim1 'build-sim1/toonui-sim1 settings /w/out.ppm smodal:anim'
T=${1:-sim1}; shift
ROOT=$(cd "$(dirname "$0")/.." && pwd)
PARENT=$(dirname "$ROOT"); NAME=$(basename "$ROOT")
case $T in sim1) D=build-sim1; B=toonui-sim1;; *) D=build-sim; B=toonui-sim;; esac
# The repo is mounted from the host and owned by another uid, so git (the Makefile's
# `git describe` version stamp) needs safe.directory. Only build errors are shown; the
# final grep drops the image's harmless loader and git warnings.
docker run --rm -v "$PARENT":/h -w "/h/$NAME/lvgl_ui_recovered/src" freetoon-sim:1 sh -c "
  git config --global --add safe.directory '*'
  make -j6 TARGET=$T 2>&1 | grep -E 'error|\*\*\*' | head -20
  cd /h/$NAME/lvgl_ui_recovered && $*" 2>&1 | grep -v 'WARNING: Error loading\|^fatal: not a git'
