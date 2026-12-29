#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
#
# Adapted from Dere3046/_patchHarmony PR #27 (scripts/strip-ko.sh).
#
# Strip DWARF debug sections (.debug_* and their .rela.debug_*) from built
# arm64 .ko modules using --strip-debug while preserving .symtab, .strtab,
# .BTF, .modinfo, .note.gnu.build-id, and all runtime relocation sections.
#
# Usage:
#   scripts/strip-ko.sh [--debug-archive DIR] <module.ko> [module.ko ...]
#
# Options:
#   --debug-archive DIR  Save unstripped copy of each stripped .ko into DIR
#   -h, --help           Show this help

set -euo pipefail
export LC_ALL=C

usage() {
	sed -n '3,16p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
}

ARCHIVE_DIR=""
MODULES=()

while [ "$#" -gt 0 ]; do
	case "$1" in
		--debug-archive)
			[ "$#" -ge 2 ] || { echo 'strip-ko: --debug-archive requires a directory' >&2; exit 2; }
			ARCHIVE_DIR=$2
			shift 2
			;;
		--debug-archive=*)
			ARCHIVE_DIR=${1#*=}
			shift
			;;
		-h|--help)
			usage
			exit 0
			;;
		--)
			shift
			while [ "$#" -gt 0 ]; do
				MODULES+=("$1")
				shift
			done
			;;
		-*)
			echo "strip-ko: unknown option: $1" >&2
			exit 2
			;;
		*)
			MODULES+=("$1")
			shift
			;;
	esac
done

if [ "${#MODULES[@]}" -lt 1 ]; then
	usage >&2
	exit 2
fi

READELF_BIN=""
if [ -n "${READELF:-}" ]; then
	if ! command -v "$READELF" >/dev/null 2>&1; then
		echo "strip-ko: READELF='$READELF' not found" >&2
		exit 1
	fi
	READELF_BIN=$READELF
elif command -v llvm-readelf >/dev/null 2>&1; then
	READELF_BIN=llvm-readelf
elif command -v llvm-readelf-21 >/dev/null 2>&1; then
	READELF_BIN=llvm-readelf-21
elif command -v llvm-readelf-20 >/dev/null 2>&1; then
	READELF_BIN=llvm-readelf-20
elif command -v readelf >/dev/null 2>&1; then
	READELF_BIN=readelf
elif command -v aarch64-linux-gnu-readelf >/dev/null 2>&1; then
	READELF_BIN=aarch64-linux-gnu-readelf
else
	echo "strip-ko: no llvm-readelf/readelf found" >&2
	exit 1
fi

STRIP_BIN=""
resolve_strip() {
	if [ -n "$STRIP_BIN" ]; then
		return 0
	fi
	if [ -n "${LLVM_STRIP:-}" ]; then
		if ! command -v "$LLVM_STRIP" >/dev/null 2>&1; then
			echo "strip-ko: LLVM_STRIP='$LLVM_STRIP' not found" >&2
			exit 1
		fi
		STRIP_BIN=$LLVM_STRIP
	elif command -v llvm-strip >/dev/null 2>&1; then
		STRIP_BIN=llvm-strip
	elif command -v llvm-strip-21 >/dev/null 2>&1; then
		STRIP_BIN=llvm-strip-21
	elif command -v llvm-strip-20 >/dev/null 2>&1; then
		STRIP_BIN=llvm-strip-20
	elif command -v aarch64-linux-gnu-strip >/dev/null 2>&1; then
		STRIP_BIN=aarch64-linux-gnu-strip
	else
		echo "strip-ko: no llvm-strip/aarch64-linux-gnu-strip found" >&2
		exit 1
	fi
}

list_sections() {
	local ko=$1
	"$READELF_BIN" -W -S "$ko" | awk '
		/^ *\[ *[0-9]+\] / {
			sub(/^ *\[ *[0-9]+\] +/, "")
			if ($1 != "") print $1
		}
	' | sort -u
}

has_section() {
	local sec_file=$1 sec=$2
	grep -qxF -- "$sec" "$sec_file"
}

check_required_sections() {
	local ko=$1 pre_file=$2 post_file=$3
	local sec bad=0

	for sec in .symtab .strtab .modinfo; do
		if ! has_section "$post_file" "$sec"; then
			echo "ERROR: $ko: missing required section after strip: $sec" >&2
			bad=1
		fi
	done

	for sec in .BTF .note.gnu.build-id; do
		if has_section "$pre_file" "$sec" && ! has_section "$post_file" "$sec"; then
			echo "ERROR: $ko: preserved section disappeared after strip: $sec" >&2
			bad=1
		fi
	done

	if grep -qE '^\.(rela\.)?debug_' "$post_file"; then
		echo "ERROR: $ko: debug section(s) remained after strip:" >&2
		grep -E '^\.(rela\.)?debug_' "$post_file" | sed 's/^/  /' >&2
		bad=1
	fi

	local pre_rel post_rel
	pre_rel=$(grep -E '^\.rela\.' "$pre_file" | grep -vE '^\.rela\.debug_' || true)
	post_rel=$(grep -E '^\.rela\.' "$post_file" | grep -vE '^\.rela\.debug_' || true)
	if [ "$pre_rel" != "$post_rel" ]; then
		echo "ERROR: $ko: runtime relocation sections changed after strip" >&2
		diff -u <(printf '%s\n' "$pre_rel") <(printf '%s\n' "$post_rel") >&2 || true
		bad=1
	fi

	return "$bad"
}

TMP=$(mktemp -d "${TMPDIR:-/tmp}/strip-ko.XXXXXX")
trap 'rm -rf -- "$TMP"' EXIT

if [ -n "$ARCHIVE_DIR" ]; then
	mkdir -p -- "$ARCHIVE_DIR"
fi

for ko in "${MODULES[@]}"; do
	if [ ! -f "$ko" ]; then
		echo "ERROR: $ko: file not found" >&2
		exit 1
	fi

	pre_secs="$TMP/pre.secs"
	post_secs="$TMP/post.secs"
	list_sections "$ko" >"$pre_secs"

	if ! grep -qE '^\.(rela\.)?debug_' "$pre_secs"; then
		check_required_sections "$ko" "$pre_secs" "$pre_secs"
		printf 'strip-ko: %s already stripped\n' "$ko"
		continue
	fi

	if [ -n "$ARCHIVE_DIR" ]; then
		base=$(basename -- "$ko")
		cp -p -- "$ko" "$ARCHIVE_DIR/$base"
	fi

	resolve_strip
	before=$(wc -c < "$ko")
	"$STRIP_BIN" --strip-debug "$ko"
	after=$(wc -c < "$ko")

	list_sections "$ko" >"$post_secs"
	check_required_sections "$ko" "$pre_secs" "$post_secs"

	printf 'strip-ko: %s %s -> %s bytes\n' "$ko" "$before" "$after"
done
