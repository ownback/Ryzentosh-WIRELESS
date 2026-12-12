<!-- SPDX-License-Identifier: GPL-3.0-only -->
# RE-W6d: the AWDL channel-sequence contract between the Family and the driver (25G241)

Issue: ownback/Ryzentosh#71 (R-AWDL-HOME), W6 ownback/Ryzentosh#63. Used by
[ADR-0004](../decisions/ADR-0004-awdl-channel-sequence-contract.md).
Source: the #71 Issue-stage handoff ([ownback/Ryzentosh#71, comment 7648554987](https://github.com/ownback/Ryzentosh/issues/71#issuecomment-7648554987); reverse-engineer, claude-opus-5-5/xhigh), items 1-9 below. The PR-stage
Developer (claude-opus-5-5/high, 2026-12-12) re-read the rows marked "re-checked" in the same local copies. In review
round 1 the same Developer disassembled the builder and `getChanSpec` again (§5); in round 2 it re-read rule 2's
getChanSpec calls and the fill-channel path (§5, "Other behaviour"); in round 3 it re-read rule 2's ceiling order (R7). **§5 supersedes the #71 handoff's
item 8 summary** of the entry rules and its precedence rules 2-4.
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
  or an entry outside rule 2 or an encoding-1 fill channel with no valid chanspec in the locale (6). [V]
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
| 8 | Apple's set accepts DFS. It returns 22 if the length isn't 1-32 or the encoding is 2 or more, 12 on allocation failure. Flags & 0x30 take the SDB path. Otherwise `buildAWDLChanSequence` sends iovar `awdl_chan_seq` asynchronously, caches the struct and returns 0 without waiting for firmware; it returns 6 if an entry outside rule 2, or the encoding-1 fill channel, has no chanspec in the locale at a width up to its request (`getChanSpec` 0xe5464, which never checks DFS or radar). The per-entry rules are in §5 | CoreMac 0x16b436 (§4), 0x16c8bc (§5) | [V] |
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
- 0x16b4fb: `flags & 0x30` → `buildChanSequenceCommand` (0x16b840, the SDB path). [V]
  - It calls `buildAWDLChanSequence` first (0x16b90c) and aborts on a nonzero return (`testl %eax,%eax` at
    0x16b918), so §5's rules and their 6 apply to SDB-flagged sequences too. This supports ADR-0004 D6. [V]
  - Its three further `getChanSpec` calls (0x16bdb6, 0x16bf16, 0x16c311) have untraced failure handling. [U]
  - The Family sets 0x10 (0x4886b, 0x48817) and 0x20 (0x488e9, 0x48c04) depending on peer-manager ivars +0x4074,
    +0xa728 and +0x103fc, which are untraced. [U]
  - So "accept and ignore" (D6) may accept what Apple refuses with 6. To be traced before W6 wires slot 540
    (ADR-0004 A7).
- 0x16b5c4: call to `buildAWDLChanSequence` (0x16c8bc); 0x16b52b / 0x16b5e1: return 6 when the builder fails. [V]

## 5. Apple's entry resolution, re-checked (review round 1)

`AppleBCMWLANProximityInterface::buildAWDLChanSequence(apple80211_awdl_sync_channel_sequence*, awdl_channel_sequence*,
unsigned short*)` at CoreMac 0x16c8bc, and `AppleBCMWLANCore::getChanSpec(unsigned char, unsigned int, Bandwidths*)`
at 0xe5464. Read with `llvm-objdump -d` and `--macho -r` (for the external calls) in the 25G241 copies above (UUIDs
re-checked). Registers in the quotes: r13 = the input struct, r15 = the current entry (in the loop), -0x3c(%rbp) = the
bandwidth request passed to getChanSpec, r13d (in the loop) = the band code (0 = 2.4 GHz, 1 = 6 GHz, 3 = 5 GHz; the
same codes as Broadcom chanspec >> 14 [I]).

| Row | Behaviour | Key instructions | Conf |
|---|---|---|---|
| R1 | Band precedence 0x10, then 0x8, then 0x2000; several band bits never refuse | 16cb43 `testb $0x10,%cl` → 16cbde (band 3); 16cb52 `testb $0x8,%cl` → 16cbef (band 0); 16cb61 `btl $0xd,%ecx` → 16cbef (band 1) | [V] |
| R2 | An encoding-1 entry with no band bit logs "channel %u[0x%X] has no band info" and goes to the next entry. Nothing is stored and the set doesn't fail. The firmware buffer is zeroed (`IOMallocZeroData`, 0x16b4eb), so the slot stays empty | 16cbbf `leaq …` (the log string at 0x21425e); 16cbd9 `jmp 0x16ce88` | [V] |
| R3 | A channel-0 entry is skipped before any chanspec work. The test reads all 32 bits | 16cb2c `movl 0x4(%rsi,%rcx,4),%eax`; 16cb30 `testl %eax,%eax`; 16cb32 `je 0x16ce90` | [V] |
| R4 | The header's request: +0x4 & 0xf; 1/2/3 become 2/3/4 (20/40/80), any other value the ivar core+0x128 → +0x408 (u32), **an ivar, not a constant** (value [U]). The entry's width bits are read only by rule 1 (0x10000) and rule 3 (DFS) | 16ca02 `movzbl 0x4(%r13),%edx`; 16ca0d `cmpb $0x3,%cl` / 16ca68 `incl %edx`; 16ca12 `movl 0x408(%rax),%edx` | [V] |
| R5 | On 5 GHz the request is capped at 80 (4); 2.4 and 6 GHz keep the header's request; rule 1 overrides the cap | 16cacb `cmpl $0x4,%edx`; 16cad3 `cmovll %edx,%eax`; 16cbde `movl -0x8c(%rbp),%r12d` (the 0x10 path only) | [V] |
| R6 | A non-infra DFS entry (isDFSChannel on the entry) keeps only a 20 or 40 MHz bit; an 80, 160 or 0x4000 bit, or none, keeps the header's request | 16cde7 `testl $0x4c06,%eax`; 16cdef `testl $0x4c00,%eax`; 16cdfb `andl $0x4,%eax` … 16ce07 `sbbl $0x0,%r12d` | [V] |
| R7 | Rule 2 needs the entry's channel (32 bits) equal to the infra's channel **byte**, zero-extended (16cb19 `movzbl -0x58(%rbp),%eax` → -0x48; 16cc05 `xorl -0x48(%rbp),%ecx`; not a 32-bit infra value, ADR-0004 A13), and the band equal to the infra's, and (the infra channel is DFS, or the country code compares equal to "XZ"). It reads the infra's live chanspec (16cc42) and calls getChanSpec with the infra's channel byte and band, using the infra's width as ceiling. If the infra is 5 GHz at 160 or more, the ceiling is capped to 80 **before** the call. The result is stored unchecked (see "Rule 2 never refuses" below) | 16c970 `callq isDFSChannel`; 16c9b3 `callq _strncmp` (with "XZ" at 0x1eb772) / 16c9ba `sete %r14b`; 16cae5 `orb %r14b,%al`; 16cc03-16cc20 `xorl`/`orl`/`sete`/`andb -0x3d(%rbp)`; 16cc42 `callq *0x1e8(%rax)` (the infra chanspec); 16cc56 `cmpw $0x3,%r15w`; 16cc66 `cmpw $0x5,%r13w`; 16cc79 `movl $0x4,-0x3c(%rbp)` → 16cc98 `callq getChanSpec`; else 16ceae `movl %r13d,-0x3c(%rbp)` → 16cec5 `callq getChanSpec` | [V]; "XZ" is a Broadcom locale quirk [I] |
| R8 | getChanSpec treats the width as a ceiling. It scans the locale chanspec list from the end for the same band (spec >> 14) and primary channel (compared as a byte), with a width field ((spec >> 11) & 7) ≤ the request. It writes back the granted width and returns the chanspec. It returns 0, writing back 1, when no entry matches; channel 0 fails first (e5476 `testl %esi,%esi`). Since it scans from the end, "the widest" is [I] | e5476 `testl %esi,%esi` / `je 0xe54f4`; e54bd `cmpl %eax,%r15d`; e54ca `cmpb %al,%r12b` (after `ChanSpecGetPrimaryChannel`); e54db `cmpl %r13d,(%rax)` / `jge`; e5516 `movl %r13d,(%rax)`; e54f8 `movl $0x1,(%rax)` / e54fe `xorl %eax,%eax` | [V] |
| R9 | Encoding 0 copies only the low byte of each channel number into the firmware command and ignores the entry flags. The Family's own band rule is "1-14 and not 0x2000" | 16ca4b `movb (%rcx),%al`; 16ca4d `movb %al,0x6(%r15,%rdx)`; 16ca5a `addq $0xc,%rcx`; Family 0x4879a `cmpb $0xd,%dil`; 0x487a0 `btl $0xd,0xa77c(%r12,%rcx)` (it sets a flag whose reader is untraced [I]) | [V] |
| R10 | Bandwidth values 2/3/4/5 = 20/40/80/160 | 16cd31 `movl $0x5,%r12d` (0x800), 16cd3d `movl $0x4` (0x400), 16cd49 `andl $0x4` → 3 or 2; 16cc79 `movl $0x4` beside the "…higher bandwidth (%d) than 80MHz…" log (0x214de0) | [I] |

Other behaviour in the same function [V]:

- **Return 6.** A failed getChanSpec in rule 1 (16cdbe → 0x16d2e3), rules 3/4 (16ce70 → 0x16d355) or for the fill
  channel (16ca9c → 0x16d157) ends in `movl $0x6,%r12d` (16d365) and returns 6.
- **Rule 2 never refuses.** Rule 2 still calls getChanSpec, with the infra's channel byte (-0x48(%rbp)), band 3 and
  ceiling 4 on the capped path (16cc79-16cc98), else the infra's band and width (16ceaa-16cec5). It stores the
  **result** without testing it (16cc9d-16cca5; 16cf0e-16cf19). Both paths continue at 0x16ce76, past the
  rules-3/4 `testw %ax,%ax` at 16ce6d, after their logging. So the set returns 0 even when the locale lacks the channel, and the firmware slot then holds
  chanspec 0 (empty). Re-read in review round 3; our resolution now matches (ADR-0004 D2: off slot on a miss). The result is a locale chanspec, not the infra's own
  chanspec copied. On a 5 GHz infra it only logs "invalid 5G bcm channel spec" when the result isn't in `chan_5g`
  (16cf86-16cfc2). (Round 1 wrote "the infra chanspec is stored"; that was loose.)
- **Fill channel (+0x9), re-read in round 2.**
  - 16c9db `cmpb $0x0,0x6(%r13)` / 16c9e4 `je 0x16ca1a`: **encoding 0** takes 16ca1a. It copies the fill byte raw
    into the firmware command when it isn't 0xff (16ca1f-16ca2f, `movw %ax,0x4(%r15)`), with no getChanSpec, and
    never fails on it.
  - **Encoding 1:** after the header's request is computed (16ca02-16ca18, 16ca68), 16ca6e `cmpb $-0x1,%al` skips
    the lookup for 0xff only. Otherwise the request goes to -0x3c(%rbp) (16ca7a). The band is 3 if the fill is ≥ 15
    (`cmpb $0xf` / `setae` / `leal (%rdx,%rdx,2)`), else 0 (16ca7c-16ca83). getChanSpec is called with the fill
    byte (16ca86-16ca89), and the result is stored byte-swapped at the command's +0x4 (16ca8e-16ca94).
    `testw %ax,%ax` / 16ca9c `je 0x16d157` → 16d15b → 16d365 `movl $0x6,%r12d`: return 6.
  - The request is the header's **before** the 5 GHz cap: the cap (16cacb) comes after the fill call, and the entry
    loop starts at 16cac0, so a failing fill returns 6 before any entry is looked at.
  - A fill of 0 isn't "none": it reaches getChanSpec, which returns 0 for channel 0 (R8), so the set returns 6.
- **Slot 0 forced to ch 6.** After the loop, if the firmware's first slot is empty (16d1b6 `cmpb $0x0,0x6(%rax)`),
  encoding 1 stores getChanSpec(6, band 0, 20 MHz) (16d1cb-16d1f7) and encoding 0 stores 6 (16d272), logging
  "chan_sequence[0]==0, forcing to 6"; the return value stays 0.
- **Channel width in the calls.** getChanSpec and isDFSChannel take the entry's channel as a byte (16cd9a
  `movzbl 0x4(%r15),%esi`, 16cdd4 `movzbl %al,%esi`); the zero check reads 32 bits, and the infra match compares the
  entry's 32 bits with the infra's zero-extended channel byte (R7, ADR-0004 A13).

## 6. Open [U]

- Whether AW-start events arrive in off (zero) slots, and which channel they report there.
- How the AW counter lines up right after a reprogram.
- The names of 0x10000, 0x4000 and +0x18c; the bandwidth enum 2/3/4/5 [I] (§5 R10).
- The value of the driver default width (core+0x128 → +0x408) and who writes it (§5 R4).
- Event 41 +0x4..+0x17: meaning, and whether the Family reads them (`monitorTimeline`, `logAWStart` not traced).
- The `_channelSeqSlotTypes` rows aren't decoded.
- Whether Broadcom firmware sends AWDL frames on a DFS infra slot.
- The SDB path (0x16b840) past its `buildAWDLChanSequence` call: its three `getChanSpec` failures and the Family
  ivars that set 0x10/0x20 (§4, ADR-0004 A7). arm64e wasn't traced and isn't needed: the kext is x86_64-only
  (ADR-0003 O7).
