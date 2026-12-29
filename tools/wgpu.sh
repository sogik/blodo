#!/usr/bin/env bash
# Builds wgpu-native from source and installs it like the official release zip
# (include/webgpu, lib, wgpu-native-meta), by default in ~/.local/wgpu-native.
# The one change is the memory hint, so that the first GPU blocks are 8 MiB and
# 4 MiB instead of 128 MiB and 64 MiB (see pkg/ui/README.md).
# Usage: tools/wgpu.sh [--prefix DIR]
# Rust is only needed to build: without it on the machine, a minimal toolchain
# goes into the cache directory, next to the sources and the build.
set -euo pipefail

version=29.0.1.1
tag="v$version"
# The commits, not the tag, so that the same source is built every time.
commit=6aed50955d934ac36049ba8d002034841633ae02
headers_commit=673658bc2bd70ec39fc55ebe6bb0173cf6d0a603

prefix="$HOME/.local/wgpu-native"
while [ $# -gt 0 ]; do
    case "$1" in
        --prefix)
            [ $# -ge 2 ] || { echo "Missing value for --prefix" >&2; exit 2; }
            prefix="$2"
            shift 2
            ;;
        -h|--help)
            echo "Usage: $0 [--prefix DIR]"
            exit 0
            ;;
        *)
            echo "Unknown option: $1" >&2
            exit 2
            ;;
    esac
done

case "$(uname -m)" in
    x86_64|aarch64|arm64) ;;
    *) echo "There is no wgpu-native build for $(uname -m)" >&2; exit 1 ;;
esac

for tool in curl tar sha256sum; do
    command -v "$tool" >/dev/null 2>&1 || { echo "$tool is missing" >&2; exit 1; }
done

cache="${WGPU_NATIVE_CACHE:-${XDG_CACHE_HOME:-$HOME/.cache}/wgpu-native-build}"
src="$cache/src/wgpu-native-$commit"
dist="$cache/dist/$(uname -m)/$tag"
# Built again when this file changes.
sum="$(sha256sum "$0" | cut -d' ' -f1)"

fresh=0
if [ -f "$dist/stamp" ] && [ "$(cat "$dist/stamp")" = "$sum" ] && [ -f "$dist/lib/libwgpu_native.so" ]; then
    echo "wgpu-native $tag: already built"
else
    fresh=1
fi

if [ "$fresh" -eq 1 ]; then
    rm -rf "$dist"
    mkdir -p "$dist/lib" "$dist/include/webgpu" "$dist/wgpu-native-meta" "$cache/src"

    echo "wgpu-native $tag: unpacking $commit"
    [ -f "$cache/src/wgpu-native.tar.gz" ] || curl -fsSL --retry 3 \
        -o "$cache/src/wgpu-native.tar.gz" "https://github.com/gfx-rs/wgpu-native/archive/$commit.tar.gz"
    [ -f "$cache/src/webgpu-headers.tar.gz" ] || curl -fsSL --retry 3 \
        -o "$cache/src/webgpu-headers.tar.gz" "https://github.com/webgpu-native/webgpu-headers/archive/$headers_commit.tar.gz"
    # Unpacked fresh every time, so that the change below is applied to untouched sources.
    rm -rf "$src"
    mkdir -p "$src/ffi/webgpu-headers"
    tar -xzf "$cache/src/wgpu-native.tar.gz" -C "$src" --strip-components 1
    tar -xzf "$cache/src/webgpu-headers.tar.gz" -C "$src/ffi/webgpu-headers" --strip-components 1

    # One change, and it has to be there exactly once.
    conv="$src/src/conv.rs"
    count="$(grep -c 'memory_hints: Default::default(),' "$conv" || true)"
    if [ "$count" != 1 ]; then
        echo "$tag: expected one 'memory_hints: Default::default(),' in src/conv.rs, found ${count:-0}" >&2
        exit 1
    fi
    sed -i 's/memory_hints: Default::default(),/memory_hints: wgt::MemoryHints::MemoryUsage,/' "$conv"
    if [ "$(grep -c 'memory_hints: wgt::MemoryHints::MemoryUsage,' "$conv" || true)" != 1 ]; then
        echo "$tag: the memory hint was not replaced" >&2
        exit 1
    fi

    # Rust, in the cache when the machine has none.
    if ! command -v cargo >/dev/null 2>&1; then
        rust="$cache/rust"
        if [ ! -x "$rust/cargo/bin/cargo" ]; then
            echo "No Rust: installing a minimal toolchain in $rust"
            case "$(uname -m)" in
                x86_64) host=x86_64-unknown-linux-gnu ;;
                *) host=aarch64-unknown-linux-gnu ;;
            esac
            mkdir -p "$rust"
            curl -fsSL --retry 3 -o "$cache/rustup-init-$host" \
                "https://static.rust-lang.org/rustup/dist/$host/rustup-init"
            chmod +x "$cache/rustup-init-$host"
            RUSTUP_HOME="$rust/rustup" CARGO_HOME="$rust/cargo" \
                "$cache/rustup-init-$host" -y --no-modify-path --profile minimal
        fi
        export RUSTUP_HOME="$rust/rustup" CARGO_HOME="$rust/cargo"
        export PATH="$rust/cargo/bin:$PATH"
    fi
    if [ -z "${LIBCLANG_PATH:-}" ]; then
        for dir in /usr/lib /usr/lib/llvm-19/lib /usr/lib/llvm-18/lib /usr/lib/llvm-17/lib \
                   /usr/lib/llvm-16/lib /usr/lib64 /usr/local/lib; do
            if compgen -G "$dir/libclang.so*" >/dev/null 2>&1; then
                export LIBCLANG_PATH="$dir"
                break
            fi
        done
    fi
    if [ -z "${LIBCLANG_PATH:-}" ]; then
        echo "libclang is missing: bindgen needs it to read ffi/webgpu.h" >&2
        exit 1
    fi

    # Vulkan and WGSL are all Blodo asks for (pkg/ui/linux/wgpu_linux.c).
    # Full LTO, one codegen unit and stripped: small, and no slower.
    # Rust links with `cc`, which a small image may not have: clang links just as well.
    for c in cc clang clang-19 clang-18 clang-17 gcc; do
        command -v "$c" >/dev/null 2>&1 || continue
        export CC="$c"
        export RUSTFLAGS="${RUSTFLAGS:+$RUSTFLAGS }-C linker=$c"
        break
    done
    (
        cd "$src"
        CARGO_TARGET_DIR="$cache/target" \
        CARGO_PROFILE_RELEASE_LTO=fat \
        CARGO_PROFILE_RELEASE_CODEGEN_UNITS=1 \
        CARGO_PROFILE_RELEASE_STRIP=symbols \
            cargo build --release --locked --no-default-features --features vulkan,wgsl
    )

    install -m644 "$src/ffi/webgpu-headers/webgpu.h" "$src/ffi/wgpu.h" "$dist/include/webgpu/"
    install -m644 "$src/ffi/webgpu-headers/webgpu.yml" "$dist/wgpu-native-meta/"
    install -m644 "$src"/LICENSE.* "$dist/wgpu-native-meta/"
    echo "$tag" > "$dist/wgpu-native-meta/wgpu-native-git-tag"
    install -m755 "$cache/target/release/libwgpu_native.so" "$dist/lib/"
    install -m644 "$cache/target/release/libwgpu_native.a" "$dist/lib/"
    echo "$sum" > "$dist/stamp"
fi

mkdir -p "$prefix/include/webgpu" "$prefix/lib" "$prefix/wgpu-native-meta"
cp -a "$dist/include/webgpu/." "$prefix/include/webgpu/"
cp -a "$dist/lib/." "$prefix/lib/"
cp -a "$dist/wgpu-native-meta/." "$prefix/wgpu-native-meta/"
echo "wgpu-native $tag in $prefix"
ls -lh "$prefix/lib"
