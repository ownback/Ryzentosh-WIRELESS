# Changelog

Format: [Keep a Changelog](https://keepachangelog.com/). Release stages: research → alpha → beta → stable.

## [Unreleased]
- Repository created from the Ryzentosh skeleton (2026-11-27).

- 2026-11-27: Relicensed GPL-2.0-only → GPL-3.0-only (owner-approved), before any code existed. Reason: the AirportMtkWlan base has GPL-3.0-only files.
- 2026-11-27: RB-W1 research findings and ADR-0001 (proposed): RyzentoshWireless.kext architecture, sources and license plan (WIRELESS#3).
- 2026-11-27: ADR-0001 accepted; issues W2–W11 filed (#5–#14). README, CLAUDE.md and BRIEF aligned with the one-repo-one-kext layout (Ryzentosh-AIR merged in).
- 2026-12-01: RB-W2 (AirportMtkWlan re-evaluation, candidate B) and ADR-0002 (proposed) added (WIRELESS#16).
- 2026-12-01: RB-W2 §13: AirportMtkWlan v2.3.7/v2.3.6 delta, official binaries verified against a rebuild, panic report traced, third review (B7 and W7 GO with conditions) (WIRELESS#16).
- 2026-12-01: RB-W2 §14: B7 hardware result, AWDL channel analysis, cause of the bluetoothd restarts (WIRELESS#16).
- 2026-12-01: RB-W2 §15: feature-by-feature path to "everything works" and top 3 steps; corrections to §14 (WIRELESS#16).
- 2026-12-01: RB-W2 §16: cause of slow AirDrop on C′ and requirements R1–R8 for our driver (WIRELESS#16).
