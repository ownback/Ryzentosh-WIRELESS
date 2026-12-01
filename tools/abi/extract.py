#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Extract the ABI table (abi/<build>.json) from a KDK. Facts only: names, sizes, slots."""
import argparse
import json
import os
import re
import sys

from macho_abi import Image, MachOError

PURE = "___cxa_pure_virtual"
KEXTS = ("IO80211Family", "IOSkywalkFamily")
# Apple's own driver overrides every pure method, so its vtables name the pure slots.
IMPLEMENTERS = ("IO80211Family", "IOSkywalkFamily", "AppleBCMWLANCoreMac")

# Classes our driver derives from or calls, parents first.
CLASSES = (
    "IOSkywalkInterface", "IOSkywalkNetworkInterface", "IOSkywalkEthernetInterface",
    "IOSkywalkPacketBufferPool", "IOSkywalkPacketBuffer", "IOSkywalkPacket", "IOSkywalkNetworkPacket",
    "IOSkywalkPacketQueue", "IOSkywalkTxSubmissionQueue", "IOSkywalkTxCompletionQueue",
    "IOSkywalkRxSubmissionQueue", "IOSkywalkRxCompletionQueue", "IOSkywalkLogicalLink",
    "IO80211Controller", "IO80211SkywalkInterface", "IO80211InfraInterface", "IO80211InfraProtocol",
    "IO80211VirtualInterface", "IO80211AWDLProtocol", "IO80211WorkQueue",
)


def load(kdk, name):
    path = os.path.join(kdk, "System/Library/Extensions", name + ".kext/Contents/MacOS", name)
    with open(path, "rb") as handle:
        return Image(handle.read())


def class_names(image):
    for name in image.by_name:
        m = re.match(r"__ZTV(\d+)(\w+)$", name)
        if m and len(m.group(2)) == int(m.group(1)):
            yield m.group(2)


def rename(symbol, cls):
    """The same method declared on cls: replaces the class part of a mangled member name."""
    m = re.match(r"(__ZNK?)(\d+)", symbol)
    if not m:
        raise MachOError("not a member function: " + symbol)
    rest = symbol[m.end() + int(m.group(2)):]
    return "%s%d%s%s" % (m.group(1), len(cls), cls, rest)


def descends(cls, ancestor, supers):
    while cls in supers:
        cls = supers[cls]
        if cls == ancestor:
            return True
    return False


def pure_name(cls, index, vtables, supers):
    """Name of a pure slot, from the nearest descendants that implement it; all must agree."""
    found = set()
    for other, slots in vtables.items():
        if descends(other, cls, supers) and index < len(slots) and slots[index] != PURE:
            found.add(rename(slots[index], cls))
    if len(found) > 1:
        raise MachOError("implementers of %s slot %d disagree: %s" % (cls, index, sorted(found)))
    return found.pop() if found else None


def build_table(images, build):
    vtables, supers, sizes, owner = {}, {}, {}, {}
    for kext, image in images.items():
        for cls in class_names(image):
            slots, meta = image.vtable(cls), image.meta(cls)
            if meta is None:
                continue  # not an OSObject class
            vtables[cls], owner[cls] = slots, kext
            supers[cls], sizes[cls] = meta
    table = {"build": build, "uuids": {k: images[k].uuid for k in KEXTS}, "classes": {}}
    for cls in CLASSES:
        slots = list(vtables[cls])
        parent = table["classes"].get(supers[cls])
        base = expand(table, supers[cls]) if parent else []
        base_count = len(base)
        own, pure, unnamed = {}, [], []
        for i, sym in enumerate(slots):
            if sym == PURE:
                if i < base_count:
                    continue  # still pure from the parent
                pure.append(i)
                sym = pure_name(cls, i, vtables, supers)
                if sym is None:
                    unnamed.append(i)
                    continue
            if i >= base_count or sym != base[i]:
                own[str(i)] = sym
        table["classes"][cls] = {
            "kext": owner[cls], "super": supers[cls], "size": sizes[cls], "slots": len(slots),
            "own": own, "pure": pure, "unnamed": unnamed,
        }
    return table


def expand(table, cls):
    """Full slot list of a class in the table (None for an unnamed pure slot)."""
    info = table["classes"][cls]
    slots = expand(table, info["super"]) if info["super"] in table["classes"] else []
    slots = slots + [None] * (info["slots"] - len(slots))
    for i, sym in info["own"].items():
        slots[int(i)] = sym
    return slots


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("kdk")
    parser.add_argument("--build", required=True, help="for example 25G241")
    parser.add_argument("-o", "--output", required=True)
    args = parser.parse_args()
    if not os.path.basename(os.path.normpath(args.kdk)).endswith("_%s.kdk" % args.build):
        sys.exit("the KDK isn't for build " + args.build)
    images = {name: load(args.kdk, name) for name in IMPLEMENTERS}
    table = build_table(images, args.build)
    with open(args.output, "w") as out:
        json.dump(table, out, indent=1, sort_keys=True)
        out.write("\n")


if __name__ == "__main__":
    main()
