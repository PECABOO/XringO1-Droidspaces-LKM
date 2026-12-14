#!/usr/bin/env python3
"""Copy only target vermagic from a same-device reference module.

This operation does not establish compatibility; run the device BTF, kallsyms,
prototype and exported-symbol audits before using the result.
"""
import argparse
import hashlib
import json
import struct
from pathlib import Path

SUPPORTED = {
    "6.18.21-android17-5-g284297031c53-abogki553682993-4k",
    "6.18.21-android17-5-g1d099fcb35e0-abogki538445360-4k",
}
FLAGS = "SMP preempt mod_unload modversions aarch64"


def modinfo(data):
    if data[:6] != b"\x7fELF\x02\x01" or struct.unpack_from("<H", data, 18)[0] != 183:
        raise ValueError("expected ELF64 little-endian AArch64 module")
    shoff = struct.unpack_from("<Q", data, 40)[0]
    shentsize, shnum, shstrndx = struct.unpack_from("<HHH", data, 58)
    if shentsize != 64 or not 0 < shstrndx < shnum or shoff + shentsize * shnum > len(data):
        raise ValueError("invalid ELF section table")
    sections = [struct.unpack_from("<IIQQQQIIQQ", data, shoff + i * shentsize) for i in range(shnum)]
    strings_section = sections[shstrndx]
    strings = data[strings_section[4]:strings_section[4] + strings_section[5]]
    modinfo_section = None
    for index, section in enumerate(sections):
        name_offset = section[0]
        end = strings.find(b"\0", name_offset)
        if end < 0:
            raise ValueError("invalid ELF section name")
        if strings[name_offset:end] == b".modinfo":
            modinfo_section = (shoff + index * shentsize, max(section[8], 1), section[4], section[5])
            break
    if not modinfo_section:
        raise ValueError("module has no .modinfo")
    return modinfo_section


def entries(data):
    _, _, offset, size = modinfo(data)
    return [item for item in data[offset:offset + size].split(b"\0") if item]


def sha(data):
    return hashlib.sha256(data).hexdigest()


def prepare(candidate, reference, release, output):
    if release not in SUPPORTED:
        raise ValueError("release is outside the two explicit O1 kernel strings")
    source = Path(candidate).read_bytes()
    reference_data = Path(reference).read_bytes()
    old_entries, ref_entries = entries(source), entries(reference_data)
    source_names = [x for x in old_entries if x.startswith(b"name=")]
    ref_versions = [x for x in ref_entries if x.startswith(b"vermagic=")]
    if source_names != [b"name=droidspaces_ns"]:
        raise ValueError("unexpected candidate module name")
    expected_prefix = f"vermagic={release} ".encode()
    if len(ref_versions) != 1 or not ref_versions[0].startswith(expected_prefix):
        raise ValueError("reference module vermagic does not match the requested device release")
    if ref_versions[0].split(b" ", 1)[1] != FLAGS.encode():
        raise ValueError("candidate target configuration flags differ from the reference module")
    preserved = [x for x in old_entries if not x.startswith(b"vermagic=")]
    new_info = b"\0".join([*preserved, ref_versions[0]]) + b"\0"
    header, alignment, _, _ = modinfo(source)
    offset = (len(source) + alignment - 1) & ~(alignment - 1)
    result = bytearray(source)
    result.extend(bytes(offset - len(result)))
    result.extend(new_info)
    struct.pack_into("<QQ", result, header + 24, offset, len(new_info))
    destination = Path(output)
    destination.parent.mkdir(parents=True, exist_ok=True)
    destination.write_bytes(result)
    record = {
        "candidate": str(Path(candidate)),
        "reference": str(Path(reference)),
        "release": release,
        "change": "replaced only the ELF .modinfo vermagic entry",
        "candidate_sha256": sha(source),
        "reference_sha256": sha(reference_data),
        "output_sha256": sha(result),
        "output": str(destination),
    }
    destination.with_suffix(destination.suffix + ".json").write_text(json.dumps(record, indent=2) + "\n")
    print(json.dumps(record, indent=2))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("candidate", type=Path)
    parser.add_argument("reference", type=Path)
    parser.add_argument("release", choices=sorted(SUPPORTED))
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    prepare(args.candidate, args.reference, args.release, args.output)
