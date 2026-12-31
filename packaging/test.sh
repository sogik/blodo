#!/usr/bin/env bash
set -euo pipefail
root=$(realpath "$(dirname "$0")")
export GITHUB_EVENT_NAME=push
[[ $(GITHUB_REF_NAME=v0.4.0 bash "$root/version.sh") == 0.4.0 ]]
[[ $(GITHUB_REF_NAME=v0.4.0-rc.1 bash "$root/version.sh") == 0.4.0~rc.1 ]]
if GITHUB_REF_NAME=82/merge bash "$root/version.sh" 2>/dev/null; then exit 1; fi
[[ $(GITHUB_EVENT_NAME=pull_request GITHUB_RUN_NUMBER=82 GITHUB_REF_NAME=82/merge bash "$root/version.sh") == 0.0.0~pr82 ]]
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cd "$tmp"
cp "$root/aur/PKGBUILD" .
printf '%064d  %s\n' 1 Blodo-x86_64.AppImage 2 Blodo-aarch64.AppImage \
    3 blodo-0.4.0-1-x86_64.pkg.tar.zst 4 blodo-0.4.0-1.fc44.aarch64.rpm > SHA256SUMS.txt
bash "$root/aur/update.sh" v0.4.0
grep -qx 'pkgver=0.4.0' PKGBUILD
for pair in x86_64:1 aarch64:2; do
    grep -Fxq "sha256sums_${pair%:*}=('$(printf '%064d' "${pair#*:}")')" PKGBUILD
done
head -1 SHA256SUMS.txt >> duplicate
cat duplicate >> SHA256SUMS.txt
if bash "$root/aur/update.sh" v0.4.0 2>/dev/null; then exit 1; fi
cp duplicate SHA256SUMS.txt
if bash "$root/aur/update.sh" v0.4.0 2>/dev/null; then exit 1; fi
