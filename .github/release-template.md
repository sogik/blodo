## Download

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

On Arch Linux, run `sudo pacman -U` followed by the path to the downloaded `.pkg.tar.zst` file.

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

Blodo needs a Vulkan loader and a working Vulkan driver (ICD), as well as a system with glibc
2.35 or newer. On Arch, `vulkan-icd-loader` alone cannot draw a window: install the Vulkan
driver for your GPU, such as `vulkan-radeon`, `vulkan-intel`, or `vulkan-swrast` in a VM.
