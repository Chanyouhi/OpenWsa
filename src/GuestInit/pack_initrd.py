#!/usr/bin/env python3
"""OpenWSA Stage 1B Initramfs Packager & Verifier (SVR4 newc CPIO 070701).

Builds either:
  1. Pure open-source initramfs: `/init` = openwsa-init (zero closed-source bytes)
  2. Magisk-compatible initramfs (`--with-magisk <src_initrd.img>`): preserves
     lspinit, magiskinit, overlay.d/, .backup/ while replacing Microsoft's
     closed-source `wsainit` with our open-source `openwsa-init`.
"""

import argparse
import os
import struct
import sys


def pad4(n: int) -> int:
    return (4 - (n % 4)) % 4


def encode_cpio_entry(name: str, mode: int, data: bytes, ino: int) -> bytes:
    name_bytes = name.encode("utf-8") + b"\x00"
    nlink = 2 if (mode & 0o170000) == 0o040000 else 1
    header = (
        f"070701"
        f"{ino:08x}"
        f"{mode:08x}"
        f"{0:08x}"  # uid
        f"{0:08x}"  # gid
        f"{nlink:08x}"
        f"{0:08x}"  # mtime
        f"{len(data):08x}"
        f"{0:08x}"  # devmajor
        f"{0:08x}"  # devminor
        f"{0:08x}"  # rdevmajor
        f"{0:08x}"  # rdevminor
        f"{len(name_bytes):08x}"
        f"{0:08x}"  # check
    ).encode("ascii")
    out = bytearray(header)
    out.extend(name_bytes)
    out.extend(b"\x00" * pad4(len(out)))
    out.extend(data)
    out.extend(b"\x00" * pad4(len(out)))
    return bytes(out)


def parse_cpio(path: str):
    data = open(path, "rb").read()
    pos = 0
    entries = []
    while pos + 110 <= len(data):
        if data[pos : pos + 6] != b"070701":
            raise ValueError(f"Invalid CPIO magic at offset {pos}: {data[pos:pos+6]!r}")
        mode = int(data[pos + 14 : pos + 22], 16)
        filesize = int(data[pos + 54 : pos + 62], 16)
        namesize = int(data[pos + 94 : pos + 102], 16)
        name = data[pos + 110 : pos + 110 + namesize - 1].decode("utf-8")
        data_pos = (pos + 110 + namesize + 3) & ~3
        payload = data[data_pos : data_pos + filesize]
        pos = (data_pos + filesize + 3) & ~3
        if name == "TRAILER!!!":
            break
        entries.append((name, mode, payload))
    return entries


def verify_elf_x64_static(data: bytes, label: str) -> None:
    if len(data) < 64 or data[:4] != b"\x7fELF":
        raise ValueError(f"{label} is not a valid ELF binary")
    ei_class = data[4]
    e_type, e_machine = struct.unpack_from("<HH", data, 16)
    if ei_class != 2 or e_machine != 62:
        raise ValueError(f"{label} must be 64-bit x86_64 ELF (class={ei_class}, machine={e_machine})")
    e_phoff = struct.unpack_from("<Q", data, 32)[0]
    e_phentsize, e_phnum = struct.unpack_from("<HH", data, 54)
    for i in range(e_phnum):
        p_type = struct.unpack_from("<I", data, e_phoff + i * e_phentsize)[0]
        if p_type == 3:  # PT_INTERP
            raise ValueError(f"{label} is dynamically linked (PT_INTERP found); must be static")
    print(f"  ELF check OK: {label} ({len(data)} bytes, x86_64 static, e_type={e_type})")


def pack_clean(init_bin: str, out_path: str) -> None:
    init_bytes = open(init_bin, "rb").read()
    verify_elf_x64_static(init_bytes, init_bin)
    os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
    blob = bytearray()
    blob.extend(encode_cpio_entry("init", 0o100755, init_bytes, 1))
    blob.extend(encode_cpio_entry("TRAILER!!!", 0, b"", 0))
    # Pad archive to 512-byte boundary
    rem = len(blob) % 512
    if rem:
        blob.extend(b"\x00" * (512 - rem))
    with open(out_path, "wb") as f:
        f.write(blob)
    print(f"Packed clean open-source initrd -> {out_path} ({len(blob)} bytes)")


def pack_with_magisk(init_bin: str, magisk_src: str, out_path: str) -> None:
    init_bytes = open(init_bin, "rb").read()
    verify_elf_x64_static(init_bytes, init_bin)
    src_entries = parse_cpio(magisk_src)
    os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
    blob = bytearray()
    ino = 1
    replaced = False
    for name, mode, payload in src_entries:
        if name == "wsainit":
            blob.extend(encode_cpio_entry("wsainit", 0o100755, init_bytes, ino))
            replaced = True
        else:
            blob.extend(encode_cpio_entry(name, mode, payload, ino))
        ino += 1
    if not replaced:
        raise ValueError(f"Source initrd {magisk_src} does not contain 'wsainit'")
    blob.extend(encode_cpio_entry("TRAILER!!!", 0, b"", 0))
    rem = len(blob) % 512
    if rem:
        blob.extend(b"\x00" * (512 - rem))
    with open(out_path, "wb") as f:
        f.write(blob)
    print(f"Packed Magisk-hybrid initrd (wsainit replaced) -> {out_path} ({len(blob)} bytes)")


def verify_archive(path: str) -> None:
    entries = parse_cpio(path)
    print(f"Verified CPIO archive: {path} ({len(entries)} entries)")
    for name, mode, payload in entries:
        print(f"  {mode:06o} {len(payload):10d} {name}")
        if name in ("init", "wsainit") and (mode & 0o170000) == 0o100000:
            verify_elf_x64_static(payload, f"{os.path.basename(path)}:/{name}")


def main() -> int:
    ap = argparse.ArgumentParser(description="OpenWSA Stage 1B initramfs packager")
    ap.add_argument("--init-bin", help="Path to compiled static x86_64 openwsa-init ELF")
    ap.add_argument("--output", help="Output initrd.img path")
    ap.add_argument("--with-magisk", help="Optional Magisk initrd.img whose closed-source wsainit will be replaced")
    ap.add_argument("--verify", help="Verify an existing CPIO initrd archive")
    args = ap.parse_args()

    if args.verify:
        verify_archive(args.verify)
        return 0

    if not args.init_bin or not args.output:
        ap.error("--init-bin and --output are required unless --verify is used")

    if args.with_magisk:
        pack_with_magisk(args.init_bin, args.with_magisk, args.output)
    else:
        pack_clean(args.init_bin, args.output)
    verify_archive(args.output)
    return 0


if __name__ == "__main__":
    sys.exit(main())
