# ADR-0004: AWDL channel-sequence contract (R-AWDL-HOME)

Status: **proposed**. Issue: ownback/Ryzentosh#71, W6 ownback/Ryzentosh#63. Requirement: ADR-0001 R-AWDL-HOME.
Author: Developer (claude-opus-5-5/high), 2026-12-12, from the Project Architect's #71 handoff.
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
- Refuse with **6** when component 5 refuses a resolved entry (D2), in either encoding.
- Otherwise accept, cache, and return **0**.
- Nothing else refuses: DFS, association state, the Family's 0x100 and 0x10000 bits, the SDB bits and the bandwidth
  nibble of +0x4 never do.
- **The version check is ours, stricter than Apple.** `AppleBCMWLANProximityInterface::setAWDL_…` (0x16b436) checks
  only length and encoding and never reads +0x0 [V, re-checked, RE-W6d §4]. The Family always stores 1 (0x48710)
  [V], so the check never fires on Family input. It guards the layout: a struct with another version may not have
  this one's offsets.
- **The cache holds the input bytes verbatim, all 0x190 of them**, padding, +0x18c and the entries past `length`
  included. Resolution is a separate output and is never written back into the cache.
- A refused set leaves the previous cache and resolution as they were. Apple caches only after its builder succeeds
  [I].
- Apple returns before waiting for firmware [V]. Our kernel side does the same: tuning failures show up in the echo,
  not in the return code.

### D2. Per-entry resolution

DFS and tunability come from the injected component-5 interface (`Regulatory::isDfs`, `Regulatory::tunable`), never
from the Family's 0x100 bit. "Infra" means the entry's channel number and band equal the associated AP's
(`InfraLink::apChannel`, read at set time).

- **Off slots.** A channel-0 entry is an off slot. It is accepted without calling either predicate, resolves to "off",
  and gets no event-41 payload (D3) [I].
- **Band (both encodings).**
  - If the entry has exactly one band bit, use it: 0x8 = 2.4 GHz, 0x10 = 5 GHz, 0x2000 = 6 GHz.
  - If it has none: channel ≤ 14 is 2.4 GHz, anything else 5 GHz. **6 GHz only through 0x2000**, because bare
    numbers overlap across 2.4, 5 and 6 GHz.
  - Two or more band bits: no valid channel, refused with 6 [I].
- **Encoding 1 (chanspec).** The width comes from the entry's flags (0x800 → 160, 0x400 → 80, 0x4 → 40, else
  20 MHz), with this precedence, mirroring Apple (RE-W6d item 8):
  1. 0x10000 set: the width from the entry's flags.
  2. Otherwise an infra entry on a DFS channel takes the AP's live channel and width, **capped at 80 MHz** (an AP at
     160 resolves to 80).
  3. Otherwise a DFS entry keeps its width.
  4. Otherwise the width from the entry's flags [I].
- **Encoding 0 (channel numbers).** Band as above; width always **20 MHz**, whatever width bits the entry carries.
  - Apple copies encoding-0 entries unchecked [V].
  - **We still call `tunable()` on every nonzero encoding-0 entry, at 20 MHz.** R-AWDL-HOME says we refuse only what
    component 5 forbids, and the radio must be able to tune what we accept. This is a deliberate difference from
    Apple and the owner reviews it ("encoding-0 predicate check").
- **6 GHz.** A 0x2000 entry is accepted if and only if component 5 allows it; channel numbers above 165 included.
  1.1.3 refuses both.
- The bandwidth nibble of +0x4 isn't applied as a cap: its enum is [U] (open items).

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

- **AWDL frames are listen-only on DFS entries**, infra or not, and on off slots. This holds until evidence shows that
  a Mac sends AWDL frames there; the Broadcom firmware's behaviour is [U].
- **Infra STA traffic is never gated by this policy.** `mayTransmit(Traffic, Slot)` takes the traffic class, and an
  infra STA frame on the AP's DFS channel during the infra slot is allowed. Gating it would break DFS APs.
- This is a regulatory decision outside the Family contract. It doesn't affect the refusal loop, and the Data sequence
  (44/6) isn't affected. It keeps ADR-0001's listen-only default as an explicit rule. It may be stricter than a Mac;
  that is documented, not silent.

### D6. SDB bits 0x10/0x20

Accept and ignore on MT7922: Apple takes a separate SDB path for them (RE-W6d §4, not traced). Whether the MT7922
has the DBDC hardware to act on them is [U].

## Open items

| # | Item | Closes by |
|---|---|---|
| A1 | Do AW-start events arrive in off (zero) slots, and what channel do they report? Until then no payload is built for off slots [I] | bench (W6) |
| A2 | How the AW counter lines up right after a reprogram | bench (W6) |
| A3 | CHANNELS_INFO / COUNTRY_CHANNELS_INFO DFS marking from component 5 (the Family's 0x100 comes from them) | component 5 |
| A4 | Names of 0x10000 and +0x18c; the bandwidth enum in the low nibble of +0x4 (not applied as a cap) | RE |
| A5 | Event 41 +0x4..+0x17: Apple's producer fills them from the firmware event; their meaning and the Family's readers (`monitorTimeline`, `logAWStart`) are untraced. We write zero | RE, before the kernel side posts event 41 |
| A6 | Whether Broadcom firmware sends AWDL frames on a DFS infra slot (would relax D5) | RE or over-the-air capture |
| A7 | MT7922 DBDC for the SDB bits (D6) | chip RE |
| A8 | `_channelSeqSlotTypes` rows not decoded | RE |
| A9 | An entry with two or more band bits is refused with 6 (D2). It mirrors Apple's "no valid chanspec → 6" but is our own refusal [I], outside "only what component 5 forbids" | Project Architect |

## Consequences

- `tests/host/awdl_channel_sequence_test.cpp` covers AC1-AC5 under ASan/UBSan in `make test`.
- The complete types live in `src/io80211/abi/Apple80211Awdl.hpp`. The generated `Family.hpp` keeps its forward
  declarations: it is generated and `abi-fresh` compares it byte for byte.
- Slots 514/540 still return `RZWUnverified` in `Family.hpp`, so the kernel side can't override them yet. Before W6
  wires them, `abi/returns.json` needs verified return types for both (site and receiver evidence, as ADR-0003 O8
  gates 359/360/364), and the header is regenerated with the SDK.
- The kernel side (W6) still has to wire slots 540/514, post event 41 from the radio's AW-start report and back
  `Regulatory`/`InfraLink` with component 5 and the infra interface. TESTPLAN row 15 (device) stays planned W6.
