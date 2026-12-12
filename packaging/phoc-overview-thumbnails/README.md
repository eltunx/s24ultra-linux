<!-- SPDX-License-Identifier: CC-BY-4.0 -->
# Phoc overview thumbnail fix

This directory contains the source and Arch Linux ARM recipe for the exact Phoc change installed on the local S24 Ultra rootfs: package `phoc 0.59.0-4`, upstream `v0.59.0`, plus `0001-phoc-allocate-thumbnails-on-render-node.patch` only.

## Change and evidence

Phosh overview cards previously remained on their loading spinner because thumbnail GBM buffers were allocated using the display/DPU path. On this device that allocation failed, while rendering allocations on the Adreno/render-capable path succeeded. The patch creates a dedicated GBM allocator using the renderer DRM file descriptor for offscreen thumbnails and leaves the regular output allocator and display modesetting path unchanged.

With this package installed, all app previews appeared in the overview. The device package contained 33 files; `pacman -Qkk` found no altered files, and `ldd` reported no missing libraries. Package and installed-binary hashes are in `sources-lock.json`. An independent clean rebuild with byte-identical output has not been completed.

The saved functional patch has no originating Git commit or named author metadata. It modifies Phoc under the upstream GPL-3.0-or-later terms; the release commit identifies the snapshot importer, while the patch author is unknown. The separate wrap-pin patch changes only the wlroots source ref from its tag to the same resolved upstream commit and does not alter runtime code. No display scale/orientation fix is included. Later output-reconfiguration and wlroots patch candidates were not part of the tested `0.59.0-4` package and are excluded. Scale and rotation changes through the local linear-alpha bridge remain intermittent; see the [output-reconfiguration note](../../docs/evidence/phoc-output-reconfigure-failure-20261128.md).

## Build

On an Arch Linux ARM aarch64 build host with `base-devel` and the dependencies in `PKGBUILD` installed:

```sh
cd packaging/phoc-overview-thumbnails
makepkg -sC
```

The upstream archive and both local patches are pinned by SHA-256. The `wlroots.wrap` tag resolves to commit `d783533489e1f75d6886c2ab5c5960090ef268f8`; the recipe applies a ref-only pin to that exact commit. `gvdb` is already pinned by commit in the upstream wrap; the `gmobile` fallback tag resolution is recorded in `sources-lock.json`, while the package depends on system `libgmobile`. `phoc` remains on the rootfs update hold until a reviewed replacement is built and tested. This recipe makes the overview-thumbnail change reproducible from source; it does not include the separate Phoc linear-alpha bridge binary.

Phoc is GPL-3.0-or-later. Preserve upstream notices; this repository does not relicense upstream code. No compiled package, rootfs, firmware, or local compositor binary is included.
