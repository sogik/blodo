#!/bin/sh
# Copies ./blodo to where the desktop finds it, with its entry in the applications menu.
# Usage: tools/install.sh [--remove]
# PREFIX says where. It is ~/.local unless told otherwise, so it needs no root.
set -eu

root="$(cd "$(dirname "$0")/.." && pwd)"
prefix="${PREFIX:-$HOME/.local}"
bin="$prefix/bin/blodo"
assets="$prefix/share/blodo"
icon="$prefix/share/icons/hicolor/scalable/apps/blodo.svg"
entry="$prefix/share/applications/blodo.desktop"

case "${1:-}" in
    "") ;;
    --remove)
        for f in "$root"/app/assets/*; do rm -f "$assets/${f##*/}"; done
        rm -f "$bin" "$icon" "$entry"
        [ ! -d "$assets" ] || rmdir "$assets"
        exit 0
        ;;
    *) echo "Usage: $0 [--remove]" >&2; exit 2 ;;
esac

[ -x "$root/blodo" ] || { echo "There is no ./blodo yet. Build it with tools/build.sh" >&2; exit 1; }

install -Dm755 "$root/blodo" "$bin"
mkdir -p "$assets" "${entry%/*}"
install -m644 "$root"/app/assets/* "$assets"
install -Dm644 "$root/design/blodo-brisa.svg" "$icon"
# With its whole path, because the menu may not look in ~/.local/bin.
while IFS= read -r line; do
    case "$line" in Exec=*) line="Exec=\"$bin\" %f" ;; esac
    printf '%s\n' "$line"
done < "$root/tools/blodo.desktop" > "$entry"

echo "$bin"
case ":$PATH:" in *":$prefix/bin:"*) ;; *) echo "Add $prefix/bin to PATH to run it as blodo" ;; esac
