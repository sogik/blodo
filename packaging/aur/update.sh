#!/usr/bin/env bash
# Run in the directory containing PKGBUILD and the release manifest.
set -euo pipefail
[[ $1 =~ ^v[0-9]+\.[0-9]+\.[0-9]+$ ]]
args=(-e "s/^pkgver=.*/pkgver=${1#v}/")
for arch in x86_64 aarch64; do
    sum=$(awk -v file="Blodo-$arch.AppImage" '$2 == file {print $1}' SHA256SUMS.txt)
    [[ $sum =~ ^[0-9a-f]{64}$ ]] || { echo "Invalid or missing checksum for $arch" >&2; exit 1; }
    args+=(-e "s/^sha256sums_$arch=.*/sha256sums_$arch=('$sum')/")
done
sed -i "${args[@]}" PKGBUILD
