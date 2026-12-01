#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Compare clang's vtables for the generated header with the KDK table, slot by slot."""
import argparse
import json
import sys

from extract import expand
from gen_headers import clang_vtables, demangle, order


def probe_source(header, table):
    lines = ['#include "%s"' % header]
    for cls in order(table):
        lines.append("struct RZWProbe_%s : %s { RZWProbe_%s(const OSMetaClass *); virtual void rzwKey(); };\n"
                     "void RZWProbe_%s::rzwKey() {}" % ((cls,) * 4))
    return "\n".join(lines) + "\n"


def load_private(path):
    with open(path) as handle:
        raw = json.load(handle)
    return {(cls, int(slot), name) for cls, slots in raw.items() if cls[0] != "_" for slot, name in slots.items()}


def compare(table, vtables, private=frozenset()):
    errors = []
    symbols = sorted({s for c in table["classes"].values() for s in c["own"].values()})
    plain = demangle(symbols)
    for cls in order(table):
        want, got = expand(table, cls), vtables["RZWProbe_" + cls][:-1]
        if len(want) != len(got):
            errors.append("%s: %d slots, KDK has %d" % (cls, len(got), len(want)))
            continue
        for i, (sym, (_, have)) in enumerate(zip(want, got)):
            if have.startswith("RZWProbe_"):  # destructor or an implicit member of the probe
                have = have.replace("RZWProbe_", "", 1)
            a, b = plain[sym].split("(")[0], have.split("(")[0]
            if "~" in a and "~" in b:
                continue
            owner, _, name = a.rpartition("::")
            if (owner, i, name) in private and b.startswith(owner + "::_RESERVED"):
                continue
            if a != b or plain[sym].endswith(" const") != have.endswith(" const"):
                errors.append("%s slot %d: header %s, KDK %s" % (cls, i, have, plain[sym]))
    return errors


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("table")
    parser.add_argument("header")
    parser.add_argument("--private", required=True, help="abi/sdk_private_slots.json")
    args = parser.parse_args()
    with open(args.table) as handle:
        table = json.load(handle)
    errors = compare(table, clang_vtables(probe_source(args.header, table), ["-I."]), load_private(args.private))
    for line in errors[:40]:
        print(line)
    print("%d classes, %d mismatches" % (len(table["classes"]), len(errors)))
    sys.exit(1 if errors else 0)


if __name__ == "__main__":
    main()
