## Download

| File | For |
|---|---|
| `Blodo-x86_64.AppImage` | PCs with Intel or AMD |
| `Blodo-aarch64.AppImage` | 64-bit ARM |
| `blodo-<version>-1-x86_64.pkg.tar.zst` | Arch Linux and its family, on Intel or AMD |
| `blodo-<version>-1-aarch64.pkg.tar.zst` | Arch Linux and its family, on 64-bit ARM |
| `blodo_<version>_amd64.deb` / `arm64.deb` | Debian and Ubuntu |
| `blodo-*.x86_64.rpm` / `*.aarch64.rpm` | Fedora |
| `blodo-*.src.rpm` | Rebuild the RPM from the release AppImages |

For an AppImage, make the file executable and open it:

```sh
chmod +x Blodo-x86_64.AppImage
./Blodo-x86_64.AppImage
```

On Arch Linux, run `sudo pacman -U` followed by the path to the downloaded `.pkg.tar.zst` file.

Blodo needs a Vulkan loader and a working Vulkan driver (ICD), as well as a system with glibc
2.35 or newer. On Arch, `vulkan-icd-loader` alone cannot draw a window: install the Vulkan
driver for your GPU, such as `vulkan-radeon`, `vulkan-intel`, or `vulkan-swrast` in a VM.
