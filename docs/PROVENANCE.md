<!-- SPDX-License-Identifier: CC-BY-4.0 -->
# Build provenance and validation

## Alpha 2 images and source trees

The BOOT image in [alpha 2](../manifests/alpha2.sha256) has SHA-256 `8ecdcffd924975d3ceb4fb9278ff371afbfacc0ac7c40ab1f96f9c6df99d0e79` and reached Phosh on an SM-S928B running S928BXXU5DZDP. The accompanying rootfs was checked with e2fsck, copied to the phone with its full SHA-256 verified, and booted on the same device. The release records and hardware results are in [STATUS.md](STATUS.md).

The exact integration and kernel commits used for that BOOT are recorded in `boot-source.tar.zst`. The archive contains both complete Git source packs, their tree IDs, the build manifest, and a restore script that checks each tree. No private repository history is needed to inspect or restore those sources.

For ongoing development, `kernel/configs/source-lock.json` pins the kernel companion to its initial public commit, `4aa0a69b022bd5246e47f1ca8e1a64df6d0d0f76`, tree `94d443ddd6620f2b697aea6d129e7be2017d02bd`. That snapshot preserves the latest kernel source tree and companion documentation. The tested BOOT sources remain available separately in the release archive.

A separate clean-checkout build produced a host-only BOOT candidate with SHA-256 `996a7b95a8ea2b584c92e1600abf7a0f8c9dbfa79232c8c0b26bf6a977ece29a`. It passed AVB and unpack round-trip checks but was not flashed. It used a test key and synthetic rootfs identity values and is not part of the alpha 2 download.

## Rootfs image record

[Alpha 2](../manifests/alpha2.sha256) derives from RC2 (`007cf269dd4161795e96957b64d2ef267c986fa7707d3af265dd4d9769d3d908`). The [branding changes](../packaging/alpha2/branding.debugfs) replace os-release and remove four logo files. These were the only differences in the filesystem inventory. The image passed e2fsck and the full SHA-256 matched on the phone before boot.

The BOOT initramfs expects `/data/e3q-linux/rootfs.ext4` and validates a locally supplied marker and ext4 UUID. The BOOT source archive includes `device.json` with the shared filesystem UUID and marker. Neither identifies a particular phone. Use your own AVB key for a new build.

## Custom userspace components

- **Phoc:** package `0.59.0-4` is based on upstream `v0.59.0` plus the renderer-node thumbnail allocator patch. Overview previews appeared with this package. The recipe, source archive and patch hashes, and package/binary hashes are in [`packaging/phoc-overview-thumbnails`](../packaging/phoc-overview-thumbnails/README.md). Scale/orientation patches are excluded; later candidates were not verified.
- **Squeekboard:** upstream tag `v1.43.1` resolves to commit `15569da021824b6da5c337ba9875c5002158f43e`. The source archive and three patches are pinned in [`sources-lock.json`](../packaging/squeekboard-e3q/sources-lock.json). The installed AArch64 binary came from an incremental build; the package recipe builds natively on Arch Linux ARM and does not copy a target binary or library.
- **StartupNotify:** the source script, path/service/timer, static legacy launcher-hash manifest, and account activation helper are included. The rootfs fixture passed the idempotence check. Runtime testing showed that Chromium launched immediately after its managed override was installed.
- **Polkit and session setup:** the overlay contains the GTK3 Wayland input-method session wrapper and a narrow NetworkManager rule for the `e3q-network` group. Runtime records contain no credentials or network secrets.
- **Phosh and GNOME Control Center:** package-owned files differ from the selected package payloads, so those packages are held from ordinary updates. [Patches and Meson settings](../packaging/shell) cover both applications and Phosh Mobile Settings.
- **Phoc linear-alpha bridge:** the session wrapper retains the bridge hook used by the local system. [Recovered bridge sources](../packaging/bridge) include the original checksums. The rebuilt library passed host tests but differed in hash from the installed library.

## Kernel and S3916 source

The kernel companion is a complete Linux 7.2.0 source snapshot with per-file SPDX identifiers, copyright lines, and license notices retained. Its parentless Git baseline is not presented as an official upstream parent. `kernel/configs/source-lock.json` records the source tree, configuration, toolchain, external module hashes, and tested BOOT relationship.

The S3916 SPI/GENI driver follows the R7A→R7F→T3/T4/T5 development chain. Its parser adapts Samsung GPL-2 Synaptics field layout and bit extraction and retains Samsung's copyright notice. The [S3916 provenance note](evidence/s3916-source-provenance-20261127.md) records the source hashes and derivation. The original project-driver author and commit were not preserved; the import commit identifies the snapshot importer, not the author of every file.

## Release contents

The Git trees exclude BOOT/rootfs images, firmware payloads, AVB keys, real PARTUUID/ext4 UUID values, account databases and password hashes, device dumps, local libraries/binaries, and research archives. Alpha 2 distributes the tested images as release assets, with their checksums and corresponding-source archives. The kernel/initramfs inputs passed one clean-checkout host build. Repeated byte-identical builds have not been checked. For userspace sources and build limitations see [rootfs integration](ROOTFS.md).
