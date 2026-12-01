#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Compare the vtables clang emits for the generated header with the KDK table, symbol by symbol."""
import argparse
import json
import re
import subprocess
import sys

from extract import expand
from gen_headers import KFLAGS, order, sdk_headers

PROBE = "RZWProbe_"
DTOR = re.compile(r"D([01])Ev$")


def probe_source(header_text, table):
    lines = [header_text]
    for cls in order(table):
        name = PROBE + cls
        lines.append("struct %s : %s { %s(const OSMetaClass *); virtual void rzwKey(); };\nvoid %s::rzwKey() {}"
                     % (name, cls, name, name))
    return "\n".join(lines) + "\n"


def emit_ir(source, extra=()):
    cmd = ["clang++", *KFLAGS, "-isystem", sdk_headers(), *extra, "-S", "-emit-llvm", "-o", "-", "-x", "c++", "-"]
    run = subprocess.run(cmd, input=source, text=True, capture_output=True)
    if run.returncode:
        sys.exit("clang failed:\n" + run.stderr[-4000:])
    return run.stdout


def ir_vtables(text):
    """{class: [Mach-O symbol]} of the probe vtables, without the Itanium header words."""
    tables = {}
    for line in text.splitlines():
        m = re.match(r"@_ZTV\d+(%s\w+) = .*?\[\d+ x ptr\] \[(.*?)\]" % PROBE, line)
        if m:
            entries = [e.strip() for e in m.group(2).split(",")][2:]
            slots = ["_" + e.split("@", 1)[1] if "@" in e else None for e in entries]
            # -fapple-kext ends a vtable with a null word, after the probe's own method.
            if len(slots) < 2 or slots[-1] is not None or not slots[-2].endswith("6rzwKeyEv"):
                sys.exit("unexpected vtable shape of " + m.group(1))
            tables[m.group(1)[len(PROBE):]] = slots[:-2]
    return tables


def load_private(path):
    with open(path) as handle:
        raw = json.load(handle)
    return {(cls, int(slot), name) for cls, slots in raw.items() if cls[0] != "_" for slot, name in slots.items()}


def same(cls, index, want, got, pure, private):
    if got is None:
        return False
    if index in pure:
        return got == "___cxa_pure_virtual"
    if want == got:
        return True
    probe = PROBE + cls
    if got.startswith(("__ZN%d%s" % (len(probe), probe), "__ZNK%d%s" % (len(probe), probe))):
        # The probe's implicit destructor stands in for the class's own.
        return bool(DTOR.search(want) and DTOR.search(got) and
                    DTOR.search(want).group(1) == DTOR.search(got).group(1))
    for owner, slot, name in private:
        m = re.match(r"__ZN%d%s%d%sE" % (len(owner), owner, len(name), name), want)
        if slot == index and m and got.startswith("__ZN%d%s" % (len(owner), owner)) and "_RESERVED" + owner in got:
            return True
    return False


def all_pure(table, cls):
    """Slots still pure in cls: declared pure here or above and not overridden since."""
    chain = []
    while cls in table["classes"]:
        chain.append(table["classes"][cls])
        cls = table["classes"][cls]["super"]
    pure = set()
    for info in reversed(chain):
        pure -= {int(i) for i in info["own"]}
        pure |= set(info["pure"])
    return pure


def compare(table, vtables, private=frozenset(), pure_named=False):
    errors = []
    for cls in order(table):
        want, got = expand(table, cls), vtables[cls]
        if len(want) != len(got):
            errors.append("%s: %d slots, KDK has %d" % (cls, len(got), len(want)))
            continue
        pure = set() if pure_named else all_pure(table, cls)
        for i, (sym, have) in enumerate(zip(want, got)):
            if not same(cls, i, sym, have, pure, private):
                errors.append("%s slot %d: header %s, KDK %s" % (cls, i, have, sym))
    return errors


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("table")
    parser.add_argument("header")
    parser.add_argument("--private", required=True, help="abi/sdk_private_slots.json")
    args = parser.parse_args()
    with open(args.table) as handle:
        table = json.load(handle)
    with open(args.header) as handle:
        header = handle.read()
    private = load_private(args.private)
    errors = compare(table, ir_vtables(emit_ir(probe_source(header, table))), private)
    # A pure slot has no symbol, so a second pass drops "= 0" to compare the names of those too.
    named = header.replace(" = 0;", ";")
    errors += compare(table, ir_vtables(emit_ir(probe_source(named, table))), private, pure_named=True)
    for line in errors[:40]:
        print(line)
    print("%d classes, %d slots (pure ones by name too), %d mismatches"
          % (len(table["classes"]), sum(c["slots"] for c in table["classes"].values()), len(errors)))
    sys.exit(1 if errors else 0)


if __name__ == "__main__":
    main()
