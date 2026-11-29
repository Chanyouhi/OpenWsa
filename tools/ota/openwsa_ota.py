#!/usr/bin/env python3
"""OpenWSA OTA, Dynamic VHDX, and Virtual Bootloader (boot.img / misc BCB) CLI.

Commands:
  pack              Pack one or more WSA partition files into a zstd OTA bundle + manifest.json
  apply             Verify, stage, atomically switch, boot-verify (90s watchdog), and auto-rollback on failure
  rollback          Restore the last rollback transaction atomically
  status            Show current ota_state.json and active partition SHA-256s
  make-dynamic-vhdx Convert raw/ext4/erofs/vhdx image to Dynamic Expanding VHDX via WSL2 qemu-img
  make-boot-img     Build standard Android Boot Image v3 (ANDROID! magic) from kernel + ramdisk
  inspect-boot-img  Inspect Android Boot Image v3 header & verify layout
  make-misc-bcb     Create 1MB dynamic misc.vhdx with clean AOSP Bootloader Control Block (BCB)
"""

import argparse
import datetime
import hashlib
import json
import os
import shutil
import struct
import subprocess
import sys
import time
from pathlib import Path

WSA_DIR = Path(r"D:\WSABuilds\WSA")
BUILD_DIR = Path(r"F:\OpenWsaBuild")
OTA_DIR = BUILD_DIR / "ota"
ROLLBACK_ROOT = OTA_DIR / "rollback"
STATE_FILE = OTA_DIR / "ota_state.json"
WSL_DISTRO = "Ubuntu-26.04"
WSA_ALIAS = Path(os.environ.get("LOCALAPPDATA", "")) / "Microsoft" / "WindowsApps" / "WsaClient.exe"
CLIENT_LOG = Path(os.environ.get("LOCALAPPDATA", "")) / "Temp" / "OpenWsaClient.log"

ALLOWED_PARTITIONS = {
    "kernel": WSA_DIR / "Tools" / "kernel",
    "boot": WSA_DIR / "boot.vhdx",
    "misc": WSA_DIR / "misc.vhdx",
    "system": WSA_DIR / "system.vhdx",
    "vendor": WSA_DIR / "vendor.vhdx",
    "system_ext": WSA_DIR / "system_ext.vhdx",
    "product": WSA_DIR / "product.vhdx",
}

BOOT_MAGIC = b"ANDROID!"
BOOT_V3_PAGE_SIZE = 4096
BOOT_V3_HEADER_SIZE = 1580


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        while True:
            chunk = f.read(1024 * 1024)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest().upper()


def win_to_wsl(path: Path) -> str:
    p = str(path.resolve())
    if len(p) >= 2 and p[1] == ":":
        drive = p[0].lower()
        rest = p[2:].replace("\\", "/")
        return f"/mnt/{drive}{rest}"
    return p.replace("\\", "/")


def run_wsl(args: list[str], check: bool = True) -> subprocess.CompletedProcess:
    cmd = ["wsl", "-d", WSL_DISTRO, "--"] + args
    return subprocess.run(cmd, capture_output=True, text=True, check=check)


def save_state(state: dict) -> None:
    OTA_DIR.mkdir(parents=True, exist_ok=True)
    tmp = STATE_FILE.with_suffix(".tmp")
    tmp.write_text(json.dumps(state, indent=2, ensure_ascii=False), encoding="utf-8")
    os.replace(tmp, STATE_FILE)


def load_state() -> dict:
    if STATE_FILE.exists():
        return json.loads(STATE_FILE.read_text(encoding="utf-8"))
    return {"state": "IDLE"}


def shutdown_wsa(timeout_sec: int = 25) -> bool:
    if WSA_ALIAS.exists():
        subprocess.run([str(WSA_ALIAS), "/shutdown"], capture_output=True)
    deadline = time.time() + timeout_sec
    while time.time() < deadline:
        st = subprocess.check_output(
            ["powershell", "-NoProfile", "-Command", "(Get-Service WsaService -ErrorAction SilentlyContinue).Status"],
            text=True,
        ).strip()
        cnt = subprocess.check_output(
            ["powershell", "-NoProfile", "-Command", "@(Get-Process WsaClient -ErrorAction SilentlyContinue).Count"],
            text=True,
        ).strip()
        if st == "Stopped" and cnt == "0":
            time.sleep(0.5)
            return True
        time.sleep(0.5)
    return False


def adb_shell(cmd: str) -> str:
    r = subprocess.run(
        ["adb", "-s", "127.0.0.1:58526", "shell", cmd],
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="ignore",
    )
    return (r.stdout + "\n" + r.stderr).strip()


def boot_and_verify_health(timeout_sec: int = 90) -> tuple[bool, str]:
    if CLIENT_LOG.exists():
        try:
            CLIENT_LOG.unlink()
        except OSError:
            pass
    subprocess.Popen([str(WSA_ALIAS), "/launch", "wsa://com.android.settings"])
    deadline = time.time() + timeout_sec
    boot_ok = False
    wsa_boot_ok = False
    while time.time() < deadline:
        subprocess.run(["adb", "disconnect", "127.0.0.1:58526"], capture_output=True)
        subprocess.run(["adb", "connect", "127.0.0.1:58526"], capture_output=True)
        if adb_shell("getprop sys.boot_completed").strip() == "1":
            boot_ok = True
            if adb_shell("getprop sys.wsa.boot_completed").strip() == "true":
                wsa_boot_ok = True
                break
        time.sleep(1.5)
    if not (boot_ok and wsa_boot_ok):
        return False, f"timeout after {timeout_sec}s (sys.boot_completed={boot_ok}, sys.wsa.boot_completed={wsa_boot_ok})"
    return True, "sys.boot_completed=1 & sys.wsa.boot_completed=true"


def cmd_pack(args: argparse.Namespace) -> int:
    out_dir = Path(args.out).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    manifest = {
        "schema": "openwsa-ota-v1",
        "version": args.version,
        "android_api": args.api,
        "created_utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
        "partitions": {},
    }
    for spec in args.part:
        if "=" not in spec:
            print(f"ERROR: invalid --part '{spec}', expected name=path", file=sys.stderr)
            return 2
        name, src_str = spec.split("=", 1)
        if name not in ALLOWED_PARTITIONS:
            print(f"ERROR: unsupported partition '{name}' (allowed: {sorted(ALLOWED_PARTITIONS)})", file=sys.stderr)
            return 2
        src = Path(src_str).resolve()
        if not src.exists():
            print(f"ERROR: source file not found: {src}", file=sys.stderr)
            return 2
        raw_sha = sha256_file(src)
        raw_size = src.stat().st_size
        payload_name = f"{name}.zst"
        payload_path = out_dir / payload_name
        r = run_wsl(["zstd", "-T0", "-3", "-f", win_to_wsl(src), "-o", win_to_wsl(payload_path)], check=False)
        if r.returncode != 0:
            print(f"ERROR: zstd failed: {r.stderr}", file=sys.stderr)
            return 3
        comp_sha = sha256_file(payload_path)
        comp_size = payload_path.stat().st_size
        manifest["partitions"][name] = {
            "payload": payload_name,
            "compression": "zstd",
            "raw_size": raw_size,
            "raw_sha256": raw_sha,
            "compressed_size": comp_size,
            "compressed_sha256": comp_sha,
        }
        print(f"Packed {name:10s}: raw={raw_size} B -> zst={comp_size} B ({comp_size * 100.0 / max(1, raw_size):.1f}%) sha={raw_sha[:12]}...")

    manifest_path = out_dir / "manifest.json"
    manifest_path.write_text(json.dumps(manifest, indent=2, ensure_ascii=False), encoding="utf-8")
    print(f"Wrote OTA manifest: {manifest_path}")
    return 0


def restore_rollback_dir(rb_dir: Path) -> bool:
    meta_path = rb_dir / "rollback_meta.json"
    if not meta_path.exists():
        return False
    meta = json.loads(meta_path.read_text(encoding="utf-8"))
    ok = True
    for name, info in meta.get("backed_up", {}).items():
        dst = Path(info["target"])
        bak = rb_dir / info["backup_file"]
        if info.get("existed", True):
            if not bak.exists():
                ok = False
                continue
            dst.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(bak, dst)
            if sha256_file(dst) != info["sha256"]:
                ok = False
        else:
            if dst.exists():
                dst.unlink()
    return ok


def cmd_apply(args: argparse.Namespace) -> int:
    pkg_dir = Path(args.package).resolve()
    manifest_path = pkg_dir / "manifest.json"
    if not manifest_path.exists():
        print(f"ERROR: manifest.json missing in {pkg_dir}", file=sys.stderr)
        return 2
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    parts = manifest.get("partitions", {})
    if not parts:
        print("ERROR: manifest contains no partitions", file=sys.stderr)
        return 2

    # 1. Verify compressed payloads and stage decompressed images BEFORE touching live WSA
    tx_id = datetime.datetime.now().strftime("%Y%m%d_%H%M%S")
    stage_dir = OTA_DIR / "staging" / tx_id
    rb_dir = ROLLBACK_ROOT / tx_id
    stage_dir.mkdir(parents=True, exist_ok=True)
    rb_dir.mkdir(parents=True, exist_ok=True)

    staged_files: dict[str, Path] = {}
    for name, meta in parts.items():
        if name not in ALLOWED_PARTITIONS:
            print(f"ERROR: unknown partition in manifest: {name}", file=sys.stderr)
            return 2
        payload_path = pkg_dir / meta["payload"]
        if not payload_path.exists():
            print(f"ERROR: missing payload: {payload_path}", file=sys.stderr)
            return 2
        actual_comp_sha = sha256_file(payload_path)
        if actual_comp_sha != meta["compressed_sha256"]:
            print(f"ERROR: compressed SHA-256 mismatch for {name}", file=sys.stderr)
            return 3
        out_raw = stage_dir / f"{name}.raw"
        r = run_wsl(["zstd", "-d", "-f", win_to_wsl(payload_path), "-o", win_to_wsl(out_raw)], check=False)
        if r.returncode != 0:
            print(f"ERROR: zstd decompress failed for {name}: {r.stderr}", file=sys.stderr)
            return 3
        actual_raw_sha = sha256_file(out_raw)
        if actual_raw_sha != meta["raw_sha256"]:
            print(f"ERROR: decompressed SHA-256 mismatch for {name}", file=sys.stderr)
            return 3
        staged_files[name] = out_raw
        print(f"Verified & staged {name:10s}: sha={actual_raw_sha[:12]}... OK")

    # 2. Shutdown WSA cleanly
    print("Shutting down WSA cleanly before atomic switch...")
    if not shutdown_wsa():
        print("ERROR: failed to stop WsaService/WsaClient cleanly", file=sys.stderr)
        return 4

    # 3. Backup replaced targets into rollback/<tx_id>/ (NEVER touch userdata.vhdx / metadata.vhdx!)
    rb_meta = {"tx_id": tx_id, "version": manifest.get("version"), "backed_up": {}}
    for name in parts:
        target = ALLOWED_PARTITIONS[name]
        if target.exists():
            bak_file = f"{name}.bak"
            shutil.copy2(target, rb_dir / bak_file)
            rb_meta["backed_up"][name] = {
                "target": str(target),
                "backup_file": bak_file,
                "existed": True,
                "sha256": sha256_file(target),
            }
        else:
            rb_meta["backed_up"][name] = {
                "target": str(target),
                "backup_file": "",
                "existed": False,
                "sha256": "",
            }
    (rb_dir / "rollback_meta.json").write_text(json.dumps(rb_meta, indent=2), encoding="utf-8")

    # 4. Atomic replacement
    save_state({
        "state": "SWITCHING",
        "tx_id": tx_id,
        "target_version": manifest.get("version"),
        "rollback_dir": str(rb_dir),
    })
    for name, staged in staged_files.items():
        target = ALLOWED_PARTITIONS[name]
        target.parent.mkdir(parents=True, exist_ok=True)
        tmp_dst = target.with_suffix(target.suffix + ".ota_tmp")
        shutil.copy2(staged, tmp_dst)
        os.replace(tmp_dst, target)
        print(f"Installed {name:10s} -> {target}")

    save_state({
        "state": "BOOT_VERIFYING",
        "tx_id": tx_id,
        "target_version": manifest.get("version"),
        "rollback_dir": str(rb_dir),
    })

    # 5. Boot Health Watchdog (90s)
    if args.simulate_boot_fail:
        healthy, reason = False, "simulated boot failure (--simulate-boot-fail)"
    elif args.no_boot_verify:
        healthy, reason = True, "skipped (--no-boot-verify)"
    else:
        print(f"Booting WSA under {args.watchdog_sec}s health watchdog...")
        healthy, reason = boot_and_verify_health(args.watchdog_sec)
        shutdown_wsa()

    shutil.rmtree(stage_dir, ignore_errors=True)

    if healthy:
        save_state({
            "state": "COMMITTED",
            "tx_id": tx_id,
            "active_version": manifest.get("version"),
            "android_api": manifest.get("android_api"),
            "rollback_dir": str(rb_dir),
            "verify_detail": reason,
            "committed_utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
        })
        print(f"OTA COMMITTED: version={manifest.get('version')} ({reason})")
        return 0

    print(f"BOOT WATCHDOG FAILED ({reason}) -> AUTO ROLLING BACK!")
    shutdown_wsa()
    rb_ok = restore_rollback_dir(rb_dir)
    save_state({
        "state": "ROLLED_BACK" if rb_ok else "ROLLBACK_ERROR",
        "tx_id": tx_id,
        "failed_version": manifest.get("version"),
        "failure_reason": reason,
        "rollback_dir": str(rb_dir),
        "rollback_verified": rb_ok,
    })
    print(f"AUTO ROLLBACK {'PASSED (SHA-256 verified)' if rb_ok else 'FAILED'}!")
    return 10 if rb_ok else 11


def cmd_rollback(args: argparse.Namespace) -> int:
    st = load_state()
    rb_str = args.rollback_dir or st.get("rollback_dir", "")
    if not rb_str or not Path(rb_str).exists():
        print("ERROR: no valid rollback directory found", file=sys.stderr)
        return 2
    shutdown_wsa()
    ok = restore_rollback_dir(Path(rb_str))
    save_state({
        "state": "ROLLED_BACK" if ok else "ROLLBACK_ERROR",
        "rollback_dir": rb_str,
        "rollback_verified": ok,
    })
    print(f"Manual rollback {'PASSED' if ok else 'FAILED'}: {rb_str}")
    return 0 if ok else 1


def cmd_status(_args: argparse.Namespace) -> int:
    print("OTA State:", json.dumps(load_state(), indent=2, ensure_ascii=False))
    print("\nActive WSA Partition Files:")
    for name, path in ALLOWED_PARTITIONS.items():
        if path.exists():
            print(f"  {name:10s}: {path.stat().st_size:12d} B  {path}")
        else:
            print(f"  {name:10s}: (absent)        {path}")
    return 0


def cmd_make_dynamic_vhdx(args: argparse.Namespace) -> int:
    src = Path(args.input).resolve()
    dst = Path(args.output).resolve()
    dst.parent.mkdir(parents=True, exist_ok=True)
    fmt_args = ["-f", args.input_format] if args.input_format else []
    r = run_wsl(
        ["qemu-img", "convert"] + fmt_args + ["-O", "vhdx", "-o", "subformat=dynamic,block_size=1M", win_to_wsl(src), win_to_wsl(dst)],
        check=False,
    )
    if r.returncode != 0:
        print(f"ERROR: qemu-img convert failed: {r.stderr}", file=sys.stderr)
        return 3
    info = run_wsl(["qemu-img", "info", win_to_wsl(dst)], check=False)
    print(info.stdout.strip())
    return 0


def align_up(val: int, align: int) -> int:
    return (val + align - 1) & ~(align - 1)


def cmd_make_boot_img(args: argparse.Namespace) -> int:
    kernel_bytes = Path(args.kernel).read_bytes()
    ramdisk_bytes = Path(args.ramdisk).read_bytes() if args.ramdisk else b""
    cmdline_bytes = args.cmdline.encode("utf-8")[:1536]
    cmdline_padded = cmdline_bytes + b"\x00" * (1536 - len(cmdline_bytes))

    # Android Boot Image Header v3:
    # magic[8], kernel_size(u32), ramdisk_size(u32), os_version(u32), header_size(u32),
    # reserved[4](16B), header_version(u32=3), cmdline[1536] => total 1580 bytes, padded to 4096.
    os_ver = ((args.os_major & 0x7F) << 25) | ((args.os_minor & 0x7F) << 18) | ((args.os_patch & 0x7F) << 11) | (args.patch_level & 0x7FF)
    hdr = struct.pack(
        "<8sIIII4II1536s",
        BOOT_MAGIC,
        len(kernel_bytes),
        len(ramdisk_bytes),
        os_ver,
        BOOT_V3_HEADER_SIZE,
        0, 0, 0, 0,
        3,
        cmdline_padded,
    )
    assert len(hdr) == BOOT_V3_HEADER_SIZE
    hdr_page = hdr + b"\x00" * (BOOT_V3_PAGE_SIZE - len(hdr))
    k_padded = kernel_bytes + b"\x00" * (align_up(len(kernel_bytes), BOOT_V3_PAGE_SIZE) - len(kernel_bytes))
    r_padded = ramdisk_bytes + b"\x00" * (align_up(len(ramdisk_bytes), BOOT_V3_PAGE_SIZE) - len(ramdisk_bytes)) if ramdisk_bytes else b""

    out = Path(args.output).resolve()
    out.parent.mkdir(parents=True, exist_ok=True)
    img_bytes = hdr_page + k_padded + r_padded
    # Optionally pad raw boot image to fixed partition size (e.g. 32 MiB) so Magisk can patch in-place
    if args.pad_mb > 0:
        min_bytes = args.pad_mb * 1024 * 1024
        if len(img_bytes) < min_bytes:
            img_bytes += b"\x00" * (min_bytes - len(img_bytes))
    out.write_bytes(img_bytes)
    print(f"Built Android Boot Image v3: {out} (total={len(img_bytes)} B, kernel={len(kernel_bytes)} B, ramdisk={len(ramdisk_bytes)} B)")
    return 0


def cmd_inspect_boot_img(args: argparse.Namespace) -> int:
    data = Path(args.input).read_bytes()
    if len(data) < BOOT_V3_HEADER_SIZE or data[:8] != BOOT_MAGIC:
        print("ERROR: not a valid ANDROID! boot image", file=sys.stderr)
        return 2
    magic, ksz, rsz, os_ver, hsz, _r0, _r1, _r2, _r3, hver, cmdline = struct.unpack_from("<8sIIII4II1536s", data, 0)
    cmd_str = cmdline.split(b"\x00", 1)[0].decode("utf-8", "replace")
    print(f"magic={magic.decode()} header_version={hver} header_size={hsz}")
    print(f"kernel_size={ksz} ramdisk_size={rsz} os_version=0x{os_ver:08x}")
    print(f"cmdline={cmd_str!r}")
    return 0


def cmd_make_misc_bcb(args: argparse.Namespace) -> int:
    # AOSP Bootloader Control Block (struct bootloader_message): 2048 bytes at offset 0 of 1 MiB dynamic VHDX
    raw_path = Path(args.output).resolve().with_suffix(".raw")
    raw_path.parent.mkdir(parents=True, exist_ok=True)
    buf = bytearray(1024 * 1024)
    if args.command:
        cb = args.command.encode("ascii")[:31]
        buf[0:len(cb)] = cb
    if args.recovery:
        rb = args.recovery.encode("ascii")[:767]
        buf[64:64 + len(rb)] = rb
    raw_path.write_bytes(buf)
    dst = Path(args.output).resolve()
    r = run_wsl(["qemu-img", "convert", "-f", "raw", "-O", "vhdx", "-o", "subformat=dynamic,block_size=1M", win_to_wsl(raw_path), win_to_wsl(dst)], check=False)
    raw_path.unlink(missing_ok=True)
    if r.returncode != 0:
        print(f"ERROR: qemu-img failed: {r.stderr}", file=sys.stderr)
        return 3
    print(f"Created dynamic BCB misc VHDX: {dst} ({dst.stat().st_size} B on disk, virtual 1 MiB)")
    return 0


def main() -> int:
    p = argparse.ArgumentParser(prog="openwsa_ota")
    sub = p.add_subparsers(dest="cmd", required=True)

    sp_pack = sub.add_parser("pack")
    sp_pack.add_argument("--version", required=True)
    sp_pack.add_argument("--api", type=int, default=34)
    sp_pack.add_argument("--part", action="append", required=True, help="name=path (e.g. kernel=D:\\...\\kernel)")
    sp_pack.add_argument("--out", required=True)
    sp_pack.set_defaults(func=cmd_pack)

    sp_apply = sub.add_parser("apply")
    sp_apply.add_argument("--package", required=True)
    sp_apply.add_argument("--watchdog-sec", type=int, default=90)
    sp_apply.add_argument("--simulate-boot-fail", action="store_true")
    sp_apply.add_argument("--no-boot-verify", action="store_true")
    sp_apply.set_defaults(func=cmd_apply)

    sp_rb = sub.add_parser("rollback")
    sp_rb.add_argument("--rollback-dir", default="")
    sp_rb.set_defaults(func=cmd_rollback)

    sp_st = sub.add_parser("status")
    sp_st.set_defaults(func=cmd_status)

    sp_dyn = sub.add_parser("make-dynamic-vhdx")
    sp_dyn.add_argument("--input", required=True)
    sp_dyn.add_argument("--output", required=True)
    sp_dyn.add_argument("--input-format", default="raw")
    sp_dyn.set_defaults(func=cmd_make_dynamic_vhdx)

    sp_boot = sub.add_parser("make-boot-img")
    sp_boot.add_argument("--kernel", required=True)
    sp_boot.add_argument("--ramdisk", default="")
    sp_boot.add_argument("--cmdline", default="androidboot.hardware=windows_x86_64")
    sp_boot.add_argument("--os-major", type=int, default=15)
    sp_boot.add_argument("--os-minor", type=int, default=0)
    sp_boot.add_argument("--os-patch", type=int, default=0)
    sp_boot.add_argument("--patch-level", type=int, default=0)
    sp_boot.add_argument("--pad-mb", type=int, default=32)
    sp_boot.add_argument("--output", required=True)
    sp_boot.set_defaults(func=cmd_make_boot_img)

    sp_ib = sub.add_parser("inspect-boot-img")
    sp_ib.add_argument("--input", required=True)
    sp_ib.set_defaults(func=cmd_inspect_boot_img)

    sp_misc = sub.add_parser("make-misc-bcb")
    sp_misc.add_argument("--output", required=True)
    sp_misc.add_argument("--command", default="")
    sp_misc.add_argument("--recovery", default="")
    sp_misc.set_defaults(func=cmd_make_misc_bcb)

    args = p.parse_args()
    return args.func(args)


if __name__ == "__main__":
    raise SystemExit(main())
