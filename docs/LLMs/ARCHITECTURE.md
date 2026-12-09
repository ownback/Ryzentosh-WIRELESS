# ARCHITECTURE: Ryzentosh-WIRELESS

Maintained by the Project Architect; the Developer updates it in the PR that changes the layout. W2 (issue #5) only; the rest follows ADR-0001.

## Components
- `abi/25G241.json`: facts read from the KDK (class, superclass, size, vtable slot symbols). `abi/returns.json`: verified return types with evidence. `abi/sdk_private_slots.json`: four IONetworkController slots the public SDK calls reserved.
- `tools/abi`: `extract.py` (KDK → table), `gen_headers.py` (table → `src/io80211/abi/Family.hpp`), `gen_allowlist.py` (table → guard allowlist), `check_layout.py` (clang's vtables vs the table), `check_symbols.py` (undefined symbols vs declared libraries).
- `src/io80211/abi/Family.hpp`: generated. A method without a verified return type returns `RZWUnverified`, a class nobody can construct or destroy, so it can't be called, or implemented by a body that returns (a body that never returns still compiles).
- `src/io80211/guard`: `AbiGuard` (pure, host-tested) and the generated `Allowlist.hpp`.
- `src/io80211/awdl`: `AwdlDatapath` (pure, host-tested): where awdl0 RX, TX and TX completion call the Family's per-frame hooks, held frames (slots 486/487), the per-packet scratch and the AWDL data header (ADR-0003). The kernel side implements its small interfaces (`HookSink`, `PacketAccess`, `DeliveryQueue`, `FreePath`, `InterfaceFacts`, `MulticastStash`, `FirmwareRing`) as plain adapter members of `RyzentoshAWDLInterface`: libkern has no multiple inheritance, so an OSObject subclass can't derive from them. Its header states which entry points may run concurrently; it holds no lock across a hook call. It lives under `src/io80211` because its contract is the Family's, beside the future `RyzentoshAWDLInterface`.
- `src/io80211/controller`: `KernelFacts` (kernel side of the guard) and the skeleton `RyzentoshWLANController`.

## Entry points
None yet: `src/Info.plist` has no IOKitPersonalities, so the kext matches nothing.

## Build targets
`make test` (host), `make layout` (needs the SDK), `make abi-fresh` (needs the KDK), `make kext`, `make symbols` (needs the KDK).
