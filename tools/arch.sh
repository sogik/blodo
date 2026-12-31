#!/usr/bin/env bash
# Packs ./blodo as blodo-<version>-1-<arch>.pkg.tar.zst: what pacman installs, on Arch Linux and on
# the systems of its family (CachyOS, EndeavourOS, Manjaro).
# Usage: tools/arch.sh [VERSION]
# Meant for the release workflow, on Debian 12. A package is a tar with a .PKGINFO in it, so no tool
# of Arch is needed to make one, only bsdtar (libarchive-tools) and zstd.
set -euo pipefail

root="$(cd "$(dirname "$0")/.." && pwd)"
case "${1:-}" in
    -h|--help) echo "Usage: $0 [VERSION]"; exit 0 ;;
esac
# In pacman's way: no hyphen in it, and only letters, digits, dots, plus, and underscores.
given="${1:-dev}"
# Pacman sorts 1.0rc1 before 1.0, but 1.0_rc1 after it.
version="$(printf '%s' "${given#v}" | sed -E 's/^([0-9]+(\.[0-9]+)*)-([[:alpha:]])/\1\3/; s/[^A-Za-z0-9.+_]/_/g')"
version="${version:-dev}"
arch="$(uname -m)"
out="$root/blodo-$version-1-$arch.pkg.tar.zst"

[ -x "$root/blodo" ] || { echo "There is no ./blodo yet. Build it with tools/build.sh" >&2; exit 1; }

tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
files="$tmp/files"

# Where Arch puts things. Only what the repositories do not have goes in: the one library that is
# built here (tools/wgpu.sh). glibc, libxkbcommon, and the rest are packages of their own, asked for
# as depend below, and their licences come with them.
install -Dm755 "$root/blodo" "$files/usr/bin/blodo"
install -Dm644 -t "$files/usr/share/blodo" "$root"/app/assets/*
install -Dm644 "$root/design/blodo-brisa.svg" "$files/usr/share/icons/hicolor/scalable/apps/blodo.svg"
install -Dm644 "$root/tools/blodo.desktop" "$files/usr/share/applications/blodo.desktop"
install -Dm644 "$root/LICENSE" "$files/usr/share/licenses/blodo/LICENSE"
install -Dm644 "$root/pkg/LICENSE" "$files/usr/share/licenses/blodo/blood/LICENSE"
wgpu="$(ldd "$root/blodo" | awk '$1 == "libwgpu_native.so" { print $3 }')"
install -Dm755 "$wgpu" "$files/usr/lib/blodo/libwgpu_native.so"
install -Dm644 -t "$files/usr/share/licenses/blodo/wgpu-native" "${wgpu%/*}"/../wgpu-native-meta/LICENSE.*

# Its own library is found from where the package puts it, in /usr/lib/blodo: the paths of this
# machine are no good in a package.
# shellcheck disable=SC2016
patchelf --set-rpath '$ORIGIN/../lib/blodo' "$files/usr/bin/blodo"
# As makepkg does with all it packs.
strip --strip-unneeded "$files/usr/bin/blodo" "$files/usr/lib/blodo/libwgpu_native.so"

# The descriptions of the optional ones are those of the README, of what needs other programs.
cat > "$tmp/.PKGINFO" <<EOF
# Written by tools/arch.sh, without makepkg.
pkgname = blodo
pkgbase = blodo
xdata = pkgtype=pkg
pkgver = $version-1
pkgdesc = A fast file manager for Linux
url = https://github.com/sogik/blodo
builddate = $(date +%s)
packager = sogik <55917460+sogik@users.noreply.github.com>
size = $(( $(du -sk "$files" | cut -f1) * 1024 ))
arch = $arch
license = MIT
depend = glibc
depend = gcc-libs
depend = fontconfig
depend = freetype2
depend = fribidi
depend = harfbuzz
depend = libdeflate
depend = libxcb
depend = libxkbcommon
depend = vulkan-icd-loader
depend = wayland
depend = xz
depend = zlib
depend = zstd
optdepend = vulkan-driver: required to open a window, choose the driver for your GPU or vulkan-swrast for software rendering
optdepend = xdg-utils: open a file with the program of the desktop
optdepend = ffmpeg: pictures of videos and of song covers
optdepend = poppler: look at PDFs
optdepend = libarchive: make and open other kinds of archive, with bsdtar
optdepend = 7zip: 7z archives
optdepend = lz4: lz4 archives
EOF

# What is inside, with its sums, which pacman keeps to check the files against later (pacman -Qkk).
( cd "$files" && find . -mindepth 1 -printf '%P\0' | LC_ALL=C sort -z |
    bsdtar --uid 0 --gid 0 -cnz --format=mtree -f "$tmp/.MTREE" \
        --options='!all,use-set,type,uid,gid,mode,time,size,md5,sha256,link' --null -T - )

# The metadata first, and every file as root's, as makepkg leaves them. -19 because the download is
# what a package may be short of, not the processor of this machine.
( cd "$tmp" && bsdtar --no-fflags --no-xattrs --uid 0 --gid 0 --uname root --gname root \
    -cf - .PKGINFO .MTREE -C "$files" usr | zstd -q -c -T0 -19 > "$out" )
chmod 644 "$out"
ls -lh "$out"
