#!/usr/bin/env python3
"""Compare macvlan's networking layouts/imports with this device's raw BTF."""
import argparse
import importlib.util
import json
from pathlib import Path
import sys
from elftools.elf.elffile import ELFFile
from elftools.elf.relocation import RelocationHandler

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location("ds_btf", ROOT.parent / "Droidspaces-LKM/scripts/abi/compare-btf.py")
btf = importlib.util.module_from_spec(spec)
spec.loader.exec_module(btf)

# Kbuild leaves R_AARCH64_NONE entries in some debug relocation sections.
# pyelftools rejects type 0 instead of treating that documented no-op as such.
_apply_relocation = RelocationHandler._do_apply_relocation


def apply_relocation(self, stream, reloc, symtab):
    if self.elffile.get_machine_arch() == "AArch64" and reloc["r_info_type"] == 0:
        return
    return _apply_relocation(self, stream, reloc, symtab)


RelocationHandler._do_apply_relocation = apply_relocation


def dwarf_type(die):
    if die is None:
        return ["void"]
    tag = die.tag
    target = die.get_DIE_from_attribute("DW_AT_type") if "DW_AT_type" in die.attributes else None
    if tag in ("DW_TAG_typedef", "DW_TAG_const_type", "DW_TAG_volatile_type", "DW_TAG_restrict_type", "DW_TAG_atomic_type"):
        return dwarf_type(target)
    if tag == "DW_TAG_pointer_type":
        return ["ptr", dwarf_type(target)]
    if tag in ("DW_TAG_subroutine_type", "DW_TAG_subprogram"):
        return ["func", dwarf_type(target),
                [dwarf_type(child.get_DIE_from_attribute("DW_AT_type")) if "DW_AT_type" in child.attributes else ["void"]
                 for child in die.iter_children() if child.tag in ("DW_TAG_formal_parameter", "DW_TAG_unspecified_parameters")]]
    if tag == "DW_TAG_base_type":
        enc = die.attributes["DW_AT_encoding"].value
        return ["int", die.attributes["DW_AT_byte_size"].value, enc in (5, 6), enc == 2]
    name = die.attributes.get("DW_AT_name")
    name = name.value.decode() if name else ""
    if tag in ("DW_TAG_structure_type", "DW_TAG_union_type"):
        return ["aggregate", name]
    if tag == "DW_TAG_enumeration_type":
        return ["enum", name, die.attributes["DW_AT_byte_size"].value]
    raise ValueError("unhandled DWARF type: " + tag)


def normalize(value):
    if value[0] == "int":
        enc = value[2] >> 24
        return ["int", value[1], bool(enc & 1), bool(enc & 4)]
    if value[0] == "ptr":
        return ["ptr", normalize(value[1])]
    if value[0] == "func":
        return ["func", normalize(value[1]), [normalize(arg) for arg in value[2]]]
    if value[0] == 0:
        return ["void"]
    if value[0] in (6, 19):
        return ["enum", value[1], value[2]]
    return value


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--module-btf", type=Path, required=True)
    p.add_argument("--module-elf", type=Path, required=True)
    p.add_argument("--device-btf", type=Path, required=True)
    p.add_argument("--imports", type=Path, required=True)
    p.add_argument("--exports", type=Path, required=True)
    p.add_argument("--output", type=Path, required=True)
    args = p.parse_args()
    build, device = btf.BTF(args.module_btf).aggregates(), btf.BTF(args.device_btf)
    live = device.aggregates()
    layouts, errors = {}, []
    for name in ("net_device", "net_device_ops", "rtnl_link_ops", "sk_buff", "sk_buff_head", "netdev_queue",
                 "header_ops", "ethtool_ops", "ethtool_drvinfo", "ethtool_link_ksettings", "nla_policy",
                 "nlattr", "netlink_ext_ack", "notifier_block", "netdev_notifier_info", "rtnl_link_stats64",
                 "work_struct", "list_head", "hlist_head", "callback_head", "net"):
        actual, expected = build.get(name), live.get(name)
        ok = actual is not None and actual == expected
        layouts[name] = {"match": ok, "build_size": actual[0] if actual else None,
                         "device_size": expected[0] if expected else None}
        if not ok:
            layouts[name].update(build=actual, device=expected)
            errors.append("layout:" + name)
    imports = {line.split()[-1] for line in args.imports.read_text().splitlines() if line.strip()}
    exports = {line.strip().removeprefix("__ksymtab_") for line in args.exports.read_text().splitlines() if line.strip()}
    missing = sorted(imports - exports)
    errors.extend("unexported:" + name for name in missing)
    declarations, dynamic, declaration_priority = {}, {}, {}
    with args.module_elf.open("rb") as stream:
        for cu in ELFFile(stream).get_dwarf_info().iter_CUs():
            for die in cu.iter_DIEs():
                attr = die.attributes.get("DW_AT_name")
                symbol = die.attributes.get("DW_AT_linkage_name", attr)
                if die.tag == "DW_TAG_subprogram" and symbol and symbol.value.decode() in imports:
                    name = symbol.value.decode()
                    # Fortify emits inline wrappers bearing the same source
                    # name, sometimes with hidden object-size arguments.
                    # Prefer the actual external declaration used for import.
                    priority = 2 if "DW_AT_declaration" in die.attributes else 0 if "DW_AT_inline" in die.attributes else 1
                    if priority > declaration_priority.get(name, -1):
                        declarations[name] = dwarf_type(die)
                        declaration_priority[name] = priority
                if die.tag == "DW_TAG_variable" and attr and attr.value.decode().startswith("ds_") and "DW_AT_type" in die.attributes:
                    value = dwarf_type(die.get_DIE_from_attribute("DW_AT_type"))
                    if value[:1] == ["ptr"] and value[1][:1] == ["func"]:
                        dynamic[attr.value.decode().removeprefix("ds_")] = value[1]
    functions = device.functions()
    prototypes = {}
    for name in sorted(imports & declarations.keys() & functions.keys()):
        actual, expected = declarations[name], normalize(functions[name])
        match = actual == expected
        prototypes[name] = {"match": match}
        if not match:
            prototypes[name].update(build=actual, device=expected)
            errors.append("prototype:" + name)
    dynamic_checks = {}
    for name, actual in sorted(dynamic.items()):
        expected = normalize(functions[name]) if name in functions else None
        match = expected is not None and actual == expected
        dynamic_checks[name] = {"match": match, "build": actual, "device": expected}
        if not match:
            errors.append("dynamic-prototype:" + name)
    result = {"layouts": layouts, "prototypes": prototypes, "dynamic_prototypes": dynamic_checks, "imports": len(imports),
              "without_comparable_prototype": sorted(imports - prototypes.keys()), "unexported": missing,
              "errors": errors, "pass": not errors}
    args.output.write_text(json.dumps(result, indent=2) + "\n")
    print(json.dumps({"layouts": len(layouts), "prototypes": len(prototypes), "imports": len(imports),
                      "errors": errors, "pass": not errors}))
    if errors:
        raise SystemExit(1)


if __name__ == "__main__":
    main()
