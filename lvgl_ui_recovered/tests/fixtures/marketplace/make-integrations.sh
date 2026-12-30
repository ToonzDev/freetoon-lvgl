#!/bin/sh
# make-integrations.sh <dir>: fake installed apps for the sim and the tests (TOONUI_INTEG_ROOT=<dir>).
# Seven apps from catalog.json (two of them with an older version: Sonos and AEX have an update) and one that is
# no longer in the catalog (Oude app: "Niet meer in de catalogus").
D=${1:?usage: make-integrations.sh <dir>}
mkdir -p "$D"
app() {   # id name version
  mkdir -p "$D/$1"
  printf '{ "id": "%s", "name": "%s", "version": "%s", "service_id": "%s",\n  "tile": { "title": "%s", "value_field": "v", "subtitle_field": "sub" } }\n' "$1" "$2" "$3" "$1" "$2" > "$D/$1/manifest.json"
}
app homeassistant "Home Assistant" 1.0.0
app inverters "Omvormers" 0.7.1
app temperaturelogger "Temperatuur Logger" 1.0.0
app sonos "Sonos Player" 1.0.9
app stocks "AEX & Aandelen" 1.0.5
app verkeer "Verkeer" 0.1.2
app agenda "Agenda & Kalender" 1.0.0
app oudeapp "Oude app" 1.0.0
