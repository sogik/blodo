# <img src="design/brand/header.svg" alt="Blodo" width="100%">

A fast native Linux file explorer written in [Blood](https://github.com/anomalyco/blood).
It starts reading the folder while the window opens, shows names first, and prioritizes
sizes and dates for visible rows. You can keep navigating while it searches, copies,
extracts, or compresses in the background.

## Usage

From the project root, run `./blodo` to open your home folder or `./blodo ~/Downloads`
to open a specific path. If you have not built the binary yet, see [Building](#building).

Type directly in the list to filter names in the current folder. Press **Ctrl+F** to
search subfolders as well. When the current filter matches nothing, **Enter** expands
the search to subfolders. The list displays up to 10,000 results and tracks the total.
Press **Ctrl+Enter** to jump to the selected result's folder.

You can combine names with filters in the current folder or with **Ctrl+F** (both
English and Spanish keywords are supported):

| Query | Matches |
|---|---|
| `invoice ext:pdf` | PDF documents whose name contains "invoice" |
| `*.tar.gz` | Files with that full compound extension |
| `ext:jpg,png` | Images matching either extension |
| `type:folder` or `tipo:carpeta` | Folders only |
| `type:file` or `tipo:archivo` | Non-folder entries, including symlinks |

With **Ctrl+F**, `trips ext:jpg` also matches `trips/beach.JPG`. Prefix a filter token
with a backslash to search for it literally, e.g. `\ext:pdf`.

| Keys | Action |
|---|---|
| F1 | Open or close the shortcuts sheet (also under **keys** in the footer) |
| Ctrl+T, Ctrl+Tab, Ctrl+W | Open a new tab, switch to the next tab, close the current tab |
| Ctrl+Shift+T, Ctrl+9 | Reopen the last closed tab, jump to the last tab |
| Ctrl+D | Add or remove the folder from favorites |
| Alt+←, Alt+→, Alt+↑ | Back, forward, parent folder |
| Ctrl+L, Ctrl+H | Edit path, show or hide hidden files |
| Ctrl+G | Switch between the list and the [grid](#grid-view) (also under **grid** in the footer) |
| Ctrl+P, Tab | Open or close a [second pane](#two-panes), go to the other pane |
| Shift+F5, Shift+F6 | Copy or move the selection to the folder in the other pane |
| Enter, Esc | Open selection, clear filter, or cancel |
| Space | Quick Look preview of the selection when the filter is empty |
| Ctrl+Space, Shift+↑ / ↓, Ctrl+A | Toggle selection, extend selection, select all |
| Ctrl+C, Ctrl+X, Ctrl+V | Copy, cut, paste |
| Ctrl+Shift+N, F2 | New folder, rename (single item inline or bulk rename for multiple) |
| F4, F5, F10 | Open a terminal here, refresh, open context menu |
| Ctrl+Shift+E, Ctrl+E | Compress selection, extract beside archive |
| Delete, Ctrl+Z | Move to trash, undo the last reversible operation |

### Grid view

**Ctrl+G** lays the entries out side by side, with a thumbnail of each photo, drawing,
video, song cover, and PDF. The arrow keys move in both directions, and every other
shortcut works as in the list. Blodo remembers which view you left on.

Thumbnails are made for what is on screen and a little beyond, and stay in memory:
nothing is written to disk, and files on network mounts are not opened for this. Videos
and song covers need `ffmpeg`, and PDFs need `pdftoppm` and `pdfinfo` in `PATH`; without
them those files keep their icon.

### Two panes

**Ctrl+P** opens the current folder again on the right, to work on two places side by
side. Pressed again, it closes the pane that does not have the focus. **Tab** or a click
moves the focus, which the red line on a tab marks; the toolbar and the shortcuts act on
that pane. Each one has its own tabs, history, filter, and search, while the sort order,
hidden files, and grid view apply to both.

**Shift+F5** copies the selection to the folder in the other pane, and **Shift+F6** moves
it there. Both are in the context menu as well, and **Ctrl+Z** undoes them. Closing the
last tab of a pane closes the pane, and **Ctrl+Shift+T** brings its tabs back in the one
that is left. When Blodo is set to start where you left off, both panes come back.

### Bulk rename

Select two or more items and press **F2** (or choose **rename…** from the context menu)
to open the bulk rename card with a live scrollable preview. It supports three modes:

- **Replace:** replaces text across the full filename, including its extension.
- **Add:** inserts a prefix and/or suffix before the extension (preserving compound extensions like `.tar.gz`).
- **Number:** numbers items with automatic zero-padding or `#` placeholders (e.g. `trip-###`) from any starting number.

It validates collisions and invalid names before touching the disk, safely handles swaps
and chains without overwriting files, rolls back the whole batch on failure, and supports
full undo with **Ctrl+Z**.

### Trash and background jobs

In **trash**, press **Enter** to restore the selected items. If a name is already taken,
the restored copy gets a numeric suffix. Pressing **Delete** in the trash asks for
confirmation before deleting permanently (defaulting to cancel).

Undo history lasts for the session, keeping up to 100 operations (dropping older entries
earlier if they accumulate too many paths). Undoing a copy moves the copied items to
the trash.

Closing the window lets in-flight disk jobs finish. To cancel a job, click **stop** before
closing. An interrupted copy may leave a partial folder behind—check the status notice
and contents before retrying. If a network mount stops responding, the worker may wait
after the window closes.

### Archives

Select one or more items and press **Ctrl+Shift+E**. Choose ZIP, TAR.ZST, TAR.GZ, or
TAR.XZ, or end the name with `.tar` to archive without compression. When extracting,
Blodo avoids overwriting existing files and warns if only part of a damaged archive
could be recovered. Password-protected archives are not supported.

ZIP, TAR, TAR.GZ, TAR.ZST, and TAR.XZ are compressed and extracted in-process using
native libraries (`libdeflate`, `zlib`/`zlib-ng`, `libzstd`, and `liblzma`). Depending on
format and compression method, extracting other archive types (such as `.7z`, `.rar`,
`.tar.bz2`, or `.tar.lz4`) may require `7z`, `bsdtar`, `bzip2`, `gzip`, or `lz4` in
`PATH`. Blodo reports whichever tool is missing.

## Building

Tested on Linux x86-64 with glibc, KDE Plasma on Wayland, and a Vulkan-capable GPU.
Uses Linux syscalls including `statx`, `openat2`, and `renameat2`.

1. Install Blood **0.0.26**, Clang with C23 support (plus `llvm-profdata` for PGO), and
   development libraries for Wayland, xkbcommon, XCB with RandR, FreeType, HarfBuzz,
   Fontconfig, FriBidi, `libdeflate`, `zlib` (or `zlib-ng`), `libzstd`, and `liblzma`.
2. Build [wgpu-native](https://github.com/gfx-rs/wgpu-native) **29.0.1.1** into
   `~/.local/wgpu-native` with `./tools/wgpu.sh`: it reserves 60 MiB of GPU memory instead
   of 240 MiB. It needs Rust, which it installs for itself when missing. The official
   release zip, unpacked in the same place, also works if you would rather not have Rust.
   The [clang-wgpu](clang-wgpu) wrapper expects `include/webgpu/webgpu.h`,
   `include/webgpu/wgpu.h`, and `lib/libwgpu_native.so` there.
3. From the repository root, run the test suite and build the optimized binary:

```sh
export PATH="$HOME/.blood/bin:$PATH"
export BLOOD_CC="$PWD/clang-wgpu"
blood pkg fetch     # Blood stdlib packages; only needs network the first time
blood check explorer
blood test
./tools/build.sh
./blodo .
```

[tools/build.sh](tools/build.sh) builds with `BLOOD_CPU=native`, `--opt s --lto full`,
and profile-guided optimization (PGO) using an isolated temporary cache. For a faster
build without PGO, run `./tools/build.sh --no-pgo` or
`BLOOD_CPU=native blood build explorer.main --opt s --lto full -o blodo`.

`BLOOD_CPU=native` tunes code generation for the host CPU. If you relocate the binary,
copy [app/assets](app/assets) beside it as `assets` or place its contents in
`../share/blodo` relative to the executable directory. Opening files with default
applications requires `xdg-open` and `setsid`.

## Benchmarking and testing

Run `EXPLORER_TRACE=1 ./blodo .` to print timing for the first frame, initial name
listing, and full metadata arrival, followed by frame-time percentiles on exit. Keep
OS page-cache state and concurrent disk activity in mind when benchmarking.

The [testing guide](tools/tests/README.md) covers headless KWin Wayland window tests,
Dolphin clipboard interop, test mounts, and archive fuzzing.
[Vendored code and assets](pkg/VENDORED.md) documents upstream origins and local patches.
