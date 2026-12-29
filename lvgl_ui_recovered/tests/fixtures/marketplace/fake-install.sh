#!/bin/sh
# fake-install.sh: a stand-in for /mnt/data/integrations-install.sh in the sim (TOONUI_INSTALL_HELPER) and the tests.
# <id>            "installs": takes a second, then writes the app's manifest (version from $SIM_CATALOG) into $TOONUI_INTEG_ROOT
# remove <id> [--purge]   "removes" it
set -eu
R=${TOONUI_INTEG_ROOT:?}
if [ "${1:-}" = remove ]; then rm -rf "$R/${2:?}"; exit 0; fi
ID=${1:?}
sleep "${FAKE_INSTALL_SECS:-1}"
V=$(tr -d '\n' < "${SIM_CATALOG:?}" | sed -E "s/.*\"id\": \"$ID\"[^}]*\"version\": \"([^\"]*)\".*/\1/")
N=$(tr -d '\n' < "$SIM_CATALOG" | sed -E "s/.*\"id\": \"$ID\"[^}]*\"name\": \"([^\"]*)\".*/\1/")
mkdir -p "$R/$ID"
printf '{ "id": "%s", "name": "%s", "version": "%s", "service_id": "%s",\n  "tile": { "title": "%s", "value_field": "v", "subtitle_field": "sub" } }\n' "$ID" "$N" "$V" "$ID" "$N" > "$R/$ID/manifest.json"
