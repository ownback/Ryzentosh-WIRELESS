# ADR-0002: Should ADR-0001 change after the AirportMtkWlan re-evaluation?

Status: **accepted, option 3** (2026-12-07). The owner's decision of 2026-12-01 (control-plane DECISIONS.md, "Wi-Fi/Bluetooth
direction") is this option: our own driver (ADR-0001 C) is the target, and interim kexts or a local patch on 1.1.3 are allowed
while they help. W2, W3 and R-PMAC have since merged on that basis. The v2.4.x line is judged in RB-W2 §17.
Proposed by: Project Lead (claude-opus-5-5/high), 2026-12-01. Recorded by: Project Lead (claude-opus-5-5/xhigh), 2026-12-07.
Evidence: [RB-W2](../re/RB-W2-airportmtk-reevaluation.md). Issues: WIRELESS#16, ownback/Ryzentosh#18.

## Question
ADR-0001 chose C (our own driver) because AirportMtkWlan 2.3.3 lost on this machine and its license provenance is unclear.
Since then upstream released v2.3.5 and has open PRs. Should we fork AirportMtkWlan instead?

## Facts
- Upstream moves fast and is active, but v2.3.5 is an untested-by-us beta with open issues on the features we need
  (#39 and #41 on ch 44, #43 iPhone discovery).
- License: `LICENSE` is the plain GPLv3 text; "or later" appears only in CREDITS and the README. The grant is declared over code inherited from GPLv2 projects
  (SimpleMtkWlan, itlwm). Only about 8 of 271 source files in the relevant folders carry an SPDX line. The owner's GPL-3.0-only
  choice makes the *repo-level* licenses compatible, but per-file origin of the inherited GPLv2 code is not shown.
  An option that forks it still needs the license-auditor's per-file trace (ADR-0001 W11).
- AWDL never goes off-channel in v2.3.5 or #44; on a DFS AP it doesn't run. A fork would inherit that.
- The MediaTek BT pair's bluetoothd patch set is now closer to what our W7 would do, and it is the most useful part.

## Options

| | Option | For | Against |
|---|---|---|---|
| 1 | **Keep ADR-0001 (C, own driver)**; use 1.1.3 or B as interim | clean per-file provenance; parity bar; off-channel designed in | longest path |
| 2 | Fork AirportMtkWlan as RyzentoshWireless | fastest feature growth | license trace (W11) first; same-channel AWDL only; no off-channel; a large third-party tree to own; parity rule gaps remain (boot-args, hooks) |
| 3 | Hybrid: keep C as the target, re-derive the **BT patch facts** (patterns, chip ids) from Apple's 25G241 binary for W7, recorded in `PROVENANCE.md` after W11 (upstream's patcher has no SPDX line and says "All rights reserved", so it is studied, not copied), and interim upstream kexts in the EFI | most value, little lock-in | still unowned code in the daily EFI until C lands |

## What today's test can and can't show
- Can: whether B boots; Wi-Fi vs 1.1.3 on one channel; whether the BT pair makes the iPhone connect and BLE advertising run;
  AirDrop on ch 44.
- Can't: DFS behaviour (no path in B), stability over days, sleep/wake (off here), Sidecar, other regions, long-term upstream health,
  license provenance.

## Recommendation
**Option 3**: ADR-0001 unchanged as the target; interim EFI choice follows the RB-W2 decision table. Revisit after W7
(Bluetooth) has its own measured result. The owner decides.
