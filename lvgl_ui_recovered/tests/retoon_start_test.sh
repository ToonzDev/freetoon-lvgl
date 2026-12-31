#!/bin/sh
# scripts/retoon/freetoon-retoon.sh install-retoon / start-retoon (#179) with a fake root: a small retoon.sh stands in
# for ReToon's and says what it was given; curl is a stand-in too and counts. No Toon, no network.
H=$(cd "$(dirname "$0")/../.." && pwd)/scripts/retoon/freetoon-retoon.sh
T=$(mktemp -d) || exit 1
trap 'rm -rf "${T:?}"' EXIT
n=0; bad=0
ok() { n=$((n + 1)); if ! eval "$2"; then bad=$((bad + 1)); echo "FAIL: $1"; cat "$T/out"; fi; }
mkdir -p "$T/bin" "$T/web" "$T/data/toon-os" "$T/tmp" "$T/p3"
cat > "$T/web/retoon.sh" <<'E'
D=$(dirname "$0"); echo "RAN $1 board=$(cat "$FT_TMP/retoon.board") images=$([ -e "$D/images.url" ] && echo yes || echo no)"
cat "$D"/files-*.sha256 2>/dev/null | sed 's/^/LIST /'
E
echo awk > "$T/web/thermostat.awk"; echo http://x > "$T/web/images.url"
cat > "$T/bin/curl" <<'E'
#!/bin/sh
echo x >> "$T/curls"; [ -e "$T/offline" ] && exit 7
while [ $# -gt 1 ]; do [ "$1" = -o ] && o=$2; shift; done
cp "$T/web/${1##*/}" "$o"
E
chmod +x "$T/bin/curl"; export T
# the helper with the checksums of the stand-ins
S1=$(sha256sum < "$T/web/retoon.sh" | cut -d ' ' -f 1); S2=$(sha256sum < "$T/web/thermostat.awk" | cut -d ' ' -f 1); S3=$(sha256sum < "$T/web/images.url" | cut -d ' ' -f 1)
sed -e "s/[0-9a-f]\{64\}  retoon.sh/$S1  retoon.sh/" -e "s/[0-9a-f]\{64\}  thermostat.awk/$S2  thermostat.awk/" -e "s/[0-9a-f]\{64\}  images.url/$S3  images.url/" "$H" > "$T/h.sh"
run() { : > "$T/curls"; FT_DATA="$T/data" FT_TMP="$T/tmp" FT_P3="$T/p3" PATH="$T/bin:$PATH" sh "$T/h.sh" "$@" > "$T/out" 2>&1; rc=$?; }
curls() { grep -c x "$T/curls"; }
st() { cat "$T/tmp/retoon.status"; }

run install-retoon toon2
ok "install: retoon.sh runs with images.url (the newest)" 'grep -q "RAN install board=toon2 images=yes" "$T/out"'
ok "install: no list of files" '! grep -q LIST "$T/out"'
ok "install: three downloads the first time" '[ "$(curls)" = 3 ]'

run start-retoon toon2
ok "start, nothing there: an error" '[ $rc = 1 ] && st | grep -q "\"error\".*not complete" && ! grep -q RAN "$T/out"'
printf 'hsqsROOT' > "$T/data/toon-os/rootfs.squashfs"; printf '\047\005\031\126BOOT' > "$T/data/toon-os/boot.scr"
echo k > "$T/p3/toon2-zImage"; echo d > "$T/p3/toon2.dtb"
run start-retoon toon2
ok "start, one file missing: an error" '[ $rc = 1 ] && st | grep -q "not complete" && grep -q "initrd.cpio.gz.u-boot is missing" "$T/out" && ! grep -q RAN "$T/out"'
echo i > "$T/p3/toon2-initrd.cpio.gz.u-boot"
touch "$T/offline"
run start-retoon toon2
ok "start: without images.url, so nothing is downloaded" 'grep -q "RAN install board=toon2 images=no" "$T/out"'
ok "start: the kept installer, no internet needed" '[ "$(curls)" = 0 ]'
ok "start: the five files of a Toon 2 in the list" '[ "$(grep -c LIST "$T/out")" = 5 ]'
s=$(sha256sum < "$T/data/toon-os/rootfs.squashfs" | cut -d " " -f 1)
ok "start: with their real checksums" 'grep -q "^LIST $s  rootfs.squashfs\$" "$T/out"'

echo broken >> "$T/data/freetoon-retoon/installer/retoon.sh"
run start-retoon toon2
ok "a changed kept installer is not used; offline: an error" '[ $rc = 1 ] && st | grep -q "Cannot download" && ! grep -q RAN "$T/out"'
rm -f "${T:?}/offline"
run start-retoon toon2
ok "online: only that file again" '[ "$(curls)" = 1 ] && grep -q RAN "$T/out"'

printf '\047\005\031\126KERN' > "$T/data/toon-os/uImage-toon1-flash"
run start-retoon toon1
ok "start on a Toon 1: its two files" 'grep -q "RAN install board=toon1 images=no" "$T/out" && [ "$(grep -c LIST "$T/out")" = 2 ]'
printf 'junk' > "$T/data/toon-os/rootfs.squashfs"
run start-retoon toon1
ok "a rootfs that is none: an error" '[ $rc = 1 ] && ! grep -q RAN "$T/out"'
printf 'hsqsROOT' > "$T/data/toon-os/rootfs.squashfs"

echo evil > "$T/web/retoon.sh"; echo broken > "$T/data/freetoon-retoon/installer/retoon.sh"
run start-retoon toon2
ok "a download with another checksum does not run" '[ $rc = 1 ] && st | grep -q "did not pass its check" && ! grep -q RAN "$T/out"'
ok "... and is not kept" 'grep -q broken "$T/data/freetoon-retoon/installer/retoon.sh"'
run start-retoon toon3
ok "an unknown board" '[ $rc = 1 ]'
[ $bad = 0 ] && echo "retoon_start: $n checks ok" || { echo "retoon_start: $bad of $n failed"; exit 1; }
