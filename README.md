# <img src="design/brand/header.svg" alt="Blodo" width="100%">

<p align="center"><strong>A fast file manager for Linux, written in <a href="https://github.com/anomalyco/blood">Blood</a>.</strong></p>

<p align="center"><a href="#installation"><strong>Download</strong></a> · <a href="#performance">Performance</a> · <a href="#features">Features</a> · <a href="#usage">Usage</a> · <a href="#building">Building</a></p>

<picture>
  <source media="(prefers-color-scheme: light)" srcset="design/readme/grid-light.webp">
  <img src="design/readme/grid-dark.webp" alt="Blodo with a folder of photographs open as a grid" width="100%">
</picture>

Blodo shows the names in a folder first, and then the sizes and dates, those of the rows on
screen before the others. Searching, copying, extracting, and compressing happen in the
background, so you can keep moving around meanwhile.

## Performance

On a [GVfs SMB share with 4,853 entries](https://github.com/sogik/blodo/pull/61),
Blodo 0.2.0 read all sizes and dates in **298 ms**, down from **37.79 seconds** before
the change. These are medians of three runs on a home network with the share already
mounted. Connection time is excluded.

### Against other fast file managers

<picture>
  <source media="(max-width: 600px)" srcset="design/readme/performance-narrow.svg">
  <img src="design/readme/performance.svg" alt="Blodo 0.5.0 against five other fast file managers. Start: 86 ms, the next one 119. A folder with 100,000 files: 88 ms, the next one 129. Processor time for it: 0.09 s, the next one 0.18. Memory with it: 38 MB, the next one 50." width="100%">
</picture>

Shorter is better. These are Blodo 0.5.0 (Blood 0.0.30, PGO) and five other file managers made
to be fast, on a laptop with Omarchy. Each number is the median of several rounds, timed from
outside by looking at the window.

| | Blodo | Flea | Maia | Strata | OpenXplorer | Folio |
|---|--:|--:|--:|--:|--:|--:|
| Start: window (ms) | **65** | **65** | 75 | 120 | 240 | 202 |
| Start: names (ms) | **86** | 139 | 119 | 216 | 301 | 303 |
| Start: processor time (s) | **0.05** | 0.15 | 0.25 | 0.19 | 0.49 | 0.23 |
| Start: memory (MB) | **30** | 48 | 46 | 90 | 88 | 91 |
| 100,000 files: window (ms) | 66 | **60** | 80 | 121 | 248 | 194 |
| 100,000 files: names (ms) | **88** | 129 | 201 | 411 | 587 | 646 |
| 100,000 files: processor time (s) | **0.09** | 0.18 | 0.64 | 0.47 | 1.84 | 0.72 |
| 100,000 files: memory (MB) | **38** | 50 | 59 | 186 | 266 | 222 |
| Search among 100,000: first result (ms) | **227** | **227** | 303 | – | – | – |
| Grid of videos and photos: done (ms) | **328** | 365 | – | – | – | – |
| Grid of videos and photos: processor time (s) | **0.74** | 0.94 | – | – | – | – |
| Graphics memory (MB) | 54 | 48 | 50 | 50 | **44** | 133 |

Two in bold are a tie. With 100,000 files Flea has its window on screen 6 ms sooner, still
without the names. Blodo is not first in graphics memory either, and it uses more memory than
Flea while it makes the pictures of videos, 118 MB against 73 for a moment (down from 142 MB
before 0.5.0, settling at 39 MB once done), because `ffmpeg` makes them. In that grid Flea
shows more pictures, and smaller ones.

<details>
<summary><strong>Against the file managers of the desktops</strong></summary>

Median, on a desktop computer, with an earlier version of Blodo, from before the last round of
improvements. *Done* is when nothing in the window changes any more.

| | Blodo | Dolphin | Nautilus | Thunar | Nemo | PCManFM-Qt | COSMIC Files |
|---|--:|--:|--:|--:|--:|--:|--:|
| Start: names (ms) | **50** | 158 | 235 | 206 | 395 | 115 | 170 |
| Start: done (ms) | **50** | 534 | 335 | 327 | 474 | 339 | 179 |
| Memory after starting (MB) | 41 | 107 | 78 | **40** | 46 | 46 | 65 |
| Open 3,000 files: names (ms) | **10** | 102 | 291 | 123 | 189 | 386 | 243 |
| Open 3,000 files: done (ms) | **10** | 155 | 291 | 188 | 237 | 388 | 243 |
| Open 100,000 files: names (ms) | **55** | 1,151 | 3,709 | 2,146 | 13,272 | 8,358 | 6,887 |
| Open 100,000 files: done (ms) | **68** | 1,269 | 3,709 | 2,566 | 17,723 | 8,363 | 6,887 |
| Processor time for that (s) | **0.26** | 2.24 | 4.57 | 16.0 | 22.8 | 20.2 | 8.04 |
| Memory with them (MB) | **52** | 185 | 252 | 400 | 249 | 475 | 280 |
| End key in them (ms) | **7** | 121 | 3,695 | 238 | 226 | 16 | 385 |
| Pictures a second with the wheel | **60** | **60** | 59 | 55 | 60 | 50 | 3 |

</details>

<details>
<summary><strong>How it was measured</strong></summary>

- **Laptop:** Ryzen 5 5600H with its integrated Radeon Vega graphics, 16 GB, btrfs, Omarchy
  (Linux 7.3.11), Hyprland 0.57.2. Blodo 0.5.0 (Blood 0.0.30, PGO, patched `wgpu-native` from
  `tools/wgpu.sh`) against Flea 0.6.1, Maia 0.8.1, Strata 1.5.1, OpenXplorer 2.1.11, and
  Folio 0.8.7. 8 rounds for the start, 3 for the graphics memory, and 6 for the rest.
- **Desktop computer:** Ryzen 5 5600X, 16 GB, Radeon RX 9060 XT, NVMe disk with ext4, CachyOS,
  KWin 6.8.4. Dolphin 26.12.0, Nautilus 51.2, Thunar 4.20.11, Nemo 6.8.7, PCManFM-Qt 2.5.0, and
  COSMIC Files 1.12.0, from the packages of CachyOS (measured against an earlier version of Blodo).
- Blodo was built on each computer for its own processor. The AppImage is built for any processor
  and takes about 16 ms more to open.
- Each program runs with a home folder of its own, without network, and with the disk already
  read once. The order changes every round.
- The time is that of the first picture of the window with the names where they stay. The search
  includes 150 ms of waiting before typing, the same for all.
- On the desktop computer the folder was opened right after getting to it, so that Blodo reading
  ahead did not count.
- Every program shows files the way it comes: Blodo, Flea, and Maia as a list, Strata and Folio as
  columns. A dash is a test that was not done with that program.

</details>

Where the speed comes from:

- The folder starts being read before there is a window to show it in.
- Names come first. Sizes and dates are asked for on all the cores, those of the rows on
  screen before the others. In a folder with 10,000 files or more, the rest wait until you get
  to them.
- The pictures of videos are made eight at a time.
- Files are copied, moved, and thrown away several at a time, and copying is left to the
  kernel. On a hard disk that turns it goes one by one, which is faster there.
- The window is drawn by the graphics card, and only what is on screen.

## Features

- **Tabs and two panes**, each with its own history, bar, filter, and search.
- **Search as you type** in the folder, and in its subfolders with **Ctrl+F**.
- **Quick Look** with **Space**: photographs, drawings, PDFs, videos that play without sound,
  song covers, code, text, and what is inside a folder or an archive.
- **Grid view** with thumbnails. Hold **Ctrl** and scroll to resize them. Blodo remembers the size when you reopen it.
- **Connect to SMB, SFTP, NFS, WebDAV, and FTP servers** from the path bar.
- **A panel on the right**, with what the cursor is on: what Quick Look shows of it, and under
  it its size, its date, its pages or how long it lasts, and the folder it is in.
- **Every panel made wider or narrower**, by its line: the side bar, the pane on the left, and
  the panel on the right.
- **Dragging by the mouse** inside the window, from one pane to the other, onto a folder, or onto
  the side bar, where **Ctrl** copies instead of moving; and to and from other programs.
- **Bulk rename** with a live preview.
- **Right click** makes a file or opens a terminal in the folder.
- **Archives**: compresses to and extracts from ZIP, TAR, TAR.GZ, TAR.ZST, and TAR.XZ on
  its own.
- **Undo** for copying, moving, renaming, and throwing away.
- **Copy and paste to and from other programs**, such as Dolphin.
- **Ten languages**: English, Spanish, French, Portuguese, Italian, German, Japanese,
  Simplified Chinese, Arabic, and Catalan. It starts in the one of the desktop.
- **Dark and light themes**. It starts in the one of the desktop, and follows it when it
  changes. On Omarchy it takes the colors of the desktop too.
- **Everything from the keyboard**: the side bar with **F6**, and a palette of every command
  with **Ctrl+Shift+P**.
- **Offline**: Blodo never connects to anything on its own.

| Two panes | Quick Look | Bulk rename |
|---|---|---|
| ![Two panes, side by side](design/readme/panes.webp) | ![A photograph seen over the list](design/readme/look.webp) | ![Numbering photographs, with a preview of their names](design/readme/rename.webp) |

**What it does not do yet:** changing permissions, and choosing which program opens a file.

## Installation

Download the file for your computer from the
[latest release](https://github.com/sogik/blodo/releases/latest):

| File | For |
|---|---|
| `Blodo-x86_64.AppImage` | PCs with Intel or AMD |
| `Blodo-aarch64.AppImage` | 64-bit ARM |
| `blodo-<version>-1-x86_64.pkg.tar.zst` | Arch Linux and its family, on Intel or AMD |
| `blodo-<version>-1-aarch64.pkg.tar.zst` | Arch Linux and its family, on 64-bit ARM |
| `blodo_<version>_amd64.deb` / `arm64.deb` | Debian and Ubuntu |
| `blodo-*.x86_64.rpm` / `*.aarch64.rpm` | Fedora |

All files are listed in `SHA256SUMS.txt`; after downloading, check them with `sha256sum -c SHA256SUMS.txt`.

For a direct install, download the package for your architecture and run the matching command from the download folder. Use the exact filename you downloaded if the folder contains several versions.

- Debian and Ubuntu — `sudo apt install ./blodo_*.deb`
- Fedora — `sudo dnf install ./blodo-*.x86_64.rpm` (use `*.aarch64.rpm` on ARM64)

For an AppImage, make the file executable and open it:

```sh
chmod +x Blodo-x86_64.AppImage
./Blodo-x86_64.AppImage
```

It is a single file, so there is nothing to install. Blodo never looks for updates, but tools
such as [AppImageUpdate](https://github.com/AppImageCommunity/AppImageUpdate) can update the
file and download only what changed.

Blodo needs a Vulkan loader and a working Vulkan driver (ICD), as well as
a system with glibc 2.35 or newer, such as Ubuntu 22.04, Debian 12, Fedora 36, or anything
later. It is tested on Wayland, with KDE Plasma and with Hyprland.

For Arch Linux, CachyOS, EndeavourOS, and Manjaro there is a package, which puts Blodo in
`/usr/bin` with its menu entry, and takes it away when you say so:

```sh
sudo pacman -U blodo-0.5.0-1-x86_64.pkg.tar.zst
sudo pacman -R blodo
```

On Arch, `vulkan-icd-loader` alone cannot draw a window. If Blodo reports
`no Vulkan graphics adapter`, install the Vulkan driver for your GPU, such as
`vulkan-radeon` for AMD or `vulkan-intel` for Intel. In a VM without Vulkan support,
install `vulkan-swrast` to draw with the CPU. OpenGL alone is insufficient.

The Arch package lists `vulkan-driver` as optional so pacman leaves the choice to you.
Its default provider can be `nvidia-utils` even on a machine without an NVIDIA GPU.
The same applies when packaging Blodo for Omarchy or the AUR.

### Ubuntu · Enable the PPA

To receive updates through APT, add the [Blodo PPA](https://launchpad.net/~sogik/+archive/ubuntu/blodo) once on Ubuntu.

```sh
sudo add-apt-repository ppa:sogik/blodo
sudo apt update
sudo apt install blodo
```

### Fedora · Enable COPR

To receive updates through DNF, enable [sogik/blodo on COPR](https://copr.fedorainfracloud.org/coprs/sogik/blodo/) once on Fedora.

```sh
sudo dnf copr enable sogik/blodo
sudo dnf install blodo
```

These repositories install the latest build available for your distribution. Repository updates can arrive after the GitHub release.

Some things need other programs: `xdg-open` and `setsid` to open files, `ffmpeg` for videos
and song covers, `pdftoppm` and `pdfinfo` for PDFs, and `7z`, `bsdtar`, `bzip2`, `gzip`, or
`lz4` for other kinds of archive. Blodo says which one is missing.

## Usage

Blodo starts in your home folder, or in the one you give it:

```sh
./Blodo-x86_64.AppImage ~/Downloads
```

To open a server, press **Ctrl+L**, type an address such as `smb://nas.local/media`
or `sftp://alice@server/home/alice`, and press **Enter**. Leave passwords out of
the address. Remote connections need the corresponding GVfs backend on your desktop.

**F1** shows all the shortcuts. The ones used most:

| Keys | What they do |
|---|---|
| Enter, Alt+←, Alt+→, Alt+↑ | Open, back, forward, the folder above |
| Any letter, Ctrl+F | Filter the folder, search its subfolders too |
| Space | See a file without opening it |
| Ctrl+C, Ctrl+X, Ctrl+V | Copy, cut, paste |
| Delete, Ctrl+Z | Move to the trash, undo |
| F2 | Rename one, or several at once |
| Ctrl+T, Ctrl+Tab, Ctrl+W | Open a tab, go to the next one, close it |
| Ctrl+G, Ctrl+P, Ctrl+I | Grid or list, one pane or two, the panel on the right |
| F6, Ctrl+Shift+P | Go to the side bar, the palette of every command |

<details>
<summary><strong>All the shortcuts</strong></summary>

| Keys | What they do |
|---|---|
| F1 | Open or close the sheet of shortcuts (also **keys**, at the bottom) |
| Enter, Esc | Open the selection, clear the filter or cancel |
| Alt+←, Alt+→, Alt+↑ | Back, forward, parent folder |
| Ctrl+L, Ctrl+H | Type a path, show or hide hidden files |
| Ctrl+D | Add the folder to favorites, or remove it |
| Ctrl+T, Ctrl+Tab, Ctrl+W | Open a tab, go to the next one, close it |
| Ctrl+Enter | Open the folder in a tab behind, or go to the folder of a search result |
| Ctrl+1…8, Ctrl+9 | Go to a tab, go to the last one |
| Ctrl+Shift+T | Open the last closed tab again |
| Ctrl+G, Alt+1, Alt+2 | Grid or list (also the pictures at the bottom) |
| Ctrl+=, Ctrl+-, Ctrl+mouse wheel | Larger or smaller grid thumbnails |
| Ctrl+P, Tab | Open or close the second pane, go to the other one |
| Shift+F5, Shift+F6 | Copy or move the selection to the other pane |
| Ctrl+I | The panel on the right, with what the cursor is on |
| Ctrl+Shift+←, Ctrl+Shift+→ | Make a panel wider or narrower |
| F6 | Go to the side bar: places, the trash, and the disks. Enter opens one, and Esc goes back |
| Ctrl+Shift+P | The palette of every command there is now, with the keys that do it |
| Space | Quick Look, when the filter is empty |
| Ctrl+Space, Shift+↑, Shift+↓, Ctrl+A | Select one more or one less, extend the selection, select everything |
| Ctrl+C, Ctrl+X, Ctrl+V | Copy, cut, paste |
| Ctrl+Shift+N, Ctrl+N, F2 | New folder, new file, rename |
| Ctrl+Shift+E, Ctrl+E | Compress the selection, extract beside the archive |
| Delete, Ctrl+Z | Move to the trash, undo |
| F4, F5, F10 | Terminal here, read the folder again, context menu |
| Ctrl+, | Settings |

</details>

### Finding things

Type in the list to filter the folder. **Ctrl+F** searches the subfolders too, and so does
**Enter** when nothing in the folder matches. It shows up to 10,000 results and says how
many there are. Names can be combined with filters:

| Query | Finds |
|---|---|
| `invoice ext:pdf` | PDFs with "invoice" in their name |
| `*.tar.gz` | Names that end like that |
| `ext:jpg,png` | Either extension |
| `type:folder` | Folders only |
| `type:file` | Everything but folders |

They also work in Spanish, French, Portuguese, Italian, German, and Catalan, as in `tipo:carpeta`,
`type:dossier`, or `typ:ordner`. With **Ctrl+F**, `trips ext:jpg` finds
`trips/beach.JPG` as well. To look for the filter itself, put a backslash before it:
`\ext:pdf`.

### Quick Look

Select a local video and press **Space** to play it without sound at up to 30 fps. Use the
controls below the video to pause, resume, or seek along the timeline. Playback uses `ffmpeg`.
Press **Esc** to close the preview. Videos on servers keep a still image.

### Grid view

**Ctrl+G** shows a thumbnail of each photograph, drawing, video, song cover, and PDF. They
are made for what is on screen and a little beyond, and they stay in memory: nothing is
written to the disk. Files in network folders keep their icon.

### Two panes

**Ctrl+P** opens the same folder again on the right, and pressed again closes the pane that
is not in use. The red line on a tab says which one is. Each pane has its own tabs, its own
path and arrows, and its own filter, and working in the one without the focus gives it the
focus. Closing the last tab closes the pane. The order, the hidden files, and the grid are the
same for both.

The line between the side bar and the lists, the one between the two panes, and the one
before the panel on the right can be dragged with the mouse, or moved 40 points at a time with
**Ctrl+Shift+←** and **Ctrl+Shift+→**. A double click on one gives it back the width it had at
first, and the widths are kept for next time.

### Moving things with the mouse

Press a file or a folder by its icon or its name, or a tile in the grid, and drag it. Over a folder
of either pane it goes into that folder, over the rest of the other pane it goes into the folder
that pane shows, and over the side bar it goes to that place, that disk, or the trash. **Ctrl**
copies instead of moving, and what is about to happen is outlined and said by the pointer:
`move 3 → Documents`. The trash takes nothing as a copy, since it would throw away what was to be
copied: with **Ctrl** over it there is no target.

Pressing one of several files that are selected and dragging takes all of them with it; letting it
go without dragging leaves that one selected. **Esc**, closing the pane, or going to another folder
gives it up. Nothing is dropped on the folder the files are already in, on a folder inside one of
them, or on a pane that is still being read. The wheel still scrolls the lists meanwhile, where the
desktop lets it, and a list also goes on by itself with the pointer near its top or its bottom.

On Wayland and on X11 a drag also goes to other programs, and theirs come in. Under Sway and
others like it it has to leave the window first, so not to one that lies over it. Out there the
files are only offered: Blodo never moves nor deletes them, whatever the program that takes them
does with them. Coming in, they go where they would have gone from one pane, with **Ctrl** copying
instead of moving, and only the addresses that are files are taken.

### The panel on the right

**Ctrl+I** opens it, and so does its picture at the bottom. It follows the
cursor: the name on top, what **Space** would show of it (a video stays still), and under it the size, the date, its
pages or how long it lasts, and the folder it is in. With nothing under the cursor it says
where you are. It hides itself while there is no room for the list beside it, and comes back
when there is. It never takes the keys: the list keeps them, and the wheel over it scrolls
what it shows.

Files on a server, and those in the trash, are not read for it: it says only what is known of
them. With **Ctrl+I** again it goes away, and nothing more is read for it.

### The keyboard alone

**F6** goes to the side bar, which walks the places, the trash, and the disks in the order they
are drawn: the arrows move, **Home** and **End** go to the ends, **Enter** opens one in the
pane with the focus, **Ctrl+Enter** opens it in a tab behind, and **F10** opens its menu.
**Esc**, **F6**, or **→** go back to the list, and so does typing a letter, which filters as it
always does.

**Ctrl+Shift+P** opens a palette of every command that can be used now, with the keys that do
the same at its right: the entries of the menus, the list and the grid, two panes, the panel,
the order of the list, the search in the subfolders, the job in progress, undo, the tabs, the
places, the trash, the disks, and the tabs of both panes. What you type keeps those whose names
have every word, whatever the case or the accents. The arrows and **Page Up** and **Page Down**
move, **Enter** does it, and **Esc** closes it.

### Bulk rename

Select several things and press **F2**. There are three ways, and all of them show the new
names before anything changes:

- **Replace** some text with another, in the whole name.
- **Add** something before the name, or between it and its extension.
- **Number** them, as in `trip-###`, from any number.

Names that clash or are not allowed are caught before touching the disk. If one fails, all
of them go back.

### Trash, undo, and background jobs

**Ctrl+Z** undoes up to the last 100 operations of the session. Undoing a copy sends what it
made to the trash. In the trash, **Enter** restores the selection, with a number if its name
is taken, and **Delete** erases it for good, after asking.

If you close the window, the jobs that are going on finish first. To cancel one, press
**stop** before closing. A copy that is cut short can leave a folder half done, and the
notice says so.

### Archives

**Ctrl+Shift+E** compresses the selection and **Ctrl+E** extracts. Nothing is ever
overwritten, and if an archive is damaged Blodo says that a part is missing. Archives with
a password are not supported.

### Settings

**Ctrl+,** changes the theme, the language, where to start, whether one click opens, and
hidden files. The widths of the panels and the panel on the right are kept there too, as
`side_width`, `split`, and `panel_width`. They are kept in `~/.config/explorer/settings.conf`. Japanese, Chinese,
and Arabic need a font of the system that has their letters, such as those of Noto.

## Building

This is only for changing Blodo, or for having it made for your own processor.

**1. Packages of the system.** Clang with C23 (**Clang 18 or newer is required on Linux
ARM64**), LLVM, Python, and some libraries. Older ARM64 systems shipping Clang 17 or earlier
(such as Ubuntu 22.04 or Debian 12 before 12.15) need a newer Clang package:

```sh
# Arch Linux, CachyOS, Manjaro
sudo pacman -S --needed base-devel clang compiler-rt lld llvm python curl unzip \
    wayland libxkbcommon libxcb freetype2 harfbuzz fontconfig fribidi libdeflate \
    zlib zstd xz

# Debian 12 (12.15+)
sudo apt install clang-19 libclang-19-dev libclang-rt-19-dev lld-19 llvm-19 python3 curl unzip \
    libwayland-dev libxkbcommon-dev libxcb1-dev libxcb-randr0-dev libfreetype-dev \
    libharfbuzz-dev libfontconfig-dev libfribidi-dev libdeflate-dev zlib1g-dev \
    libzstd-dev liblzma-dev
export PATH="/usr/lib/llvm-19/bin:$PATH"
```

**2. Blood 0.0.30**, the version this project uses. With another one already installed, Blood
offers to download this one:

```sh
curl -fsSL https://blood-lang.org/install.sh | sh -s -- --version 0.0.30
export PATH="$HOME/.blood/bin:$PATH"
```

**3. [wgpu-native](https://github.com/gfx-rs/wgpu-native) 29.0.1.1**, which draws the
window, in `~/.local/wgpu-native`. From the root of this repository:

```sh
./tools/wgpu.sh
```

It builds it from source with smaller blocks of graphics memory, 54 MB in all instead of 240. It
needs Rust, and brings its own if there is none. The official release, unpacked in the same
place, works too.

**4. Blodo**, from the same place:

```sh
./tools/build.sh
```

It leaves the program in `./blodo`, made for the processor of this computer and trained with
real use first (PGO). `--no-pgo` skips the training.

**5. The applications menu.** This copies it to `~/.local` with its menu entry, without root,
and `--remove` takes it away:

```sh
./tools/install.sh
```

To open folders with Blodo from other programs too, make it the default:

```sh
xdg-mime default blodo.desktop inode/directory
```

### Releases

A tag with the version builds the AppImages and the packages of Arch on GitHub, and leaves
them in a draft release, with the list of changes, ready to look at and publish. GitHub writes
the list of changes; the [download block](.github/release-template.md) goes below it:

```sh
git tag v0.5.0
git push origin v0.5.0
```

`tools/appimage.sh` and `tools/arch.sh` make each one of them. After `tools/build.sh` they run
by hand too, anywhere with `bsdtar`, `patchelf`, and `zstd`.

A release covers only some of what is in `dev`, so its branch is made by copying those
commits. GitHub names the people of a release by the pull requests merged into the released
branch, which leaves out everyone whose pull request went to `dev`. Two tools keep that
honest:

```sh
tools/copy-commits.sh v0.2.0..v0.3.0   # copies, without becoming the committer of anything
tools/release-notes.sh v0.2.0 v0.3.0 sogik/blodo notes.md  # credits whoever is new
```

The release job runs the second one by itself, so nobody has to remember.

### Development

```sh
export BLOOD_CC="$PWD/clang-wgpu"
blood pkg fetch        # only needs the network the first time
blood check explorer
blood test
EXPLORER_TRACE=1 ./blodo .   # says how long the first frame, the names and the rest took
```

Inside the code Blodo is still called `explorer`, its first name.

| Folder | What is in it |
|---|---|
| [app](app) | The program |
| [pkg](pkg) | The window and drawing code of Blood, with [our changes](pkg/VENDORED.md) |
| [tools](tools) | The build, the fonts, and the icons |
| [tools/tests](tools/tests/README.md) | Tests in a real window that nobody sees, with full disks, with broken archives, and measures |
| [design](design/brand/README.md) | The logo and the colors |

## License

Blodo is under the [MIT](LICENSE) license.

It uses the window and drawing code of [Blood](https://github.com/anomalyco/blood) (MIT),
[wgpu-native](https://github.com/gfx-rs/wgpu-native), and the
[OpenMono Kinky](https://github.com/anomalyco/openmono) font
([OFL](app/assets/OpenMono-OFL.txt)).
