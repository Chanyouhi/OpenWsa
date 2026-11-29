#!/usr/bin/env python3
"""OpenWSA Modular SELinux Policy Builder & secilc Validator.

Assembles modular version-parameterized CIL sources from sepolicy/modules/*.cil
for any Android platform policy version (e.g. 33.0 for A14-compat, 34.0 for A14,
or 202404 for Android 15), compiles & validates the combined policy with secilc
in WSL2, and optionally repacks a Dynamic Expanding vendor.vhdx for OTA deployment.
"""

import argparse
import hashlib
import pathlib
import shutil
import subprocess
import sys

REPO_SEPOLICY = pathlib.Path(r"D:\WSABuilds\OpenWsaSettings\sepolicy")
WSL_DISTRO = "Ubuntu-26.04"


def win_to_wsl(p: pathlib.Path) -> str:
    s = str(p.resolve())
    if len(s) >= 2 and s[1] == ":":
        return f"/mnt/{s[0].lower()}{s[2:].replace(chr(92), '/')}"
    return s.replace("\\", "/")


def sha256_file(p: pathlib.Path) -> str:
    return hashlib.sha256(p.read_bytes()).hexdigest()


def build_vendor_sepolicy_cil(plat_ver: str, out_cil: pathlib.Path) -> int:
    ver_tag = plat_ver.replace(".", "_")
    modules = sorted((REPO_SEPOLICY / "modules").glob("*.cil"))
    if not modules:
        raise RuntimeError(f"No CIL modules found in {REPO_SEPOLICY / 'modules'}")

    parts = [
        "; =============================================================================",
        f"; OpenWSA Open-Source Vendor SELinux Policy (target plat_sepolicy_vers={plat_ver})",
        "; Generated from modular CIL sources in OpenWsaSettings/sepolicy/modules/",
        "; =============================================================================",
        "",
    ]
    total_rules = 0
    for mod in modules:
        txt = mod.read_text(encoding="utf-8")
        rendered = txt.replace("@VER@", ver_tag)
        parts.append(f"; --- BEGIN MODULE: {mod.name} ---")
        parts.append(rendered.rstrip())
        parts.append(f"; --- END MODULE: {mod.name} ---\n")
        total_rules += sum(1 for l in rendered.splitlines() if l.strip() and not l.strip().startswith(";"))

    out_cil.parent.mkdir(parents=True, exist_ok=True)
    out_cil.write_text("\n".join(parts) + "\n", encoding="utf-8", newline="\n")
    return total_rules


def main() -> int:
    ap = argparse.ArgumentParser(prog="build_openwsa_sepolicy")
    ap.add_argument("--plat-ver", default="33.0", help="Target platform sepolicy version (e.g. 33.0, 34.0, 202404)")
    ap.add_argument("--orig-dir", default=r"F:\OpenWsaBuild\sepolicy\orig", help="Extracted system/system_ext/product/vendor selinux root")
    ap.add_argument("--out-dir", default=r"F:\OpenWsaBuild\sepolicy\out", help="Output directory for assembled & validated vendor selinux")
    ap.add_argument("--repack-vendor-vhdx", default="", help="Optional output path for repacked dynamic vendor.vhdx")
    args = ap.parse_args()

    orig = pathlib.Path(args.orig_dir).resolve()
    out = pathlib.Path(args.out_dir).resolve()
    vendor_out = out / "vendor_selinux"
    if vendor_out.exists():
        shutil.rmtree(vendor_out)
    vendor_out.mkdir(parents=True, exist_ok=True)

    # 1. Assemble vendor_sepolicy.cil from modular open-source files
    vendor_cil = vendor_out / "vendor_sepolicy.cil"
    rule_count = build_vendor_sepolicy_cil(args.plat_ver, vendor_cil)
    print(f"[1/4] Assembled openwsa-sepolicy ({rule_count} CIL statements) -> {vendor_cil}")

    # 2. Write plat_sepolicy_vers.txt + contexts + plat_pub_versioned.cil
    (vendor_out / "plat_sepolicy_vers.txt").write_text(args.plat_ver + "\n", encoding="utf-8", newline="\n")
    (vendor_out / "selinux_denial_metadata").write_bytes(b"")
    for f in (REPO_SEPOLICY / "contexts").iterdir():
        if f.is_file():
            shutil.copy2(f, vendor_out / f.name)

    plat_pub_src = orig / "vendor" / "plat_pub_versioned.cil"
    if plat_pub_src.exists():
        # Parameterize if upgrading plat_ver on future A15 builds
        if args.plat_ver != "33.0":
            ver_tag = args.plat_ver.replace(".", "_")
            txt = plat_pub_src.read_text(encoding="utf-8").replace("_33_0", f"_{ver_tag}")
            (vendor_out / "plat_pub_versioned.cil").write_text(txt, encoding="utf-8", newline="\n")
        else:
            shutil.copy2(plat_pub_src, vendor_out / "plat_pub_versioned.cil")

    # 3. Compile & validate full combined policy via WSL2 secilc (same flags as Android init!)
    cil_inputs = [
        orig / "system" / "plat_sepolicy.cil",
        orig / "system" / "mapping" / f"{args.plat_ver}.cil",
    ]
    plat_compat = orig / "system" / "mapping" / f"{args.plat_ver}.compat.cil"
    if plat_compat.exists():
        cil_inputs.append(plat_compat)
    # Exact Android init/selinux.cpp secilc input list (with -m multiple-decl):
    for extra in (
        orig / "system_ext" / "system_ext_sepolicy.cil",
        orig / "system_ext" / "mapping" / f"{args.plat_ver}.cil",
        orig / "product" / "product_sepolicy.cil",
        vendor_out / "plat_pub_versioned.cil",
        vendor_cil,
    ):
        if extra.exists() and extra.stat().st_size > 0:
            cil_inputs.append(extra)

    precompiled = vendor_out / "precompiled_sepolicy"
    secilc_cmd = [
        "wsl", "-d", WSL_DISTRO, "--",
        "secilc", "-m", "-M", "true", "-G", "-N", "-c", "30",
        "-o", win_to_wsl(precompiled),
        "-f", "/dev/null",
    ] + [win_to_wsl(p) for p in cil_inputs]

    print(f"[2/4] Validating & compiling {len(cil_inputs)} CIL inputs via secilc (-c 30)...")
    res = subprocess.run(secilc_cmd, capture_output=True, text=True)
    if res.returncode != 0:
        print("ERROR: secilc compilation FAILED!", file=sys.stderr)
        print(res.stdout, file=sys.stderr)
        print(res.stderr, file=sys.stderr)
        return res.returncode

    print(f"[3/4] secilc PASSED! precompiled_sepolicy = {precompiled.stat().st_size} bytes (sha256={sha256_file(precompiled)[:16]}...)")

    # Write matching Android init sha256 stamp files so init loads precompiled_sepolicy directly!
    for stamp_src, stamp_dst in (
        (orig / "system" / "plat_sepolicy_and_mapping.sha256", "precompiled_sepolicy.plat_sepolicy_and_mapping.sha256"),
        (orig / "system_ext" / "system_ext_sepolicy_and_mapping.sha256", "precompiled_sepolicy.system_ext_sepolicy_and_mapping.sha256"),
        (orig / "product" / "product_sepolicy_and_mapping.sha256", "precompiled_sepolicy.product_sepolicy_and_mapping.sha256"),
    ):
        if stamp_src.exists():
            shutil.copy2(stamp_src, vendor_out / stamp_dst)

    if args.repack_vendor_vhdx:
        out_vhdx = pathlib.Path(args.repack_vendor_vhdx).resolve()
        out_vhdx.parent.mkdir(parents=True, exist_ok=True)
        print(f"[4/4] Repacking Dynamic Expanding vendor.vhdx -> {out_vhdx} ...")
        repack_sh = out / "repack_vendor.sh"
        repack_sh.write_text(
            "#!/usr/bin/env bash\n"
            "set -euo pipefail\n"
            "RAW=/home/chanyouhi/openwsa-sepolicy-work/vendor.raw\n"
            "WORK=/home/chanyouhi/openwsa-sepolicy-work/vendor_new.raw\n"
            "MNT=/tmp/wsa_vendor_edit\n"
            f"SRC_DIR='{win_to_wsl(vendor_out)}'\n"
            f"OUT_VHDX='{win_to_wsl(out_vhdx)}'\n"
            "cp -f \"$RAW\" \"$WORK\"\n"
            "mkdir -p \"$MNT\"\n"
            "umount \"$MNT\" 2>/dev/null || true\n"
            "mount -o loop,rw \"$WORK\" \"$MNT\"\n"
            "cp -f \"$SRC_DIR\"/* \"$MNT/etc/selinux/\"\n"
            "chmod 0644 \"$MNT/etc/selinux/\"*\n"
            "chown root:root \"$MNT/etc/selinux/\"*\n"
            "sync\n"
            "umount \"$MNT\"\n"
            "e2fsck -f -p \"$WORK\" || true\n"
            "qemu-img convert -f raw -O vhdx -o subformat=dynamic,block_size=1M \"$WORK\" \"$OUT_VHDX\"\n"
            "rm -f \"$WORK\"\n"
            "qemu-img info \"$OUT_VHDX\"\n",
            encoding="utf-8",
            newline="\n",
        )
        r = subprocess.run(["wsl", "-d", WSL_DISTRO, "-u", "root", "--", "bash", win_to_wsl(repack_sh)], capture_output=True, text=True)
        print(r.stdout)
        if r.returncode != 0:
            print(r.stderr, file=sys.stderr)
            return r.returncode
    else:
        print("[4/4] Done (no vendor.vhdx repack requested).")

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
