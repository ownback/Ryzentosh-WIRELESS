# RE-W6d: the AWDL channel-sequence contract between the Family and the driver (25G241)

Issue: ownback/Ryzentosh#71 (R-AWDL-HOME), W6 ownback/Ryzentosh#63. Used by
[ADR-0004](../decisions/ADR-0004-awdl-channel-sequence-contract.md).
Source: the #71 Issue-stage handoff ([ownback/Ryzentosh#71, comment 7648554987](https://github.com/ownback/Ryzentosh/issues/71#issuecomment-7648554987); reverse-engineer, claude-opus-5-5/xhigh), items 1-9 below. The PR-stage
Developer (claude-opus-5-5/high, 2026-12-12) re-read the rows marked "re-checked" in the same local copies.
Build: macOS 26.7.1 **25G241**, x86_64 slices from `KDK_26.7.1_25G241`, read locally from the gitignored `temp/apple-25G241/`.

| Binary | LC_UUID |
|---|---|
| IO80211Family (x86_64 slice) | 4184F404-9547-3499-A311-C1920829EA25 |
| AppleBCMWLANCoreMac | D09C7323-1C09-36E3-B8C1-B58E52F48537 |

Tools: llvm-objdump/llvm-nm. Tags: **[V]** read at the cited symbol/address, **[I]** inferred, **[U]** unknown.
Addresses are x86_64 file addresses. "ivars" is the peer manager's +0x20 pointer. All offsets are hex.
No Apple code is reproduced here: only symbol names, addresses, offsets, constants and prose.

## 0. Short answer

- The Family builds AWDL channel sequences without any DFS gate and puts the associated AP's channel in them as is,
  DFS included. Apple's driver accepts a DFS chanspec. It refuses only a malformed header (22), a failed allocation (12)
  or an entry with no valid chanspec in the locale (6). [V]
- The loop that keeps the sequence programmed is driven by the AW-start echo (event 41), not by GET. If the echoed
  channel differs from the desired entry at the Family's index, the Family counts a mismatch and forces a reprogram
  about once a second. [V]
- 1.1.3 refuses every sequence with a DFS entry and keeps echoing its old channel, hence the `Couldn't set` and
  `mismatch … force to program` lines on a DFS AP. [V]

## 1. Behaviour table

| # | Behaviour | Where | Conf |
|---|---|---|---|
| 1 | The set path runs `IO80211AWDLPeerManager::setChannelSequenceUnconditional` → internal `SIOCSA80211` type 0x81 → `apple80211setAWDL_SYNCHRONIZATION_CHANNEL_SEQUENCE` (0xe58af) → `isCommandProhibited(0x81)` (slot 409) → **slot 540** | Family, request at 0x490b8 | [V] |
| 2 | The struct is 0x190 bytes (§2). The Family builds it at 0x48710-0x487cd and stores version 1 at +0x0 (0x48710, re-checked) | Family | [V] layout, [I] names |
| 3 | The log's "length 64" is the expanded length, length × (step+1) × (duplicate+1). It is never sent | Family ivars+0xa770 | [V] |
| 4 | A nonzero return from slot 540 logs "Couldn't set". The Family clears its last-programmed copy and still advertises the refused sequence (`updateBroadcastMI(6)`); no retry, no state change. An accepted sequence sent again unchanged with force=0 isn't sent | Family 0x4912f, 0x491da, 0x48909 | [V] |
| 5 | The driver posts `APPLE80211_M_AWDL_AVAILABILITY_WINDOW_START` (41) with a 0x24-byte payload (§3). The Family computes idx = (seq mod (len × (step+1))) / (step+1), capped at 15. `sanityCheckAWStart` (0x5f1de) counts a mismatch when the channel differs from desired[idx] or the band bits (flags & 0x2018) differ; `monitorAWDLState` (0x6b79c) then forces a reprogram | Family `reportDataPathEvents` case 41 (0x5cb2e) | [V] |
| 6 | GET (slot 514) is reached only from the user client. A difference there is only logged, and 0xe00002c7 (kIOReturnUnsupported) is an acceptable fallback | Family 0xf8fc4, 0x9c7bc | [V] |
| 7 | The Family builds sequences without DFS gating. Slot types copy the infra channel as is (`infraAllowedForNonRealtimeCases`, `addInfraToMinimumChannelSequence`; the latter excludes 6 GHz infra). `processAWDLDFSChannelSequence` (0x97466) runs just before the send and removes nothing: it adds 0x100 to entries that CHANNELS_INFO (0xcf) or COUNTRY_CHANNELS_INFO (0x17b) mark DFS, and for the DFS entry equal to the associated infra channel it adds the infra's bandwidth (0x400 = 80 MHz) and 0x10000. DFS proxy and `isDFSChannelUsageAllowed` apply only to realtime (AirPlay) | Family 0x723aa, 0x59540, 0x72ef6 | [V] |
| 8 | Apple's set accepts DFS. It returns 22 if the length isn't 1-32 or the encoding is 2 or more, 12 on allocation failure. Flags & 0x30 take the SDB path. Otherwise `buildAWDLChanSequence` sends iovar `awdl_chan_seq` asynchronously, caches the struct and returns 0 without waiting for firmware; it returns 6 if an entry has no valid chanspec in the locale (`getChanSpec` 0xe5464, which never checks DFS or radar). Infra-DFS entry: the infra's live chanspec, capped at 80 MHz. Other DFS entry: bandwidth kept | CoreMac 0x16b436 (§4) | [V] |
| 9 | Apple's AW-start echo converts the firmware AW-start event to event 41 | CoreMac `AppleBCMWLANProximityInterface::handleAvailabilityWindowStart` 0x15f756 (§3) | [V] |

## 2. The sequence struct (0x190 bytes)

| Off | Width | Meaning | Conf |
|---|---|---|---|
| +0x0 | u32 | version, 1 | [V] |
| +0x4 | u8 | flags: low nibble = max-bandwidth request (enum [U]); 0x10 SDB on, 0x20 SDB off | [V] bits, [U] enum |
| +0x5 | u8 | length: number of coded entries | [V] |
| +0x6 | u8 | encoding: 0 channel numbers, 1 chanspec | [V] |
| +0x7 | u8 | step: each entry lasts step+1 AWs | [V] |
| +0x8 | u8 | duplicate count | [V] |
| +0x9 | u8 | fill: 0xff means none | [V] |
| +0xa | 2 | alignment, not read | [I] |
| +0xc | 32 × 12 | entries, each `apple80211_channel` {u32 version, u32 channel, u32 flags} | [V] |
| +0x18c | u32 | name and meaning [U] | [U] |

Entry flags: 0x8 = 2.4 GHz, 0x10 = 5 GHz, 0x2000 = 6 GHz; 0x2 / 0x4 / 0x400 / 0x800 = 20 / 40 / 80 / 160 MHz;
0x100 = DFS; 0x10000 = the Family set the bandwidth (name [U]). The Family's band mask is 0x2018 (item 5).
Our types: `src/io80211/abi/Apple80211Awdl.hpp`, with `static_assert`s on every size and offset.

## 3. Event 41 payload (0x24 bytes), re-checked

- Apple's type name is `apple80211_availability_window_start`, from the mangled
  `IO80211AWDLPeerManager::monitorTimeline(apple80211_availability_window_start*)` and `logAWStart(…)` [V].
- Family, case 41 (0x5cb2e) [V]:
  - 0x5cb3d calls `monitorTimeline(payload)`.
  - 0x5cb50 / 0x5cb5a copy +0x20 (u32) and +0x18 (u64: version and channel) into ivars+0xa75c / +0xa754.
  - 0x5cbb2 loads **+0x0 as 32 bits** (the AW sequence number) and stores it at ivars+0x3ee8.
  - 0x5cbbc-0x5cbe3: len = ivars+0xa744 (u8), step = ivars+0xa773 (u8). The divisor len × (step+1) is a 32-bit
    product (`imull`), the modulo a 32-bit `divl`, the division by step+1 a 16-bit `divw`. len = 0 skips the
    division and gives index 0 (0x5cbc6 → 0x5d219).
  - 0x5d21b-0x5d226: the index is capped at 15 (`cmpl $0xf` / `cmovb`).
  - 0x5d286 calls `logAWStart(payload)`.
- Apple's producer, `AppleBCMWLANProximityInterface::handleAvailabilityWindowStart` (0x15f756) [V]:
  - The payload is a zeroed 0x24-byte local, posted as event 0x29 (41) with length 0x24 (0x15f8bd-0x15f8d1).
  - +0x0: u32 store of a zero-extended u16 from the firmware event (fw +0xa).
  - +0x4: u32 from one firmware byte (fw +0xd) mapped 0 → 2, 1 → 3, 2 → 1; other values log and leave 0.
  - +0x8: u32 (fw +0x4). +0xc: u16 (fw +0x8). +0xe: 4 + 2 bytes (fw +0x16, +0x1a; six bytes, an address-sized field [I]).
    +0x14: u32 (fw +0x0).
  - +0x18: `apple80211_channel`, from `AppleBCMWLANChanSpec::getAppleChannelSpec` of the firmware's u16 chanspec
    (fw +0xf), so the echo carries the chanspec the firmware reports [V].
  - The meaning of +0x4..+0x17, and whether `monitorTimeline` or `logAWStart` read them, is [U]. Our type keeps
    them as `reserved_04` and writes zero.

## 4. Apple's set, re-checked

The symbol at CoreMac 0x16b436 is `AppleBCMWLANProximityInterface::setAWDL_SYNCHRONIZATION_CHANNEL_SEQUENCE`
(`__ZN30AppleBCMWLANProximityInterface40setAWDL_SYNCHRONIZATION_CHANNEL_SEQUENCEEP37apple80211_awdl_sync_channel_sequence`),
in the AppleBCMWLANCoreMac binary. The Issue-stage table called it `AppleBCMWLANCoreMac::…`; the class is
`AppleBCMWLANProximityInterface`. Likewise 0x16c8bc is
`AppleBCMWLANProximityInterface::buildAWDLChanSequence(apple80211_awdl_sync_channel_sequence*, awdl_ch…)`. [V]

- 0x16b461-0x16b46f: the only header checks are +0x5 (length - 0x21, unsigned, must be ≥ 0xe0, i.e. 1-32) and +0x6
  (encoding < 2). 0x16b47d: return 22. **+0x0 (version) isn't read** here, and no load of +0x0 of the input appears
  anywhere in `buildAWDLChanSequence`. [V]
- 0x16b4e5: 0xa0-byte allocation; 0x16b5ac: 12 on failure. [V]
- 0x16b4fb: `flags & 0x30` → `buildChanSequenceCommand` (0x16b840, the SDB path, not traced). [V]
- 0x16b5c4: call to `buildAWDLChanSequence` (0x16c8bc); 0x16b52b / 0x16b5e1: return 6 when the builder fails. [V]

## 5. Open [U]

- Whether AW-start events arrive in off (zero) slots, and which channel they report there.
- How the AW counter lines up right after a reprogram.
- The names of 0x10000 and +0x18c; the bandwidth enum in the low nibble of +0x4.
- Event 41 +0x4..+0x17: meaning, and whether the Family reads them (`monitorTimeline`, `logAWStart` not traced).
- The `_channelSeqSlotTypes` rows aren't decoded.
- Whether Broadcom firmware sends AWDL frames on a DFS infra slot.
- The SDB path (0x16b840) and arm64e weren't traced. arm64e isn't needed: the kext is x86_64-only (ADR-0003 O7).
