#!/usr/bin/env python3
"""Check the NAT module's accessed layouts and prototypes against live BTF."""
import argparse
import importlib.util
import json
from pathlib import Path
import sys
from elftools.elf.elffile import ELFFile

sys.dont_write_bytecode = True


def dwarf_signature(die):
    if die is None:
        return ["void"]
    tag = die.tag
    if tag in ("DW_TAG_typedef", "DW_TAG_const_type", "DW_TAG_volatile_type",
               "DW_TAG_restrict_type", "DW_TAG_atomic_type"):
        return dwarf_signature(die.get_DIE_from_attribute("DW_AT_type"))
    if tag == "DW_TAG_pointer_type":
        target = die.get_DIE_from_attribute("DW_AT_type") if "DW_AT_type" in die.attributes else None
        return ["ptr", dwarf_signature(target)]
    if tag == "DW_TAG_subroutine_type":
        target = die.get_DIE_from_attribute("DW_AT_type") if "DW_AT_type" in die.attributes else None
        return ["func", dwarf_signature(target),
                [dwarf_signature(arg.get_DIE_from_attribute("DW_AT_type"))
                 for arg in die.iter_children() if arg.tag == "DW_TAG_formal_parameter"]]
    if tag == "DW_TAG_base_type":
        encoding = die.attributes["DW_AT_encoding"].value
        return ["int", die.attributes["DW_AT_byte_size"].value,
                encoding in (5, 6), encoding == 2]
    if tag in ("DW_TAG_structure_type", "DW_TAG_union_type"):
        name = die.attributes.get("DW_AT_name")
        return ["aggregate", name.value.decode() if name else ""]
    raise ValueError("Unhandled prototype type: " + tag)


def normalize_btf(value):
    if value[0] == "int":
        encoding = value[2] >> 24
        return ["int", value[1], bool(encoding & 1), bool(encoding & 4)]
    if value[0] == "ptr":
        return ["ptr", normalize_btf(value[1])]
    if value[0] == "func":
        return ["func", normalize_btf(value[1]),
                [normalize_btf(arg) for arg in value[2]]]
    if value[0] == 0:
        return ["void"]
    return value


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--module-btf", type=Path, required=True)
    parser.add_argument("--module-elf", type=Path, required=True)
    parser.add_argument("--device-btf", type=Path, required=True)
    parser.add_argument("--parser", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    spec = importlib.util.spec_from_file_location("ds_btf", args.parser)
    helper = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(helper)
    build = helper.BTF(args.module_btf)
    device = helper.BTF(args.device_btf)
    build_types, device_types = build.aggregates(), device.aggregates()
    checks, errors = {}, []
    for name in ("nf_hook_ops", "pernet_operations", "xt_table", "ip6t_replace",
                 "net_generic"):
        actual, expected = build_types.get(name), device_types.get(name)
        checks[name] = {"build": actual, "device": expected,
                        "match": actual is not None and actual == expected}
        if not checks[name]["match"]:
            errors.append(name)
    for name, member in (("net", "gen"),):
        actual = build_types.get(name, (None, {}))[1].get(member)
        expected = device_types.get(name, (None, {}))[1].get(member)
        key = name + "." + member
        checks[key] = {"build": actual, "device": expected,
                       "match": actual is not None and actual == expected}
        if not checks[key]["match"]:
            errors.append(key)
    variables = {}
    with args.module_elf.open("rb") as stream:
        dwarf = ELFFile(stream).get_dwarf_info()
        for cu in dwarf.iter_CUs():
            for die in cu.iter_DIEs():
                attr = die.attributes.get("DW_AT_name")
                if die.tag == "DW_TAG_variable" and attr and attr.value.startswith(b"ds_") and "DW_AT_type" in die.attributes:
                    variables[attr.value.decode()] = dwarf_signature(die.get_DIE_from_attribute("DW_AT_type"))
    prototypes = {}
    for name in ("ip6t_do_table", "ip6t_alloc_initial_table", "ip6t_register_table",
                 "ip6t_unregister_table_exit", "xt_find_table", "xt_register_template",
                 "xt_unregister_template", "nf_nat_ipv6_register_fn",
                 "nf_nat_ipv6_unregister_fn"):
        # Static typeof pointers retain each function's exact C prototype.
        actual = variables.get("ds_" + name)
        if actual and actual[0] == "ptr":
            actual = actual[1]
        expected = normalize_btf(device.functions()[name]) if name in device.functions() else None
        prototypes[name] = {"build": actual, "device": expected,
                            "match": actual is not None and actual == expected}
        if not prototypes[name]["match"]:
            errors.append(name)
    result = {"checks": checks, "prototypes": prototypes,
              "errors": errors, "pass": not errors}
    args.output.write_text(json.dumps(result, indent=2) + "\n")
    print(json.dumps({"layout_checks": len(checks), "prototypes": len(prototypes),
                      "errors": errors, "pass": not errors}))
    if errors:
        raise SystemExit(1)


if __name__ == "__main__":
    main()
