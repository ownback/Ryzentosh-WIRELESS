# Changelog

Format: [Keep a Changelog](https://keepachangelog.com/). Release stages: research → alpha → beta → stable.

## [Unreleased]
- Repository created from the Ryzentosh skeleton (2026-11-27).

- 2026-11-27: Relicensed GPL-2.0-only → GPL-3.0-only (owner-approved), before any code existed. Reason: the AirportMtkWlan base has GPL-3.0-only files.
- 2026-11-27: RB-W1 research findings and ADR-0001 (proposed): RyzentoshWireless.kext architecture, sources and license plan (WIRELESS#3).
- 2026-11-27: ADR-0001 accepted; issues W2–W11 filed (#5–#14). README, CLAUDE.md and BRIEF aligned with the one-repo-one-kext layout (Ryzentosh-AIR merged in).
- 2026-12-01: W2: 25G241 IO80211/IOSkywalk ABI table, generated headers, layout check, ABI guard and skeleton kext (WIRELESS#5).
- 2026-12-01: W2 review fixes; plan additions for W3–W7; ADR-0001 amendment proposed (kernel UUID as the guard key).
- 2026-12-01: W3 host parts (draft): firmware image parser, MCU command encoder and event matcher, RX ring, RX descriptor parser with refusal counters (WIRELESS#6).
- 2026-12-01: W3 bring-up sequence, register map and reset coordinator against a simulated chip (draft, WIRELESS#6); negative tests for the symbol check (WIRELESS#20).
- 2026-12-01: tools/ci.sh: CI builds the kext and runs the host tests and the layout check; KDK checks are skipped without a KDK.
- 2026-12-06: Requirement R-PMAC (a private Wi-Fi address is the radio's own address) in ADR-0001's test plan, PLAN-W3-W6 and TESTPLAN, from ownback/Ryzentosh#4; `tools/bench/privmac-capture.sh` for the bench check.
- 2026-12-07: RCA for slow AirDrop (#24): the Family never sees AWDL frames on 1.1.3; requirements R-AWDL-DATA and R-AWDL-HOME (ADR-0001 amendment) and two TESTPLAN rows. RB-W2 and ADR-0002 folded in from #17 (ADR-0002 accepted, option 3). `tools/bench/bt-t2a-capture.sh` for the iPhone PAN test (#12).
- 2026-12-07: RE-W6: per frame, the Family counts AWDL frames only through the interface hooks the driver calls (`inputPacket`, `logSkywalkTxReqPacket`), as Apple's bus kext does; R-AWDL-DATA says how, and a host TESTPLAN row (WIRELESS#24).
- 2026-12-08: ADR-0003 (proposed): the awdl0 datapath calls the Family's per-frame hooks; RE-W6b: per-packet scratch layout, hook arguments and return types (WIRELESS#24, W6).
- 2026-12-08: ADR-0003 accepted. ABI prep: verified return types for the awdl0 hooks, slots 486/487 and `IO80211NetworkPacket::getVirtualAddress`; `IO80211NetworkPacket` in the ABI table (extract.py, regenerated header and allowlist). Pure awdl0 datapath `src/io80211/awdl/AwdlDatapath` with host tests (WIRELESS#24, W6; Worker claude-opus-5-5, low effort).
- 2026-12-08: PR #28 review fixes: a failed awdl0 TX gate frees and counts as Apple does (third gate: interface id), concurrency contract and atomic counters, Skywalk offset widths, Apple's TX scratch-zeroing order, held-frame ledger; ADR-0003 O8/O9 (Worker claude-opus-5-5, low effort).
