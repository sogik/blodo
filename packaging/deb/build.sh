#!/usr/bin/env bash
# Build the Debian/Ubuntu .deb from an AppImage release.
# Usage: build.sh <AppImage> <version> [output.deb]
# Run on a Debian-based machine matching the AppImage architecture.
set -eu
AI=$(realpath "${1:?appimage path}")
V=${2:?version}
OUT=$(realpath -m "${3:-blodo_${V}_$(dpkg --print-architecture).deb}")
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
cd "$TMP"
chmod +x "$AI"
"$AI" --appimage-extract >/dev/null

R=root
mkdir -p "$R"/usr/bin "$R"/usr/lib/blodo/{bin,lib,share} "$R"/usr/share/applications "$R"/DEBIAN
cp -a squashfs-root/usr/bin/blodo "$R"/usr/lib/blodo/bin/
cp -a squashfs-root/usr/lib/. "$R"/usr/lib/blodo/lib/
cp -a squashfs-root/usr/share/blodo squashfs-root/usr/share/icons \
      squashfs-root/usr/share/licenses "$R"/usr/share/
ln -s /usr/share/blodo "$R/usr/lib/blodo/share/blodo"
ln -s /usr/lib/blodo/bin/blodo "$R/usr/bin/blodo"
grep -v X-AppImage squashfs-root/blodo.desktop > "$R"/usr/share/applications/blodo.desktop

cat > "$R"/DEBIAN/control <<EOF
Package: blodo
Version: $V
Section: utils
Priority: optional
Architecture: $(dpkg --print-architecture)
Depends: fontconfig, libfreetype6, libfribidi0, libgcc-s1, libharfbuzz0b, libwayland-client0, libxcb1, hicolor-icon-theme, libvulkan1, xkb-data
Maintainer: sogik <itssogik@gmail.com>
Description: Look at your files, find them and move them around
  Blodo is a keyboard-driven file manager for Linux: tabs, split panes,
  previews, bulk rename, and search that keeps running in the background.
EOF

dpkg-deb -b "$R" "$OUT"
echo "built: $OUT"