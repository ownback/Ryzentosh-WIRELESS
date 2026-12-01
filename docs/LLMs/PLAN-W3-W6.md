# Plan additions for W3–W7 from 2026-12-01

Evidence: RB-W2 §14–§16 (PR #17). R1–R8 are its requirements. [o] observed, [r] read, [i] inferred. ADR-0001 stays the plan; this adds entry gates and tests. MtkWireless is study-only.

| Issue | Add | Why | Proof required |
|---|---|---|---|
| W3 (#6) | Entry gate: full link of the W2 skeleton on both link paths (kmutil, OpenCore), by the Orchestrator | four reserved-slot symbols aren't exported by 25G241 [o]; patching them is unproven | both links succeed, or W2 changes |
| W3 | Separate counters: refill failure, refused RX frame by reason (R7). Refill failure must retry and never stall the ring | 1.1.3's `RxFillFail` mixes refused frames and DMA drops; real refill errors are only printed [r] | host tests of the parser and ring with injected allocation failure |
| W3 | Channel-move research: which MCU path moves the radio and how fast (R2) | ROC grant takes a median 139 ms (134–159, n = 29) with 1.1.3's request [o]; a third party claims about 9 ms for a direct switch, not measured by us | measured move time on our hardware before the W6 design is fixed |
| W4 (#7) | RX filter closed to other networks by default (R8); `getLogger`/`getFaultReporterFromDriver` null handling in the Family | the AWDL filter lets other networks' frames in [r] | host test of the filter policy; RE note |
| W4 | Power save: leave only after the AP's ACK of PM=1, wake on return, watchdog | 1.1.3 waits a fixed 2 ms and checks no ACK [r]; PM=1 to window end is 202–236 ms [o] | host state-machine tests; ping p95 and max with AWDL active, against AWDL off |
| W5 (#8) | Home on a DFS channel allowed, AWDL never transmits there | on ch 100 slot 0 is refused, off-channel social channels still work [o] | host policy tests |
| W6 (#9) | RE first: which Family call feeds `monitorAWDLDataMode` and "packet counts" (R1). Candidates: `getAWDL_DEV_STATS`, the AW-end event, IO80211 packet accounting [i] | macOS stays in Low Power (22 %) through a transfer, packet counts 0 in the sampled log lines [o]; that this is the cause is [i] | RE note with addresses; then data mode seen in the log during AirDrop |
| W6 | 80 MHz windows (R4), clock held through missed windows (R6), no visit to a channel without a peer (R3) | about 13 % airtime at 20 MHz; peer dropped after 6.2–6.7 s without action frames [o] | schedule maths on the host; 1 GB each way without a drop |
| W7 (#10) | Call audio: CVSD must work first; WBS only if the controller answers the command | with SRS_7922 bluetoothd sends ENA_WBS and restarts after 15 s, 2 of 2 [o] | 5-minute AirPods call, bluetoothd pid unchanged |
| W9 (#12) | Pairing: the Mac's inquiry does find the iPhone, flagged SameAccount/Hidden/BLEPaired/CloudPaired [o]. Why iPhone → Mac fails is open | — | one attempt **from the iPhone** with the second noted, then bluetoothd's log ±30 s (pairing, SSP, connection complete, disconnect reason); an HCI trace if that says nothing |
