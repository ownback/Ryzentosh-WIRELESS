#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Generate src/io80211/abi/Family.hpp from abi/<build>.json.

A mangled name has no return type. Methods of public SDK classes take theirs from
clang's own view of the SDK headers; every other method returns RZWUnverified, which
nothing outside can construct or destroy, until abi/returns.json gives a verified type
with its evidence. Calling an unverified method doesn't compile, and
neither does a body that returns (one that never returns does).
"""
import argparse
import json
import os
import re
import subprocess
import sys

PRIMITIVE = {"unsigned", "int", "long", "short", "char", "bool", "void", "const", "signed", "double", "float"}
SDK_ROOTS = {
    "IOService": "IOKit/IOService.h", "IOEthernetController": "IOKit/network/IOEthernetController.h",
    "IOEventSource": "IOKit/IOEventSource.h", "IOCommand": "IOKit/IOCommand.h",
    "IOWorkLoop": "IOKit/IOWorkLoop.h", "OSObject": "libkern/c++/OSObject.h",
}
# Flags for a syntax pass over the kernel headers.
KFLAGS = ["-std=gnu++17", "-arch", "x86_64", "-mkernel", "-fapple-kext", "-fno-rtti", "-fno-exceptions",
          "-nostdinc", "-DKERNEL", "-DKERNEL_PRIVATE", "-Wno-deprecated-declarations", "-w"]


def sdk_headers():
    sdk = subprocess.run(["xcrun", "--sdk", "macosx", "--show-sdk-path"], check=True, text=True,
                         capture_output=True).stdout.strip()
    return os.path.join(sdk, "System/Library/Frameworks/Kernel.framework/Headers")


def clang_vtables(source, extra=()):
    cmd = ["clang++", *KFLAGS, "-isystem", sdk_headers(), *extra, "-Xclang", "-fdump-vtable-layouts",
           "-S", "-emit-llvm", "-o", "/dev/null", "-x", "c++", "-"]
    run = subprocess.run(cmd, input=source, text=True, capture_output=True)
    if run.returncode:
        sys.exit("clang failed:\n" + run.stderr[-4000:])
    return parse_vtables(run.stdout)


def parse_vtables(text):
    """{class: [(return type, 'Class::method(args)')]} without the Itanium header entries."""
    tables, current = {}, None
    for line in text.splitlines():
        m = re.match(r"Vtable for '(\w+)' \((\d+) entries\)", line)
        if m:
            current = tables.setdefault(m.group(1), [])
            continue
        if re.match(r"\S", line):
            current = None
        m = re.match(r"\s*(\d+) \| (.*)", line)
        if current is None or not m:
            continue
        body = m.group(2)
        if body.startswith(("offset_to_top", "vcall_offset", "vbase_offset")) or body.endswith(" RTTI"):
            continue
        body = re.sub(r" \[(complete|deleting|pure)\]", "", body)
        head = body.split("(", 1)[0]
        at = re.match(r"(.*?)((?:\w+::)+[~\w]+)$", head)
        ret = at.group(1).strip() if at else ""
        current.append((ret, body[len(at.group(1)):] if at else body))
    return tables


def sdk_slots(cls):
    source = "#include <%s>\nstruct RZWProbe : %s { RZWProbe(const OSMetaClass *); virtual void rzwKey(); };\n" \
             "void RZWProbe::rzwKey() {}\n" % (SDK_ROOTS[cls], cls)
    slots = clang_vtables(source)["RZWProbe"]
    if not slots[-1][1].startswith("RZWProbe::rzwKey"):
        sys.exit("unexpected SDK layout of " + cls)
    return slots[:-1]


def demangle(symbols):
    out = subprocess.run(["c++filt"], input="\n".join(symbols) + "\n", text=True, check=True,
                         capture_output=True).stdout
    return dict(zip(symbols, out.splitlines()))


def split_signature(text):
    """('name', 'params', 'const' or '') of a demangled member function."""
    const = " const" if text.endswith(" const") else ""
    if const:
        text = text[:-6]
    open_at = text.index("(")
    name = text[:open_at].rsplit("::", 1)[1]
    return name, text[open_at + 1:-1], const


def named_types(params):
    stripped = re.sub(r"\w+::\w+", " ", params)
    return {w for w in re.findall(r"[A-Za-z_]\w*", stripped) if w not in PRIMITIVE}


def nested_types(params):
    """(owner, name) pairs such as IOSkywalkPacketBufferPool::PoolOptions."""
    return set(re.findall(r"(\w+)::(\w+)", params))


def root_of(table, cls):
    while cls in table["classes"]:
        cls = table["classes"][cls]["super"]
    return cls


def generate(table, returns, sdk_known):
    symbols = sorted({s for c in table["classes"].values() for s in c["own"].values()})
    plain = demangle(symbols)
    declared, body = set(), []
    nested = {}
    for text in plain.values():
        if "(" in text and "~" not in text:
            for owner, name in nested_types(split_signature(text)[1]):
                if owner in table["classes"]:
                    nested.setdefault(owner, set()).add(name)
    ret_of = {}  # (class, slot) -> type, inherited down the chain
    for cls in order(table):
        info = table["classes"][cls]
        supercls = info["super"]
        parent = table["classes"].get(supercls)
        base_count = parent["slots"] if parent else len(sdk_known[supercls])
        for i in range(base_count):
            ret_of[cls, i] = ret_of[supercls, i] if parent else sdk_known[supercls][i][0]
        base_size = parent["size"] if parent else None
        lines, seen_dtor = [], False
        for key in sorted(info["own"], key=int):
            i, sym = int(key), info["own"][key]
            if not re.match(r"__ZNK?%d%s" % (len(cls), cls), sym):
                continue  # inherited unchanged from the SDK class
            if re.search(r"D[01]Ev$", sym):
                seen_dtor = True
                continue
            name, params, const = split_signature(plain[sym])
            if name == "getMetaClass":
                continue  # declared by OSDeclareAbstractStructors
            declared |= named_types(params)
            if i >= base_count:
                ret_of[cls, i] = returns.get(sym, {}).get("type", "RZWUnverified")
                declared |= named_types(ret_of[cls, i])
            pure = " = 0" if i in info["pure"] else ""
            over = " override" if i < base_count else ""
            lines.append("    virtual %s %s(%s)%s%s%s; // %d" % (ret_of[cls, i], name, params, const, over, pure, i))
        if not seen_dtor:
            sys.exit("no destructor slots in " + cls)
        size = "kRZWSize_" + cls
        pad = "sizeof(%s)" % supercls
        lines.append("\nprivate:")
        lines.append("    uint8_t rzwStorage[kRZWSize_%s - %s];" % (cls, pad)
                     if info["size"] != base_size else "    // no instance variables of its own")
        body.append("enum { %s = %d };\nclass %s : public %s {\n    OSDeclareAbstractStructors(%s)\npublic:\n%s%s\n};\n"
                    "static_assert(sizeof(%s) == %s, \"%s: instance size\");\n"
                    % (size, info["size"], cls, supercls, cls,
                       "".join("    struct %s;\n" % n for n in sorted(nested.get(cls, ()))),
                       "\n".join(lines), cls, size, cls))
    enums = returns.get("_enums", {})
    sdk_types = returns.get("_sdk_types", [])
    forward = sorted(declared - set(table["classes"]) - set(sdk_types) - set(enums) - {"RZWUnverified"})
    out = ["// SPDX-License-Identifier: GPL-3.0-only",
           "// Generated by tools/abi/gen_headers.py from abi/%s.json. Don't edit." % table["build"],
           "#ifndef RZW_ABI_FAMILY_HPP", "#define RZW_ABI_FAMILY_HPP", ""]
    out += ["#include <%s>" % SDK_ROOTS[r] for r in sorted({root_of(table, c) for c in table["classes"]})]
    out += ["#include <%s>" % h for h in returns.get("_includes", [])]
    out += ["", "// Return type of a method nobody has verified: private, and defined nowhere.",
            "class RZWUnverified {", "    RZWUnverified();", "    RZWUnverified(const RZWUnverified &);",
            "    ~RZWUnverified();", "};", ""]
    out += ["class %s;" % c for c in order(table)]
    out += ["enum %s : %s;" % (e, spec["type"]) for e, spec in sorted(enums.items())]
    out += ["struct %s;" % t for t in forward]
    return "\n".join(out) + "\n\n" + "\n".join(body) + "\n#endif\n"


def order(table):
    done = []

    def visit(cls):
        if cls in table["classes"] and cls not in done:
            visit(table["classes"][cls]["super"])
            done.append(cls)
    for cls in sorted(table["classes"]):
        visit(cls)
    return done


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("table")
    parser.add_argument("returns")
    parser.add_argument("-o", "--output", required=True)
    args = parser.parse_args()
    with open(args.table) as handle:
        table = json.load(handle)
    with open(args.returns) as handle:
        returns = json.load(handle)
    sdk_known = {r: sdk_slots(r) for r in {root_of(table, c) for c in table["classes"]}}
    text = generate(table, returns, sdk_known)
    with open(args.output, "w") as out:
        out.write(text)


if __name__ == "__main__":
    main()
