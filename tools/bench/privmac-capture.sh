#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
#
# Private Wi-Fi address check (ownback/Ryzentosh#4, TESTPLAN R-PMAC).
# Runs on the test Mac as the normal user: no root, changes nothing.
#
#   tools/bench/privmac-capture.sh LABEL [PEER_IP [TAILSCALE_PEER]]
#
# LABEL names the run (for example hwmac or privmac). PEER_IP is a LAN
# host to ping (optional; the router is always pinged). TAILSCALE_PEER is
# that host's Tailscale name, to see whether the path is direct or relayed.
# Environment: RZ_IFACE (Wi-Fi port, found by default), RZ_PINGS (50),
# RZ_LOG_WINDOW (15m), RZ_DMESG_FILE (a dmesg saved by root).
#
# This script only sees the Mac's side. The reported symptom is that LAN
# hosts can't reach the Mac, so the R-PMAC row also needs the peer's side:
# from a wired host, flush its neighbour entry for the Mac, then ping and
# ssh to the Mac and check that the entry resolves again.
#
# The raw output, which contains addresses, stays in ~/rz-privmac/LABEL-*/.
# Only the summary on stdout is meant to be shared: it compares addresses
# and prints the results, never an address or a path with the login name.
set -eu

usage='usage: privmac-capture.sh LABEL [PEER_IP [TAILSCALE_PEER]]'
label=${1:?$usage}
case $label in */* | .* | '') echo "LABEL must be a plain name" >&2; exit 2 ;; esac
peer=${2:-}
ts_peer=${3:-}
count=${RZ_PINGS:-50}
case $count in '' | 0* | *[!0-9]*) echo "RZ_PINGS must be a number from 1" >&2; exit 2 ;; esac
window=${RZ_LOG_WINDOW:-15m}
dmesg_file=
if [ -n "${RZ_DMESG_FILE:-}" ]; then
    case $RZ_DMESG_FILE in /*) dmesg_file=$RZ_DMESG_FILE ;; *) dmesg_file=$PWD/$RZ_DMESG_FILE ;; esac
    [ -r "$dmesg_file" ] || { echo "RZ_DMESG_FILE is not readable" >&2; exit 2; }
fi
# The Wi-Fi port's BSD name (en1 on the bench), unless RZ_IFACE is set.
iface=${RZ_IFACE:-$(networksetup -listallhardwareports 2>/dev/null |
    awk '/^Hardware Port: Wi-Fi/ { getline; print $2; exit }')}
[ -n "$iface" ] || { echo "no Wi-Fi port found; set RZ_IFACE" >&2; exit 1; }

run=$label-$(date -u +%Y%m%dT%H%M%SZ)
out="$HOME/rz-privmac/$run"
mkdir -p "$out"
cd "$out"

mac_re='([0-9a-f]{1,2}:){5}[0-9a-f]{1,2}'

# 1. Addresses: BSD, IORegistry, and what networksetup reports for the
#    port. Whether networksetup keeps the burned-in address while a private
#    address is set is not checked yet; the locally-administered bit is.
ifconfig "$iface" > ifconfig.txt 2>&1 || true
ifconfig awdl0 > ifconfig-awdl0.txt 2>&1 || true
ioreg -r -k IOMACAddress -l -d1 -w0 > ioreg.txt 2>&1 || true
networksetup -getmacaddress "$iface" > hwport.txt 2>&1 || true
bsd=$(awk '$1 == "ether" { print tolower($2); exit }' ifconfig.txt)
port=$(grep -Eio "$mac_re" hwport.txt | head -1 | tr 'A-F' 'a-f' || true)
# ioreg prints the address as <aabbccddeeff>. Keep the addresses of the
# Wi-Fi driver's objects (controller, Skywalk interface); "+-o" starts one.
awk '
    /\+-o / { cur = ($0 ~ /Airport|Mtk|80211/) }
    cur && /"IOMACAddress"/ { gsub(/[<>]/, "", $NF); print tolower($NF) }
' ioreg.txt > ioreg-driver-macs.txt
bsd_hex=$(printf '%s' "$bsd" | awk -F: '{ for (i = 1; i <= NF; i++) printf "%02s", $i }' | tr ' ' 0)

# 2. Driver log: address changes and restarts. 1.1.3 (study-only) logs
#    "AirportMtkWlan-wcl: set mac ... plan=N" (AirportMtkWlan.cpp:828;
#    N from WCL/WCL.hpp:19: 0 Invalid, 1 Unchanged, 2 Busy, 3 Change) and
#    ": init mac address=..." when mwx_init runs again and sends the device
#    info with the address it has then (MtkMwx.cpp:1365; "preinit mac
#    address" is a different line). Its kernel printf lines reach only the
#    message buffer, not the unified log (checked on 25G241), and dmesg
#    needs root. The buffer wraps, so a 0 from dmesg is not proof either.
if [ -n "$dmesg_file" ]; then
    cp "$dmesg_file" driver.log; log_source="dmesg file"
elif dmesg > driver.log 2>/dev/null; then
    log_source=dmesg
else
    /usr/bin/log show --last "$window" --predicate \
        'process == "kernel" AND (eventMessage CONTAINS "AirportMtkWlan" OR eventMessage CONTAINS "mwx" OR eventMessage CONTAINS[c] "mtk")' \
        > driver.log 2>&1 || true
    log_source=
fi
grep -E 'set mac|mac address|add dev|lladdr|reconfig' driver.log > driver-mac.log || true

# 3. Reachability from the Mac, pinned to the Wi-Fi port so a connected
#    Ethernet port can't stand in for it.
router=$(route -n get -ifscope "$iface" default 2>/dev/null | awk '/gateway:/ { print $2; exit }')
default_if=$(route -n get default 2>/dev/null | awk '/interface:/ { print $2; exit }')
ping_loss() {
    ping -b "$iface" -c "$count" -i 0.2 -t $((count / 2 + 10)) "$1" > "ping-$2.txt" 2>&1 || true
    sed -n 's/.* \([0-9.]*%\) packet loss.*/\1/p' "ping-$2.txt"
}
router_loss=; peer_loss=
[ -n "$router" ] && router_loss=$(ping_loss "$router" router)
[ -n "$peer" ] && peer_loss=$(ping_loss "$peer" peer)
arp -an > arp.txt 2>&1 || true
arp_has() { grep -F "($1) at " arp.txt | grep -F " on $iface " | grep -qv incomplete; }

# 4. Tailscale: path of the last pong to the peer, if the CLI exists.
ts=/Applications/Tailscale.app/Contents/MacOS/Tailscale
[ -x "$ts" ] || ts=$(command -v tailscale || true)
ts_path=n/a
if [ -n "$ts_peer" ] && [ -n "$ts" ]; then
    "$ts" status > tailscale.txt 2>&1 || true
    "$ts" ping -c 5 "$ts_peer" > tailscale-ping.txt 2>&1 || true
    last=$(grep 'pong from' tailscale-ping.txt | tail -1)
    case $last in
        *'via DERP'*) ts_path=DERP ;;
        *'via peer-relay'*) ts_path=peer-relay ;;
        *'via '*) ts_path=direct ;;
        *) ts_path=none ;;
    esac
fi

# 5. Byte counters, to compare against a run's throughput test.
netstat -I "$iface" -b > netstat.txt 2>&1 || true

# Summary: comparisons only, no addresses.
local_bit() {
    [ -n "$1" ] || { echo unknown; return; }
    b=$(printf '%d' "0x${1%%:*}")
    [ $((b & 2)) -ne 0 ] && echo yes || echo no
}
same() { [ -n "$1" ] && [ "$1" = "$2" ] && echo yes || echo no; }
yesno() { "$@" && echo yes || echo no; }
if [ -n "$log_source" ]; then
    plans=$(grep -o 'plan=[0-9]' driver-mac.log | sort | uniq -c | awk '{ printf "%s%s(x%s)", sep, $2, $1; sep = " " }')
    set_lines="$(grep -c 'set mac' driver-mac.log || true)${plans:+ [$plans]}"
    init_lines=$(grep -c ': init mac address=' driver-mac.log || true)
    init=$(grep ': init mac address=' driver-mac.log | tail -1 | grep -Eio "$mac_re" | head -1 | tr 'A-F' 'a-f' || true)
    init_same=$([ -n "$init" ] && same "$init" "$bsd" || echo n/a)
else
    log_source="unified log only"
    set_lines="n/a (no dmesg)"; init_lines=$set_lines; init_same=$set_lines
fi

cat <<EOF
run: $label
interface: $iface
default route is on the Wi-Fi port: $(same "$default_if" "$iface")
bsd address is locally administered (private): $(local_bit "$bsd")
bsd address equals the address networksetup reports: $(same "$bsd" "$port")
driver ioreg objects with IOMACAddress (AWDL has its own): $(wc -l < ioreg-driver-macs.txt | tr -d ' '), equal to the bsd address: $(grep -cxF "${bsd_hex:-none}" ioreg-driver-macs.txt || true)
driver log source: $log_source
driver "set mac" lines: $set_lines
driver "init mac address" lines: $init_lines
last init address equals the bsd address: $init_same
router ping loss (Wi-Fi): ${router_loss:-n/a}, ARP entry: $([ -n "$router" ] && yesno arp_has "$router" || echo n/a)
peer ping loss (Wi-Fi): ${peer_loss:-n/a}, ARP entry: $([ -n "$peer" ] && yesno arp_has "$peer" || echo n/a)
tailscale path to peer (last pong): $ts_path
raw output (local only, contains addresses): ~/rz-privmac/$run
EOF
