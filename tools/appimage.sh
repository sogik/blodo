#!/usr/bin/env bash
# Packs ./blodo as Blodo-<arch>.AppImage, a single file that runs on any Linux with glibc 2.35 or newer.
# Usage: tools/appimage.sh [VERSION]
# Meant for the release workflow, on Debian 12: what is built on a newer system does not open on an older one.
set -euo pipefail

root="$(cd "$(dirname "$0")/.." && pwd)"
version="${1:-dev}"
arch="$(uname -m)"
# wgpu-native from source (tools/wgpu.sh) asks for hypot, which glibc only has from 2.35.
oldest=2.35
out="$root/Blodo-$arch.AppImage"

# The part that mounts the file and starts what is inside.
runtime=20251108
case "$arch" in
    x86_64) sum=2fca8b443c92510f1483a883f60061ad09b46b978b2631c807cd873a47ec260d ;;
    aarch64) sum=00cbdfcf917cc6c0ff6d3347d59e0ca1f7f45a6df1a428a0d6d8a78664d87444 ;;
    *) echo "There is no AppImage for $arch" >&2; exit 1 ;;
esac

tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
curl -fsSL --retry 3 -o "$tmp/runtime" \
    "https://github.com/AppImage/type2-runtime/releases/download/$runtime/runtime-$arch"
echo "$sum  $tmp/runtime" | sha256sum -c --quiet -

app="$tmp/app"
PREFIX="$app/usr" "$root/tools/install.sh" >/dev/null
mkdir "$app/usr/lib"
# The rest is on every desktop, and the graphics driver needs the system's own.
for lib in libwgpu_native.so libxkbcommon.so.0; do
    from="$(ldd "$root/blodo" | awk -v l="$lib" '$1 == l { print $3 }')"
    install -m755 "$from" "$app/usr/lib/$lib"
    strip --strip-unneeded "$app/usr/lib/$lib"
done
# Not with LD_LIBRARY_PATH, which the programs that Blodo opens would inherit.
# shellcheck disable=SC2016
patchelf --set-rpath '$ORIGIN/../lib' "$app/usr/bin/blodo"

for f in "$app/usr/bin/blodo" "$app"/usr/lib/*; do
    needs="$(objdump -T "$f" | grep -o 'GLIBC_[0-9.]*' | sort -Vu | tail -1)"
    if [ "$(printf '%s\n' "$oldest" "${needs#GLIBC_}" | sort -V | tail -1)" != "$oldest" ]; then
        echo "${f##*/} needs glibc ${needs#GLIBC_}, newer than $oldest" >&2
        exit 1
    fi
    # DT_RELR and GLIBC_ABI_DT_RELR are not GLIBC_2.x symbols, but need glibc 2.36+.
    if readelf -dW "$f" | grep -F '(RELR)' >/dev/null \
        || readelf -VW "$f" | grep -F 'GLIBC_ABI_DT_RELR' >/dev/null; then
        echo "${f##*/} uses DT_RELR (needs glibc 2.36, newer than $oldest; build with BLOOD_NO_RELR=1)" >&2
        exit 1
    fi
done

# The licences of all that goes inside: this program, Blood's code, wgpu-native and the system's
# libraries. The font has its own next to it.
notices="$app/usr/share/licenses/blodo"
install -Dm644 "$root/LICENSE" "$notices/LICENSE"
install -Dm644 "$root/pkg/LICENSE" "$notices/blood/LICENSE"
wgpu="$(ldd "$root/blodo" | awk '$1 == "libwgpu_native.so" { print $3 }')"
mkdir "$notices/wgpu-native"
install -m644 "${wgpu%/*}"/../wgpu-native-meta/LICENSE.* "$notices/wgpu-native"
for package in libdeflate-dev zlib1g-dev libzstd-dev liblzma-dev libxcb-randr0-dev libxkbcommon0; do
    install -Dm644 "/usr/share/doc/$package/copyright" "$notices/$package/copyright"
done

rm "$app/usr/share/applications/blodo.desktop"
{ cat "$root/tools/blodo.desktop"; echo "X-AppImage-Version=$version"; } > "$app/blodo.desktop"
cp "$root/design/blodo-brisa.svg" "$app/blodo.svg"
ln -s blodo.svg "$app/.DirIcon"
ln -s usr/bin/blodo "$app/AppRun"

# Not compressed: it takes 9 MB more, and the window opens 21 ms sooner (104 instead of 125).
mksquashfs "$app" "$tmp/app.squashfs" -root-owned -noappend -comp zstd -noI -noD -noF -noX -quiet -no-progress
cat "$tmp/runtime" "$tmp/app.squashfs" > "$out"
chmod 755 "$out"
ls -lh "$out"
