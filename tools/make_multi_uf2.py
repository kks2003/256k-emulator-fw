#!/usr/bin/env python3
"""Merge several RP2350 firmware UF2 files into one flashable UF2.

Each input must already be linked for its own flash address (firmware slot,
see src/fw_select.h). The blocks of the RP2350 Arm family are renumbered into
one sequence; the first file's RP2350-E10 workaround ("absolute") blocks are
kept, the other files' are dropped. Overlapping images are rejected.

Usage: make_multi_uf2.py OUTPUT.uf2 INPUT1.uf2 [INPUT2.uf2 ...]
"""
import struct
import sys

UF2_MAGIC_START0 = 0x0A324655
UF2_MAGIC_START1 = 0x9E5D5157
UF2_MAGIC_END = 0x0AB16F30
FAMILY_RP2350_ARM_S = 0xE48BFF59
FAMILY_ABSOLUTE = 0xE48BFF57
FLASH_SIZE_LIMIT = 0x10100000  # keep clear of the 15 MB LittleFS drive at 1 MB


def read_blocks(path):
    data = open(path, "rb").read()
    if len(data) % 512:
        sys.exit(f"{path}: not a UF2 file (size {len(data)})")
    blocks = []
    for off in range(0, len(data), 512):
        blk = bytearray(data[off:off + 512])
        m0, m1, flags, addr, size, bno, nblocks, family = struct.unpack_from("<8I", blk, 0)
        (mend,) = struct.unpack_from("<I", blk, 508)
        if m0 != UF2_MAGIC_START0 or m1 != UF2_MAGIC_START1 or mend != UF2_MAGIC_END:
            sys.exit(f"{path}: bad UF2 block at offset {off}")
        blocks.append((family, addr, size, blk))
    return blocks


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    out_path, inputs = sys.argv[1], sys.argv[2:]

    absolute_blocks = []
    image_blocks = []
    ranges = []
    for i, path in enumerate(inputs):
        blocks = read_blocks(path)
        img = [b for b in blocks if b[0] == FAMILY_RP2350_ARM_S]
        if not img:
            sys.exit(f"{path}: no RP2350 Arm (secure) blocks")
        lo = min(b[1] for b in img)
        hi = max(b[1] + b[2] for b in img)
        if hi > FLASH_SIZE_LIMIT:
            sys.exit(f"{path}: image 0x{lo:08x}..0x{hi:08x} reaches the LittleFS drive")
        for (plo, phi, ppath) in ranges:
            if lo < phi and plo < hi:
                sys.exit(f"{path} (0x{lo:08x}..0x{hi:08x}) overlaps {ppath} (0x{plo:08x}..0x{phi:08x})")
        ranges.append((lo, hi, path))
        image_blocks.extend(img)
        if i == 0:
            absolute_blocks = [b for b in blocks if b[0] == FAMILY_ABSOLUTE]
        print(f"  {path}: 0x{lo:08x}..0x{hi:08x} ({hi - lo} bytes)")

    out = bytearray()
    for _, _, _, blk in absolute_blocks:
        out += blk
    total = len(image_blocks)
    for n, (_, _, _, blk) in enumerate(image_blocks):
        struct.pack_into("<II", blk, 20, n, total)  # blockNo, numBlocks
        out += blk
    open(out_path, "wb").write(out)
    print(f"Wrote {out_path}: {total} image blocks from {len(inputs)} firmware(s)")


if __name__ == "__main__":
    main()
