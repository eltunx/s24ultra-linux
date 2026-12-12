<!-- SPDX-License-Identifier: CC-BY-4.0 -->
# Native Linux on Samsung Galaxy S24 Ultra

Linux 7.2 boots directly on the **SM-S928B** (`e3q`, Snapdragon 8 Gen 3 / SM8650) without Android userspace, Halium or a chroot. The reference system runs Phosh on a root filesystem based on Arch Linux ARM. The kernel and boot process are independent of the distribution and desktop.

[Install Linux](docs/INSTALLATION.md) · [Download alpha 2](https://github.com/eltunx/s24ultra-linux/releases/tag/v0.1.0-alpha.2) · [Return to Android](docs/INSTALLATION.md#8-return-to-android) · [Video demo](https://www.reddit.com/r/mobilelinux/comments/1xpo6fr/)

<p align="center">
  <a href="media/photos/e3q-phosh-fastfetch.jpg"><img src="media/photos/e3q-phosh-fastfetch.jpg" width="280" alt="Fastfetch in GNOME Console with the on-screen keyboard open on a Galaxy S24 Ultra"></a><br>
  <em>Arch Linux ARM with Phosh on an early development build.</em>
</p>

## Before you install

Alpha 2 was tested on **SM-S928B with S928BXXU5DZDP**. It needs an unlocked bootloader, root access in Android and unencrypted F2FS userdata. Preparing the phone can erase all internal storage. Linux reads GPU firmware from the installed Android system.

Download **[boot.img](https://github.com/eltunx/s24ultra-linux/releases/download/v0.1.0-alpha.2/boot.img)**, **[rootfs.ext4.zst](https://github.com/eltunx/s24ultra-linux/releases/download/v0.1.0-alpha.2/rootfs.ext4.zst)** and **[SHA256SUMS](https://github.com/eltunx/s24ultra-linux/releases/download/v0.1.0-alpha.2/SHA256SUMS)**. The [installation guide](docs/INSTALLATION.md) covers verification, the Android BOOT backup and where to copy the 16 GiB filesystem. No compilation or repartitioning is required.

Switching systems means flashing the BOOT partition. Keep your own Android BOOT backup on the computer. There is no boot menu.

## Hardware status

| Area | Status | Notes |
| --- | --- | --- |
| Linux boot | **Working** | The kernel and initramfs boot a separate Linux root filesystem. |
| Internal storage (UFS) | **Working** | The ext4 image lives on Android’s existing `userdata` partition. No repartitioning required. |
| Internal display | **Working (with workaround)** | 1440 × 3120 at 120 Hz over DSI. Phoc uses two DRM planes to remove visible stripes. Brightness control and panel off/on cycling are still missing. |
| Touchscreen | **Working** | Synaptics S3916 multitouch with automatic recovery after SPI timeouts. |
| GPU acceleration | **Working** | Adreno 750 with Mesa Freedreno (OpenGL ES) and Turnip (Vulkan). |
| Wi-Fi | **Working** | WCN7850 over PCIe/MHI. Alpha 2 includes the [Wi-Fi firmware](docs/FIRMWARE.md). |
| Bluetooth | **Working** | A2DP playback through headphones and speakers. |
| USB serial | **Working** | CDC ACM provides a login prompt after each logout. |
| Battery monitoring | **Working** | MAX77775 reports charge level, voltage, battery status and USB power. |
| Charging | **Working** | The battery charges over USB while Linux runs. |
| Shutdown & reboot | **Working** | Linux can power off, restart or reboot into Download Mode. |
| Built-in speakers | **Not working** | The Qualcomm DSP and CS35L43 amplifiers still need a working playback route. |
| USB-C DisplayPort | **Implemented, not tested** | Driver and device tree support is in place. |
| Other hardware | **Not supported** | Cameras, cellular, NFC, S Pen, fingerprint reader, sensors, haptics, etc. |

[Hardware details](docs/STATUS.md) · [Known issues](KNOWN-ISSUES.md)

## Source guide

- [Kernel source](https://github.com/eltunx/s24ultra-linux-kernel) · [Build guide](docs/BUILD.md) · [Release notes](RELEASE_NOTES.md)
- [Boot sequence](docs/ARCHITECTURE.md) · [Initramfs and PID 1](initramfs/) · [BOOT packaging](scripts/build-release.sh)
- [Kernel configuration](kernel/configs/) · [S3916 driver](kernel/external/e3q-s3916/) · [Touch recovery](docs/TOUCHSCREEN.md)
- [Rootfs overlay](rootfs-overlay/) · [Package recipes](packaging/) · [USB console](docs/USB-CDC.md)

[Roadmap](ROADMAP.md) · [Contributing](CONTRIBUTING.md) · [Licenses and credits](docs/LICENSING.md)
