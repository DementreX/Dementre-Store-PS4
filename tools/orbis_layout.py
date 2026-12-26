"""Inspect uncompressed OpenOrbis Preview artifacts without executing them."""
from collections import namedtuple
import hashlib
import json
from pathlib import Path
import struct
import sys

PAGE = 0x4000
LOAD, PROC_PARAM, RELRO, DYNLIB = 1, 0x61000001, 0x61000010, 0x61000000
Program = namedtuple("Program", "kind flags off addr physical filesz memsz align")
PH = struct.Struct("<IIQQQQQQ")
SH = struct.Struct("<IIQQQQIIQQ")
ENTRY = struct.Struct("<QQQQ")


def require(condition, message):
    if not condition:
        raise ValueError(message)


def headers(raw, base):
    require(raw[base:base+8] == b"\x7fELF\x02\x01\x01\x09", "Invalid Orbis ELF header")
    kind, machine, _, entry, offset = struct.unpack_from("<HHIQQ", raw, base+16)
    size, count = struct.unpack_from("<HH", raw, base+54)
    require((kind, machine) == (0xfe10, 62) and offset == 64 and size == PH.size,
            "Expected x86-64 Orbis executable")
    require(0 < count <= 64 and base+offset+count*size <= len(raw), "Invalid program table")
    return entry, [Program(*PH.unpack_from(raw, base+offset+i*size)) for i in range(count)]


def check_sections(oe, segments):
    # OELF relocates its dynamic table separately. Initialized program data
    # and the zero-fill tail must still be covered by the mapped segments.
    offset, = struct.unpack_from("<Q", oe, 40)
    size, count, strings = struct.unpack_from("<HHH", oe, 58)
    require(size == SH.size and strings < count and offset+size*count <= len(oe),
            "Invalid section table")
    sections = [SH.unpack_from(oe, offset+i*size) for i in range(count)]
    start, length = sections[strings][4:6]
    names = oe[start:start+length]
    seen = set()
    for pos, kind, flags, addr, off, length, *_ in sections:
        name = names[pos:].split(b"\0", 1)[0].decode("ascii")
        if not (flags & 2 and length and
                (name.startswith(".data") or name in (".text", ".got", ".got.plt", ".bss"))):
            continue
        seen.add(name)
        matches = [p for p in segments if p.addr <= addr and addr+length <= p.addr+p.memsz]
        require(len(matches) == 1, f"Unmapped section {name}")
        p = matches[0]
        if name in (".data", ".bss"):
            require(p.flags == 6, f"Expected writable section {name}")
        if kind != 8:  # SHT_NOBITS has no file payload.
            require(off-p.off == addr-p.addr and off+length <= p.off+p.filesz,
                    f"Initialized section outside file-backed segment: {name}")
    require({".data", ".text", ".bss", ".data.sce_process_param"} <= seen, "Incomplete layout")


def inspect_image(image, oe=None):
    require(image[:4] == bytes.fromhex("4f153d1d"), "Invalid SELF magic")
    length, count = struct.unpack_from("<QH", image, 16)
    require(length == len(image) and 0 < count <= 64, "Invalid SELF length or segment count")
    base = 32 + count*ENTRY.size
    entry, programs = headers(image, base)
    mapped = sorted((p for p in programs if p.kind in (LOAD, RELRO)), key=lambda p:p.addr)
    end = 0
    for p in mapped:
        require(p.addr >= end, f"Overlapping Orbis mappings at {p.addr:#x}")
        require(p.addr % PAGE == 0 and p.off % PAGE == 0 and p.align == PAGE and
                0 < p.filesz <= p.memsz, "Invalid Orbis segment alignment or size")
        end = p.addr+p.memsz
    require([(p.kind,p.flags) for p in mapped] == [(LOAD,5),(RELRO,4),(LOAD,6)],
            "Expected one RX, one SCE_RELRO and one RW mapping")
    text, _, writable = mapped
    require(text.addr <= entry < text.addr+text.filesz, "Entry outside executable code")
    params = [p for p in programs if p.kind == PROC_PARAM]
    require(len(params) == 1 and params[0].addr == writable.addr and
            params[0].off == writable.off and 0 < params[0].filesz <= writable.filesz,
            "Missing or misplaced process parameters")
    if oe is not None:
        require(headers(oe, 0) == (entry, programs), "SELF and OELF program tables differ")
        check_sections(oe, mapped)

    pending = {i:p for i,p in enumerate(programs) if p.kind in (LOAD, RELRO, DYNLIB)}
    for i in range(count):
        flags, off, size, unpacked = ENTRY.unpack_from(image, 32+i*ENTRY.size)
        require(off+size <= length, "Truncated SELF entry")
        if not flags & 0x800:  # Skip the per-segment digest entries.
            continue
        p = pending.pop((flags >> 20) & 0xfff, None)
        require(p is not None and size == unpacked == p.filesz, "Wrong or repeated SELF payload")
        if oe is not None:
            require(image[off:off+size] == oe[p.off:p.off+size], "SELF segment differs from OELF")
    require(not pending, "Missing SELF payload")
    return {"self_sha256": hashlib.sha256(image).hexdigest(), "entry": entry,
            "program_headers": len(programs), "self_entries": count,
            "segments": [dict(type=name, address=p.addr, file_bytes=p.filesz, memory_bytes=p.memsz)
                         for name,p in zip(("RX","SCE_RELRO","RW"),mapped)]}


if __name__ == "__main__":
    for arg in sys.argv[1:]:
        print(json.dumps(inspect_image(Path(arg).read_bytes()), sort_keys=True))
