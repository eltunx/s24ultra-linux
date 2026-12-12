<!-- SPDX-License-Identifier: CC-BY-4.0 -->
# Updating custom userspace components

The working Arch Linux ARM rootfs holds only the packages whose package-owned files differ from the selected package payload. Its `IgnorePkg` list is exactly:

```ini
IgnorePkg = gnome-control-center phoc phosh
```

Recorded local versions: GNOME Control Center `51.1-1`, Phoc `0.59.0-4`, and Phosh `0.57.0-2`. The package-file plan found 12 modified package-owned paths: one under GNOME Control Center, one Phoc executable, and ten Phosh files (the executable and quick-setting metadata). A normal upgrade could replace those changes. `wireless-regdb` was not held because its files matched the selected package payload. No other package is held.

## Available source recipes

- **Phoc:** [`packaging/phoc-overview-thumbnails`](../packaging/phoc-overview-thumbnails/README.md) builds the exact tested `0.59.0-4` package with the single render-node thumbnail allocator patch. Later output-reconfiguration candidates are not part of the verified set.
- **Squeekboard:** [`packaging/squeekboard-e3q`](../packaging/squeekboard-e3q/README.md) contains the pinned source, three patches and an Arch Linux ARM recipe for `/usr/local/bin/squeekboard`. The stock `squeekboard` package files are not modified; its service drop-in selects the separate executable.
- **StartupNotify:** the script and user service/path/timer live under `/usr/local`, outside ordinary package ownership. The account-scoped activation helper is `scripts/enable-startup-notify-user-units.py`.

## Shell packages

[Shell patches](../packaging/shell) cover Phosh, Phosh Mobile Settings and GNOME Control Center. The source kit includes their upstream snapshots, subprojects and ABI file. From its `kits/rootfs/sources/shell` directory run `python3 prepare.py /tmp/e3q-shell --compile` with a fresh destination and the dependencies in `sources.json`.

Keep all three holds during upgrades. Check the proposed transaction and library ABI changes before updating. Rebuild affected packages together. Check Squeekboard against the GNOME Desktop SONAME and test touch, previews and keyboard shortcuts before removing any hold.
