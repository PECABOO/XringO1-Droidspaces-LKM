#!/system/bin/sh
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
#
# multi-btf-dispatcher.sh - Fail-closed multi-BTF OTA profile dispatcher.
#
# Matches live /sys/kernel/btf/vmlinux SHA-256 against profiles/*/manifest.json
# inside a multi-BTF anti-brick package. If the device BTF does not match any
# audited profile exactly, or if uname -r or any .ko SHA-256 disagrees, it
# refuses to load 100% fail-closed with a clear diagnostic message.
#
# Strictly POSIX / Android mksh / BusyBox compatible (no bashisms, no jq,
# no python3 required on device, never executes any restart command).
#
# Exit codes:
#   0   matched and verified (dry-run/plan/load succeeded)
#   2   usage error
#   10  uname -r mismatch for matched profile
#   11  BTF missing/unreadable or no matching profile (fail-closed)
#   17  payload .ko missing, unsafe path, or SHA-256 mismatch (fail-closed)

ROOT=${DS_ROOT:-}
PKG_DIR=${MODDIR:-${0%/*}}
BTF_PATH="$ROOT/sys/kernel/btf/vmlinux"
UNAME_R=""
MODE="dry-run"
JSON_OUT=0

usage() {
    printf '%s\n' "usage: multi-btf-dispatcher.sh [--pkg-dir DIR] [--btf PATH] [--uname STR] [--mode dry-run|plan|load] [--json]" >&2
}

while [ $# -gt 0 ]; do
    case "$1" in
    --pkg-dir)
        [ $# -ge 2 ] || { usage; exit 2; }
        PKG_DIR=$2
        shift 2
        ;;
    --btf)
        [ $# -ge 2 ] || { usage; exit 2; }
        BTF_PATH=$2
        shift 2
        ;;
    --uname)
        [ $# -ge 2 ] || { usage; exit 2; }
        UNAME_R=$2
        shift 2
        ;;
    --mode)
        [ $# -ge 2 ] || { usage; exit 2; }
        MODE=$2
        shift 2
        ;;
    --json)
        JSON_OUT=1
        shift
        ;;
    -h | --help)
        usage
        exit 0
        ;;
    *)
        printf 'multi-btf-dispatcher: unknown option: %s\n' "$1" >&2
        exit 2
        ;;
    esac
done

case "$MODE" in
dry-run | plan | load) ;;
*)
    printf 'multi-btf-dispatcher: invalid mode: %s\n' "$MODE" >&2
    exit 2
    ;;
esac

if [ -z "$UNAME_R" ]; then
    UNAME_R=$(uname -r 2>/dev/null)
fi

sha256_of() {
    sha256sum "$1" 2>/dev/null | awk '{print tolower($1)}'
}

is_hex64() {
    case "$1" in
    *[!0-9a-fA-F]* | '') return 1 ;;
    esac
    [ "${#1}" -eq 64 ]
}

is_safe_name() {
    case "$1" in
    '' | /* | *..* | */* | *[!A-Za-z0-9._-]*) return 1 ;;
    esac
    return 0
}

json_esc() {
    printf '%s' "$1" | sed 's/\\/\\\\/g; s/"/\\"/g'
}

emit_fail() {
    _ef_code=$1
    _ef_reason=$2
    _ef_detail=$3
    if [ "$JSON_OUT" -eq 1 ]; then
        printf '{"verdict":"FAIL","exit_code":%s,"reason":"%s","detail":"%s","btf_sha256":"%s","uname_r":"%s"}\n' \
            "$_ef_code" "$(json_esc "$_ef_reason")" "$(json_esc "$_ef_detail")" \
            "$(json_esc "${LIVE_BTF_SHA:-}")" "$(json_esc "$UNAME_R")"
    else
        printf 'multi-btf-dispatcher: REFUSED [%s] %s\n' "$_ef_reason" "$_ef_detail" >&2
    fi
    exit "$_ef_code"
}

# Extract a top-level JSON string value for a simple key from pretty JSON.
json_get_str() {
    _jg_file=$1
    _jg_key=$2
    awk -v key="\"$_jg_key\"" '
        $1 == key ":" {
            sub(/^[^:]*:[ \t]*"/, "", $0)
            sub(/"[ \t]*,?[ \t]*$/, "", $0)
            print $0
            exit
        }
    ' "$_jg_file"
}

# Extract string items from a JSON array field ("load_order": [ ... ]).
json_get_list() {
    _jl_file=$1
    _jl_key=$2
    awk -v key="\"$_jl_key\"" '
        $1 == key ":" && $0 ~ /\[/ { in_arr = 1; next }
        in_arr && $0 ~ /\]/ { in_arr = 0; exit }
        in_arr {
            line = $0
            gsub(/^[ \t]*"/, "", line)
            gsub(/"[ \t]*,?[ \t]*$/, "", line)
            if (line != "") print line
        }
    ' "$_jl_file"
}

# Extract value for a key inside "ko_sha256s": { ... }.
json_get_ko_sha() {
    _jk_file=$1
    _jk_name=$2
    awk -v key="\"$_jk_name\"" '
        $1 == "\"ko_sha256s\"" ":" && $0 ~ /\{/ { in_map = 1; next }
        in_map && $0 ~ /\}/ { in_map = 0; exit }
        in_map && $1 == key ":" {
            sub(/^[^:]*:[ \t]*"/, "", $0)
            sub(/"[ \t]*,?[ \t]*$/, "", $0)
            print tolower($0)
            exit
        }
    ' "$_jk_file"
}

# 1. Verify BTF file exists and compute live SHA-256.
LIVE_BTF_SHA=""
if [ ! -r "$BTF_PATH" ]; then
    emit_fail 11 "BTF_UNREADABLE" "cannot read BTF file: $BTF_PATH"
fi

LIVE_BTF_SHA=$(sha256_of "$BTF_PATH")
if ! is_hex64 "$LIVE_BTF_SHA"; then
    emit_fail 11 "BTF_HASH_FAILED" "failed to compute SHA-256 for $BTF_PATH"
fi

# 2. Scan profiles/*/manifest.json for an exact 64-hex BTF SHA-256 match.
PROFILES_DIR="$PKG_DIR/profiles"
if [ ! -d "$PROFILES_DIR" ]; then
    emit_fail 11 "NO_PROFILES_DIR" "profiles directory missing: $PROFILES_DIR"
fi

MATCH_DIR=""
MATCH_MANIFEST=""
MATCH_ID=""
MATCH_COUNT=0

for _pm in "$PROFILES_DIR"/*/manifest.json; do
    [ -f "$_pm" ] || continue
    _pdir=${_pm%/manifest.json}
    _pid=${_pdir##*/}
    is_safe_name "$_pid" || continue
    _psha=$(json_get_str "$_pm" "btf_sha256" | awk '{print tolower($1)}')
    is_hex64 "$_psha" || continue
    if [ "$_psha" = "$LIVE_BTF_SHA" ]; then
        MATCH_COUNT=$((MATCH_COUNT + 1))
        MATCH_DIR=$_pdir
        MATCH_MANIFEST=$_pm
        MATCH_ID=$_pid
    fi
done

if [ "$MATCH_COUNT" -eq 0 ]; then
    emit_fail 11 "BTF_NO_MATCH" "no audited profile matches live BTF sha256=$LIVE_BTF_SHA; refusing to load"
fi
if [ "$MATCH_COUNT" -gt 1 ]; then
    emit_fail 11 "BTF_AMBIGUOUS" "multiple profiles ($MATCH_COUNT) match live BTF sha256=$LIVE_BTF_SHA; refusing to load"
fi

# 3. Verify uname -r matches profile manifest exactly.
PROF_UNAME=$(json_get_str "$MATCH_MANIFEST" "uname_r")
if [ -z "$PROF_UNAME" ] || [ "$PROF_UNAME" != "$UNAME_R" ]; then
    emit_fail 10 "UNAME_MISMATCH" "profile $MATCH_ID expects uname_r='$PROF_UNAME', got '$UNAME_R'"
fi

# 4. Verify every .ko in load_order exists inside kernel/ and passes SHA-256.
LOAD_ORDER=$(json_get_list "$MATCH_MANIFEST" "load_order")
if [ -z "$LOAD_ORDER" ]; then
    emit_fail 17 "EMPTY_LOAD_ORDER" "profile $MATCH_ID defines an empty load_order"
fi

KERNEL_DIR="$MATCH_DIR/kernel"
VERIFIED_KOS=""
KO_COUNT=0

for _ko in $LOAD_ORDER; do
    if ! is_safe_name "$_ko"; then
        emit_fail 17 "UNSAFE_KO_NAME" "profile $MATCH_ID contains unsafe payload name: $_ko"
    fi
    _ko_path="$KERNEL_DIR/$_ko"
    if [ ! -f "$_ko_path" ] || [ -L "$_ko_path" ]; then
        emit_fail 17 "KO_MISSING" "profile $MATCH_ID missing regular payload file: $_ko"
    fi
    _want_sha=$(json_get_ko_sha "$MATCH_MANIFEST" "$_ko")
    if ! is_hex64 "$_want_sha"; then
        emit_fail 17 "KO_MANIFEST_INVALID" "profile $MATCH_ID has missing/invalid sha256 for $_ko"
    fi
    _got_sha=$(sha256_of "$_ko_path")
    if [ "$_got_sha" != "$_want_sha" ]; then
        emit_fail 17 "KO_SHA_MISMATCH" "profile $MATCH_ID $_ko sha256 mismatch: have=$_got_sha want=$_want_sha"
    fi
    VERIFIED_KOS="$VERIFIED_KOS $_ko"
    KO_COUNT=$((KO_COUNT + 1))
done
VERIFIED_KOS=${VERIFIED_KOS# }

# 5. Execute requested mode.
INSMOD_BIN=${DS_INSMOD:-insmod}
if [ "$MODE" = "load" ]; then
    for _ko in $VERIFIED_KOS; do
        "$INSMOD_BIN" "$KERNEL_DIR/$_ko" || emit_fail 17 "LOAD_FAILED" "insmod failed for $_ko in profile $MATCH_ID"
    done
fi

if [ "$JSON_OUT" -eq 1 ]; then
    _kos_json=""
    for _ko in $VERIFIED_KOS; do
        if [ -n "$_kos_json" ]; then
            _kos_json="$_kos_json,"
        fi
        _kos_json="$_kos_json\"$(json_esc "$_ko")\""
    done
    printf '{"verdict":"PASS","mode":"%s","profile_id":"%s","btf_sha256":"%s","uname_r":"%s","ko_count":%s,"load_order":[%s]}\n' \
        "$MODE" "$(json_esc "$MATCH_ID")" "$LIVE_BTF_SHA" "$(json_esc "$UNAME_R")" \
        "$KO_COUNT" "$_kos_json"
else
    printf 'multi-btf-dispatcher: PASS mode=%s profile=%s uname_r=%s kos=%s\n' \
        "$MODE" "$MATCH_ID" "$UNAME_R" "$KO_COUNT"
    if [ "$MODE" = "plan" ]; then
        for _ko in $VERIFIED_KOS; do
            printf '  load %s/%s\n' "$KERNEL_DIR" "$_ko"
        done
    fi
fi
exit 0
