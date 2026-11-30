import struct
import sys

FLOPPY_SIZE = 1440 * 1024
BOOT_SIZE = 512
STAGE2_SECTORS = 8
STAGE2_SIZE = STAGE2_SECTORS * BOOT_SIZE
HEADER_LBA = 1 + STAGE2_SECTORS
KERNEL_LBA = HEADER_LBA + 1
MAX_KERNEL_SECTORS = 960
HEADER_MAGIC = 0x52444842


def main():
    if len(sys.argv) != 5:
        print("Usage: pad_image.py <boot.bin> <stage2.bin> <kernel.bin> <out.img>")
        sys.exit(1)

    boot_path, stage2_path, kernel_path, out_path = sys.argv[1:5]

    with open(boot_path, "rb") as f:
        boot = f.read()
    with open(stage2_path, "rb") as f:
        stage2 = f.read()
    with open(kernel_path, "rb") as f:
        kernel = f.read()

    if len(boot) != BOOT_SIZE:
        sys.exit("ERROR: boot.bin must be 512 bytes, got %d" % len(boot))
    if len(stage2) == 0 or len(stage2) > STAGE2_SIZE:
        sys.exit("ERROR: stage2.bin must be 1..%d bytes, got %d"
                 % (STAGE2_SIZE, len(stage2)))

    kernel_sectors = (len(kernel) + BOOT_SIZE - 1) // BOOT_SIZE
    if kernel_sectors == 0:
        sys.exit("ERROR: kernel.bin is empty")
    if kernel_sectors > MAX_KERNEL_SECTORS:
        sys.exit("ERROR: kernel too large (%d sectors, max %d, %d bytes)"
                 % (kernel_sectors, MAX_KERNEL_SECTORS,
                    MAX_KERNEL_SECTORS * BOOT_SIZE))

    header = bytearray(BOOT_SIZE)
    struct.pack_into(
        "<IIIIIIII",
        header,
        0,
        HEADER_MAGIC,
        1,
        KERNEL_LBA,
        kernel_sectors,
        0x10000,
        0x10000,
        0,
        0,
    )

    img = bytearray(FLOPPY_SIZE)
    img[0:BOOT_SIZE] = boot
    img[BOOT_SIZE:BOOT_SIZE + len(stage2)] = stage2
    header_off = HEADER_LBA * BOOT_SIZE
    img[header_off:header_off + BOOT_SIZE] = header
    kernel_off = KERNEL_LBA * BOOT_SIZE
    img[kernel_off:kernel_off + len(kernel)] = kernel

    with open(out_path, "wb") as f:
        f.write(img)

    print("[OK] %s: %d bytes (boot=512, stage2=%d, kernel=%d bytes/%d sectors)"
          % (out_path, FLOPPY_SIZE, len(stage2), len(kernel), kernel_sectors))


if __name__ == "__main__":
    main()
