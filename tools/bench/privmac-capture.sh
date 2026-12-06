#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
#
# Private Wi-Fi address check (ownback/Ryzentosh#4, TESTPLAN R-PMAC).
# Runs on the test Mac as the normal user: no root, changes nothing.
#
#   tools/bench/privmac-capture.sh LABEL [PEER_IP [TAILSCALE_PEER]]
#
# LABEL names the run (for example hwmac or privmac). PEER_IP is a LAN
# host to ping (optional; the default router is always pinged).
# TAILSCALE_PEER is that host's Tailscale name, to see whether the path
# is direct or relayed (DERP).
# The raw output, which contains addresses, stays in ~/rz-privmac/LABEL-*/.
# Only the summary on stdout is meant to be shared, and it prints no
# addresses: it compares them and prints the result.
set -eu

label=${1:?usage: privmac-capture.sh LABEL [PEER_IP [TAILSCALE_PEER]]}
peer=${2:-}
ts_peer=${3:-}
# The Wi-Fi port's BSD name (en1 on the bench), unless RZ_IFACE is set.
iface=${RZ_IFACE:-$(networksetup -listallhardwareports 2>/dev/null |
    awk '/^Hardware Port: Wi-Fi/ { getline; print $2; exit }')}
[ -n "$iface" ] || { echo "no Wi-Fi port found; set RZ_IFACE" >&2; exit 1; }
count=${RZ_PINGS:-50}
window=${RZ_LOG_WINDOW:-15m}
out="$HOME/rz-privmac/$label-$(date -u +%Y%m%dT%H%M%SZ)"
mkdir -p "$out"
cd "$out"

mac_re='([0-9a-f]{1,2}:){5}[0-9a-f]{1,2}'

# 1. Addresses: BSD, IORegistry, and the hardware port's permanent address.
ifconfig "$iface" > ifconfig.txt 2>&1 || true
ifconfig awdl0 > ifconfig-awdl0.txt 2>&1 || true
ioreg -r -k IOMACAddress -l -d1 -w0 > ioreg.txt 2>&1 || true
networksetup -getmacaddress "$iface" > hwport.txt 2>&1 || true
bsd=$(awk '$1 == "ether" { print tolower($2); exit }' ifconfig.txt)
perm=$(grep -Eio "$mac_re" hwport.txt | head -1 | tr 'A-F' 'a-f' || true)
# ioreg prints the address as <aabbccddeeff>. Keep the addresses of the
# Wi-Fi driver's objects (controller, Skywalk interface); "+-o" starts one.
awk '
    /\+-o / { cur = ($0 ~ /Airport|Mtk|80211/) }
    cur && /"IOMACAddress"/ { gsub(/[<>]/, "", $NF); print tolower($NF) }
' ioreg.txt > ioreg-driver-macs.txt
bsd_hex=$(printf '%s' "$bsd" | awk -F: '{ for (i = 1; i <= NF; i++) printf "%02s", $i }' | tr ' ' 0)

# 2. Driver log: address changes and restarts. 1.1.3 logs
# "AirportMtkWlan-wcl: set mac ... plan=N" (0 Invalid, 1 Unchanged, 2 Busy,
# 3 Change) and "init mac address=..." when mwx_init runs again and sends
# the device info with the address it has then. Its kernel printf lines
# reach only the message buffer, not the unified log (checked on 25G241),
# and dmesg needs root. So: RZ_DMESG_FILE (a dmesg saved by root), else
# dmesg if it works, else the unified log for the last $window, which
# then has only the system's side.
if [ -n "${RZ_DMESG_FILE:-}" ]; then
    cp "$RZ_DMESG_FILE" driver.log; log_source="dmesg file"
elif dmesg > driver.log 2>/dev/null; then
    log_source=dmesg
else
    /usr/bin/log show --last "$window" --predicate \
        'process == "kernel" AND (eventMessage CONTAINS "AirportMtkWlan" OR eventMessage CONTAINS "mwx" OR eventMessage CONTAINS[c] "mtk")' \
        > driver.log 2>&1 || true
    log_source="unified log only (driver printf needs dmesg, root)"
fi
grep -E 'set mac|mac address|add dev|lladdr|reconfig' driver.log > driver-mac.log || true

# 3. Reachability. A missing ARP entry for the router or peer means
#    unicast replies to our address did not arrive.
router=$(route -n get default 2>/dev/null | awk '/gateway:/ { print $2; exit }')
ping_loss() {
    ping -c "$count" -i 0.2 -t $((count / 2 + 10)) "$1" > "ping-$2.txt" 2>&1 || true
    awk -F', ' '/packet loss/ { print $3 }' "ping-$2.txt" | awk '{ print $1 }'
}
router_loss=; peer_loss=
[ -n "$router" ] && router_loss=$(ping_loss "$router" router)
[ -n "$peer" ] && peer_loss=$(ping_loss "$peer" peer)
arp -an > arp.txt 2>&1 || true
arp_has() { grep -F "($1) at " arp.txt | grep -F " on $iface " | grep -qv incomplete; }

# 4. Tailscale: direct or relayed (DERP) to the peer, if the CLI exists.
ts=/Applications/Tailscale.app/Contents/MacOS/Tailscale
ts_path=n/a
if [ -n "$ts_peer" ] && [ -x "$ts" ]; then
    "$ts" status > tailscale.txt 2>&1 || true
    "$ts" ping -c 5 "$ts_peer" > tailscale-ping.txt 2>&1 || true
    if grep -q 'via DERP' tailscale-ping.txt; then ts_path=DERP
    elif grep -q 'via ' tailscale-ping.txt; then ts_path=direct
    else ts_path=none; fi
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
plans=$(grep -o 'plan=[0-9]' driver-mac.log | sort | uniq -c | awk '{ printf "%s%s(x%s)", sep, $2, $1; sep = " " }')

cat <<EOF
run: $label
interface: $iface
bsd address is locally administered (private): $(local_bit "$bsd")
bsd address equals the permanent hardware address: $(same "$bsd" "$perm")
driver ioreg objects with IOMACAddress (AWDL has its own): $(wc -l < ioreg-driver-macs.txt | tr -d ' '), equal to the bsd address: $(grep -cxF "${bsd_hex:-none}" ioreg-driver-macs.txt || true)
driver log source: $log_source
driver "set mac" lines: $(grep -c 'set mac' driver-mac.log || true) ${plans:+[$plans]}
driver "init mac address" lines: $(grep -c 'init mac address' driver-mac.log || true)
last init address equals the bsd address: $(init=$(grep 'init mac address' driver-mac.log | tail -1 | grep -Eio "$mac_re" | tr 'A-F' 'a-f'); [ -n "$init" ] && same "$init" "$bsd" || echo n/a)
router ping loss: ${router_loss:-n/a}, ARP entry: $([ -n "$router" ] && yesno arp_has "$router" || echo n/a)
peer ping loss: ${peer_loss:-n/a}, ARP entry: $([ -n "$peer" ] && yesno arp_has "$peer" || echo n/a)
tailscale path to peer: $ts_path
raw output (local only, contains addresses): $out
EOF
