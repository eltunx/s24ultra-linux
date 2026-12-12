<!-- SPDX-License-Identifier: CC-BY-4.0 -->
# Squeekboard e3q source package

This package rebuilds the source changes currently installed as `/usr/local/bin/squeekboard`. It does not include the local binary or a copied GNOME Desktop library. The package is built natively on Arch Linux ARM aarch64 so Cargo/GTK/Wayland link against the target system ABI; `check()` fails if the expected GNOME Desktop SONAME is absent.

## Source and patch set

The source is Squeekboard `v1.43.1`, pinned to commit `15569da021824b6da5c337ba9875c5002158f43e`. The upstream archive was fetched and SHA-256 checked. All three patches apply in order to that clean source archive; the patch hashes and upstream tag resolution are in `sources-lock.json`. Upstream `COPYING` is retained. Squeekboard declares GPLv3; these patches follow GPL-3.0-only and do not relicense upstream files. The original patch author identity was not preserved, so no personal author is inferred from the release import.

The patches provide real Shift-modifier behavior, a short-tap US/Russian toggle with long-press layout chooser, and Russian URL/email layouts while keeping terminal-purpose input English with Ctrl/Alt/Shift/navigation. The lower-left alternate letters/symbols view remains separate from Shift.

## Build and installation

Use an Arch Linux ARM aarch64 build environment with the dependencies listed in `PKGBUILD`:

```sh
cd packaging/squeekboard-e3q
makepkg -sC
```

The result is a separate local package named `squeekboard-e3q`; it installs only `/usr/local/bin/squeekboard`. The overlay drop-in at `rootfs-overlay/etc/systemd/user/mobi.phosh.OSK.service.d/override.conf` selects this path. The stock `/usr/bin/squeekboard` package files are left untouched, and ordinary updates do not own the `/usr/local` executable. The custom binary dynamically uses the system `libgnome-desktop-3.so.21`; after a package ABI transition, rebuild and check `ldd` before restarting Squeekboard.

The on-device executable hash records the tested local binary. It came from an incremental build; a clean byte-identical rebuild has not been demonstrated. The source recipe is complete, but has not been package-built in a clean pass. On the device, Shift and copy/paste shortcuts, the independent alternate view, and the English terminal layout worked. Russian URL/email spacing still needs a separate visual check.
