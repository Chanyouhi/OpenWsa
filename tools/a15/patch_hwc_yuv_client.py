#!/usr/bin/env python3
"""Patch vendor hwcomposer.windows.so (x86_64) so SurfaceView / orphan layers
with taskId <= 0 (e.g. ExoPlayer / MediaCodec YV12 / YUV420 video SurfaceViews)
do NOT bypass GuestComposer::validateDisplay()'s PixelFormat == RGBA_8888 check!

Root cause:
  In GuestComposer::validateDisplay (VMA 0x2726b), layers with taskId <= 0
  jump to 0x271f0 -> markValidForComposition(al) -> 0x27200, skipping the
  GraphicBufferMapper::getPixelFormatRequested != RGBA_8888 -> CLIENT fallback
  at 0x272e5..0x27456. As a result, planar YV12 (0x32315659) video SurfaceViews
  stay marked DEVICE (2), and presentDisplay -> composeBuffer ->
  Gralloc::AcquireHostResource fails every frame with HWC2::Error::NoResources (6),
  making the video invisible and collapsing display FPS to ~4 FPS.

In-place 2-spot patch (zero ELF layout changes, idempotent check):
  1. 0x271f0..0x271ff (16B): inline Layer::markValidForComposition(al) and
     jump to unused Layer::setWindowType cave at 0x29640.
  2. 0x29640..0x2965f (32B): preserve prevTaskId in %r12d; if valid &&
     layer->mBuffer (0x8(%rdi)) != nullptr, jump to 0x272e5 to run the existing
     compositionType == DEVICE && PixelFormat == RGBA_8888 check; else jump to 0x27200.
"""
import struct
import sys


def vma_to_off(vma: int) -> int:
    # .text Address = 0x157a0, File Offset = 0x147a0 (delta = 0x1000)
    return vma - 0x1000


def patch_hwc_yuv(src_path: str, dst_path: str) -> None:
    buf = bytearray(open(src_path, "rb").read())

    # Spot 1: 0x271f0..0x271ff (16 bytes)
    orig_271f0 = bytes.fromhex(
        "48 8b 7c 24 48"        # mov 0x48(%rsp), %rdi
        "0f b6 f0"              # movzbl %al, %esi
        "e8 f3 3e 00 00"        # call 2b0f0 <Layer::markValidForComposition(bool)@plt>
        "41 89 ec"              # mov %ebp, %r12d
    )
    patch_271f0 = (
        bytes.fromhex(
            "48 8b 7c 24 48"        # mov 0x48(%rsp), %rdi
            "88 87 95 00 00 00"     # mov %al, 0x95(%rdi)
            "e9"
        )
        + struct.pack("<i", 0x29640 - 0x27200)  # jmp 0x29640
    )
    assert len(orig_271f0) == 16 and len(patch_271f0) == 16

    # Spot 2: 0x29640..0x2965f (32 bytes, unused android::Layer::setWindowType)
    orig_29640 = bytes.fromhex(
        "39 b7 90 00 00 00"     # cmp %esi, 0x90(%rdi)
        "74 07"                 # je 2964f
        "c6 87 96 00 00 00 01"  # movb $1, 0x96(%rdi)
        "89 b7 90 00 00 00"     # mov %esi, 0x90(%rdi)
        "31 c0"                 # xor %eax, %eax
        "c3"                    # ret
        "cc cc cc cc cc cc cc cc"
    )
    patch_29640 = (
        bytes.fromhex(
            "41 89 ec"              # 29640: mov %ebp, %r12d
            "84 c0"                 # 29643: test %al, %al
            "74 0e"                 # 29645: je 0x29655
            "48 83 7f 08 00"        # 29647: cmpq $0, 0x8(%rdi)
            "74 07"                 # 2964c: je 0x29655
            "e9"                    # 2964e: jmp 0x272e5
        )
        + struct.pack("<i", 0x272E5 - 0x29653)
        + bytes.fromhex(
            "90 90"                 # 29653: nop; nop
            "e9"                    # 29655: jmp 0x27200
        )
        + struct.pack("<i", 0x27200 - 0x2965A)
        + bytes.fromhex("cc cc cc cc cc cc")  # 2965a..2965f
    )
    assert len(orig_29640) == 32 and len(patch_29640) == 32

    off1 = vma_to_off(0x271F0)
    off2 = vma_to_off(0x29640)

    if buf[off1:off1 + 16] == patch_271f0 and buf[off2:off2 + 32] == patch_29640:
        print("[patch_hwc_yuv] Already patched; copying unchanged.")
        open(dst_path, "wb").write(buf)
        return

    assert buf[off1:off1 + 16] == orig_271f0, f"Mismatch at 0x271f0: {buf[off1:off1+16].hex()}"
    assert buf[off2:off2 + 32] == orig_29640, f"Mismatch at 0x29640: {buf[off2:off2+32].hex()}"

    buf[off1:off1 + 16] = patch_271f0
    buf[off2:off2 + 32] = patch_29640

    open(dst_path, "wb").write(buf)
    print(f"[patch_hwc_yuv] Patched OK -> {dst_path} ({len(buf)} bytes)")


if __name__ == "__main__":
    if len(sys.argv) != 3:
        print(f"Usage: {sys.argv[0]} <src_hwc.so> <dst_hwc.so>")
        sys.exit(2)
    patch_hwc_yuv(sys.argv[1], sys.argv[2])
