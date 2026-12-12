<!-- SPDX-License-Identifier: CC-BY-4.0 -->
# Root filesystem

The [alpha 2 release](https://github.com/eltunx/s24ultra-linux/releases/tag/v0.1.0-alpha.2) pairs a 16 GiB ext4 filesystem with the [tested BOOT](STATUS.md). It is based on Arch Linux ARM and starts Phosh. Keep the image at `/data/e3q-linux/rootfs.ext4`. The initramfs checks the image UUID and marker. See [installation](INSTALLATION.md) and [GPU firmware](FIRMWARE.md).

## Overlay and packages

- **Phosh startup and touchscreen:** greetd/Phosh session wrappers, S3916 systemd start/stop, and a bounded module-only recovery timer. Touch works in Phosh; the recovery guard can restore a stopped report worker without rebooting.
- **USB and networking:** repeatable authenticated `serial-getty@ttyGS0`, WCN7850 module ordering, and a narrow Polkit rule for three NetworkManager operations granted only to `e3q-network` members.
- **Screen and idle policy:** Phoc DSI default scale `2.5` (250%); idle blank, dim, lock, and automatic suspend are disabled while explicit power-button handling remains. Physical scale/orientation application through the current linear-alpha bridge remains intermittent.
- **Squeekboard:** custom source package in [`packaging/squeekboard-e3q`](../packaging/squeekboard-e3q/README.md). The OSK unit drop-in selects `/usr/local/bin/squeekboard`; stock package-owned files remain untouched. Source patches restore genuine Shift/Ctrl+Shift behavior, US/Russian short tap, long-press layout chooser, Russian URL/email layouts, and English terminal-purpose layout. The local binary is not included.
- **Phoc overview previews:** source recipe pins Phoc `0.59.0-4` and only the render-node thumbnail allocator patch. App previews appeared in the tested system. The binary package is not included.
- **Fast application launch:** an idempotent per-user StartupNotify synchronizer, path watcher and five-minute timer maintain marked local launcher overrides for new, changed and removed applications. Chromium opened immediately after its managed override was installed.
- **Package update protection:** `pacman.conf` ignores exactly `gnome-control-center`, `phoc`, and `phosh`, whose active package-owned contents contain modifications. Other packages remain updateable. No full `pacman -Syu` was run after installing the guard.
- **Clean profile:** source overlay carries no user home, password hash, machine-id, SSH key, Wi-Fi profile, Bluetooth pairing database, firmware payload, compiled module, application binary, BOOT, or rootfs image. A rootfs assembly process must create fresh identities and obtain a local password; it must not copy a prior user directory or the working image's account database.

The overlay manifest records file hashes, portable POSIX permissions, and purpose. Permission comparison normalizes group/other write bits because Git does not store them and a Linux checkout under a permissive umask can add them; the recorded `target_mode` remains the intended installed permission. Regenerate and check it with `scripts/refresh-rootfs-overlay-manifest.py` and `scripts/verify-rootfs-overlay.py`. After creating the target account and applying the overlay, enable the three StartupNotify units with `scripts/enable-startup-notify-user-units.py --rootfs ROOTFS --user e3q`. This helper creates only account-scoped systemd symlinks and refuses to replace unexpected existing entries. It does not build or clean a rootfs.

## Building components

The repository contains the overlay and custom changes. Reconstructing the entire rootfs still requires the base packages and installation state. See [custom updates](CUSTOM-COMPONENT-UPDATES.md). The exact launcher and touch stop script shipped in the image are in [packaging/alpha2](../packaging/alpha2). The development overlay adds XDG data paths and checks worker state before stopping touch. The image uses the same keyboard override under `/usr/local/lib/systemd/user`.

Run `sh packaging/bridge/build.sh` on ARM64 with libdrm, GBM, EGL and GLES development files. Install the resulting shared library as `/usr/lib/e3q-linear-alpha-phoc-bridge.so`. The recovered source passed its host checks. The image retains the tested library.
