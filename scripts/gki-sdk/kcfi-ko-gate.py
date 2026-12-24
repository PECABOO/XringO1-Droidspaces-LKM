#!/usr/bin/env python3
# -*- coding: utf-8 -*-
# Copyright (c) 2026 UniOHOS Contributors
# SPDX-License-Identifier: MIT
"""ARM64 外部内核模块 (.ko) ELF64 结构、GOT=0 重定位与 KCFI 类型门禁校验工具。

校验四项硬契约：
  1. `.gnu.linkonce.this_module` 节尺寸必须严格等于 `0x680`（1,664 B，对齐 Linux 6.18
     标准 `scripts/module.lds` 布局与 EL2 `xhee` 模块加载器预期）；
  2. `RELA` 重定位表严禁包含任何 ARM64 GOT 重定位（`R_AARCH64_ADR_GOT_PAGE = 311`、
     `R_AARCH64_LD64_GOT_LO12_NC = 312` 等），杜绝 `arch/arm64/kernel/module.c` 拒载 `-ENOEXEC`；
  3. 符号表严禁残留未定义弱符号（`STB_WEAK` + `SHN_UNDEF`），防止编译器生成隐式 GOT 判空桩；
  4. 可选传入 `--vmlinux` 时，交叉核对模块引用的全部 `__kcfi_typeid_*` 绝对符号值与内核完全一致。
"""
import argparse
import glob
import json
import os
import shutil
import struct
import subprocess
import sys

sys.dont_write_bytecode = True

SHT_SYMTAB = 2
SHT_RELA = 4
SHN_UNDEF = 0
SHN_ABS = 0xFFF1
STB_WEAK = 2

EXPECTED_THIS_MODULE_SIZE = 0x680

# Linux 6.18 arch/arm64/kernel/module.c::apply_relocate_add() 明确不支持的 GOT 重定位类型
# 编号严格对齐 /usr/include/elf.h (IHI0056 AArch64 ELF ABI)
FORBIDDEN_AARCH64_GOT_RELOCS = {
    300: "R_AARCH64_MOVW_GOTOFF_G0",
    301: "R_AARCH64_MOVW_GOTOFF_G0_NC",
    302: "R_AARCH64_MOVW_GOTOFF_G1",
    303: "R_AARCH64_MOVW_GOTOFF_G1_NC",
    304: "R_AARCH64_MOVW_GOTOFF_G2",
    305: "R_AARCH64_MOVW_GOTOFF_G2_NC",
    306: "R_AARCH64_MOVW_GOTOFF_G3",
    307: "R_AARCH64_GOTREL64",
    308: "R_AARCH64_GOTREL32",
    309: "R_AARCH64_GOT_LD_PREL19",
    310: "R_AARCH64_LD64_GOTOFF_LO15",
    311: "R_AARCH64_ADR_GOT_PAGE",
    312: "R_AARCH64_LD64_GOT_LO12_NC",
    313: "R_AARCH64_LD64_GOTPAGE_LO15",
    515: "R_AARCH64_TLSGD_MOVW_G1",
    516: "R_AARCH64_TLSGD_MOVW_G0_NC",
    539: "R_AARCH64_TLSIE_MOVW_GOTTPREL_G1",
    540: "R_AARCH64_TLSIE_MOVW_GOTTPREL_G0_NC",
    541: "R_AARCH64_TLSIE_ADR_GOTTPREL_PAGE21",
    542: "R_AARCH64_TLSIE_LD64_GOTTPREL_LO12_NC",
    543: "R_AARCH64_TLSIE_LD_GOTTPREL_PREL19",
    565: "R_AARCH64_TLSDESC_OFF_G1",
    566: "R_AARCH64_TLSDESC_OFF_G0_NC",
    1025: "R_AARCH64_GLOB_DAT",
}


def cstr(buf, off):
    end = buf.find(b"\x00", off)
    if end < 0:
        return buf[off:].decode("utf-8", errors="replace")
    return buf[off:end].decode("utf-8", errors="replace")


def audit_one_ko(path, expect_size=EXPECTED_THIS_MODULE_SIZE):
    blob = open(path, "rb").read()
    # 剥离可选末尾 PKCS#7 模块签名不影响头部与节表解析
    if len(blob) < 64 or blob[:4] != b"\x7fELF" or blob[4] != 2 or blob[5] != 1:
        raise ValueError(f"不是有效的 64-bit Little-Endian ELF: {path}")

    e_machine = struct.unpack_from("<H", blob, 18)[0]
    if e_machine != 183:  # EM_AARCH64
        raise ValueError(f"ELF 架构不是 EM_AARCH64 (183): {e_machine}")

    e_shoff = struct.unpack_from("<Q", blob, 40)[0]
    e_shentsize, e_shnum, e_shstrndx = struct.unpack_from("<HHH", blob, 58)

    shdrs = []
    for i in range(e_shnum):
        off = e_shoff + i * e_shentsize
        shdrs.append(struct.unpack_from("<IIQQQQIIQQ", blob, off))

    shstr_off, shstr_sz = shdrs[e_shstrndx][4], shdrs[e_shstrndx][5]
    shstr = blob[shstr_off : shstr_off + shstr_sz]

    this_mod_size = None
    this_mod_align = None
    symtab_idx = None

    for idx, sh in enumerate(shdrs):
        nm = cstr(shstr, sh[0])
        if nm == ".gnu.linkonce.this_module":
            this_mod_size = sh[5]
            this_mod_align = sh[8]
        if sh[1] == SHT_SYMTAB:
            symtab_idx = idx

    syms = []
    weak_undef = []
    defined_syms = set()
    kcfi_refs = {}
    kcfi_non_abs = []
    if symtab_idx is not None:
        st_sh = shdrs[symtab_idx]
        str_sh = shdrs[st_sh[6]]
        strtab = blob[str_sh[4] : str_sh[4] + str_sh[5]]
        entsz = st_sh[9] or 24
        cnt = st_sh[5] // entsz
        for i in range(cnt):
            soff = st_sh[4] + i * entsz
            st_name, st_info, _other, st_shndx, st_value, _st_size = struct.unpack_from(
                "<IBBHQQ", blob, soff
            )
            sname = cstr(strtab, st_name)
            bind = st_info >> 4
            syms.append((sname, bind, st_shndx, st_value))
            if st_shndx != SHN_UNDEF and sname:
                defined_syms.add(sname)
            if bind == STB_WEAK and st_shndx == SHN_UNDEF and sname:
                weak_undef.append(sname)
            if sname.startswith("__kcfi_typeid_"):
                if st_shndx == SHN_ABS:
                    kcfi_refs[sname] = st_value
                elif st_shndx != SHN_UNDEF:
                    kcfi_non_abs.append({"symbol": sname, "shndx": st_shndx})

    total_relocs = 0
    got_relocs = []
    for sh in shdrs:
        if sh[1] != SHT_RELA:
            continue
        sec_name = cstr(shstr, sh[0])
        entsz = sh[9] or 24
        cnt = sh[5] // entsz
        for i in range(cnt):
            roff = sh[4] + i * entsz
            r_offset, r_info, _r_addend = struct.unpack_from("<QQq", blob, roff)
            r_type = r_info & 0xFFFFFFFF
            r_sym = r_info >> 32
            total_relocs += 1
            if r_type in FORBIDDEN_AARCH64_GOT_RELOCS:
                sym_name = syms[r_sym][0] if r_sym < len(syms) else f"sym#{r_sym}"
                got_relocs.append(
                    {
                        "section": sec_name,
                        "offset": f"0x{r_offset:x}",
                        "type": r_type,
                        "type_name": FORBIDDEN_AARCH64_GOT_RELOCS[r_type],
                        "symbol": sym_name,
                    }
                )

    errors = []
    if this_mod_size != expect_size:
        errors.append(
            f".gnu.linkonce.this_module size={hex(this_mod_size) if this_mod_size is not None else 'MISSING'} != {hex(expect_size)}"
        )
    if got_relocs:
        errors.append(f"forbidden ARM64 GOT relocations={len(got_relocs)}")
    if weak_undef:
        errors.append(f"weak undefined symbols={weak_undef}")
    if kcfi_non_abs:
        errors.append(f"non-SHN_ABS __kcfi_typeid_* symbols={len(kcfi_non_abs)}")

    return {
        "module": os.path.basename(path),
        "path": path,
        "this_module_size_hex": hex(this_mod_size) if this_mod_size is not None else None,
        "this_module_align": this_mod_align,
        "total_rela_entries": total_relocs,
        "got_relocation_count": len(got_relocs),
        "got_relocations": got_relocs,
        "weak_undef_symbols": weak_undef,
        "kcfi_non_abs_symbols": kcfi_non_abs,
        "kcfi_typeids": {k: f"0x{v:08x}" for k, v in sorted(kcfi_refs.items())},
        "_defined_syms": defined_syms,
        "signed_pkcs7": b"~Module signature appended~" in blob,
        "errors": errors,
        "passed": len(errors) == 0,
    }


def load_vmlinux_kcfi(vmlinux_path):
    nm_bin = (
        os.environ.get("CROSS_NM")
        or shutil.which("aarch64-linux-gnu-nm")
        or shutil.which("llvm-nm")
        or "nm"
    )
    p = subprocess.run([nm_bin, "--defined-only", vmlinux_path], capture_output=True, text=True, check=True)
    out = {}
    for ln in p.stdout.splitlines():
        cols = ln.split()
        if len(cols) >= 3 and cols[1] == "A" and cols[2].startswith("__kcfi_typeid_"):
            out[cols[2]] = f"0x{int(cols[0], 16) & 0xFFFFFFFF:08x}"
    return out


def main(argv):
    ap = argparse.ArgumentParser(description="校验 ARM64 .ko 的 .this_module=0x680、GOT=0 与 KCFI 类型")
    ap.add_argument("--ko", action="append", default=[], help="单个 .ko 文件路径（可重复）")
    ap.add_argument("--dir", action="append", default=[], help="包含 .ko 的目录（可重复）")
    ap.add_argument("--expect-this-module-size", default="0x680", help="期望 .gnu.linkonce.this_module 字节数（默认 0x680）")
    ap.add_argument("--vmlinux", help="可选 vmlinux 路径，交叉核验 __kcfi_typeid_*")
    ap.add_argument("--json", help="可选 JSON 报告输出路径")
    a = ap.parse_args(argv[1:])

    expect_sz = int(a.expect_this_module_size, 0)
    targets = list(a.ko)
    for d in a.dir:
        targets.extend(sorted(glob.glob(os.path.join(d, "*.ko"))))
    if not targets:
        ap.error("请通过 --ko 或 --dir 指定至少一个 .ko 模块")

    vmlinux_kcfi = load_vmlinux_kcfi(a.vmlinux) if a.vmlinux else None
    results = []
    failed = 0

    for p in targets:
        res = audit_one_ko(p, expect_size=expect_sz)
        defined_syms = res.pop("_defined_syms", set())
        if vmlinux_kcfi is not None:
            mismatches = []
            missing = []
            for sym, val in res["kcfi_typeids"].items():
                if sym in vmlinux_kcfi:
                    if vmlinux_kcfi[sym] != val:
                        mismatches.append({"symbol": sym, "ko": val, "vmlinux": vmlinux_kcfi[sym]})
                else:
                    base = sym[len("__kcfi_typeid_"):]
                    if base not in defined_syms:
                        missing.append(sym)
            res["kcfi_mismatches"] = mismatches
            res["kcfi_missing_in_vmlinux"] = missing
            if mismatches:
                res["errors"].append(f"KCFI typeid mismatches={len(mismatches)}")
                res["passed"] = False
            if missing:
                res["errors"].append(f"KCFI typeid symbols missing from vmlinux={len(missing)}")
                res["passed"] = False
        results.append(res)
        status = "PASS" if res["passed"] else "FAIL"
        print(
            f"{status}  {res['module']:<32} this_module={res['this_module_size_hex']} "
            f"got_relocs={res['got_relocation_count']} weak_undef={len(res['weak_undef_symbols'])} "
            f"signed={int(res['signed_pkcs7'])}"
        )
        if not res["passed"]:
            failed += 1
            for err in res["errors"]:
                print(f"      ERROR: {err}", file=sys.stderr)

    summary = {"total": len(results), "failed": failed, "passed": failed == 0, "modules": results}
    if a.json:
        os.makedirs(os.path.dirname(os.path.abspath(a.json)), exist_ok=True)
        with open(a.json, "w", encoding="utf-8") as f:
            json.dump(summary, f, ensure_ascii=False, indent=2)
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
