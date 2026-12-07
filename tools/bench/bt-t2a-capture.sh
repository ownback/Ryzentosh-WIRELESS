#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
#
# iPhone Bluetooth test T2a (WIRELESS#12): did the PAN (Personal Hotspot)
# connection come up after pairing, or did it fail like the profile connect?
# Runs on the test Mac as the normal user, after the test: no root, changes
# nothing.
#
#   tools/bench/bt-t2a-capture.sh LABEL START END
#
# START and END are local times as `log show` takes them, for example
# "2026-12-08 10:15:00". The owner's test window plus a minute each side.
#
# The raw logs, which contain device names and addresses, stay in
# ~/rz-bt-t2a/LABEL/. Only the summary on stdout is meant to be shared: it
# prints counts and result codes, never a name, an address or a path.
set -eu

usage='usage: bt-t2a-capture.sh LABEL START END'
label=${1:?$usage}
start=${2:?$usage}
end=${3:?$usage}
case $label in */* | .* | '') echo "LABEL must be a plain name" >&2; exit 2 ;; esac

LOG=/usr/bin/log    # zsh has a builtin named log
out="$HOME/rz-bt-t2a/$label"
mkdir -p "$out"
chmod 700 "$HOME/rz-bt-t2a" "$out"

# A bad time argument makes `log show` fail; say so instead of printing zero counts.
fail=0
grab() { # grab FILE PREDICATE
    if ! "$LOG" show --start "$start" --end "$end" --style compact --predicate "$2" > "$out/$1" 2> "$out/$1.err"; then
        echo "FAILED: log show for $1 ($(head -1 "$out/$1.err"))" >&2
        fail=1
    fi
}
grab bluetoothd.log 'process == "bluetoothd" OR process == "BlueTool"'
grab kernel.log 'process == "kernel" AND (eventMessage CONTAINS[c] "bluetooth" OR eventMessage CONTAINS[c] "Mtk" OR eventMessage CONTAINS[c] "PAN")'
grab configd.log 'process == "configd" AND (eventMessage CONTAINS[c] "bluetooth" OR eventMessage CONTAINS[c] "PAN" OR eventMessage CONTAINS "bridge")'
[ "$fail" = 0 ] || { echo "T2a $label: capture failed, no summary" >&2; exit 1; }
/sbin/ifconfig -a > "$out/ifconfig.txt" 2>/dev/null || true
# Crash reports written inside the window only. A failed search (for example a
# time that `find -newermt` can't parse) stops the script instead of reading 0.
set --
for d in /Library/Logs/DiagnosticReports "$HOME/Library/Logs/DiagnosticReports"; do
    [ -d "$d" ] && set -- "$@" "$d"
done
: > "$out/crashes.txt"
if [ $# -gt 0 ] && ! find "$@" -type f \( -iname '*bluetoothd*' -o -iname '*BlueTool*' \) \
        -newermt "$start" ! -newermt "$end" > "$out/crashes.txt" 2> "$out/crashes.err"; then
    echo "FAILED: crash-report search ($(head -1 "$out/crashes.err"))" >&2
    echo "T2a $label: capture failed, no summary" >&2
    exit 1
fi

count() { grep -c -E "$1" "$2" 2>/dev/null || true; }
b="$out/bluetoothd.log"

echo "T2a $label  window $start .. $end"
echo "lines: bluetoothd $(wc -l < "$b" | tr -d ' ')  kernel $(wc -l < "$out/kernel.log" | tr -d ' ')  configd $(wc -l < "$out/configd.log" | tr -d ' ')"
echo "pairing completed (result 0):   $(count 'Pairing has completed with result 0' "$b")"
echo "ConnectDevice start/completed:  $(count 'ConnectDevice start' "$b") / $(count 'ConnectDevice completed' "$b")"
echo "Activate failed:                $(count 'Activate failed' "$b")"
echo "PAN / NetSharing lines:         $(count '[Pp][Aa][Nn]|NetSharing|NetworkConsumer|BNEP' "$b")"
echo "connection results (code: count):"
grep -o -E 'Connection Result [0-9]+' "$b" 2>/dev/null | sort | uniq -c \
    | awk '{printf "  %s: %s\n", $4, $1}' || true
echo "overridden results:             $(count 'Overriding Connection Result' "$b")"
echo "disconnect STATUS codes (code: count):"
grep -o -E 'STATUS [0-9]+' "$b" 2>/dev/null | sort | uniq -c \
    | awk '{printf "  %s: %s\n", $3, $1}' || true
echo "Unknown chipset faults:         $(count 'Unknown chipset' "$b")"
# A relaunch shows as more than one bluetoothd PID in the window.
echo "bluetoothd PIDs in the window:  $(grep -o -E ' bluetoothd\[[0-9]+' "$b" 2>/dev/null | sort -u | wc -l | tr -d ' ')"
echo "crash reports in the window (bluetoothd/BlueTool): $(wc -l < "$out/crashes.txt" | tr -d ' ')"
# A PAN link shows up as a network interface with an IPv4 address from the
# phone (172.20.10.0/28 for Personal Hotspot). Print only whether it exists.
if grep -q -E 'inet 172\.20\.10\.' "$out/ifconfig.txt"; then
    echo "hotspot address on an interface now: yes"
else
    echo "hotspot address on an interface now: no (expected if PAN was disconnected before the capture)"
fi
echo "PAN-related configd lines:      $(wc -l < "$out/configd.log" | tr -d ' ')"
echo "raw files: ~/rz-bt-t2a/$label/ (local only)"
