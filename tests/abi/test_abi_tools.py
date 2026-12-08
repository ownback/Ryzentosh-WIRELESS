# SPDX-License-Identifier: GPL-3.0-only
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "tools/abi"))

import check_layout  # noqa: E402
import check_symbols  # noqa: E402
import extract  # noqa: E402
import gen_allowlist  # noqa: E402
import gen_headers  # noqa: E402
from macho_abi import MachOError, meta_owner, metaclass_ctor_args, thin_slice  # noqa: E402

PROLOGUE = b"\x55\x48\x89\xe5\x53\x50\x48\x89\xfb"
CALL = b"\xe8\0\0\0\0"


def table():
    with open(os.path.join(ROOT, "abi/25G241.json")) as handle:
        return json.load(handle)


def returns():
    with open(os.path.join(ROOT, "abi/returns.json")) as handle:
        return json.load(handle)


class Constructor(unittest.TestCase):
    def code(self, name_disp, super_op=b"\x48\x8b\x15", size=0x128):
        return PROLOGUE + b"\x48\x8d\x35" + struct.pack("<i", name_disp) + super_op + struct.pack("<i", 16) + \
            b"\xb9" + struct.pack("<I", size) + CALL

    def test_fields(self):
        args = dict(metaclass_ctor_args(self.code(0x100)))
        self.assertEqual(args["size"], 0x128)
        self.assertEqual(args["super-load"], 9 + 7 + 7 + 16)

    def test_opcode_bytes_inside_a_displacement(self):
        # 0xe8 (call) and 0xb9 (mov) as displacement bytes: the 25G241 IOSkywalkPacketQueue case.
        for disp in (0x26ee8, 0xb9b9):
            self.assertEqual(dict(metaclass_ctor_args(self.code(disp)))["size"], 0x128)

    def test_super_address_form(self):
        self.assertIn("super-addr", dict(metaclass_ctor_args(self.code(0, b"\x48\x8d\x15"))))

    def test_unknown_or_truncated_code_is_an_error(self):
        for code in (PROLOGUE + b"\x0f\x0b" + CALL, PROLOGUE, b"\x48\x8b\x15\0"):
            with self.assertRaises(MachOError):
                list(metaclass_ctor_args(code))


class MachO(unittest.TestCase):
    def test_rejects_garbage(self):
        for data in (b"", b"\0" * 64, struct.pack("<II", 0xFEEDFACF, 7) + b"\0" * 32,
                     struct.pack(">II", 0xCAFEBABE, 1) + struct.pack(">IIIII", 0x01000007, 3, 4096, 99, 0) + b"\0" * 8):
            with self.assertRaises(MachOError):
                thin_slice(data)

    def test_meta_owner(self):
        self.assertEqual(meta_owner(["__ZN9IOService10gMetaClassE"]), "IOService")
        self.assertIsNone(meta_owner(["__ZN9IOService5startEPS_"]))


class Extract(unittest.TestCase):
    def test_rename_keeps_signature(self):
        self.assertEqual(extract.rename("__ZNK4Four3getEPi", "Eleven"), "__ZNK6Eleven3getEPi")

    def test_pure_name_needs_agreement(self):
        supers = {"A": "P", "B": "P"}
        vt = {"P": [extract.PURE], "A": ["__ZN1A1fEv"], "B": ["__ZN1B1fEv"]}
        self.assertEqual(extract.pure_name("P", 0, vt, supers), "__ZN1P1fEv")
        vt["B"] = ["__ZN1B1gEv"]
        with self.assertRaises(MachOError):
            extract.pure_name("P", 0, vt, supers)

    def test_hint_must_look_like_a_subclass(self):
        parent = ["__ZN1P1aEv", "__ZN1P1bEv", "__ZN1P1cEv"]
        extract.check_hint(["__ZN1P1aEv", "__ZN1C1bEv", "__ZN1P1cEv"], parent, "C")
        for bad in (parent[:2], ["__ZN1P1bEv", "__ZN1P1aEv", "__ZN1P1cEv"], ["__ZN1C1xEv"] + parent[1:]):
            with self.assertRaises(MachOError):
                extract.check_hint(bad, parent, "C")


class Table(unittest.TestCase):
    def test_every_slot_is_named(self):
        t = table()
        for cls, info in t["classes"].items():
            self.assertEqual(info["unnamed"], [], cls)
            self.assertNotIn(None, extract.expand(t, cls), cls)

    def test_family_uuid_of_the_pinned_build(self):
        self.assertEqual(table()["uuids"]["IO80211Family"], "4184F404-9547-3499-A311-C1920829EA25")

    def test_returns_name_real_symbols_and_carry_evidence(self):
        t = table()
        known = {s for c in t["classes"].values() for s in c["own"].values()}
        for sym, entry in returns().items():
            if not sym.startswith("_Z", 1):
                continue
            self.assertIn(sym, known)
            self.assertTrue(entry["type"] and entry["evidence"], sym)
            self.assertRegex(entry["site"], r" at 0x[0-9a-f]+", sym)
            # The receiver at the site is the declaring class or one of its subclasses: controller and
            # interface vtables overlap in index range, so the class decides which method a slot is.
            receiver = re.match(r"\w+", entry["receiver"]).group(0)
            owner = re.match(r"__ZNK?(\d+)", sym)
            declaring = sym[owner.end():owner.end() + int(owner.group(1))]
            self.assertIn(receiver, t["classes"], sym)
            self.assertTrue(receiver == declaring or extract.descends(receiver, declaring,
                                                                     {c: i["super"] for c, i in
                                                                      t["classes"].items()}), sym)

    def test_header_carries_the_verified_returns(self):
        """Family.hpp declares every verified method with its verified type (no SDK needed)."""
        with open(os.path.join(ROOT, "src/io80211/abi/Family.hpp")) as handle:
            header = handle.read()
        t = table()
        for sym, entry in returns().items():
            if not sym.startswith("_Z", 1):
                continue
            owner = re.match(r"__ZNK?(\d+)", sym)
            cls = sym[owner.end():owner.end() + int(owner.group(1))]
            slot = next(int(i) for i, s in t["classes"][cls]["own"].items() if s == sym)
            # The declaring class's block has the line without "override".
            block = re.search(r"^class %s : .*?^};" % cls, header, re.S | re.M).group(0)
            self.assertRegex(block, r"\n    virtual %s \w+\([^\n]*\)( const)?( = 0)?; // %d\n"
                             % (re.escape(entry["type"]), slot), sym)

    def test_adr0003_hooks_are_verified(self):
        """ADR-0003 section 2: the awdl0 hooks and the packet address have verified return types (not yet a proof that
        each one can be called: slots 359/360/364 take apple80211_wme_ac by value, still incomplete, O8)."""
        want = {
            "__ZN23IO80211SkywalkInterface11inputPacketEP20IO80211NetworkPacketP15packet_info_tagP12ether_headerPbb":
                "bool",
            "__ZN23IO80211SkywalkInterface21logSkywalkTxReqPacketEP20IO80211NetworkPacketP20PacketSkywalkScratchPh"
            "17apple80211_wme_acb": "void",
            "__ZN23IO80211SkywalkInterface11logTxPacketEP20IO80211NetworkPacketP20PacketSkywalkScratch"
            "17apple80211_wme_acb": "void",
            "__ZN23IO80211SkywalkInterface21logTxCompletionPacketEP20IO80211NetworkPacketP20PacketSkywalkScratchPh"
            "17apple80211_wme_acijbb": "void",
            "__ZN23IO80211VirtualInterface25sendPendingPacketsToStackEPP20IO80211NetworkPacketj": "void",
            "__ZN23IO80211VirtualInterface18freePendingPacketsEPP20IO80211NetworkPacketj": "void",
            "__ZN20IO80211NetworkPacket17getVirtualAddressEv": "void *",
        }
        r = returns()
        for sym, kind in want.items():
            self.assertEqual(r[sym]["type"], kind, sym)
        t = table()
        packet = t["classes"]["IO80211NetworkPacket"]
        self.assertEqual((packet["super"], packet["size"]), ("IOSkywalkNetworkPacket", 0x78))
        self.assertEqual(packet["own"]["62"], "__ZN20IO80211NetworkPacket17getVirtualAddressEv")  # +0x1f0
        self.assertEqual(t["classes"]["IOSkywalkNetworkPacket"]["slots"], 61)  # no +0x1f0 slot below

    def test_allowlist_is_current(self):
        with open(os.path.join(ROOT, "src/io80211/guard/Allowlist.hpp")) as handle:
            self.assertEqual(handle.read(), gen_allowlist.generate(table()))


class Sources(unittest.TestCase):
    def test_no_interface_data_stats_report(self):
        """ADR-0003 section 1: nothing calls updateInterfaceDataStats (slot 453); only the generated header names it."""
        hits = []
        for folder, _, files in os.walk(os.path.join(ROOT, "src")):
            for name in files:
                path = os.path.join(folder, name)
                if os.path.relpath(path, ROOT) == os.path.join("src", "io80211", "abi", "Family.hpp"):
                    continue
                with open(path, errors="replace") as handle:
                    if "updateInterfaceDataStats" in handle.read():
                        hits.append(os.path.relpath(path, ROOT))
        self.assertEqual(hits, [])


class Symbols(unittest.TestCase):
    def test_exactly_the_listed_symbols_may_be_missing(self):
        listed = check_symbols.reserved(os.path.join(ROOT, "abi/sdk_private_slots.json"))
        self.assertEqual(len(listed), 4)
        self.assertTrue(check_symbols.verdict(listed, listed)[1])
        one = sorted(listed)[0]
        for missing, reported in ((listed | {"_bogus"}, "unresolved: _bogus"),
                                  (listed - {one}, "listed but not unresolved: " + one),
                                  (set(), "listed but not unresolved: " + one)):
            lines, good = check_symbols.verdict(missing, listed)
            self.assertFalse(good)
            self.assertIn(reported, lines)
        self.assertFalse(check_symbols.verdict(listed, set())[1])


class Layout(unittest.TestCase):
    def test_swapped_and_changed_slots_are_found(self):
        names = ["__ZN1A1aEi", "__ZN1A1aEPi", "__ZN1A1bEv"]
        t = {"classes": {"A": {"super": "OSObject", "slots": 3, "pure": [2],
                               "own": {str(i): n for i, n in enumerate(names)}}}}
        pure = "___cxa_pure_virtual"
        self.assertEqual(check_layout.compare(t, {"A": names[:2] + [pure]}), [])
        self.assertEqual(len(check_layout.compare(t, {"A": [names[1], names[0], pure]})), 2)  # overloads swapped
        self.assertEqual(len(check_layout.compare(t, {"A": names})), 1)  # not pure any more
        self.assertEqual(len(check_layout.compare(t, {"A": names[:2] + [None]})), 1)
        self.assertEqual(len(check_layout.compare(t, {"A": names[:2]})), 1)

    def test_private_sdk_slot_only_where_listed(self):
        want, got = "__ZN1N5startEv", "__ZN1N11_RESERVEDN2Ev"
        self.assertTrue(check_layout.same("A", 5, want, got, set(), {("N", 5, "start")}))
        self.assertFalse(check_layout.same("A", 6, want, got, set(), {("N", 5, "start")}))
        self.assertFalse(check_layout.same("A", 5, want, got, set(), set()))

    def test_destructor_kind_matters(self):
        probe = "__ZN10RZWProbe_AD%dEv"
        self.assertTrue(check_layout.same("A", 0, "__ZN1AD1Ev", probe % 1, set(), set()))
        self.assertFalse(check_layout.same("A", 0, "__ZN1AD1Ev", probe % 0, set(), set()))

    def compiles(self, body):
        source = '#include "src/io80211/abi/Family.hpp"\n' + body
        cmd = ["clang++", *gen_headers.KFLAGS, "-isystem", gen_headers.sdk_headers(), "-I.", "-fsyntax-only",
               "-x", "c++", "-"]
        return subprocess.run(cmd, input=source, text=True, capture_output=True, cwd=ROOT).returncode == 0

    @unittest.skipUnless(shutil.which("xcrun"), "SKIPPED: needs the macOS SDK")
    def test_unverified_methods_cannot_be_called_or_overridden(self):
        self.assertTrue(self.compiles("IOReturn f(IO80211Controller *c) { return c->isCommandProhibited(1); }"))
        self.assertFalse(self.compiles("void f(IO80211Controller *c) { c->debugStateInit(); }"))
        self.assertFalse(self.compiles("struct T : IO80211Controller { int debugStateInit() override; };"))
        self.assertFalse(self.compiles("class RZWUnverified {};"))
        for body in ("return {};", "return RZWUnverified();", "return IO80211Controller::debugStateInit();"):
            self.assertFalse(self.compiles("struct T : IO80211Controller { RZWUnverified debugStateInit() override "
                                           "{ %s } };" % body), body)
        self.assertFalse(self.compiles("struct T : IO80211Controller { bool isCommandProhibited(int) override; };"))

    @unittest.skipUnless(shutil.which("xcrun"), "SKIPPED: needs the macOS SDK")
    def test_adr0003_hooks_compile(self):
        """Compiled with the SDK: a call to inputPacket (the only hook compiled as a call; 359/360/364 wait on O8),
        bodies for 486/487 and getVirtualAddress, and a wrong return type refused."""
        self.assertTrue(self.compiles(
            "bool f(IO80211VirtualInterface *i, IO80211NetworkPacket *p, packet_info_tag *t, ether_header *e) "
            "{ bool held = false; return i->inputPacket(p, t, e, &held, false); }"))
        self.assertTrue(self.compiles(
            "struct A : IO80211AWDLProtocol { void sendPendingPacketsToStack(IO80211NetworkPacket **, unsigned int) "
            "override {} void freePendingPackets(IO80211NetworkPacket **, unsigned int) override {} };"))
        self.assertTrue(self.compiles("struct P : IO80211NetworkPacket { void *getVirtualAddress() override "
                                      "{ return nullptr; } };"))
        self.assertFalse(self.compiles("struct P : IO80211NetworkPacket { bool getBufferSize() override; };"))

    def test_bundle_id_and_version_agree(self):
        import plistlib
        with open(os.path.join(ROOT, "src/Info.plist"), "rb") as handle:
            info = plistlib.load(handle)
        with open(os.path.join(ROOT, "src/kmod_info.c")) as handle:
            decl = 'KMOD_EXPLICIT_DECL(%s, "%s"' % (info["CFBundleIdentifier"], info["CFBundleVersion"])
            self.assertIn(decl, handle.read())
        self.assertNotIn("IOKitPersonalities", info)


if __name__ == "__main__":
    unittest.main()
