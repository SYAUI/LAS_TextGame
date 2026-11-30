#!/usr/bin/env python3
"""Create FAT12/16/32 and MBR/GPT test images under out/."""
import os
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "out"
TMP = OUT / "imgtmp"


def find_exfat_mkfs():
    for name in ("mkfs.exfat", "mkexfatfs"):
        path = shutil.which(name)
        if path:
            return path
    local = OUT / "tools" / "root" / "sbin" / "mkexfatfs"
    if local.exists():
        return str(local)
    return None


EXFAT_MKFS = find_exfat_mkfs()


def run(cmd):
    print("+", " ".join(str(x) for x in cmd))
    subprocess.run([str(x) for x in cmd], check=True)


def write_file(path, data):
    path.write_bytes(data)


def prepare_files():
    TMP.mkdir(parents=True, exist_ok=True)
    write_file(TMP / "README.TXT", b"readme body\n")
    write_file(TMP / "HELLO.TXT", b"hello from disk\n")
    write_file(TMP / "NOTE.TXT", b"docs note\n")
    for name, size in (("BIG12.BIN", 256 * 1024), ("BIG.BIN", 1024 * 1024)):
        big = bytearray(size)
        for i in range(len(big)):
            big[i] = (i * 37 + 11) & 0xFF
        write_file(TMP / name, big)

    w = h = 64
    row = (w * 3 + 3) & ~3
    pixels = bytearray()
    for y in range(h - 1, -1, -1):
        line = bytearray()
        for x in range(w):
            if (x // 8 + y // 8) & 1:
                line += bytes((30, 120, 220))
            else:
                line += bytes((240, 180, 40))
        line += b"\x00" * (row - len(line))
        pixels += line
    size = 54 + len(pixels)
    bmp = bytearray()
    bmp += b"BM" + size.to_bytes(4, "little") + b"\x00\x00\x00\x00" + (54).to_bytes(4, "little")
    bmp += (40).to_bytes(4, "little") + w.to_bytes(4, "little") + h.to_bytes(4, "little")
    bmp += (1).to_bytes(2, "little") + (24).to_bytes(2, "little")
    bmp += (0).to_bytes(4, "little") + len(pixels).to_bytes(4, "little")
    bmp += (2835).to_bytes(4, "little") * 2 + (0).to_bytes(4, "little") * 2
    bmp += pixels
    write_file(TMP / "PIC.BMP", bmp)


def populate(target, offset_bytes=0, big_name="BIG.BIN"):
    base = str(target)
    if offset_bytes:
        base = base + "@@" + str(offset_bytes)
    run(["mmd", "-i", base, "::/DOCS"])
    run(["mcopy", "-i", base, str(TMP / "README.TXT"), "::/README.TXT"])
    run(["mcopy", "-i", base, str(TMP / "HELLO.TXT"), "::/HELLO.TXT"])
    run(["mcopy", "-i", base, str(TMP / big_name), "::/BIG.BIN"])
    run(["mcopy", "-i", base, str(OUT / "user" / "init.elf"), "::/INIT.ELF"])
    run(["mcopy", "-i", base, str(OUT / "user" / "vfs.elf"), "::/VFS.ELF"])
    for src, dst in (("wm.elf", "WM.ELF"), ("term.elf", "TERM.ELF"),
                     ("clockapp.elf", "CLOCK.ELF"),
                     ("files.elf", "FILES.ELF"),
                     ("hello.sef", "HELLO.SEF"),
                     ("clockapp.sef", "CLOCK.SEF")):
        p = OUT / "user" / src
        if p.exists():
            run(["mcopy", "-i", base, str(p), "::/" + dst])
    run(["mcopy", "-i", base, str(TMP / "PIC.BMP"), "::/PIC.BMP"])
    run(["mcopy", "-i", base, str(ROOT / "src/bin/test/PIC.PNG"), "::/PIC.PNG"])
    run(["mcopy", "-i", base, str(ROOT / "src/bin/test/PIC.JPG"), "::/PIC.JPG"])
    run(["mcopy", "-i", base, str(TMP / "NOTE.TXT"), "::/DOCS/NOTE.TXT"])


def format_partition(path, size_mb, kind, label):
    with open(path, "wb") as f:
        f.truncate(size_mb * 1024 * 1024)
    if kind == "exfat":
        if not EXFAT_MKFS:
            return False
        run([EXFAT_MKFS, "-n", label, str(path)])
        return True
    fat = 16 if kind == "fat16" else 32
    run(["mkfs.fat", "-F", str(fat), "-n", label, str(path)])
    return True


def raw_image(name, size_mb, fat, label):
    path = OUT / name
    with open(path, "wb") as f:
        f.truncate(size_mb * 1024 * 1024)
    run(["mkfs.fat", "-F", str(fat), "-n", label, str(path)])
    populate(path, 0, "BIG12.BIN" if fat == 12 else "BIG.BIN")


def part_image(name, total_mb, fat, label, gpt):
    disk = OUT / name
    part = OUT / (name + ".part")
    start_mb = 1
    end_mb = total_mb - 1
    part_mb = end_mb - start_mb
    if part_mb <= 0:
        raise SystemExit("partition too small")

    with open(disk, "wb") as f:
        f.truncate(total_mb * 1024 * 1024)
    with open(part, "wb") as f:
        f.truncate(part_mb * 1024 * 1024)

    if gpt:
        run(["parted", "-s", str(disk), "mklabel", "gpt",
             "mkpart", "primary", "fat32", f"{start_mb}MiB", f"{end_mb}MiB"])
    else:
        run(["parted", "-s", str(disk), "mklabel", "msdos",
             "mkpart", "primary", "fat16", f"{start_mb}MiB", f"{end_mb}MiB"])

    run(["mkfs.fat", "-F", str(fat), "-n", label, str(part)])
    populate(part)

    with open(part, "rb") as src, open(disk, "r+b") as dst:
        dst.seek(start_mb * 1024 * 1024)
        shutil.copyfileobj(src, dst)

    part.unlink()


def copy_partition(disk, part, start_mb):
    with open(part, "rb") as src, open(disk, "r+b") as dst:
        dst.seek(start_mb * 1024 * 1024)
        shutil.copyfileobj(src, dst)


def gpt_partition_image(name, total_mb, kind, label):
    disk = OUT / name
    part = OUT / (name + ".part")
    start_mb = 1
    end_mb = total_mb - 1
    part_mb = end_mb - start_mb
    if part_mb <= 0:
        raise SystemExit("partition too small")
    with open(disk, "wb") as f:
        f.truncate(total_mb * 1024 * 1024)
    run(["parted", "-s", str(disk), "mklabel", "gpt",
         "mkpart", "primary", "fat32", f"{start_mb}MiB", f"{end_mb}MiB"])
    if not format_partition(part, part_mb, kind, label):
        part.unlink(missing_ok=True)
        disk.unlink(missing_ok=True)
        print("skip", name, "(exfat tool missing)")
        return
    if kind != "exfat":
        populate(part)
    copy_partition(disk, part, start_mb)
    part.unlink()


def mbr_partition_image(name, total_mb, kind, label):
    disk = OUT / name
    part = OUT / (name + ".part")
    start_mb = 1
    end_mb = total_mb - 1
    part_mb = end_mb - start_mb
    with open(disk, "wb") as f:
        f.truncate(total_mb * 1024 * 1024)
    run(["parted", "-s", str(disk), "mklabel", "msdos",
         "mkpart", "primary", "fat32", f"{start_mb}MiB", f"{end_mb}MiB"])
    if not format_partition(part, part_mb, kind, label):
        part.unlink(missing_ok=True)
        disk.unlink(missing_ok=True)
        print("skip", name, "(exfat tool missing)")
        return
    if kind != "exfat":
        populate(part)
    copy_partition(disk, part, start_mb)
    part.unlink()
    type_code = {"fat16": 0x06, "fat32": 0x0C, "exfat": 0x07}[kind]
    with open(disk, "r+b") as f:
        f.seek(446 + 4)
        f.write(bytes([type_code]))


def mbr_logical_image(name, total_mb):
    disk = OUT / name
    with open(disk, "wb") as f:
        f.truncate(total_mb * 1024 * 1024)
    run(["parted", "-s", str(disk), "mklabel", "msdos",
         "mkpart", "primary", "fat16", "1MiB", "17MiB",
         "mkpart", "extended", "17MiB", "63MiB",
         "mkpart", "logical", "fat32", "18MiB", "58MiB"])
    p1 = OUT / (name + ".p1.part")
    p5 = OUT / (name + ".p5.part")
    format_partition(p1, 16, "fat16", "P1")
    format_partition(p5, 40, "fat32", "P5")
    run(["mcopy", "-i", str(p1), str(TMP / "README.TXT"), "::/P1.TXT"])
    run(["mcopy", "-i", str(p5), str(TMP / "HELLO.TXT"), "::/P5.TXT"])
    copy_partition(disk, p1, 1)
    copy_partition(disk, p5, 18)
    p1.unlink()
    p5.unlink()


def multi_gpt_image(name, total_mb):
    disk = OUT / name
    parts = [
        ("fat16", "SODAFAT16", 1, 17, "SODA16"),
        ("fat32", "SODAFAT32", 17, 57, "SODA32"),
        ("exfat", "SODAEXFAT", 57, 81, "SODAEX"),
    ]
    if not EXFAT_MKFS:
        print("skip", name, "(exfat tool missing)")
        return
    with open(disk, "wb") as f:
        f.truncate(total_mb * 1024 * 1024)
    cmd = ["parted", "-s", str(disk), "mklabel", "gpt"]
    for _, _, start, end, _ in parts:
        cmd += ["mkpart", "primary", "fat32", f"{start}MiB", f"{end}MiB"]
    run(cmd)
    for kind, label, start, end, _ in parts:
        part = OUT / (name + "." + kind + ".part")
        format_partition(part, end - start, kind, label)
        if kind != "exfat":
            populate(part)
        copy_partition(disk, part, start)
        part.unlink()


def main():
    OUT.mkdir(exist_ok=True)
    if not (OUT / "user" / "init.elf").exists() or not (OUT / "user" / "vfs.elf").exists():
        raise SystemExit("build user ELFs first: make images")
    prepare_files()

    raw_image("fat12.img", 1, 12, "SODAFAT12")
    raw_image("fat16.img", 16, 16, "SODAFAT16")
    raw_image("fat32.img", 64, 32, "SODAFAT32")
    part_image("mbr16.img", 32, 16, "SODAMBR16", False)
    part_image("gpt32.img", 64, 32, "SODAGPT32", True)

    mbr_partition_image("part-mbr-fat16.img", 32, "fat16", "SODAMBR16")
    mbr_partition_image("part-mbr-fat32.img", 64, "fat32", "SODAMBR32")
    mbr_partition_image("part-mbr-exfat.img", 64, "exfat", "SODAMBREX")

    gpt_partition_image("part-gpt-fat16.img", 32, "fat16", "SODAGPT16")
    gpt_partition_image("part-gpt-fat32.img", 64, "fat32", "SODAGPT32")
    gpt_partition_image("part-gpt-exfat.img", 64, "exfat", "SODAEXFAT")
    multi_gpt_image("part-gpt-multi.img", 96)
    mbr_logical_image("part-mbr-logical.img", 64)

    if not (OUT / "blank-gpt.img").exists():
        with open(OUT / "blank-gpt.img", "wb") as f:
            f.truncate(64 * 1024 * 1024)
    if not (OUT / "blank-mbr.img").exists():
        with open(OUT / "blank-mbr.img", "wb") as f:
            f.truncate(64 * 1024 * 1024)

    print("images ready in", OUT)


if __name__ == "__main__":
    main()
