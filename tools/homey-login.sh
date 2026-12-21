#!/bin/sh
# homey-login.sh - one-time Athom login for a Homey without API keys
# (Homey Early 2016/2018). After this FreeToon on the Toon renews its own
# 24-hour session token automatically every 20 hours.
#
#   sh homey-login.sh                      prints the two values to paste in
#                                          http://<toon>:10081/homey
#   sh homey-login.sh root@<toon>          writes /mnt/data/homey_cloud.conf over ssh
#   TOON_SSH="ssh -p 2222 root@nas" sh homey-login.sh -   same, with your own ssh command
#
# Needs the official Homey CLI (npm i -g homey) and curl. It logs in under a
# throwaway CLI profile, so your own `homey login` is left alone, and it never
# runs the CLI again after reading the login (the refresh token would rotate).
set -eu
command -v homey >/dev/null 2>&1 || { echo "Install the Homey CLI first: npm i -g homey" >&2; exit 1; }
command -v node >/dev/null 2>&1 || { echo "node is missing (it comes with the Homey CLI)" >&2; exit 1; }

D=$(mktemp -d)
trap 'rm -rf "$D"' EXIT INT TERM
chmod 700 "$D"
umask 077

# HOMEY_HOME points the CLI at the throwaway profile. HOME alone is not enough:
# on Windows the CLI keeps its login in %APPDATA%\athom-cli and ignores HOME
# (user report 2026-12-21: "No login found" under Git Bash / MSYS2). Node on
# Windows needs a Windows path, so convert it where cygpath exists.
P="$D/athom-cli"
if command -v cygpath >/dev/null 2>&1; then P=$(cygpath -m "$P"); fi
mkdir -p "$D/athom-cli"

echo "A browser window opens: log in with the Athom account of your Homey."
HOMEY_HOME="$P" HOME="$D" homey login || true

F="$P/settings.json"
[ -f "$F" ] || { echo "No login found, try again." >&2; exit 1; }
REFRESH=$(node -e 'const s=require(process.argv[1]); process.stdout.write(s.homeyApi.token.refresh_token||"")' "$F")
ACCESS=$(node -e 'const s=require(process.argv[1]); process.stdout.write(s.homeyApi.token.access_token||"")' "$F")
[ -n "$REFRESH" ] && [ -n "$ACCESS" ] || { echo "The login did not give a refresh token." >&2; exit 1; }

printf 'Authorization: Bearer %s\n' "$ACCESS" > "$D/h"
curl -s -m 20 -H @"$D/h" https://api.athom.com/user/me > "$D/me.json"
node -e '
const me = require(process.argv[1]);
for (const h of (me.homeys || [])) console.log([h._id || h.id, h.name || "", h.modelName || h.model || ""].join("\t"));
' "$D/me.json" > "$D/homeys"
N=$(wc -l < "$D/homeys" | tr -d " ")
if [ "$N" -eq 0 ]; then echo "This account has no Homey." >&2; exit 1; fi
if [ "$N" -eq 1 ]; then HOMEY_ID=$(cut -f1 "$D/homeys")
else
    echo "Which Homey?"; nl -w2 -s") " "$D/homeys"
    printf "Number: "; read -r k
    HOMEY_ID=$(sed -n "${k}p" "$D/homeys" | cut -f1)
fi
case "$HOMEY_ID" in *[!0-9a-f]*|"") echo "Unexpected Homey id" >&2; exit 1 ;; esac

TARGET="${1:-}"
if [ -z "$TARGET" ]; then
    echo
    echo "Paste these in http://<toon>:10081/homey (Oudere Homey), and fill in the"
    echo "Homey's IP address under Adres too (leave API-sleutel empty):"
    echo "  Homey-id:        $HOMEY_ID"
    echo "  Vernieuwsleutel: $REFRESH"
    exit 0
fi
if [ "$TARGET" = "-" ]; then SSH="${TOON_SSH:?set TOON_SSH}"; else SSH="ssh $TARGET"; fi

printf 'homey_id=%s\nrefresh=%s\ntoken_at=0\n' "$HOMEY_ID" "$REFRESH" | $SSH '
umask 077
cat > /mnt/data/homey_cloud.conf.new
chmod 600 /mnt/data/homey_cloud.conf.new
mv /mnt/data/homey_cloud.conf.new /mnt/data/homey_cloud.conf
echo "Saved /mnt/data/homey_cloud.conf on the Toon. Now open /homey, fill in the IP address of the Homey under Adres and press Opslaan + verbinden."'
