# TESTPLAN: Ryzentosh-WIRELESS

The full per-row plan, pass criteria and baseline are in [ADR-0001](decisions/ADR-0001-ryzentoshwireless-architecture.md#test-plan-per-compatibility-matrix-row).
Baseline: MtkWireless 1.1.3 on the owner's machine (control plane `logs-local/ewifi2/`): 97.9/50.7 Mbps, 308 RPM, Tx 867, 0 % gateway ping loss in 30 min.

| Parity target | Test | Host or device | Status |
|---|---|---|---|
| Wi-Fi throughput/latency ≥ baseline | networkQuality ×3, 30-min ping, 1-h idle | device | planned (W4) |
| A private Wi-Fi address is the radio's own address (R-PMAC) | simulated MCU: each address change sends BSS_INFO off, DEV_INFO off (old address), DEV_INFO on (new address), BSS_INFO on, before the next join (mt76's remove-then-add order); a change during bring-up is applied, not dropped | host | planned (W4) |
| Wi-Fi with "Private Wi-Fi address" on works like the hardware address (R-PMAC, ownback/Ryzentosh#4) | `tools/bench/privmac-capture.sh` and LAN iperf3, private against hardware address; a wired peer with the Mac's neighbour entry flushed pings and SSHes to the Mac; then forget and rejoin and repeat (ADR-0001 test plan) | device | planned (W4); 1.1.3 fails it [V] |
| AirDrop both ways, also with the AP on a DFS channel | 10 photos + 1 GB each way, ch 52 and ch 36–48 | device | planned (W6); owner test T1 open |
| The Family counts AWDL frames during a transfer (R-AWDL-DATA, #24) | 10 photos + 1 GB each way. The `monitorAWDLDataMode … In AW: Tx/Rx` deltas track the driver's own awdl0 frame counters (sampled per second); `HasActAirDrop 1`; the schedule stays in Data or Infra Priority until each transfer ends (no `RptDataPathThres → Idle` during it); no "AWDL on … with no TX or RX" line. Pass bar: the same log lines from a real Mac on the same AP. The row can't pass until that capture exists; ax210's 25G332 result (a third-party driver with the data-stats workaround, Data with 11–12 of 16 slots) is only a sanity floor | device | planned (W6); 1.1.3 fails it [V] (RCA-24: 0 counts, Data dropped after 1.0 and 1.6 s) |
| The awdl0 datapath calls the Family's hooks once per frame (R-AWDL-DATA, RE-W6) | mock interface: each RX frame calls `inputPacket` once and is delivered only on 1; each dequeued TX frame calls `logSkywalkTxReqPacket` once, `isUnicast` matching the destination; each completion calls `logTxCompletionPacket`; no call to `updateInterfaceDataStats` | host | planned (W6) |
| The Family's channel sequences stick, home channel included (R-AWDL-HOME, #1) | AP on ch 100 (DFS) and on 36–48; 10 photos + 1 GB each way. Zero `Couldn't set channel sequence` and `mismatch of channel sequence with Firmware` lines. Slot split per state from the `AWDL ON: … [sequence] <state>` lines, on ours and on a real Mac on the same AP. Our executed split from the driver's per-channel time counters, the Mac's from an over-the-air capture on ch 100 and 44 (a second Wi-Fi card in monitor mode). On ch 100: no AWDL frame from us on the home channel until the DFS-proxy RE allows it | device | planned (W6); 1.1.3 fails it on a DFS AP [V] (1,807 Low Power and 186 Infra Priority refusals in 45 min) |
| Download after 30+ min uptime, busy link; en1 Ierrs (start/end; recorded, not a fail criterion unless it differs between candidates on one channel) | networkQuality/curl, `netstat -I en1`, driver RX counters | device | required for every interim candidate and the 1.1.3 baseline (RB-W2 §10) |
| Handoff / Universal Clipboard ≥ 19/20 | 10 tries each way, link type logged | device | planned (W6, W8); owner test T3 open |
| iPhone Bluetooth pair/connect from either side | T2a: pair, then PAN to the phone's Personal Hotspot (`tools/bench/bt-t2a-capture.sh LABEL START END`, no root; summary only); pair/unpair/re-pair ×3, HCI trace if PAN fails too | device | planned (W9); T2a waits for the owner (WIRELESS#12) |
| BLE advertising never fails | log counters per hour | device | planned (W8) |
| Firmware images, MCU messages, RX ring with failing allocation, RX descriptor refusals | `make test` (chip_test) | host | passing (W3 draft); device part open |
| Register map, bring-up sequence, reset coordinator | `make test` (bringup_test, simulated chip) | host | passing (W3 draft); device part open |
| A missing import is impossible to ship | #20: `make symbols` on the exact binary, OpenCore log | host + device | symbol check has negative tests; first boot open |
| DMA addresses below 4 GB (descriptors and whole buffers) | `make test`: refused at the boundary | host | passing (W3 draft) |
| DMA: the chip takes 32-bit addresses and our memory is mapped to them (IOMMU/DART or bounce) | address of every ring and buffer logged once, traffic without corruption | device | **needs hardware** |
| DMA: ring base alignment and the count register's width (mt76: page-aligned coherent memory; not checked in our code) | rings set up with mt76's sizes, index wrap seen | device | **needs hardware** |
| DMA: descriptor layout, done/last/length/drop bits are as in mt76 | counters and a frame dump of the first beacons | device | **needs hardware** |
| DMA: coherent descriptors, our store order and the barrier before the CPU index are enough | 24 h of traffic, no stale or torn descriptor | device | **needs hardware** |
| DMA: one slot stays free, and index registers start at 0 after a ring reset | ring full and wrap under load | device | **needs hardware** |
| DMA: a segment is never longer than the posted length | badLength counter stays 0 | device | **needs hardware** |
| DMA: after the busy bits clear, nothing is written any more; until then buffers stay mapped | reset under load 100 times, guard pattern in freed buffers | device | **needs hardware** |
| DMA: a Wi-Fi reset with DMA running (mt76's order) writes nowhere else | same test, reset during a transfer | device | **needs hardware** |
| The low half of the chip id register reads 0x7922; a Wi-Fi reset frees the ROM's patch semaphore and leaves Bluetooth alone | log at start; Bluetooth audio during 20 resets | device | **needs hardware** |
| Every `ChipAccess` call returns within its bound (`Bringup.hpp`), also with hung firmware | pull the firmware into an assert; stop() takes at most 8 s. By the contract the worst case is 7.5 s: a command issued just as the cancel lands (3 + 1 s), release (0.5 + 1 s), quiesce and halt (1 s each); a wait already under way ends within 0.1 s | device | **needs hardware** |
| Direct channel-switch time (R2) | measured move time on our chip | device | **needs hardware** (W3), before W6 is designed |
| Firmware headers, MCU TLVs, BA reorder, regulatory, AWDL window maths, bluetoothd signatures | unit tests | host | planned (W2-W7) |
| IO80211/IOSkywalk ABI: guard, vtable layout, symbol resolution | `make test layout symbols abi-fresh` | host | passing (W2); OpenCore link on a KC copy passes, kmutil link unproven, not booted |
