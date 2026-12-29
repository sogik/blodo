#!/usr/bin/env bash
# Builds an optimized Blodo binary with Full-LTO and optional PGO.
# Usage: tools/build.sh [--opt s|z|3] [--no-pgo] [-o PATH]
set -euo pipefail

root="$(cd "$(dirname "$0")/.." && pwd)"
opt="s"
use_pgo=1
out="$root/blodo"

while [ $# -gt 0 ]; do
    case "$1" in
        --opt)
            [ $# -ge 2 ] || { echo "Missing value for --opt" >&2; exit 2; }
            opt="$2"
            shift 2
            ;;
        --no-pgo)
            use_pgo=0
            shift
            ;;
        -o)
            [ $# -ge 2 ] || { echo "Missing value for -o" >&2; exit 2; }
            out="$2"
            shift 2
            ;;
        -h|--help)
            echo "Usage: $0 [--opt s|z|3] [--no-pgo] [-o PATH]"
            exit 0
            ;;
        *)
            echo "Unknown option: $1" >&2
            exit 2
            ;;
    esac
done

case "$out" in
    /*) ;;
    *) out="$PWD/$out" ;;
esac

export PATH="$HOME/.blood/bin:$PATH"
# With LTO, Blood requires the C compiler wrapper name to start with clang*.
export BLOOD_CC="$root/clang-wgpu"
export BLOOD_CPU="${BLOOD_CPU:-native}"

if [ "$use_pgo" -eq 1 ] && ! command -v llvm-profdata >/dev/null 2>&1; then
    echo "warning: llvm-profdata is not installed; building with Full-LTO only" >&2
    use_pgo=0
fi

cd "$root"

# Blood stdlib packages (only requires network on first run).
blood pkg fetch

if [ "$use_pgo" -eq 0 ]; then
    blood build explorer.main --opt "$opt" --lto full -o "$out"
    ls -lh "$out"
    exit 0
fi

tmp="$(mktemp -d "${TMPDIR:-/tmp}/explorer-pgo.XXXXXX")"
trap 'rm -rf "$tmp"' EXIT

prof_dir="$tmp/prof"
mkdir -p "$prof_dir" "$tmp/bin" "$tmp/shots-out" "$tmp/home" "$tmp/work" "$tmp/trash"
ln -s "$root/app/assets" "$tmp/bin/assets"

# 1. Instrumented build in an isolated Blood DB so the normal workspace cache stays clean.
#    CI can point EXPLORER_PGO_GEN_DB at a cached directory to reuse unchanged instrumented units.
gen_db="${EXPLORER_PGO_GEN_DB:-$tmp/gen-db}"
mkdir -p "$gen_db" "$tmp/use-db"
EXPLORER_PGO_GEN=1 \
    blood build --db "$gen_db" explorer.shots.main --opt 2 -o "$tmp/bin/shots"
EXPLORER_PGO_GEN=1 \
    blood build --db "$gen_db" explorer.optest.main --opt 2 -o "$tmp/bin/optest"

# 2. Headless PGO training: real UI scenes + archive compression/extraction/copy.
python3 "$root/tools/tests/demo.py" "$tmp/home" >/dev/null
LLVM_PROFILE_FILE="$prof_dir/default_%m_%p.profraw" \
    "$tmp/bin/shots" "$tmp/shots-out" "$tmp/home" >/dev/null 2>&1

cp -a "$root/app" "$tmp/work/sample"
for ext in zip tar tar.gz tar.zst tar.xz; do
    LLVM_PROFILE_FILE="$prof_dir/default_%m_%p.profraw" \
        "$tmp/bin/optest" "$tmp/trash" pack - "$tmp/work" "train.$ext" sample >/dev/null 2>&1
    LLVM_PROFILE_FILE="$prof_dir/default_%m_%p.profraw" \
        "$tmp/bin/optest" "$tmp/trash" unpack - - "$tmp/work/train.$ext" >/dev/null 2>&1
    rm -f "$tmp/work/train.$ext"
done
mkdir -p "$tmp/work/copied"
LLVM_PROFILE_FILE="$prof_dir/default_%m_%p.profraw" \
    "$tmp/bin/optest" "$tmp/trash" copy - "$tmp/work/copied" "$tmp/work/sample" >/dev/null 2>&1

# 3. Merge profiles and run the final Full-LTO + PGO build.
llvm-profdata merge -output="$tmp/explorer.profdata" "$prof_dir"/*.profraw

EXPLORER_PGO_USE="$tmp/explorer.profdata" \
    blood build --db "$tmp/use-db" explorer.main --opt "$opt" --lto full -o "$out"

ls -lh "$out"
