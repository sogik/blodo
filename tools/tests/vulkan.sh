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

# A rejected shader used to leave a blank window even with a successful exit.
# Set VK_ICD_FILENAMES to the Mesa 22.3.6 Lavapipe ICD to exercise the fallback.
timeout 20 "$app" --frames 2 2>&1 | tee "$tmp/log"
if grep -Eq 'Validation Error|Shader validation error' "$tmp/log"; then
    echo "Vulkan rejected the UI shader or pipeline." >&2
    exit 1
fi

# Keep the display diagnostic when there is genuinely no display configured.
status=0
env -u DISPLAY timeout 20 "$app" --frames 2 >"$tmp/log" 2>&1 || status=$?
test "$status" = 2
grep -Fq 'no Wayland' "$tmp/log"
