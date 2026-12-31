#!/usr/bin/env bash
# Run with xvfb-run -a tools/tests/vulkan.sh [path to blodo] and a working Vulkan ICD.
set -euo pipefail
app="${1:-./blodo}"
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
export HOME="$tmp" LC_ALL=C
unset WAYLAND_DISPLAY XDG_CONFIG_HOME XDG_CACHE_HOME XDG_DATA_HOME

# Keep the loader installed but hide every ICD, including software drivers.
status=0
VK_DRIVER_FILES="$tmp/missing.json" VK_ICD_FILENAMES="$tmp/missing.json" \
    timeout 20 "$app" --frames 2 >"$tmp/log" 2>&1 || status=$?
cat "$tmp/log"
test "$status" = 2
grep -Fq 'install a Vulkan driver' "$tmp/log"
if grep -Fq 'no Wayland' "$tmp/log"; then
    echo "The display is available. Only the Vulkan driver is missing." >&2
    exit 1
fi

# The same display must present two frames with the real driver.
timeout 20 "$app" --frames 2

# Keep the display diagnostic when there is genuinely no display configured.
status=0
env -u DISPLAY timeout 20 "$app" --frames 2 >"$tmp/log" 2>&1 || status=$?
test "$status" = 2
grep -Fq 'no Wayland' "$tmp/log"
