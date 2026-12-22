#!/bin/sh
# Host-side test of wastefetch (the QuickJS helper that runs the waste provider scripts).
#
#   wastefetch_test.sh <wastefetch binary> <tests dir> <plugins dir>
#
# No network: a fake `curl` first in PATH logs every argument and answers from a map
# (URL part | HTTP status | body file), the way `curl -w '\n@@HTTP@@%{http_code}'` does.
#
# Covers: request headers reaching curl (quoted, long values, injection, the ones curl
# sets itself), the HTTP status seen by the script, the key/value store, a POST provider
# body, and the Utrecht scripts (provider 57 and the Utrecht branch of provider 1).
# Addresses and ids in the fixtures are made up.

[ -f "$1" ] && [ -d "$2/fixtures/utrecht" ] && [ -d "$3" ] || { echo "usage: $0 <wastefetch> <tests dir> <plugins dir>"; exit 2; }
WF=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
TESTS=$(cd "$2" && pwd)
PLUG=$(cd "$3" && pwd)
FIX=$TESTS/fixtures/utrecht
[ -x "$WF" ] || { echo "$WF is not executable"; exit 2; }

T=$(mktemp -d "${TMPDIR:-/tmp}/wastefetch_test.XXXXXX") || exit 2
trap 'rm -rf "$T"' EXIT
cd "$T" || exit 2                # a command that is run by mistake would write here, not in the tree
mkdir -p "$T/bin" "$T/plug"
PASS=0; FAIL=0

ok()   { PASS=$((PASS + 1)); }
bad()  { FAIL=$((FAIL + 1)); echo "FAIL: $1"; }
check() { # check <description> <command...>
    d=$1; shift
    if "$@" >/dev/null 2>&1; then ok; else bad "$d"; fi
}

# ---- the fake curl ---------------------------------------------------------
cat > "$T/bin/curl" <<'EOF'
#!/bin/sh
for a in "$@"; do url=$a; printf 'ARG:%s\n' "$a" >> "$FAKE_LOG"; done
printf 'URL:%s\n' "$url" >> "$FAKE_LOG"
code=000
while IFS='|' read -r pat c file; do
    [ -n "$pat" ] || continue
    case "$url" in *"$pat"*) code=$c; [ -n "$file" ] && [ -f "$file" ] && cat "$file"; break;; esac
done < "$FAKE_MAP"
printf '\n@@HTTP@@%s' "$code"
EOF
chmod +x "$T/bin/curl"
export FAKE_LOG="$T/curl.log" FAKE_MAP="$T/map"
export PATH="$T/bin:$PATH"
: > "$T/empty"
export WASTEFETCH_PLUGIN_DIR="$T/plug"

reset() { : > "$FAKE_LOG"; : > "$FAKE_MAP"; rm -rf "$T/plug/kv" "$T/out.ics"; }
mapline() { printf '%s|%s|%s\n' "$1" "$2" "$3" >> "$FAKE_MAP"; }
run_wf() { # run_wf <provider> <zip> <house number>   (exit status in $RC)
    rm -f "$T/out.ics"
    "$WF" "$1" "$2" "$3" "" "" "" "" "$T/out.ics" > "$T/wf.stderr" 2>&1
    RC=$?
}
logged()  { grep -q -F -- "$1" "$FAKE_LOG"; }
events()  { [ -f "$T/out.ics" ] && grep -c "^BEGIN:VEVENT" "$T/out.ics" || echo 0; }

# ---- 1. request headers ----------------------------------------------------
LONG=$(printf '%0900d' 0 | tr 0 A)
cat > "$T/hdr.js.in" <<'EOF'
function readCalendar() {
    var x = new XMLHttpRequest();
    x.open("GET", "https://example.test/hdr", true);
    x.setRequestHeader("authorization", "@LONG@");
    x.setRequestHeader("X-Test", "a\"b$(touch PWNED)`id`;'q'");
    x.setRequestHeader("Content-length", "3");
    x.setRequestHeader("Connection", "close");
    x.setRequestHeader("HOST", "evil.example");
    x.setRequestHeader("Transfer-Encoding", "chunked");
    x.send(null);
    var y = new XMLHttpRequest();
    y.open("GET", "https://example.test/bad", true);
    y.setRequestHeader("X-Bad\nInjected", "1");
    y.send(null);
    var z = new XMLHttpRequest();
    z.open("GET", "https://example.test/bad2", true);
    z.setRequestHeader("X-Bad", "v\r\nInjected: 1");
    z.send(null);
    var p = new XMLHttpRequest();
    p.open("PUT", "file:///x/wasteDates.ics");
    p.send("done");
}
EOF
sed "s/@LONG@/$LONG/" "$T/hdr.js.in" > "$T/plug/wastecollectionProvider_91.js"
reset; mapline "example.test/hdr" 200 "$T/empty"
run_wf 91 x 1
check "headers: provider 91 ran" test "$RC" -eq 0
check "headers: authorization (900 characters) reaches curl whole" logged "ARG:authorization: $LONG"
check "headers: quotes, \$(), backticks and ; stay one argument" logged "ARG:X-Test: a\"b\$(touch PWNED)\`id\`;'q'"
check "headers: nothing was executed" test ! -e "$T/PWNED"
check "headers: Content-length is left to curl" sh -c "! grep -qi '^ARG:content-length' '$FAKE_LOG'"
check "headers: Connection is left to curl" sh -c "! grep -qi '^ARG:connection' '$FAKE_LOG'"
check "headers: Host is left to curl" sh -c "! grep -qi '^ARG:host' '$FAKE_LOG'"
check "headers: Transfer-Encoding is left to curl" sh -c "! grep -qi '^ARG:transfer-encoding' '$FAKE_LOG'"
check "headers: a header name with a newline sends no request" sh -c "! grep -q 'example.test/bad' '$FAKE_LOG'"
check "headers: a header value with CR LF sends no request" sh -c "! grep -q 'example.test/bad2' '$FAKE_LOG'"
check "headers: Injected never reaches curl" sh -c "! grep -q 'Injected' '$FAKE_LOG'"

# ---- 2. HTTP status seen by the script -------------------------------------
cat > "$T/plug/wastecollectionProvider_92.js" <<'EOF'
function readCalendar() {
    var out = [];
    var urls = ["s404", "s204", "s200", "s500", "s301", "none"];
    for (var i = 0; i < urls.length; i++) {
        var x = new XMLHttpRequest();
        x.open("GET", "https://example.test/" + urls[i], true);
        x.send(null);
        out.push(x.status);
    }
    var p = new XMLHttpRequest();
    p.open("PUT", "file:///x/wasteDates.ics");
    p.send("S:" + out.join(","));
}
EOF
reset
mapline "example.test/s404" 404 "$T/empty"; mapline "example.test/s204" 204 "$T/empty"
mapline "example.test/s200" 200 "$T/empty"; mapline "example.test/s500" 500 "$T/empty"
mapline "example.test/s301" 301 "$T/empty"
run_wf 92 x 1
check "status: 404 and 500 reach the script, 2xx and 3xx stay 200, no answer is 200 only with a body" grep -q "S:404,200,200,500,200,200" "$T/out.ics"

# ---- 3. key/value store ----------------------------------------------------
cat > "$T/plug/wastecollectionProvider_93.js" <<'EOF'
function readCalendar() {
    var r = [];
    r.push(__kv_get("abc_1"));
    __kv_set("abc_1", "12345");
    r.push(__kv_get("abc_1"));
    __kv_set("abc_1", "");
    r.push(__kv_get("abc_1"));
    __kv_set("../evil", "x");
    __kv_set("a b", "x");
    __kv_set("multi", "a\nb");
    r.push("[" + __kv_get("../evil") + "]");
    var p = new XMLHttpRequest();
    p.open("PUT", "file:///x/wasteDates.ics");
    p.send("KV:" + r.join("|"));
}
EOF
reset
run_wf 93 x 1
check "kv: empty, set, read back, removed, bad keys read as empty" grep -q "KV:|12345||\[\]" "$T/out.ics"
check "kv: a key with ../ writes nothing outside kv/" test ! -e "$T/plug/evil" -a ! -e "$T/evil"
check "kv: a key with a space writes nothing" test ! -e "$T/plug/kv/a b"
check "kv: a multi-line value writes nothing" test ! -e "$T/plug/kv/multi"

# ---- 4. a POST provider (as 27, 34, 36, 38, 43) ----------------------------
cat > "$T/plug/wastecollectionProvider_94.js" <<'EOF'
function readCalendar() {
    var params = "companyCode=c&postCode=1234AB&houseNumber=\u00e98&houseLetter=";
    var x = new XMLHttpRequest();
    x.open("POST", "https://example.test/post", true);
    x.setRequestHeader("Content-type", "application/x-www-form-urlencoded");
    x.setRequestHeader("Content-length", params.length);
    x.setRequestHeader("Connection", "close");
    x.onreadystatechange = function() {
        if (x.readyState == 4) {
            var p = new XMLHttpRequest();
            p.open("PUT", "file:///x/wasteDates.ics");
            p.send("POST:" + x.status + ":" + x.responseText.length);
        }
    };
    x.send(params);
}
EOF
reset; mapline "example.test/post" 200 "$FIX/cal.json"
run_wf 94 x 1
check "post: answer arrives with status 200" grep -q "POST:200:" "$T/out.ics"
check "post: body is passed unchanged" sh -c "grep -A1 '^ARG:--data-raw\$' '$FAKE_LOG' | tail -1 | grep -q -F 'ARG:companyCode=c&postCode=1234AB&houseNumber=é8&houseLetter='"
check "post: Content-type still goes through" logged "ARG:Content-type: application/x-www-form-urlencoded"
check "post: Content-length does not" sh -c "! grep -qi '^ARG:content-length' '$FAKE_LOG'"

# ---- 5. Utrecht: provider 57 -----------------------------------------------
cp "$PLUG/wastecollectionProvider_57.js" "$PLUG/wastecollectionProvider_1.js" "$T/plug/"
utrecht_map() {
    mapline "identitytoolkit" 200 "$FIX/signup.json"
    mapline "zipcode=3450AB&housenumber=118" 200 "$FIX/addr.json"
    mapline "zipcode=3450AB&housenumber=999" 200 "$FIX/empty_list.json"
    mapline "/address/1001/calendar" 204 "$T/empty"
    mapline "/address/1002/calendar" 200 "$FIX/cal.json"
    mapline "/address/1003/calendar" 200 "$FIX/cal.json"
}
reset; utrecht_map
run_wf 57 3450AB 118A
check "57: 118A runs" test "$RC" -eq 0
check "57: 5 events (duplicate GFT removed)" test "$(events)" -eq 5
for n in "Groente/Fruit/Tuinafval" "Papier/karton" "Restafval" "Kerstboom" "Onbekend"; do
    check "57: $n" grep -q "SUMMARY:$n" "$T/out.ics"
done
check "57: dates" grep -q "DTSTART;VALUE=DATE:20270105" "$T/out.ics"
check "57: sign-in is sent as JSON" logged "ARG:Content-Type: application/json"
check "57: authorization goes with the address request" logged "ARG:authorization: FAKE.ID.VALUE"
check "57: the id of the unit is kept" test "$(cat "$T/plug/kv/utrecht_3450AB_118_A")" = "1002"
cp "$T/out.ics" "$T/out_118A.ics"

# the second round uses the kept id
: > "$FAKE_LOG"
run_wf 57 3450AB 118A
check "57: second round runs" test "$RC" -eq 0
check "57: second round does not look the address up again" sh -c "! grep -q 'zipcode=' '$FAKE_LOG'"
check "57: second round asks the calendar of the kept id" logged "/address/1002/calendar"
check "57: same result" cmp -s "$T/out.ics" "$T/out_118A.ics"

# other spellings of the same address
reset; utrecht_map; run_wf 57 3450AB 118
check "57: 118 (no addition; that address has no schedule) falls to the next unit" test "$(events)" -eq 5
reset; utrecht_map; run_wf 57 "3450 ab" "118 a"
check "57: postcode with a space and 118 a (lower case)" test "$(events)" -eq 5
reset; utrecht_map; run_wf 57 3450AB 118B
check "57: 118B uses unit B first" sh -c "grep -n '/calendar' '$FAKE_LOG' | head -1 | grep -q 1003"

# no unit has a schedule: failed, the old dates stay
reset; mapline "identitytoolkit" 200 "$FIX/signup.json"; mapline "zipcode=3450AB&housenumber=118" 200 "$FIX/addr.json"; mapline "/calendar" 204 "$T/empty"
run_wf 57 3450AB 118A
check "57: no schedule at all fails" test "$RC" -ne 0
check "57: nothing is kept for an address without a schedule" test ! -e "$T/plug/kv/utrecht_3450AB_118_A"

# a kept id that stopped working is forgotten
reset; mapline "identitytoolkit" 200 "$FIX/signup.json"; mapline "/address/9999/calendar" 204 "$T/empty"
mkdir -p "$T/plug/kv"; printf 9999 > "$T/plug/kv/utrecht_3450AB_118_A"
run_wf 57 3450AB 118A
check "57: a stale id fails the round" test "$RC" -ne 0
check "57: and is forgotten" test ! -e "$T/plug/kv/utrecht_3450AB_118_A"

# sign-in fails, address unknown, bad input
reset; run_wf 57 3450AB 118A
check "57: no answer at all fails without a crash" test "$RC" -ne 0
reset; mapline "identitytoolkit" 200 "$FIX/signup.json"; mapline "zipcode=3450AB" 200 "$FIX/empty_list.json"
run_wf 57 3450AB 118A
check "57: unknown address fails" test "$RC" -ne 0
reset; utrecht_map; run_wf 57 "abc" "118A"
check "57: bad postcode sends no request" test ! -s "$FAKE_LOG"
reset; utrecht_map; run_wf 57 3450AB "A118"
check "57: bad house number sends no request" test ! -s "$FAKE_LOG"

# ---- 6. Utrecht branch of provider 1 ---------------------------------------
reset; utrecht_map; run_wf 1 3450AB 118A
check "1: an Utrecht address is served by the Afvalapp" test "$(events)" -eq 5
check "1: and does not ask mijnafvalwijzer" sh -c "! grep -q mijnafvalwijzer '$FAKE_LOG'"

reset; utrecht_map; run_wf 1 3450AB 999
check "1: an address the Utrecht API does not know goes to mijnafvalwijzer" logged "www.mijnafvalwijzer.nl/nl/3450AB/999"

reset; utrecht_map; run_wf 1 1234AB 118A
check "1: a postcode outside 3400-3599 goes to mijnafvalwijzer" logged "www.mijnafvalwijzer.nl/nl/1234AB/118A"
check "1: without asking Google" sh -c "! grep -q googleapis '$FAKE_LOG'"

reset; mapline "identitytoolkit" 200 "$FIX/signup.json"; mapline "zipcode=3450AB&housenumber=118" 200 "$FIX/addr.json"; mapline "/calendar" 204 "$T/empty"
run_wf 1 3450AB 118A
check "1: an Utrecht address that does not load is not sent to mijnafvalwijzer" sh -c "! grep -q mijnafvalwijzer '$FAKE_LOG'"
check "1: and fails" test "$RC" -ne 0

reset; run_wf 1 3450AB 118A
check "1: no sign-in goes on to mijnafvalwijzer" logged "www.mijnafvalwijzer.nl"

echo "wastefetch_test: $PASS passed, $FAIL failed"
[ "$FAIL" -eq 0 ]
