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
