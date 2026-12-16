#!/bin/sh
# First step of reassembling 7-byte frames from the bytestream-style capture.
# The plan: treat the W and R streams independently as two byte streams,
# emit consecutive bytes per direction, and group every 7 bytes
# starting after a "header byte" with bit7=1 (c2/cb) into a request,
# or a 7-byte block starting with 0x42 (response).
# This script only does the split: it writes the R and W lines (minus the
# single-byte 0x6a reads/writes) to two files and counts them; the grouping
# was never added here.

LOG=/tmp/qt_rebuild/captures/ttymxc0_capture.log

# Split the log per direction; grep keeps the original line order.
grep "^R " "$LOG" | grep -v "n=1 6a " > /tmp/qt_rebuild/boxtalk_re/_reads.txt
grep "^W " "$LOG" | grep -v "n=1 6a " > /tmp/qt_rebuild/boxtalk_re/_writes.txt
wc -l /tmp/qt_rebuild/boxtalk_re/_reads.txt /tmp/qt_rebuild/boxtalk_re/_writes.txt
