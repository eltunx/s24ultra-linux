<!-- SPDX-License-Identifier: CC-BY-4.0 -->
# USB CDC repeat-login validation — 2026-11-27

## Candidate and build

- Device: Samsung Galaxy S24 Ultra SM-S928B (`e3q`).
- BOOT SHA-256: `8ecdcffd924975d3ceb4fb9278ff371afbfacc0ac7c40ab1f96f9c6df99d0e79` (100,663,296 bytes).
- Main source commit used for the build: `25bec84ca0cc86a8b759192f3ce7190f1bb0a752`.
- Kernel companion: `6a216fd007166a3e0424ee74eefdfea629249984`, tree `3b8777313ed8140b2886c33e040b93c9b47e6703`.
- Kernel release: `7.2.0-e3q+`.
- Image.gz SHA-256: `9abf2255534b0aeb3a884f0bb24afd09914ded31c85e6c8ae106cff9f17fe091`.
- CPIO SHA-256: `fe8761e74e76fc9d92873781db70fd3dd9bcb7dca499965e7c1e2aebe800103b`.
- DTB SHA-256: `3db5eeb1b9ab9d55bf9cfa97449be277ed5ae2b254494b77157776235821c413`.
- The host package checks passed: AVB footer, fixed BOOT size and offsets, CPIO slot and verified zero padding, kernel and ramdisk round-trip.

The CDC change removes PID1's one-shot root-shell launch and enables the distro's `serial-getty@ttyGS0.service` through the release rootfs overlay. The service is configured to restart after its login process exits. It uses the ordinary `e3q` account; no root login or credential is embedded in BOOT.

## Physical observations

1. Flashed only the BOOT partition using Heimdall; no other partition was written.
2. Linux 7.2.0-e3q+ booted. Over `/dev/cu.usbmodem2101`, the host received `Arch Linux ARM ... (ttyGS0)` and `e3q login:`.
3. Authenticated as `e3q`; `id -un` returned `e3q`, and `tty` returned `/dev/ttyGS0`.
4. Exited the shell. systemd returned to a fresh `e3q login:` prompt without a phone reboot.
5. Closed the first macOS `screen` connection, opened a new `screen` session against the same CDC device, received the login prompt, authenticated again, ran read-only checks, and logged out. `serial-getty@ttyGS0.service` reported `active` and `enabled`; the prompt returned again.
6. Read-only process inspection showed `graphical.target`, `phoc`, `phosh`, `Xwayland`, and `squeekboard` running. `/dev/input/event0` existed. A later read-only check showed `e3q-touch.service`, `e3q-touch-recover.timer`, and `serial-getty@ttyGS0.service` all active and enabled.

The USB cable remained connected throughout. Physical cable removal/reconnection was not tested. No phone reboot was performed between serial sessions.

## Rootfs boundary

The standalone local candidate
`rootfs/e3q-rootfs-r3g-s3916-cdc.ext4` has SHA-256
`2f3cd0eb25f16c8b8866fadff3ea5c1ba57001eae37b9448496219189867a6ae`,
passed read-only `e2fsck`, removes the retired helper
`/usr/lib/e3q/usb-root-shell.bash`, and enables the serial-getty symlink.
To preserve active device data, this 16-GiB image was not copied to the phone.
The physical run used the existing active rootfs with the matching getty-enable
symlink installed. The old helper may remain in that existing rootfs, but the
new initramfs no longer launches it. Therefore this proves the new BOOT plus
the enabled systemd getty on the active rootfs, not a byte-for-byte boot of the
local ext4 candidate.

The preceding BOOT `2436f0ebb4d5b04149d21384a626e460199c6969c39abe76f922925b3b463d31`
has separate physical evidence for the S3916 worker recovery guard and touch
confirmation. On the CDC BOOT the touch unit and recovery timer were active,
but no new tap/swipe check or fault injection was performed. The CDC follow-up
changes the early initramfs shell handoff, not the kernel, DTB, or S3916 driver.
