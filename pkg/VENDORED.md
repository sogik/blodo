# Vendored Blood Code and Assets in Explorer

Upstream reference for vendored packages: [anomalyco/blood, tag v0.0.30](https://github.com/anomalyco/blood/tree/v0.0.30).
The [Anomaly MIT license](LICENSE) accompanies the vendored copies. The workspace toolchain
and the non-vendored Blood packages pin [v0.0.30](https://github.com/anomalyco/blood/tree/v0.0.30) as well.

## Windowing and ABI (`pkg/ui`, `pkg/abi`)

`pkg/ui` and `pkg/abi` are vendored locally from Blood 0.0.30 because the Linux window C
sources share headers across subdirectories. Upstream test suites and unused packages
(`android`, `app`, `desktop`, `examples`, `inbox`, `terminal`, `web`) were omitted, and
test targets plus `verify` dependencies were stripped from the manifests.

Upstream's Wayland fractional scaling (`wp_fractional_scale_v1`, `wp_viewport`, the v6
`preferred_buffer_scale`), the BGRA8 color-emoji atlas with its `color_glyph` pipeline, and the
unified `View.editor` / `HostScroll` / `View.cursor` / `ui.kit.range_slider` APIs are kept as
0.0.30 ships them. The text patches below work beside them: a color bitmap glyph goes to the
BGRA8 atlas, and every other fallback glyph to the single-channel atlas.

`gpu`, `motion`, and `color` (required by `ui`) are not vendored: they are declared with
`source: .Blood` alongside `image`, `syntax`, and `svg`, pinned to `v0.0.30` in
[package.lock](../package.lock).

| Files in `pkg/ui` | Local change |
|---|---|
| `linux/wayland_linux.c`, `linux/x11_linux.c`, `ui_host_abi.h` | Back and forward mouse side buttons on Wayland and X11. |
| `slab/field.blood`, `field/field.blood`, `field/input.blood`, `view.blood` | Text field selection uses the caret color; narrow `TextField.secret` mode masks password input as bullets (word navigation/deletion intentionally operates on the uniform bullet mask without exposing secret word boundaries) and disables clipboard copy/cut, undo retention, and IME preedit. |
| `linux/wgpu_linux.c`, `linux/unpack.wgsl.inc` | Vulkan-only initialization, deferred creation of unused pipelines at startup, and a WGSL fallback for adapters that cannot pack `f16` instances natively. |
| `linux/shell_linux.c`, `linux/ui_linux.h`, `linux/wgpu_linux.c` | The first window starts building its renderer on a worker while the shell connects to the display. The opening thread joins the worker before using the renderer or when opening fails. |
| `linux/desktop_linux.h`, `linux/shell_linux.h`, `linux/wayland_linux.c`, `linux/wayland_stubs.c` | Window icon, KDE titlebar colors (including live theme switching), and Wayland file clipboard supporting URI lists, GNOME format, and KDE cut markers. |
| `linux/desktop_linux.h`, `linux/shell_linux.h`, `linux/wayland_linux.c`, `linux/wayland_stubs.c` | Dragging files to and from other programs on Wayland, with a data source of its own beside the clipboard's. |
| `linux/desktop_linux.h`, `linux/shell_linux.h`, `linux/wayland_linux.c`, `linux/x11_linux.c` | The file clipboard on X11 as well as Wayland: URI list, GNOME format, and KDE cut mark served from the shared staged files, with INCR for a body too big for one request. |
| `linux/shell_linux.h`, `linux/x11_linux.c` | Dragging files to and from other programs on X11 (XDND 5), both directions, with Ctrl for copy, XdndProxy, an X11 pointer grab, and INCR for long address lists. |
| `linux/window_frame.h`, `linux/wayland_linux.c`, `linux/shell_linux.h` | Client-side Wayland decorations: title bar, buttons, grips and title drawn into the window's own subsurfaces, with the surface height trimmed by the bar and `xdg_surface.set_window_geometry` enlarged by it, beside upstream's fractional-scale size math. |
| `linux/chain_linux.h`, `linux/text_linux.c`, `linux/wgpu_linux.c`, `linux/ui_linux.h`, `package.blood` | On-demand Fontconfig initialization for fallback fonts, HarfBuzz shaping for measurement and drawing, FriBidi RTL ordering for Arabic/Hebrew, and ignoring explicit bidi override/isolate controls in filenames. |
| `README.md` | How to build wgpu-native with small GPU allocations (`tools/wgpu.sh`). |

The text patch keeps Blood 0.0.30's Fontconfig lookup and line metrics, and leaves its color-emoji
work in place: emoji from a font of color bitmaps land in the BGRA8 atlas, fallback faces of other
alphabets in the single-channel one. The file clipboard
shares its staged files between the Wayland data-source queue and the X11 selection, beside the
native text clipboard.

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
