#!/bin/sh
# Run the sim on the Marktplaats screen with ALL apps, no network (STYLEGUIDE 9.2, docs/ui-polish).
# Usage: scripts/sim_marketplace.sh <sim|sim1> <out_dir under the repo's parent> [steps of the sim...]
# e.g.   scripts/sim_marketplace.sh sim1 ../shots wait:1200 shot:/h/shots/a.ppm
# What it sets: SIM_CATALOG = tests/fixtures/marketplace/catalog.json (23 apps), TOONUI_INTEG_ROOT = a copy of the
# fake installed apps (make-integrations.sh: 7 apps, Sonos and AEX with an update, one no longer in the catalog),
# TOONUI_INSTALL_HELPER = fake-install.sh (Installeren / Verwijderen / Update work on that copy).
# Inside the sim_docker.sh container the repo is /h/<name>; steps may use /h paths.
T=${1:-sim1}; shift
ROOT=$(cd "$(dirname "$0")/.." && pwd); NAME=$(basename "$ROOT")
B=toonui-sim; [ "$T" = sim1 ] && B=toonui-sim1
F=tests/fixtures/marketplace
sh "$ROOT/scripts/sim_docker.sh" "$T" "rm -rf /tmp/mk_integ && sh $F/make-integrations.sh /tmp/mk_integ &&
  SIM_CATALOG=\$PWD/$F/catalog.json TOONUI_INTEG_ROOT=/tmp/mk_integ TOONUI_INSTALL_HELPER=\$PWD/$F/fake-install.sh SIM_CATALOG_SLOW=$SIM_CATALOG_SLOW FAKE_INSTALL_SECS=${FAKE_INSTALL_SECS:-1} \
  SIM_LANG=\${SIM_LANG:-nl} SIM_ANIM=0 build-$T/$B marketplace $*"
