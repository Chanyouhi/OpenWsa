#!/usr/bin/env python3
"""Deterministic Android 14 -> Android 15 framework-res.apk (0x01xxxxxx) ID remapper
for WSA system_ext APKs (SystemUIApp, UserApp, SystemApp):
  - Remaps DEX bytecode literals via baksmali/smali -a 35
  - Remaps binary XML (AndroidManifest.xml + res/**/*.xml) Res_value & ResXmlResourceMap
  - Remaps resources.arsc Res_value & ResTable_map_entry parent/key IDs
  - zipalign -p -f 4 + apksigner v1/v2/v3 with OpenWSA platform cert
"""
import os
import pathlib
import re
import shutil
import struct
import subprocess
import zipfile

WORK = pathlib.Path("/home/chanyouhi/openwsa-a15-work")
A14_RES = WORK / "a14_framework-res.apk"
A15_RES = WORK / "a15_mnt/system/framework/framework-res.apk"
KEY_DIR = pathlib.Path("/mnt/f/OpenWsaBuild/a15/keys")
OUT_APKS = WORK / "a15_remapped_apks"


def parse_arsc_id_map(apk_path: pathlib.Path) -> dict:
    with zipfile.ZipFile(apk_path) as z:
        data = z.read("resources.arsc")

    def read_sp(buf, off):
        _, hdr_sz, _ = struct.unpack_from("<HHI", buf, off)
        str_cnt, _, flags, str_start, _ = struct.unpack_from("<IIIII", buf, off + 8)
        is_utf8 = bool(flags & (1 << 8))
        offsets = struct.unpack_from(f"<{str_cnt}I", buf, off + hdr_sz)
        base = off + str_start
        out = []
        for o in offsets:
            p = base + o
            if is_utf8:
                b = buf[p]; p += 1
                if b & 0x80: p += 1
                blen = buf[p]; p += 1
                if blen & 0x80:
                    blen = ((blen & 0x7F) << 8) | buf[p]; p += 1
                out.append(buf[p:p + blen].decode("utf-8", errors="replace"))
            else:
                ulen = struct.unpack_from("<H", buf, p)[0]; p += 2
                if ulen & 0x8000:
                    ulen = ((ulen & 0x7FFF) << 16) | struct.unpack_from("<H", buf, p)[0]; p += 2
                out.append(buf[p:p + ulen * 2].decode("utf-16le", errors="replace"))
        return out

    _, hdr_sz, total_sz = struct.unpack_from("<HHI", data, 0)
    pos = hdr_sz
    id_to_name = {}
    while pos < total_sz:
        ct, chs, csz = struct.unpack_from("<HHI", data, pos)
        if ct == 0x0200:
            pkg_id = struct.unpack_from("<I", data, pos + 8)[0]
            type_str_off, _, key_str_off, _ = struct.unpack_from("<IIII", data, pos + 268)
            type_strs = read_sp(data, pos + type_str_off)
            key_strs = read_sp(data, pos + key_str_off)
            sub, end = pos + chs, pos + csz
            while sub < end:
                sct, schs, scsz = struct.unpack_from("<HHI", data, sub)
                if sct == 0x0201:
                    tid, flags = data[sub + 8], data[sub + 9]
                    entry_cnt, entries_start = struct.unpack_from("<II", data, sub + 12)
                    tname = type_strs[tid - 1] if 1 <= tid <= len(type_strs) else f"t{tid}"
                    arr_pos, ebase = sub + schs, sub + entries_start

                    def dkey(ep):
                        w0, ef = struct.unpack_from("<HH", data, ep)
                        return w0 if (ef & 0x0008) else struct.unpack_from("<I", data, ep + 4)[0]

                    if flags & 0x01:
                        for i in range(entry_cnt):
                            eid, eo16 = struct.unpack_from("<HH", data, arr_pos + i * 4)
                            ki = dkey(ebase + eo16 * 4)
                            rid = (pkg_id << 24) | (tid << 16) | eid
                            if rid not in id_to_name and ki < len(key_strs):
                                id_to_name[rid] = (tname, key_strs[ki])
                    else:
                        for i in range(entry_cnt):
                            if flags & 0x02:
                                eo = struct.unpack_from("<H", data, arr_pos + i * 2)[0]
                                if eo == 0xFFFF:
                                    continue
                                ep = ebase + eo * 4
                            else:
                                eo = struct.unpack_from("<I", data, arr_pos + i * 4)[0]
                                if eo == 0xFFFFFFFF:
                                    continue
                                ep = ebase + eo
                            ki = dkey(ep)
                            rid = (pkg_id << 24) | (tid << 16) | i
                            if rid not in id_to_name and ki < len(key_strs):
                                id_to_name[rid] = (tname, key_strs[ki])
                sub += scsz
        pos += csz
    return id_to_name


def build_id_map() -> dict:
    a14 = parse_arsc_id_map(A14_RES)
    a15 = parse_arsc_id_map(A15_RES)
    a15_rev = {}
    for rid, tn in sorted(a15.items()):
        if tn not in a15_rev:
            a15_rev[tn] = rid
    remap = {}
    for k, tn in a14.items():
        if tn in a15_rev:
            new_id = a15_rev[tn]
            if new_id != k:
                remap[k] = new_id
    print(f"[remap] Built A14->A15 table: {len(remap)} shifted 0x01xxxxxx IDs")
    return remap


def remap_binary_xml(raw: bytes, remap: dict) -> tuple[bytes, int]:
    if len(raw) < 8:
        return raw, 0
    ctype, hdr_sz, total_sz = struct.unpack_from("<HHI", raw, 0)
    if ctype != 0x0003:  # RES_XML_TYPE
        return raw, 0
    buf = bytearray(raw)
    hits = 0
    pos = hdr_sz
    while pos + 8 <= total_sz:
        ct, chs, csz = struct.unpack_from("<HHI", buf, pos)
        if csz < 8:
            break
        if ct == 0x0180:  # RES_XML_RESOURCE_MAP_TYPE
            cnt = (csz - chs) // 4
            for i in range(cnt):
                o = pos + chs + i * 4
                rid = struct.unpack_from("<I", buf, o)[0]
                if rid in remap:
                    struct.pack_into("<I", buf, o, remap[rid])
                    hits += 1
        elif ct == 0x0102:  # RES_XML_START_ELEMENT_TYPE
            attr_start, attr_size, attr_cnt = struct.unpack_from("<HHH", buf, pos + chs + 8)
            base = pos + chs + attr_start
            for i in range(attr_cnt):
                ao = base + i * attr_size
                # ResXMLTree_attribute: ns(4), name(4), rawValue(4), typedValue(Res_value: size(2), res0(1), type(1), data(4))
                vtype = buf[ao + 15]
                vdata = struct.unpack_from("<I", buf, ao + 16)[0]
                if vtype in (0x01, 0x02) and vdata in remap:
                    struct.pack_into("<I", buf, ao + 16, remap[vdata])
                    hits += 1
        pos += csz
    return bytes(buf), hits


def remap_arsc(raw: bytes, remap: dict) -> tuple[bytes, int]:
    buf = bytearray(raw)
    hits = 0
    ctype, hdr_sz, total_sz = struct.unpack_from("<HHI", buf, 0)
    assert ctype == 0x0002
    pos = hdr_sz
    while pos + 8 <= total_sz:
        ct, chs, csz = struct.unpack_from("<HHI", buf, pos)
        if csz < 8:
            break
        if ct == 0x0200:  # RES_TABLE_PACKAGE_TYPE
            sub, end = pos + chs, pos + csz
            while sub + 8 <= end:
                sct, schs, scsz = struct.unpack_from("<HHI", buf, sub)
                if scsz < 8:
                    break
                if sct == 0x0201:  # RES_TABLE_TYPE_TYPE
                    flags = buf[sub + 9]
                    entry_cnt, entries_start = struct.unpack_from("<II", buf, sub + 12)
                    arr_pos, ebase = sub + schs, sub + entries_start
                    entry_offs = []
                    if flags & 0x01:
                        for i in range(entry_cnt):
                            _, eo16 = struct.unpack_from("<HH", buf, arr_pos + i * 4)
                            entry_offs.append(ebase + eo16 * 4)
                    else:
                        for i in range(entry_cnt):
                            if flags & 0x02:
                                eo = struct.unpack_from("<H", buf, arr_pos + i * 2)[0]
                                if eo != 0xFFFF:
                                    entry_offs.append(ebase + eo * 4)
                            else:
                                eo = struct.unpack_from("<I", buf, arr_pos + i * 4)[0]
                                if eo != 0xFFFFFFFF:
                                    entry_offs.append(ebase + eo)
                    for ep in entry_offs:
                        if ep + 8 > sub + scsz:
                            continue
                        esize, eflags = struct.unpack_from("<HH", buf, ep)
                        if eflags & 0x0008:  # FLAG_COMPACT
                            vtype = (eflags >> 8) & 0xFF
                            vdata = struct.unpack_from("<I", buf, ep + 4)[0]
                            if vtype in (0x01, 0x02) and vdata in remap:
                                struct.pack_into("<I", buf, ep + 4, remap[vdata])
                                hits += 1
                        elif eflags & 0x0001:  # FLAG_COMPLEX (ResTable_map_entry)
                            parent_id, map_cnt = struct.unpack_from("<II", buf, ep + 8)
                            if parent_id in remap:
                                struct.pack_into("<I", buf, ep + 8, remap[parent_id])
                                hits += 1
                            mp = ep + esize
                            for _ in range(map_cnt):
                                mname = struct.unpack_from("<I", buf, mp)[0]
                                if mname in remap:
                                    struct.pack_into("<I", buf, mp, remap[mname])
                                    hits += 1
                                vtype = buf[mp + 7]
                                vdata = struct.unpack_from("<I", buf, mp + 8)[0]
                                if vtype in (0x01, 0x02) and vdata in remap:
                                    struct.pack_into("<I", buf, mp + 8, remap[vdata])
                                    hits += 1
                                mp += 12
                        else:  # Simple entry + Res_value
                            vo = ep + esize
                            vtype = buf[vo + 3]
                            vdata = struct.unpack_from("<I", buf, vo + 4)[0]
                            if vtype in (0x01, 0x02) and vdata in remap:
                                struct.pack_into("<I", buf, vo + 4, remap[vdata])
                                hits += 1
                sub += scsz
        pos += csz
    return bytes(buf), hits


def ensure_signing_key() -> tuple[pathlib.Path, pathlib.Path, str]:
    KEY_DIR.mkdir(parents=True, exist_ok=True)
    ks = KEY_DIR / "openwsa_platform.jks"
    cert_der = KEY_DIR / "openwsa_platform.der"
    if not ks.exists():
        subprocess.run([
            "keytool", "-genkeypair", "-v",
            "-keystore", str(ks), "-storepass", "openwsa", "-keypass", "openwsa",
            "-alias", "openwsa_platform", "-keyalg", "RSA", "-keysize", "2048",
            "-validity", "10000",
            "-dname", "CN=OpenWSA Platform, OU=Android, O=OpenWSA, L=Local, ST=Local, C=US",
        ], check=True)
    if not cert_der.exists():
        subprocess.run([
            "keytool", "-exportcert", "-keystore", str(ks), "-storepass", "openwsa",
            "-alias", "openwsa_platform", "-file", str(cert_der),
        ], check=True)
    cert_hex = cert_der.read_bytes().hex()
    return ks, cert_der, cert_hex


HEX_RES_RE = re.compile(r"(?<![0-9a-fA-Fx])0x(1[0-1][0-9a-f]{5})(?![0-9a-fA-F])")


def remap_apk(name: str, src_apk: pathlib.Path, dst_apk: pathlib.Path, remap: dict, ks: pathlib.Path) -> None:
    print(f"\n=== Remapping {name} ({src_apk.stat().st_size // 1024} KiB) ===")
    tmp_dir = WORK / f"remap_{name}"
    shutil.rmtree(tmp_dir, ignore_errors=True)
    tmp_dir.mkdir(parents=True)

    dex_hits = 0
    xml_hits = 0
    arsc_hits = 0
    unaligned = tmp_dir / f"{name}.unaligned.apk"

    with zipfile.ZipFile(src_apk, "r") as zin, zipfile.ZipFile(unaligned, "w") as zout:
        for info in zin.infolist():
            fn = info.filename
            if fn.startswith("META-INF/"):
                continue  # strip old signature before re-signing
            data = zin.read(fn)
            if fn.endswith(".dex"):
                dex_in = tmp_dir / fn
                s_dir = tmp_dir / f"s_{fn}"
                dex_in.write_bytes(data)
                subprocess.run(["baksmali", "d", str(dex_in), "-o", str(s_dir)], check=True)
                local_hits = 0
                for sf in s_dir.rglob("*.smali"):
                    txt = sf.read_text(encoding="utf-8")
                    if "0x10" not in txt and "0x11" not in txt:
                        continue

                    def sub_fn(m):
                        nonlocal local_hits
                        val = int(m.group(1), 16)
                        if val in remap:
                            local_hits += 1
                            return hex(remap[val])
                        return m.group(0)

                    new_txt = HEX_RES_RE.sub(sub_fn, txt)
                    if new_txt != txt:
                        sf.write_text(new_txt, encoding="utf-8", newline="\n")
                dex_hits += local_hits
                if local_hits > 0:
                    dex_out = tmp_dir / f"new_{fn}"
                    subprocess.run(["smali", "a", "-a", "35", str(s_dir), "-o", str(dex_out)], check=True)
                    data = dex_out.read_bytes()
                shutil.rmtree(s_dir, ignore_errors=True)
            elif fn == "resources.arsc":
                data, arsc_hits = remap_arsc(data, remap)
            elif fn == "AndroidManifest.xml" or (fn.startswith("res/") and fn.endswith(".xml")):
                data, h = remap_binary_xml(data, remap)
                xml_hits += h

            zi = zipfile.ZipInfo(fn, date_time=(2025, 4, 15, 0, 0, 0))
            if fn == "resources.arsc" or fn.endswith(".dex") or fn.endswith(".so") or info.compress_type == zipfile.ZIP_STORED:
                zi.compress_type = zipfile.ZIP_STORED
            else:
                zi.compress_type = zipfile.ZIP_DEFLATED
            zout.writestr(zi, data)

    aligned = tmp_dir / f"{name}.aligned.apk"
    subprocess.run(["zipalign", "-p", "-f", "4", str(unaligned), str(aligned)], check=True)
    dst_apk.parent.mkdir(parents=True, exist_ok=True)
    subprocess.run([
        "apksigner", "sign",
        "--ks", str(ks), "--ks-pass", "pass:openwsa", "--key-pass", "pass:openwsa",
        "--ks-key-alias", "openwsa_platform",
        "--v1-signing-enabled", "true", "--v2-signing-enabled", "true", "--v3-signing-enabled", "true",
        "--out", str(dst_apk), str(aligned),
    ], check=True)
    subprocess.run(["apksigner", "verify", str(dst_apk)], check=True)
    shutil.rmtree(tmp_dir, ignore_errors=True)
    print(f"  -> {name} DONE! dex_hits={dex_hits}, xml_hits={xml_hits}, arsc_hits={arsc_hits}, signed & verified OK!")


def main():
    remap = build_id_map()
    ks, _, cert_hex = ensure_signing_key()
    (KEY_DIR / "openwsa_platform.hex").write_text(cert_hex, encoding="utf-8")
    print(f"[key] OpenWSA platform cert hex len={len(cert_hex)}")

    OUT_APKS.mkdir(parents=True, exist_ok=True)
    for name in ["SystemUIApp", "UserApp", "SystemApp"]:
        src = WORK / f"wsa_assets/sext/priv-app/{name}/{name}.apk"
        dst = OUT_APKS / f"{name}.apk"
        remap_apk(name, src, dst, remap, ks)


if __name__ == "__main__":
    main()
