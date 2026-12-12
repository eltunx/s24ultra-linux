<!-- SPDX-License-Identifier: CC-BY-4.0 -->
# Phoc Overview thumbnail verification — 2026-11-28

## Result

The Phoc `0.59.0-4` aarch64 package containing `packaging/phoc-overview-thumbnails/0001-phoc-allocate-thumbnails-on-render-node.patch` is installed on the live S24 Ultra Linux system. After opening the Phosh overview and waiting about ten seconds, **all app-card previews appeared**.

At 2026-11-28 07:46 UTC, `pacman -Q` reported `phoc 0.59.0-4` and `wlroots0.20 0.20.2-1`. `pacman -Qkk phoc` reported 33 files with zero altered files. The installed `/usr/bin/phoc` SHA-256 was `cbf70daa182cbac53448b9c23e218d373e04910ad8245fd70b7c90da066b2fe4`; extracting that file from the installed package produced the same hash. The package at `/home/e3q/build/phoc-thumbfix-20261128/phoc-0.59.0-4-aarch64.pkg.tar.xz` was 631,288 bytes with SHA-256 `f8fd78d5ff0b2d70a092721ead18211357dfb2f1f50703259e64982795afba9b`.

The five-minute journal query immediately after the visual check returned zero `screencopy failed`, `Failed to allocate buffer`, and `gbm_bo_create failed` messages. `ldd /usr/bin/phoc` reported no missing libraries; the embedded wlroots subproject is static.

## Diagnosis

Phosh requested 627×1302 logical thumbnails; its screencopy buffers were 500×993. Before the final change, Phosh logged repeated `screencopy failed!`, and Phoc/wlroots reported GBM allocation errors. A device-side allocation probe at the thumbnail dimensions found that `ARGB8888` with `GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING` succeeded on `/dev/dri/renderD128` and `/dev/dri/card0`, but failed with `EINVAL` on `/dev/dri/card1` (the DPU display node). Rendering-only allocation on `/dev/dri/card1` succeeded. This identifies allocator/device-node selection as the observed failure boundary.

The patch creates a separate GBM thumbnail allocator from the renderer's DRM fd, rather than changing the primary output allocator. It uses `DRM_FORMAT_MOD_INVALID` for this offscreen buffer. The earlier package candidate that only relaxed the modifier did not resolve allocation failure; the render-node allocator in `0.59.0-4` did.

## Scope and limits

- Confirmed: all overview previews appeared on the live device after the final package was installed.
- A second independent clean rebuild, long-duration compositor stress, and behavior on other devices and Phoc versions have not been tested.
- No reboot or BOOT flash was needed. The graphical session was restarted to load the new Phoc binary.
- The package binary is not embedded in the system overlay. The alpha 2 release supplies a complete reference rootfs, while the repository keeps the Phoc build recipe under `packaging/phoc-overview-thumbnails/` for future rootfs builds.
- The per-node GBM diagnostic was performed during the live investigation; a standalone raw probe log was not retained. The retained records are the source patch, package/source hashes, package integrity check, journal query, and the displayed previews.

## Reproduction references

- Package source and build recipe: `packaging/phoc-overview-thumbnails/`
- Pinned inputs and artifact hashes: `packaging/phoc-overview-thumbnails/sources-lock.json`
- Final patch SHA-256: `b8876993cf315acf44fb398646e07b3ffd337764ac5eed7e0fd1e6e0a16daffc`
