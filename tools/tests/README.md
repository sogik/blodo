# Integration, UI, and Stress Tests

Fast unit tests live in `app/*_tests.blood` and run with `blood test`. This folder holds
the tests that need a real Wayland window, external programs, huge directories, or custom
mounts.

```sh
export PRUEBAS=/tmp/explorer-pruebas     # output directory for test binaries and screenshots
tools/tests/preparar.sh                  # builds test binaries and captures shots into $PRUEBAS/fotos
```

Scripts create temporary fixtures in `/dev/shm`, `/var/tmp/explorer-prueba`, and
`.prueba-disco` (inside the repo root, in case it is on another filesystem). Python
scripts clean up after themselves; shell scripts leave fixtures for inspection and
`limpiar.sh` removes everything. None of them touch the user's real trash.

## Window frame on Wayland

Run `python3 tools/tests/window_frame.py ./blodo` with Weston (X11 backend), Xvfb,
xdotool and Pillow. It opens a private desktop without server decorations and checks
dragging, resizing, maximizing, restoring, cancelling a close, minimizing and closing.

## Real-window tests (headless KWin Wayland)

`nest.sh` launches an isolated off-screen KWin desktop with a virtual keyboard and mouse.
Nothing reaches your real desktop session. Put `kwin_wayland` in `PATH` and install
Pillow and PyGObject for the Python interpreter running the tests. `nest_swap.py` also
requires Dolphin.

```sh
T=40 tools/tests/nest.sh tools/tests/nest_use.py
```

| Script | Coverage |
|---|---|
| `nest_use.py` | General smoke test: opening, cutting, pasting, undo, filtering, renaming |
| `nest_pack.py` | Compressing and extracting archives via keyboard and mouse |
| `nest_renombrar.py` | Bulk rename: replace, number, preview scrolling, invalid names, and Ctrl+Z undo |
| `nest_filtros.py` | Extension and type filters and selection paths in current folder and subfolders |
| `nest_teclas.py` | Opening/closing F1 shortcuts sheet, footer button, and narrow-window scrolling |
| `nest_ajustes.py` | Settings: live updates including titlebar recolor, persistence, and system theme tracking |
| `nest_ver.py [SCALE]` | Quick Look preview timing, crisp 1x/1.5x/2x image rendering, and bounded memory |
| `nest_cuadricula.py [SCALE]` | Grid view: thumbnails drawn dot for dot, keyboard and mouse, bounded memory over thousands of photos, and the view surviving a restart |
| `nest_fuera.py [SCALE]` | External previewers (PDF, video, audio covers, archives) and zero orphan processes on fast navigation/close (requires `gs`, `ffmpeg`, `7z`) |
| `nest_pestanas.py` | Tabs: shortcuts, mouse, per-tab state, switching speed on huge folders, session restore |
| `nest_paneles.py` | Two panes: opening, closing, focus with Tab and mouse, wheel under the pointer, copying and moving across, two huge folders, session restore |
| `nest_favoritos.py` | Sidebar favorites: add, open, remove, multi-window concurrency, and sidebar scrolling |
| `nest_find.py DIR` | Recursive subfolder search |
| `nest_muchas.py N` | Visiting N folders without leaking file descriptors, inotify watches, or memory |
| `nest_big.py DIR` | Huge directory: scrolling, sorting, filtering, memory, and idle CPU |
| `nest_seleccion.py N` | Selecting N files at once: copy, cut, trash, undo, timing, and memory |
| `nest_alfabetos.py` | Multi-script and emoji filenames: saves `alfabetos.png` and `alfabetos-campo.png` for inspection |
| `nest_job.py DIR`, `nest_jobs.py DIR` | Long copies, cancellation, and concurrent short jobs |
| `nest_swap.py` | Two-way copy/paste interop with Dolphin |
| `nest_size.py DIR` | Window resizing, maximize, and minimum size |
| `nest_start.py` | Startup latency measurement |
| `nest_mudo.py` | Unresponsive network mount (run via `mudo.sh`) |

## Disk and archive tests

These drive `$PRUEBAS/bin/optest` headlessly without opening a window.

| Script | Coverage |
|---|---|
| `comprimir.py`, `extraer.py` | Interoperability with external archive tools in both directions |
| `rincones_comprimir.py`, `rincones_extraer.py`, `limites_extraer.py` | Edge cases, huge files, corruption, and path-traversal traps |
| `malos.py` | Thousands of randomly fuzzed corrupt archives |
| `notas_tar.py` | Out-of-range PAX/tar metadata values |
| `extraer_medir.py`, `copias.py`, `grande.py`, `seleccion.py`, `vaciar.py` | Benchmarks against standard Linux CLI tools |
| `papeleras.sh`, `papelera_kde.sh` | Freedesktop Trash interop with KDE and GNOME |
| `discos.sh`, `montado.sh` | Full disks, permission errors, and nested mount points |

Shell scripts require isolated namespaces or a private D-Bus session:

```sh
unshare -Urm --propagation private sh tools/tests/discos.sh       # and montado.sh
dbus-run-session --config-file=tools/tests/bus.conf -- sh tools/tests/papeleras.sh   # and papelera_kde.sh
```

## Startup and thumbnail timings

Run `xvfb-run -a tools/tests/trace.sh ./blodo` with a working Vulkan driver to check
both tracing and the default quiet mode. For timings on a desktop, open a local folder
with `EXPLORER_TRACE=1 ./blodo /path/to/folder`, switch to the grid and scroll through
images and videos. Compare interleaved runs on the same machine and display server.

Preparation runs from entry to the window call. Window opening **includes** the time
waiting for the GPU thread. The first frame includes both phases, fonts and drawing.
Thumbnail request times cover the worker batch, including I/O, decoding and any
cancellation or fallback scheduling. Workers overlap. Uploads count actual attempts
per frame and measure CPU time handing them to the GPU, not GPU completion.

## Shared folder workload and Windows x64

With the compiler and `BLOOD_CC` set as for a Linux build, run from the project root:

```sh
blood profile explorer.browse.main --alloc --save /tmp/blodo-browse.json
# After a change, on the same machine
blood profile explorer.browse.main --alloc --compare /tmp/blodo-browse.json
python3 tools/tests/windows.py
```

The PGO build also runs this 100,000-entry in-memory workload. It checks natural
ordering, folders first, hidden files, accent folding and reverse filtering. It
measures CPU work independently of disk access and window startup.

The Python check cross-compiles the app, file-operation driver, shared folder workload
and experimental Windows entrypoint to Windows x64 LLVM IR. It compares their combined app-level FFI imports with
`windows-imports.txt`. Remove entries as their last use disappears. The list includes
Linux desktop calls that currently resolve to no-ops, and excludes Blood runtime and
UI internals. It is not a linker report. The folder workload and the Windows entrypoint must use none of these imports.
The Windows job uses an x64 Visual Studio developer shell with Clang and the
Windows SDK. Blood 0.0.30 checks the workspace, builds and runs the shared
workload, and runs the platform-independent `app/*_tests.blood` suites that do
not assert POSIX `/` path separators (`format`, `grid`, `launch`, `theme`, and
headless `pkg/ui` `view` tests, plus `win_tests`).

### Experimental Windows M1 window

`app/win.blood` (`explorer.win.main`) is a read-only native Windows entrypoint. It
uses Blodo's real state, drawing and messages (`explorer.App`, `explorer.draw`,
`explorer.Msg`) over `pkg/ui`'s vendored `pkg/ui/win/*.c` Direct3D 12 backend, and
only the portable services (`std.sys.Fs`, `Env`, `Process`, `Clock`, `Stdio` and
`ui.WindowHost`). It never uses the Linux desktop services, the fontconfig
`Fonts` service or the app's Linux FFI, so the cross-emit check reports 0 app
imports for it. Folders are read synchronously with `std.sys.Fs.list`/`stat`, the
first listing is loaded before the first frame, and copy/move/job wants are
refused with a read-only notice. Fonts come from `assets/` beside the program (or
`app/assets`, `../share/blodo`, `../share/explorer`, and the working directory);
when they are missing it warns on stderr and keeps the system fallback fonts.
`app/win_tests.blood` covers the portable pieces on both hosts with `MemFs`: CLI
argument filtering, folder reading and ordering, answered wants, side-bar places
and drives, and font folder discovery.

The Windows job also compiles and runs the vendored native Windows UI smoke suites
(`pkg/ui/win/smoke_uia_win.c`, `smoke_win.c`, and `smoke_shell_win.c`) with Clang under
WARP to verify DirectWrite optical sizing/fallback/ClearType, fractional DPI snapping
(1.25x/1.5x) and multi-monitor DPI math, `blood_ui_set_ui_scale`, `WM_DPICHANGED`,
Win32/DComp window lifecycle, and UIA change events on every run.

The Windows job builds `blodo-win.exe`, stages it with the fonts and a short
README into `dist/blodo-win`, and renders a real Direct3D 12 WARP frame with
`BLOOD_UI_FORCE_WARP=1 blodo-win.exe --headless-render dist/blodo-warp.png
--frames 3`, then checks the PNG magic and size. Both are uploaded as the
`blodo-windows-x64-experimental` bundle and the `blodo-windows-warp-preview`
image. The main loop must never call `sh.post_event`: the Windows shell clears its
`--frames` bound there and the render would not stop. The full app still needs
native filesystem, path handling, desktop, network and codec support before it
can run on Windows.
