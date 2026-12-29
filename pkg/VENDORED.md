# Vendored Blood Code and Assets in Explorer

Upstream reference: [anomalyco/blood, tag v0.0.26](https://github.com/anomalyco/blood/tree/v0.0.26).
The [Anomaly MIT license](LICENSE) accompanies the vendored copies, and the workspace pins
that compiler version.

## Windowing and ABI (`pkg/ui`, `pkg/abi`)

`pkg/ui` and `pkg/abi` are vendored locally from Blood 0.0.26 because the Linux window C
sources share headers across subdirectories. Upstream test suites and unused packages
(`android`, `app`, `desktop`, `examples`, `inbox`, `terminal`, `web`) were omitted, and
test targets plus `verify` dependencies were stripped from the manifests.

`gpu`, `motion`, and `color` (required by `ui`) are not vendored: they are declared with
`source: .Blood` alongside `image`, `syntax`, and `svg`, pinned to the same tag in
[package.lock](../package.lock).

| Files in `pkg/ui` | Local change |
|---|---|
| `linux/wayland_linux.c`, `linux/x11_linux.c`, `ui_host_abi.h` | Back and forward mouse side buttons on Wayland and X11. |
| `slab/field.blood`, `field/field.blood`, `field/input.blood`, `view.blood` | Text field selection uses the caret color; narrow `TextField.secret` mode masks password input as bullets (word navigation/deletion intentionally operates on the uniform bullet mask without exposing secret word boundaries) and disables clipboard copy/cut, undo retention, and IME preedit. |
| `linux/wgpu_linux.c` | Vulkan-only initialization, deferred creation of unused pipelines at startup, and room for 1024 images at once for grid thumbnails. |
| `linux/shell_linux.c`, `linux/ui_linux.h`, `linux/wgpu_linux.c` | The first window starts building its renderer on a worker while the shell connects to the display. The opening thread joins the worker before using the renderer or when opening fails. |
| `linux/desktop_linux.h`, `linux/shell_linux.h`, `linux/wayland_linux.c`, `linux/wayland_stubs.c` | Window icon, KDE titlebar colors (including live theme switching), and Wayland file clipboard supporting URI lists, GNOME format, and KDE cut markers. |
| `linux/chain_linux.h`, `linux/text_linux.c`, `linux/wgpu_linux.c`, `linux/ui_linux.h`, `package.blood` | On-demand Fontconfig initialization for fallback fonts, HarfBuzz shaping for measurement and drawing, FriBidi RTL ordering for Arabic/Hebrew, and ignoring explicit bidi override/isolate controls in filenames. |
| `README.md` | How to build wgpu-native with small GPU allocations (`tools/wgpu.sh`). |

The text patch uses Blood 0.0.26’s Fontconfig lookup and line metrics. The file clipboard
uses its Wayland data-source queue alongside the native text clipboard.

When upgrading Blood, replace the vendored `pkg/ui` and `pkg/abi` sources from the new tag,
reapply the local patches above, and run `blood pkg update` to refresh `package.lock`.
Afterwards, verify text fields, long names, mouse buttons, and Dolphin clipboard exchange
using the scripts in the [testing guide](../tools/tests/README.md).

## Native codecs

Earlier prototypes included a patched copy of Blood's DEFLATE encoder in `pkg/deflate`.
That copy was removed and replaced by [app/codec_linux.c](../app/codec_linux.c), which
links directly against system libraries (`libdeflate`, `zlib`/`zlib-ng`, `libzstd`, and
`liblzma`) for parallel SIMD compression/decompression and hardware CRC-32.

## Typography and icons

Regular and bold faces of [OpenMono Kinky](https://github.com/anomalyco/openmono) are
built with [tools/fonts.py](../tools/fonts.py), preserving Latin characters and accents
while stripping programming ligatures so every character in a filename stays unambiguous.
See [OpenMono-OFL.txt](../app/assets/OpenMono-OFL.txt) for the font license.
[tools/icons.py](../tools/icons.py) generates the dot-matrix icon font inspired by Blood's
website, and [tools/appicon.py](../tools/appicon.py) generates the application icon.
