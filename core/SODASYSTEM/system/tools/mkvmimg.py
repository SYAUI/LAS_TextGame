#!/usr/bin/env python3
# mkvmimg.py - patch kernel ELF entry to SODA-VM paravirt entry
import struct, subprocess, sys, pathlib

def main():
    if len(sys.argv) != 3:
        print("usage: mkvmimg.py <kernel.elf> <out.img>")
        return 2
    src, dst = map(pathlib.Path, sys.argv[1:3])
    data = bytearray(src.read_bytes())
    if data[:4] != b"\x7fELF" or data[4] != 2 or data[5] != 1:
        print("not ELF64 LE")
        return 1
    nm = subprocess.check_output(["nm", str(src)], text=True)
    addr = None
    for line in nm.splitlines():
        parts = line.split()
        if len(parts) >= 3 and parts[2] == "soda_pv_entry":
            addr = int(parts[0], 16)
            break
    if addr is None:
        print("soda_pv_entry not found")
        return 1
    struct.pack_into("<Q", data, 24, addr)
    dst.write_bytes(data)
    print(f"entry=0x{addr:x} -> {dst}")
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
