<!-- SPDX-License-Identifier: GPL-3.0-only -->
# ADR-0004: AWDL channel-sequence contract (R-AWDL-HOME)

Status: **proposed**. Issue: ownback/Ryzentosh#71, W6 ownback/Ryzentosh#63. Requirement: ADR-0001 R-AWDL-HOME.
Author: Developer (claude-opus-5-5/high), 2026-12-12, from the Project Architect's #71 handoff.
Owner review (2026-12-12): D5 and D6 approved as written; the encoding-0 check is option C, consistent strict (D2).
Evidence: [RE-W6d](../re/RE-W6d-awdl-channel-sequence.md). Code: `src/io80211/abi/Apple80211Awdl.hpp` (types),
`src/io80211/awdl/AwdlChannelSequence.{hpp,cpp}` (pure contract), `tests/host/awdl_channel_sequence_test.cpp`.

Tags: **[V]** verified in a 25G241 binary (RE-W6d), **[I]** inferred, **[U]** unknown.

## Context

On a DFS AP (ch 100, 80 MHz), 1.1.3 refuses the Family's Low Power and Infra Priority sequences, the only ones that
carry the AP's channel, and keeps echoing its old channel in event 41. The Family then logs `Couldn't set channel
sequence` and `mismatch … force to program` about once a second [V]. The Family builds these sequences without a DFS
gate, and Apple's driver accepts a DFS chanspec [V] (RE-W6d items 7, 8). This ADR fixes how RyzentoshWireless meets
the Family's side of the contract the way `AppleBCMWLANProximityInterface` does.

Scope: the pure contract and its host tests. Wiring slots 540/514 in the kernel, posting event 41, ROC/channel
programming, component 5 (regulatory, CHANNELS_INFO) and the bench stay in W6 (#63).

## Decision

### D1. Set (slot 540): return codes and cache

- Refuse with **22** when:
  - the version (+0x0) isn't 1;
  - the length (+0x5) is 0 or above 32;
  - the encoding (+0x6) is 2 or more.
- Refuse with **6** only for "not in the locale": component 5 doesn't list the channel and band at any width up to
  the request (`Regulatory::grant` returns false, as `getChanSpec` returns 0). That applies to:
  - a nonzero entry that rule 2 doesn't take, in either encoding (D2);
  - the fill channel (+0x9 ≠ 0xff) in either encoding, checked before any entry (D2, "Fill channel").
- Otherwise accept, cache, and return **0**.
- Nothing else refuses: DFS, association state, rule 2 (the infra entry on a DFS infra channel), the Family's 0x100
  and 0x10000 bits, several band bits, a missing band bit, the SDB bits and the bandwidth nibble of +0x4 never do.
- **The version check is ours, stricter than Apple.** `AppleBCMWLANProximityInterface::setAWDL_…` (0x16b436) checks
  only length and encoding and never reads +0x0 [V, re-checked, RE-W6d §4]. The peer manager's builder always
  stores 1 (0x48710) [V], so the check never fires on input from the peer manager's builder (0x48710). The Family's
  set handler (`apple80211setAWDL_SYNCHRONIZATION_CHANNEL_SEQUENCE`, 0xe58af) forwards any caller's struct
  unchecked, so the check guards the layout: a struct with another version may not have this one's offsets.
- **The cache holds the input bytes verbatim, all 0x190 of them**, padding, +0x18c and the entries past `length`
  included. Resolution is a separate output and is never written back into the cache.
- A refused set leaves the previous cache and resolution as they were. Apple caches only after its builder succeeds
  [I].
- Apple returns before waiting for firmware [V]. Our kernel side does the same: tuning failures show up in the echo,
  not in the return code.

### D2. Per-entry resolution

This section mirrors `AppleBCMWLANProximityInterface::buildAWDLChanSequence` (CoreMac 0x16c8bc) and
`AppleBCMWLANCore::getChanSpec` (0xe5464), as re-read in RE-W6d §5. It supersedes the #71 handoff's item 8 summary and
its precedence rules 2-4.

- **Component 5.** DFS and the locale come from the injected `Regulatory`, never from the Family's 0x100 bit.
  - `isDfs(number, band)` is Apple's `isDFSChannel`.
  - `grant(number, band, ceiling, &granted)` is Apple's `getChanSpec`. It treats the request as a **ceiling**: it
    returns the locale's width up to the request and writes back the width it grants. It fails only when the locale
    has no entry for that primary channel and band at any width up to the request [V]. Apple scans the locale list from
    its end, so "the widest width up to the request" is [I].
  - The resolved width is the granted width. `set()` returns 6 only when `grant` fails outside rule 2 (D1); in
    rule 2 a failed `grant` leaves the slot off.
- **Infra** means the entry's channel number and band equal the associated AP's (`InfraLink::apChannel`, read at set
  time: the AP's primary channel number, band and live width).
- **Off slots.** A channel-0 entry (all 32 bits, 0x16cb30) is an off slot. It is accepted with no predicate call,
  resolves to "off", and gets no event-41 payload (D3) [V skip, I payload].
- **Encoding 1 (chanspec).**
  - **Band:** 0x10 (5 GHz) first, then 0x8 (2.4 GHz), then 0x2000 (6 GHz) (0x16cb43-0x16cb68) [V]. Several band bits
    never refuse.
  - **No band bit:** Apple logs "has no band info" and leaves the slot empty; the set doesn't fail (0x16cb6e →
    0x16ce88; the firmware buffer is `IOMallocZeroData`, 0x16b4eb) [V]. We accept it as an off slot, with no
    predicate call.
  - **The header's request:** the low nibble of +0x4 maps 1/2/3 → 20/40/80 MHz. Any other value takes a driver
    default, which Apple reads from an ivar (core+0x128 → +0x408, 0x16ca12) [V]. Its value is [U], so the kernel side
    injects it (`ChannelSequence` constructor). On 5 GHz this request is capped at 80 MHz (0x16cacb, 0x16cbde); on
    2.4 and 6 GHz it isn't [V].
  - **Width precedence**, first match wins [V]:
    1. **0x10000 set:** the entry's own width bits (0x800 → 160, 0x400 → 80, 0x4 → 40, else 20), uncapped
       (0x16cbef → 0x16cd31).
    2. **Infra entry and the infra channel is DFS:** `grant` on the AP's channel and band, with the AP's width as
       ceiling (0x16cc03-0x16cc20 match, 0x16cc26-0x16cc42 read the AP's live chanspec). Apple also takes this rule
       when the country code equals "XZ" (strncmp at 0x16c9b3). That Broadcom locale quirk has no MT7922
       counterpart yet and isn't coded [I] (A11). Same as Apple [V]:
       - **The cap comes before the call.** If the AP's chanspec is 5 GHz (`cmpw $0x3`, 0x16cc56) at 160 or more
         (`cmpw $0x5`, 0x16cc66), Apple stores 80 as the ceiling (`movl $0x4,-0x3c(%rbp)`, 0x16cc79) and calls
         getChanSpec with band 3 (0x16cc8f-0x16cc98). Otherwise the ceiling is the AP's own width code and the band
         the AP's band (0x16ceaa-0x16cec5). The channel is the AP's (-0x48(%rbp)), equal to the entry's by the match.
       - **The slot takes the granted width**, which can be narrower than the AP's when the locale lists the channel
         narrower.
       - **It never refuses.** Apple stores getChanSpec's result without testing it (0x16cca5, 0x16cf19) and skips
         the zero test that rules 3/4 use (0x16ce6d). On a locale miss the firmware slot holds chanspec 0, and
         `set()` returns 0. Ours is then an **off slot**: no event-41 payload (D3), no AWDL TX (D5). A12 (slot 0
         forced to ch 6) applies to it as to any empty slot 0.
       - **The Family's real infra-DFS entry carries 0x10000**, as in the AC1 bench vector, so it takes rule 1, goes
         through `grant` at its own width and refuses with 6 when the locale lacks it. R-AWDL-HOME therefore depends
         on component 5 listing the AP's channel (A3); rule 2 covers only an infra-DFS entry without 0x10000.
    3. **DFS entry:** it keeps a 20 or 40 MHz bit (0x4 → 40, else 20). An 80, 160 or 0x4000 bit, or no width bit,
       takes the header's request (0x16cde3-0x16ce0b).
    4. **Otherwise:** the header's request. The entry's width bits aren't read.
  - The entry's width bits are therefore read only by rules 1 and 3.
- **Encoding 0 (channel numbers).**
  - Apple copies only the low byte of each channel number into the firmware command and ignores the entry flags
    (0x16ca4b-0x16ca61) [V].
  - The band comes from the channel number only: 1-14 is 2.4 GHz, anything else 5 GHz. **6 GHz can't be
    expressed in encoding 0**, and the request is 20 MHz. The source is the Family's "1-14 and not 0x2000" test
    in `setChannelSequenceUnconditional` (0x4878f-0x487ad). The instructions are [V], but that code only sets a flag
    whose reader is untraced, and Apple's driver sends the raw byte without assigning a band. Using the test as our
    band rule is therefore [I].
  - **The encoding-0 predicate check.** Apple checks nothing in encoding 0. **We still call `grant()` on every
    nonzero encoding-0 entry, with a 20 MHz ceiling**, and return 6 when the locale doesn't have it. R-AWDL-HOME says
    we refuse only what component 5 forbids, and the radio must be able to tune what we accept. This is a deliberate
    difference from Apple; the owner chose it on 2026-12-12 and extended it to the fill channel (option C, below).
- **Fill channel (+0x9).** 0xff means none; any other value, 0 included, is a fill channel [V].
  - **Encoding 1:** resolved before any entry (0x16ca6a-0x16ca9c, the entry loop starts at 0x16cac0) with
    `grant(fill, band, ceiling)`. The band is 5 GHz if the fill is 15 or more, else 2.4 GHz (0x16ca7e-0x16ca83);
    6 GHz can't be expressed. The ceiling is the header's request **before** the 5 GHz cap, which Apple applies
    after the fill (0x16cacb). A failed grant returns 6 (0x16ca9c → 0x16d157 → 0x16d365) and leaves the previous
    sequence. A fill of 0 fails, since getChanSpec has no channel 0 (RE-W6d §5 R8).
  - **Encoding 0:** Apple copies it raw into the firmware command with no lookup (0x16c9db → 0x16ca1a, 0x16ca2f) [V].
    **We resolve it before any entry with `grant(fill, band, 20 MHz)`**, the band by the encoding-0 rule above (1-14
    is 2.4 GHz, else 5 GHz; 6 GHz can't be expressed). A failed grant, a fill of 0 included, returns 6, keeps the
    previous sequence and makes no entry lookup; 0xff makes no lookup. Owner decision 2026-12-12, option C: every
    nonzero channel we accept, in either encoding, is in the locale. This is stricter than Apple, which copies
    encoding-0 entries and the fill channel raw (0x16c9db → 0x16ca1a, 0x16ca2f; 0x16ca4b–0x16ca61). It is a
    deliberate, recorded difference.
  - The contract keeps only the refusal. Programming the fill chanspec (Apple stores it at the firmware command's
    +0x4, 0x16ca94 [V]) is the kernel side's (W6).
- **6 GHz (encoding 1).** A 0x2000 entry is accepted if and only if component 5 lists it, numbers above 165 included.
  1.1.3 refuses both.

### D3. Echo (event 41)

- For every AW start the radio reports, the kernel side builds the payload from a `TunedChannel`: the channel the
  radio reports it is on.
- `TunedChannel` has no conversion from a desired or resolved channel (`Channel`, `Slot`) or a raw
  `apple80211_channel`. The only way to make one is `TunedChannel::fromRadio`. The type system, not a comment, keeps
  the echo from faking the desired channel.
- Payload: +0x0 the AW sequence number (u32, the counter the Family indexes with [V]; Apple's producer stores a
  zero-extended 16-bit firmware counter there [V], so the kernel side echoes the radio's AW counter the same way and
  its wrap at 65536, not a multiple of every period, belongs to A2); +0x18 the tuned
  `apple80211_channel` with band and width bits (version 1 [I]); +0x4..+0x17 zero (open items).
- The AW counter must stay consistent with the Family's index:
  - idx = (seq mod (length × (step+1))) / (step+1), capped at 15 [V];
  - `length` is the coded length (+0x5);
  - the duplicate count doesn't enter it.
  - How the counter lines up right after a reprogram is [U]. The index code is one function (`slotIndex`), so the
    bench can change it in one place.
- No payload is built for an AW whose desired slot is off, or when no sequence is cached [I].

### D4. Get (slot 514)

Return the cached copy, byte for byte. With nothing cached the kernel side returns `kIOReturnUnsupported`
(0xe00002c7), which the Family accepts [V].

### D5. AWDL TX policy on DFS entries

- **AWDL frames are listen-only on DFS entries**, infra or not, and on off slots. The policy follows the entry the
  radio is actually on: `ChannelSequence::active()` / `mayTransmitAt()` use the uncapped index
  (seq mod (length × (step+1))) / (step+1). The Family's capped index (`desired()`, cap 15) is only for the echo
  comparison; past entry 15 it no longer names the radio's entry. This holds until evidence shows that
  a Mac sends AWDL frames there; the Broadcom firmware's behaviour is [U].
- **Infra STA traffic is never gated by this policy.** `mayTransmit(Traffic, Slot)` takes the traffic class, and an
  infra STA frame on the AP's DFS channel during the infra slot is allowed. Gating it would break DFS APs.
- This is a regulatory decision outside the Family contract. It doesn't affect the refusal loop, and the Data sequence
  (44/6) isn't affected. It keeps ADR-0001's listen-only default as an explicit rule. It may be stricter than a Mac;
  that is documented, not silent.

### D6. SDB bits 0x10/0x20

Accept and ignore on MT7922: Apple takes a separate SDB path for them (RE-W6d §4). Whether the MT7922
has the DBDC hardware to act on them is [U]. The SDB path runs `buildAWDLChanSequence` first and aborts on its
failure, so D2 (and its 6) applies to SDB-flagged sequences too; its further lookups are untraced (A7).

## Open items

| # | Item | Closes by |
|---|---|---|
| A1 | Do AW-start events arrive in off (zero) slots, and what channel do they report? Until then no payload is built for off slots [I] | bench (W6) |
| A2 | How the AW counter lines up right after a reprogram | bench (W6) |
| A3 | CHANNELS_INFO / COUNTRY_CHANNELS_INFO DFS marking from component 5 (the Family's 0x100 comes from them) | component 5 |
| A4 | Names of 0x10000, 0x4000 (read with the wide widths by rule 3) and +0x18c | RE |
| A5 | Event 41 +0x4..+0x17: Apple's producer fills them from the firmware event; their meaning and the Family's readers (`monitorTimeline`, `logAWStart`) are untraced. We write zero | RE, before the kernel side posts event 41 |
| A6 | Whether Broadcom firmware sends AWDL frames on a DFS infra slot (would relax D5) | RE or over-the-air capture |
| A7 | MT7922 DBDC for the SDB bits (D6). Apple's SDB path `buildChanSequenceCommand` (0x16b840) calls `buildAWDLChanSequence` first (0x16b90c) and aborts on a nonzero return (0x16b918), so D2 applies to SDB-flagged sequences too, which supports D6 [V]. Its three further `getChanSpec` calls (0x16bdb6, 0x16bf16, 0x16c311) have untraced failure handling. The Family sets 0x10 (0x4886b, 0x48817) and 0x20 (0x488e9, 0x48c04) depending on peer-manager ivars +0x4074, +0xa728 and +0x103fc, which are untraced. "Accept and ignore" may therefore accept what Apple refuses with 6 | chip RE; the SDB path's failure handling and the ivars: RE, **before W6 wires slot 540** |
| A8 | `_channelSeqSlotTypes` rows not decoded | RE |
| A9 | The driver default width (Apple's ivar core+0x128 → +0x408, D2) [U]. The kernel side injects it; who writes the ivar is untraced | RE, before the kernel side wires slot 540 |
| A10 | The bandwidth enum: 2/3/4/5 = 20/40/80/160 MHz [I] (0x16cd31-0x16cd55, the "than 80MHz" log at 0x16cc79, and getChanSpec's chanspec field (spec >> 11) & 7). The nibble mapping 1/2/3 → 20/40/80 follows from it | RE |
| A11 | Rule 2's "XZ" country alternative (strncmp at 0x16c9b3) [I], a Broadcom locale quirk with no MT7922 counterpart yet. Not coded | component 5 |
| A12 | Apple forces the firmware's slot 0 to ch 6 (2.4 GHz, 20 MHz) when it is empty after resolution, and still returns 0 (0x16d1b6-0x16d272, "chan_sequence[0]==0, forcing to 6") [V]. Not coded. It bears on A1: the radio may be on ch 6 in an AW whose desired slot 0 is off | **W6 kernel stage/bench**: it is firmware programming, and it interacts with A1 |
| A13 | Apple passes the entry's channel to getChanSpec and isDFSChannel as a byte (0x16cd9a, 0x16cdd4), but its zero check reads 32 bits (0x16cb30), and its infra match compares the entry's 32 bits with the infra's channel byte, zero-extended (0x16cb19, 0x16cc05; RE-W6d §5 R7) [V]. We use the full 32-bit number throughout; only channel numbers above 255 differ (an AP channel always fits a byte, so the infra match agrees) | RE |

## Consequences

- `tests/host/awdl_channel_sequence_test.cpp` covers AC1-AC5 under ASan/UBSan in `make test`.
- The complete types live in `src/io80211/abi/Apple80211Awdl.hpp`. The generated `Family.hpp` keeps its forward
  declarations: it is generated and `abi-fresh` compares it byte for byte.
- Slots 514/540 still return `RZWUnverified` in `Family.hpp`, so the kernel side can't override them yet. Before W6
  wires them, `abi/returns.json` needs verified return types for both (site and receiver evidence, as ADR-0003 O8
  gates 359/360/364), and the header is regenerated with the SDK.
- The kernel side (W6) still has to wire slots 540/514, post event 41 from the radio's AW-start report and back
  `Regulatory`/`InfraLink` with component 5 and the infra interface. TESTPLAN row 15 (device) stays planned W6.
