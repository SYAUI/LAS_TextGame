#!/usr/bin/env python3
"""Convert a single-segment flat user ELF into SODA SEF."""
import struct
import sys
from pathlib import Path

MAGIC = b"SODAEXEC"
HEADER_SIZE = 64


def main():
    if len(sys.argv) != 3:
        print("usage: mksef.py <in.elf> <out.sef>")
        return 1
    blob = Path(sys.argv[1]).read_bytes()
    if len(blob) < 64 or blob[:4] != b"\x7fELF":
        raise SystemExit("not ELF")
    if blob[4] != 2 or blob[5] != 1:
        raise SystemExit("not ELF64 little-endian")
    e_type, e_machine = struct.unpack_from("<HH", blob, 16)
    e_entry, e_phoff = struct.unpack_from("<QQ", blob, 24)
    e_phentsize, e_phnum = struct.unpack_from("<HH", blob, 54)
    if e_phentsize != 56:
        raise SystemExit("bad phdr size")
    loads = []
    for i in range(e_phnum):
        off = e_phoff + i * e_phentsize
        p_type, p_flags = struct.unpack_from("<II", blob, off)
        p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, p_align = \
            struct.unpack_from("<QQQQQQ", blob, off + 8)
        if p_type == 1 and p_memsz:
            loads.append((p_offset, p_vaddr, p_filesz, p_memsz, p_align))
    if len(loads) != 1:
        raise SystemExit("SEF requires exactly one PT_LOAD, got %d" % len(loads))
    p_offset, p_vaddr, p_filesz, p_memsz, p_align = loads[0]
    if p_align and (p_vaddr % p_align):
        raise SystemExit("unaligned load address")
    if p_filesz > p_memsz or p_offset + p_filesz > len(blob):
        raise SystemExit("bad segment")
    if e_entry < p_vaddr or e_entry >= p_vaddr + p_memsz:
        raise SystemExit("entry outside image")
    header = bytearray(HEADER_SIZE)
    header[0:8] = MAGIC
    struct.pack_into("<IIII", header, 8,
                     1,        # version
                     0,        # flags flat
                     HEADER_SIZE,
                     HEADER_SIZE)
    struct.pack_into("<QQQQQ", header, 24,
                     p_vaddr, e_entry, p_filesz, p_memsz, 0)
    out = bytes(header) + blob[p_offset:p_offset + p_filesz]
    Path(sys.argv[2]).write_bytes(out)
    print("[SEF] %s: load=0x%x entry=0x%x image=%d mem=%d" %
          (sys.argv[2], p_vaddr, e_entry, p_filesz, p_memsz))
    return 0


if __name__ == "__main__":
    sys.exit(main())
