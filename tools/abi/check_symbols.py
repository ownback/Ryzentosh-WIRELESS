#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Every undefined symbol of the kext must come from a library its Info.plist declares.

The only exceptions are the reserved slots in abi/sdk_private_slots.json: the public SDK
names them, 25G241 doesn't export them. Whether the kext linkers patch those vtable
slots from the superclass is not checked here.
"""
import argparse
import json
import os
import plistlib
import subprocess
import sys

KPI = {"com.apple.kpi.bsd": "BSDKernel", "com.apple.kpi.iokit": "IOKit", "com.apple.kpi.libkern": "Libkern",
       "com.apple.kpi.mach": "Mach"}


def nm(path, *flags):
    return subprocess.run(["nm", "-arch", "x86_64", *flags, path], check=True, text=True,
                          capture_output=True).stdout.splitlines()


def kpi_exports(path):
    """A KPI kext lists its exports as undefined or indirect symbols."""
    names = set()
    for line in nm(path):
        parts = line.split()
        if len(parts) >= 2 and parts[0] in ("U", "I"):
            names.add(parts[1])
    return names


def kext_exports(path):
    return {p[2] for p in (line.split() for line in nm(path, "-g")) if len(p) == 3 and p[1] in "TSDBC"}


def exports(kdk, library):
    base = os.path.join(kdk, "System/Library/Extensions")
    if library in KPI:
        name = KPI[library]
        return kpi_exports(os.path.join(base, "System.kext/PlugIns", name + ".kext", name))
    name = library.rsplit(".", 1)[1]
    return kext_exports(os.path.join(base, name + ".kext/Contents/MacOS", name))


def reserved(path):
    with open(path) as handle:
        return set(json.load(handle)["_symbols"])


def verdict(missing, listed):
    """Exactly the listed symbols may be missing. Returns report lines and whether it holds."""
    lines = ["unresolved: " + s for s in sorted(missing - listed)]
    lines += ["listed but not unresolved: " + s for s in sorted(listed - missing)]
    if not lines:
        lines = ["%d reserved-slot symbols unresolved as listed, 0 unexpected" % len(listed)]
        return lines, True
    return lines + ["FAILED: don't ship this kext"], False


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("kext")
    parser.add_argument("kdk")
    parser.add_argument("--private", required=True)
    args = parser.parse_args()
    with open(os.path.join(args.kext, "Contents/Info.plist"), "rb") as handle:
        info = plistlib.load(handle)
    known = set()
    for library in info["OSBundleLibraries"]:
        known |= exports(args.kdk, library)
    binary = os.path.join(args.kext, "Contents/MacOS", info["CFBundleExecutable"])
    lines, good = verdict({line.split()[-1] for line in nm(binary, "-u")} - known, reserved(args.private))
    print("\n".join(lines))
    sys.exit(0 if good else 1)


if __name__ == "__main__":
    main()
