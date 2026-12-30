#!/usr/bin/env python3
"""check_font_chars.py - characters in UI strings that the FreeToon fonts do not have.

The UI fonts hold ASCII, the degree sign, the bullet (U+2022), superscript 3, the euro sign and
e with a diaeresis (U+00EB; patches/lvgl-0002, -0005 and -0006, in the Montserrat sizes of text,
12 to 24) and the LVGL symbols (U+F000..U+F8FF); any other
character in a label shows as a box (backlog #142: a middle dot "·" on the weather screen).
This scans the string literals of the UI sources (lvgl_ui_recovered/src/*.c, *.h) for other
characters, written literally or as \\x escapes, and lists them.

Skipped: log lines (printf / fprintf / perror / syslog on the same line), and files whose strings
never reach the screen (NOT_DRAWN below). Other lines may opt out with the marker  font-ok  in a
comment on the same line: for strings that are never drawn with the UI fonts (web pages, files, HTTP).

Usage: check_font_chars.py [src_dir]     exit 1 when it finds something
"""
import os
import re
import sys

SRC = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), "..", "lvgl_ui_recovered", "src")

STR_RE = re.compile(r'"((?:[^"\\\n]|\\.)*)"')


def unescape_bytes(lit):
    """The bytes of a C string literal body (enough for \\x, octal and simple escapes)."""
    out = bytearray()
    i = 0
    raw = lit.encode("utf-8", "surrogateescape")
    while i < len(raw):
        c = raw[i]
        if c != 0x5C:                      # backslash
            out.append(c)
            i += 1
            continue
        i += 1
        if i >= len(raw):
            break
        e = raw[i]
        if e in b"xX":
            j = i + 1
            while j < len(raw) and j < i + 3 and chr(raw[j]) in "0123456789abcdefABCDEF":
                j += 1
            if j > i + 1:
                out.append(int(raw[i + 1:j], 16) & 0xFF)
            i = j
        elif chr(e) in "01234567":
            j = i
            while j < len(raw) and j < i + 3 and chr(raw[j]) in "01234567":
                j += 1
            out.append(int(raw[i:j], 8) & 0xFF)
            i = j
        else:
            out.append({0x6E: 10, 0x74: 9, 0x72: 13, 0x30: 0}.get(e, e))
            i += 1
    return bytes(out)


# The Western accents the Montserrat fonts have (patches 0006 to 0008): Latin-1 letters, oe, S and Z with caron, Y with diaeresis
WESTERN = set(range(0xC0, 0x100)) - {0xD7, 0xF7} | {0x152, 0x153, 0x160, 0x161, 0x178, 0x17D, 0x17E}


def bad_chars(b, opensans=False):
    """Characters the fonts lack. Montserrat (the UI): ASCII, degree, superscript 3, bullet, euro, the Western accents (WESTERN),
    LVGL symbols. OpenSans (the old-style home, fonts_opensans.h): ASCII, degree, Latin-1 letters."""
    found = []
    s = b.decode("utf-8", "replace")
    for ch in s:
        o = ord(ch)
        if o < 0x80 or o == 0xB0:
            continue
        if opensans:
            if 0xC0 <= o <= 0xFF or 0xF000 <= o <= 0xF8FF:   # symbols: drawn with a Montserrat label there
                continue
        elif o in (0xB3, 0x2022, 0x20AC) or o in WESTERN or 0xF000 <= o <= 0xF8FF:
            continue
        found.append(ch)
    return found


def strip_comments(text):
    """Blank out /* */ and // comments, keeping line numbers and string literals."""
    out, i, n = [], 0, len(text)
    while i < n:
        c = text[i]
        if c == '"' or c == "'":
            q = c
            j = i + 1
            while j < n and text[j] != q and text[j] != "\n":
                j += 2 if text[j] == "\\" else 1
            out.append(text[i:j + 1])
            i = j + 1
        elif text.startswith("/*", i):
            j = text.find("*/", i + 2)
            j = n if j < 0 else j + 2
            out.append(re.sub(r"[^\n]", " ", text[i:j]))
            i = j
        elif text.startswith("//", i):
            j = text.find("\n", i)
            j = n if j < 0 else j
            out.append(" " * (j - i))
            i = j
        else:
            out.append(c)
            i += 1
    return "".join(out)


LOG_RE = re.compile(r"\b(f?printf|perror|syslog|log_line|LOGF?)\s*\(")
OPENSANS = {"screen_home_stock.c"}   # the old Toon look: OpenSans labels (no superscript 3 / euro)
NOT_DRAWN = {"telegram.c",     # messages to the phone: emoji welcome
             "pwa_server.c"}   # web pages, drawn by the browser


def main():
    problems = 0
    for name in sorted(os.listdir(SRC)):
        if not name.endswith((".c", ".h")) or name.startswith("lv_font_") or name.startswith("icon") or name in NOT_DRAWN:
            continue
        path = os.path.join(SRC, name)
        if not os.path.isfile(path):
            continue
        with open(path, encoding="utf-8", errors="surrogateescape") as f:
            text = f.read()
        code = strip_comments(text)
        raw_lines = text.split("\n")
        for ln, line in enumerate(code.split("\n"), 1):
            if "font-ok" in raw_lines[ln - 1] or LOG_RE.search(line):
                continue
            for m in STR_RE.finditer(line):
                bad = bad_chars(unescape_bytes(m.group(1)), name in OPENSANS)
                if bad:
                    problems += 1
                    shown = " ".join("U+%04X" % ord(c) for c in sorted(set(bad)))
                    print("%s:%d: %s  %s" % (name, ln, shown, m.group(0)[:90]))
    if problems:
        print("\n%d string(s) with characters the UI fonts do not have (see the top of this script for what each font has)."
              "\nUse plain ASCII, or mark a line that is never drawn on the screen with a  font-ok  comment." % problems)
        return 1
    print("font characters: OK")
    return 0


if __name__ == "__main__":
    sys.exit(main())
