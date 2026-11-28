#!/usr/bin/env python3
"""Convert a 32-bit little-endian RISC-V ELF into imem.mem and dmem.mem."""

import argparse
import struct
import sys


def write_mem(path: str, buf: bytearray) -> None:
    with open(path, "w", encoding="utf-8") as f:
        for i in range(0, len(buf), 4):
            word = struct.unpack_from("<I", buf, i)[0]
            f.write(f"{word:08x}\n")


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("elf")
    ap.add_argument("imem")
    ap.add_argument("dmem")
    ap.add_argument("--imem-words", type=int, default=2048)
    ap.add_argument("--dmem-words", type=int, default=2048)
    ap.add_argument("--dmem-base", type=lambda s: int(s, 0), default=None)
    args = ap.parse_args()

    imem_base = 0x80000000
    imem_size = args.imem_words * 4
    dmem_size = args.dmem_words * 4

    if args.dmem_base is not None:
        dmem_bases = [args.dmem_base]
    else:
        dmem_bases = [0x00000000, imem_base + imem_size, 0x80020000]

    with open(args.elf, "rb") as f:
        data = f.read()

    if data[:4] != b"\x7fELF" or data[4] != 1 or data[5] != 1:
        print("Error: expected 32-bit little-endian ELF", file=sys.stderr)
        return 1

    (e_phoff,) = struct.unpack_from("<I", data, 28)
    e_phentsize, e_phnum = struct.unpack_from("<HH", data, 42)

    imem = bytearray(imem_size)
    dmem = bytearray(dmem_size)

    for i in range(e_phnum):
        off = e_phoff + i * e_phentsize
        p_type, p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, _, _ = struct.unpack_from("<8I", data, off)
        if p_type != 1 or p_filesz == 0:
            continue
        addr = p_paddr
        seg = data[p_offset : p_offset + p_filesz]
        if imem_base <= addr and addr + p_filesz <= imem_base + imem_size:
            dst = addr - imem_base
            imem[dst : dst + p_filesz] = seg
            continue

        placed = False
        for base in dmem_bases:
            if base <= addr and addr + p_filesz <= base + dmem_size:
                dst = addr - base
                dmem[dst : dst + p_filesz] = seg
                placed = True
                break
        if not placed:
            print(f"Error: PT_LOAD segment at 0x{addr:08x} ({p_filesz} bytes) out of range", file=sys.stderr)
            return 1

    write_mem(args.imem, imem)
    write_mem(args.dmem, dmem)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
