#!/usr/bin/env bash
# Run with xvfb-run -a tools/tests/trace.sh [path to blodo] and a working Vulkan ICD.
set -euo pipefail
app="${1:-./blodo}"
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
export HOME="$tmp" XDG_RUNTIME_DIR="$tmp" LC_ALL=C
unset WAYLAND_DISPLAY XDG_CONFIG_HOME XDG_CACHE_HOME XDG_DATA_HOME EXPLORER_TRACE
mkdir -p "$tmp/.config/explorer" "$tmp/pictures"
printf 'view = grid\n' > "$tmp/.config/explorer/settings.conf"
cp "$(dirname "$0")/../../app/assets/icono.png" "$tmp/pictures/one.png"

timeout 30 "$app" "$tmp/pictures" --frames 2 2>&1 | tee "$tmp/quiet"
if grep -Eq 'waiting for GPU initialization|to prepare the window|to open the window|to the first frame|thumbnail (requests|uploads)' "$tmp/quiet"; then
    echo "Unexpected timings without EXPLORER_TRACE" >&2
    exit 1
fi

EXPLORER_TRACE=1 timeout 30 "$app" "$tmp/pictures" --frames 2 2>&1 | tee "$tmp/trace"
for label in 'to prepare the window' 'to open the window' 'waiting for GPU initialization' \
             'to the first frame' 'other thumbnail requests' '1 thumbnail uploads (0 failed)'; do
    grep -Fq "$label" "$tmp/trace" || { echo "Missing timing for $label" >&2; exit 1; }
done
