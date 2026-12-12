<!-- SPDX-License-Identifier: CC-BY-4.0 -->
# Build BOOT from source

To install [alpha 2](https://github.com/eltunx/s24ultra-linux/releases/tag/v0.1.0-alpha.2), follow the [installation guide](INSTALLATION.md). The steps below build a new image from the integration checkout. For the exact sources of the distributed BOOT, use `boot-source.tar.zst` from the release.

## Requirements

Use the toolchain recorded in [`source-lock.json`](../kernel/configs/source-lock.json). The validated environment is Ubuntu 24.04 in the Lima build VM. Required host tools include Git, GNU make, Clang/LLD, `llvm-strip`, gzip, kmod (`depmod` and `modprobe`), the AArch64 GNU cross-compiler, Python 3, `file`, `readelf`, curl, and `sha256sum`.

The build also needs:

- A clean checkout of the kernel companion at the exact commit in `source-lock.json`.
- BusyBox 1.38.0, verified by the archive and canonical source-tree hashes.
- The pinned AOSP `mkbootimg` and `avb` checkouts.
- A local device configuration and a local RSA-4096 AVB key. Neither belongs in Git.

A host build needs no phone. To boot the result, prepare a [Linux root filesystem](ROOTFS.md) with the UUID and marker used below.

## Fetch pinned build sources

Create a fresh dependency directory outside the source checkout, then run:

```sh
export DEPS_DIR="$HOME/e3q-build-deps"
./scripts/fetch-pinned-sources.sh
```

This fetches and verifies the BusyBox archive and checks out the locked Android packaging tools. From the integration repository root, check out the kernel revision for your branch or tag.

```sh
git clone https://github.com/eltunx/s24ultra-linux-kernel.git ../s24ultra-linux-kernel
kernel_rev=$(python3 -c 'import json; print(json.load(open("kernel/configs/source-lock.json"))["kernel_companion"]["source_commit"])')
git -C ../s24ultra-linux-kernel checkout --detach "$kernel_rev"
```

The build checks the kernel commit and tree. Using the tip of `main` can fail even when only documentation has changed.

## Local device inputs

Create an ignored local configuration from the example and fill it from the intended phone/rootfs installation:

```sh
mkdir -p local
cp initramfs/config/device.example.json local/device.json
```

Set `rootfs_uuid` to the ext4 filesystem UUID. Set `rootfs_marker` to the exact contents of `/etc/e3q-rootfs.id` inside the image, with no trailing newline. Both `rootfs_image_relative` and `stage_dir_relative` are relative to the root of Android userdata. PID 1 discovers the partition and checks its geometry at boot.

The [configuration generator](../scripts/mk-early-boot-config.py) rejects an empty or all-zero UUID, unsafe paths and fixture markers. It writes the C header under `BUILD_DIR`. The build manifest records the configuration’s SHA-256.

## Build a BOOT candidate

Run the build from a new output directory. `AVB_KEY` must point to a local RSA-4096 key. For structural checks only, an AOSP test key can be used; that does not make the result suitable for a locked device or for publication.

```sh
export KERNEL_SOURCE="$PWD/../s24ultra-linux-kernel"
export BUSYBOX_SOURCE="$DEPS_DIR/busybox-1.38.0"
export DEVICE_CONFIG="$PWD/local/device.json"
export AVB_KEY="$HOME/keys/e3q-test-rsa4096.pem"
export MKBOOTIMG_DIR="$DEPS_DIR/mkbootimg"
export AVB_DIR="$DEPS_DIR/avb"
export BUILD_DIR="$PWD/out/clean-build"
export JOBS=8
./scripts/build-release.sh
```

The script refuses to overwrite an existing output directory. It checks locked source revisions and tool binaries, builds in-tree modules and the e3q DTB, links `vmlinux`, installs modules, then builds the locked out-of-tree S3916 report-to-input module into a separate output directory. It verifies the module source hashes, installs the module, and reruns `depmod` so the touchscreen driver is present in the module indexes before initramfs assembly.

BusyBox is verified against the source lock, copied into the marked build directory with source symlinks dereferenced, and hash-checked before compilation so generated files stay out of the fetched dependency tree. With `RESUME_BUILD=1`, an interrupted initramfs build may reuse that marked output directory; if its BusyBox working copy has been changed by configuration or compilation, the script keeps that failed copy beside the build and stages a fresh copy from the verified source.

The CPIO is embedded in the kernel, image offsets are checked, BOOT v4 is packaged, its AVB footer is verified, and the unpacked kernel/ramdisk are checked for a byte-for-byte round trip.

Kernel and external-module debug paths are mapped to stable virtual source and object directories so build IDs do not depend on the staging or output path. The initramfs is exposed to Kbuild through a temporary, fixed-name symlink in the kernel source tree; its relative name is stable in the embedded kernel config, and the build removes the symlink on exit. The script refuses to reuse an existing link and checks that the kernel checkout is clean afterward. The final artifacts and manifest stay under `BUILD_DIR`.

The kernel tree itself is about 2 GiB; a full build needs several additional GiB for object files, modules, and packaging. Check available disk space before starting a build.

## Build output

A successful build produces a BOOT candidate with the locked initramfs slot, zero trailer, Image/DTB layout, AVB footer, and byte-for-byte kernel/ramdisk unpack round trip. A phone test is required to check bootloader acceptance and runtime behavior.


## Previous host build

A clean checkout in the ARM64 Lima VM compiled the kernel modules, e3q DTB, external S3916 module and initramfs, then packaged a BOOT candidate. The candidate passed AVB verification and byte-for-byte unpack round-trip checks. It used a synthetic rootfs UUID and marker with the AOSP test key, and was not flashed. It is a build check, not the alpha 2 image. The matching sources for the tested alpha 2 BOOT are in `boot-source.tar.zst` on the release page.

The current integration checkout pins the kernel source tree in `kernel/configs/source-lock.json`. Follow that lock when building from a clean checkout.
