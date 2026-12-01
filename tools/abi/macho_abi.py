# SPDX-License-Identifier: GPL-3.0-only
"""Read C++ class layout facts (size, superclass, vtable) from an x86_64 KDK kext.

Only names, sizes and slot numbers are read. Nothing of the binary is copied.
"""
import re
import struct

CPU_X86_64 = 0x01000007
FAT_MAGIC, FAT_MAGIC_64 = 0xCAFEBABE, 0xCAFEBABF
MH_MAGIC_64 = 0xFEEDFACF
LC_SEGMENT_64, LC_SYMTAB, LC_DYSYMTAB, LC_UUID = 0x19, 0x2, 0xB, 0x1B
N_STAB, N_TYPE, N_SECT = 0xE0, 0x0E, 0x0E
X86_64_RELOC_UNSIGNED = 0


class MachOError(Exception):
    pass


def thin_slice(data, cputype=CPU_X86_64):
    """The x86_64 image of a thin or fat file."""
    if len(data) < 32:
        raise MachOError("truncated file")
    if struct.unpack_from("<I", data)[0] == MH_MAGIC_64:
        if struct.unpack_from("<I", data, 4)[0] != cputype:
            raise MachOError("wrong CPU type")
        return data
    magic, count = struct.unpack_from(">II", data)
    if magic not in (FAT_MAGIC, FAT_MAGIC_64):
        raise MachOError("not a Mach-O file")
    step = 20 if magic == FAT_MAGIC else 32
    for i in range(count):
        base = 8 + i * step
        if magic == FAT_MAGIC:
            cpu, _, off, size, _ = struct.unpack_from(">IIIII", data, base)
        else:
            cpu, _, off, size, _, _ = struct.unpack_from(">IIQQII", data, base)
        if cpu == cputype:
            if off + size > len(data):
                raise MachOError("slice outside the file")
            return data[off:off + size]
    raise MachOError("no x86_64 slice")


class Image:
    """A kext bundle binary with classic (non-chained) relocations."""

    def __init__(self, data):
        self.data = thin_slice(data)
        self.segments, self.uuid = [], None
        self.symbols, self.by_name, self.relocs = [], {}, {}
        sym = dysym = None
        ncmds = struct.unpack_from("<I", self.data, 16)[0]
        off = 32
        for _ in range(ncmds):
            cmd, size = struct.unpack_from("<II", self.data, off)
            if size < 8 or off + size > len(self.data):
                raise MachOError("bad load command")
            if cmd == LC_SEGMENT_64:
                addr, vmsize, foff, fsize = struct.unpack_from("<QQQQ", self.data, off + 24)
                self.segments.append((addr, vmsize, foff, fsize))
            elif cmd == LC_SYMTAB:
                sym = struct.unpack_from("<IIII", self.data, off + 8)
            elif cmd == LC_DYSYMTAB:
                dysym = struct.unpack_from("<18I", self.data, off + 8)
            elif cmd == LC_UUID:
                h = self.data[off + 8:off + 24].hex().upper()
                self.uuid = "-".join((h[:8], h[8:12], h[12:16], h[16:20], h[20:]))
            off += size
        if not sym:
            raise MachOError("no symbol table")
        symoff, nsyms, stroff, strsize = sym
        for i in range(nsyms):
            strx, n_type, sect, _, value = struct.unpack_from("<IBBHQ", self.data, symoff + 16 * i)
            end = self.data.index(b"\0", stroff + strx)
            if end > stroff + strsize:
                raise MachOError("string outside the table")
            name = self.data[stroff + strx:end].decode()
            defined = not n_type & N_STAB and n_type & N_TYPE == N_SECT
            self.symbols.append((name, value, defined))
            if defined:
                self.by_name[name] = value
        if dysym:
            self._read_relocs(dysym[14], dysym[15], external=True)
            self._read_relocs(dysym[16], dysym[17], external=False)
        # Symbols by address; a global name wins over local aliases when sorted.
        self.by_addr = {}
        for name, value in self.by_name.items():
            self.by_addr.setdefault(value, []).append(name)

    def _read_relocs(self, offset, count, external):
        base = self.segments[0][0]
        for i in range(count):
            addr, info = struct.unpack_from("<iI", self.data, offset + 8 * i)
            length, is_ext, rtype = info >> 25 & 3, info >> 27 & 1, info >> 28
            # Vtable slots are 8-byte absolute pointers; branches use other types.
            if length != 3 or rtype != X86_64_RELOC_UNSIGNED or bool(is_ext) != external:
                continue
            self.relocs[base + addr] = self.symbols[info & 0xFFFFFF][0] if external else None

    def file_offset(self, addr):
        for start, _, foff, fsize in self.segments:
            if start <= addr < start + fsize:
                return foff + addr - start
        raise MachOError("address %#x isn't in the file" % addr)

    def read(self, addr, size):
        off = self.file_offset(addr)
        return self.data[off:off + size]

    def pointer(self, addr):
        """Target of a pointer slot: ('sym', name), ('addr', value) or None (no relocation)."""
        if addr not in self.relocs:
            return None
        name = self.relocs[addr]
        if name is not None:
            return "sym", name
        return "addr", struct.unpack("<Q", self.read(addr, 8))[0]

    def vtable(self, cls):
        """Slot symbols of cls, without the two Itanium header words."""
        start = self.by_name.get(mangled("__ZTV", cls))
        if start is None:
            return None
        slots, addr = [], start + 16
        while True:
            target = self.pointer(addr)
            if target is None:
                break  # kext vtables end in a null word
            if target[0] == "sym":
                slots.append(target[1])
            else:
                names = [n for n in self.by_addr.get(target[1], ()) if n.startswith("__Z")]
                if not names:
                    raise MachOError("slot %#x of %s has no symbol" % (addr, cls))
                slots.append(sorted(names, key=lambda n: owner_rank(n, cls))[0])
            addr += 8
        return slots

    def meta(self, cls):
        """(superclass, size) from the OSMetaClass constructor of cls."""
        start = self.by_name.get("__ZN%d%s9MetaClassC1Ev" % (len(cls), cls))
        if start is None:
            return None
        size = supercls = None
        for kind, value in metaclass_ctor_args(self.read(start, 64)):
            if kind == "size":
                size = value
            elif kind == "super-load":
                supercls = self._metaclass_at(start + value)
            elif kind == "super-addr":
                supercls = meta_owner(self.by_addr.get(start + value, ()))
        if size is None or supercls is None:
            raise MachOError("can't decode the metaclass constructor of " + cls)
        return supercls, size

    def superclass(self, cls):
        """Superclass from the class's static superClass pointer (also for classes without a ctor symbol)."""
        slot = self.by_name.get(mangled("__ZN", cls) + "10superClassE")
        return self._metaclass_at(slot) if slot is not None else None

    def _metaclass_at(self, slot):
        target = self.pointer(slot)
        if target is None:
            return None
        if target[0] == "sym":
            return meta_owner([target[1]])
        names = list(self.by_addr.get(target[1], ()))
        if not names:  # __gMetaClass is in zero-fill data, or super is a pointer to it
            return None
        return meta_owner(names)


# Instructions that may come before the OSMetaClass::OSMetaClass(name, super, size) call.
_PLAIN = (b"\x55", b"\x48\x89\xe5", b"\x53", b"\x50", b"\x48\x89\xfb", b"\x41\x56", b"\x41\x57",
          b"\x49\x89\xfe")
_RIP = {b"\x48\x8d\x35": "name", b"\x48\x8b\x15": "super-load", b"\x48\x8d\x15": "super-addr"}


def metaclass_ctor_args(code):
    """Yield (kind, value) up to the call; RIP-relative values are offsets from code[0].

    Any instruction outside the known set is an error, so a changed compiler
    pattern can't produce a wrong size silently.
    """
    i = 0
    while i < len(code):
        if code[i] == 0xE8:
            return
        if code[i] == 0xB9 and i + 5 <= len(code):  # mov imm32, %ecx
            yield "size", struct.unpack_from("<I", code, i + 1)[0]
            i += 5
            continue
        kind = _RIP.get(bytes(code[i:i + 3]))
        if kind and i + 7 <= len(code):
            yield kind, i + 7 + struct.unpack_from("<i", code, i + 3)[0]
            i += 7
            continue
        for plain in _PLAIN:
            if code[i:i + len(plain)] == plain:
                i += len(plain)
                break
        else:
            raise MachOError("unknown instruction at +%d in a metaclass constructor" % i)
    raise MachOError("no call in the metaclass constructor")


def mangled(prefix, cls):
    return "%s%d%s" % (prefix, len(cls), cls)


def meta_owner(names):
    for name in names:
        m = re.match(r"__ZN(\d+)(\w+)", name)
        if m:
            cls = m.group(2)[:int(m.group(1))]
            if m.group(2)[int(m.group(1)):] in ("10gMetaClassE", "9metaClassE"):
                return cls
    return None


def owner_rank(name, cls):
    """Prefer the class's own symbol if the linker folded several functions."""
    own = re.match(r"__ZNK?%d%s\d" % (len(cls), cls), name)
    return (0 if own else 1, name)
