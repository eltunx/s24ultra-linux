<!-- SPDX-License-Identifier: CC-BY-4.0 -->
# Initramfs

Each build generates a fresh initramfs from source. The source contains the C PID1, a small shell wrapper, an inittab, a BusyBox configuration, an exact module map, and a firmware-name allowlist. It contains no timed Download watchdog and does not launch a one-shot CDC shell.

## Boot sequence

1. The kernel starts `/e3q-init` from its built-in initramfs.
2. The wrapper loads the selected Bluetooth stack modules, then the SPI GENI controller and S3916 input modules, and execs `/sbin/e3q-init`. Module-load errors are logged and do not prevent PID1 from starting. Loading the S3916 module registers its Linux input device; it does not enable touch reports or poll the controller. The later rootfs service triggers the worker; transient SPI transport errors now use the driver's bounded-backoff sensor power-cycle/reconfigure path. See [TOUCHSCREEN.md](TOUCHSCREEN.md).
3. PID1 uniquely discovers the whole disk with exactly one child partition named `userdata`. It validates the sysfs parent relationship and checks disk and partition geometry through both sysfs and block ioctls, without pinning a vendor, model, serial, capacity, partition index, PARTUUID, or fixed sector size.
4. It mounts Android userdata as F2FS, rejects encrypted or unsafe rootfs files, and checks the ext4 UUID and exact rootfs marker before mounting the image through a loop device.
5. It prepares temporary runtime filesystems, moves the required mounts, and switches root.
6. It records the CDC device state and hands over to the rootfs init system. The rootfs enables systemd's `serial-getty@ttyGS0.service`; getty restarts after logout or serial disconnect, so later host sessions do not depend on the early PID1 process. Log in with the configured Linux account and use `sudo` for administration. BusyBox inittab defines a tty shell for the kernel's default-init fallback if `/e3q-init` cannot start. Once C PID1 starts, its failure path requests a Download-mode reboot and retries if that request returns; it does not hand off to the inittab shell. No timer forces a reboot to Download mode.

Boot stages are written to `<stage_dir_relative>/pid1-stage.log` (by default `e3q-linux/boot-attempt-001/pid1-stage.log`) on Android userdata and to the kernel log. The rootfs and stage paths are selected in the ignored device configuration.

## Fixed-slot rules

The CPIO slot is locked at 26,567,988 bytes, matching the retained Run138 image layout. Its `TRAILER!!!` must be followed only by zero bytes; the source archive is padded to the full slot. Kbuild compresses the whole fixed slot into a gzip stream. The verifier checks that this stream decompresses byte-for-byte to the CPIO slot and occurs exactly once in the uncompressed kernel Image. It also checks the Image size and the embedded initramfs and e3q DTB offsets against the locked profile. Each candidate manifest records its active CPIO length and verified zero trailer; adding or replacing modules never changes the slot or its offsets. The release integration preserves the fixed slot and both offsets. Its CPIO omits the retired 600-second watchdog executable and carries the S3916 recovery module, so the gzip-compressed CPIO and resulting Image are smaller than the earlier Run138 profile. The new exact Image size is pinned in `boot-profile.json`; any further change still fails closed.

The installed module paths in `config/modules.list` are explicit pairs: the early-boot path inside CPIO and the exact path under `modules_install/lib/modules/<kernelrelease>`. The builder adds the selected modules' hard and soft dependency closure under the standard release directory, runs the locked host `depmod`, and verifies every included module with `modprobe --show-depends`. It ships text indexes plus the binary dependency, alias, and symbol indexes required by the rootfs kmod 34.3. Early-boot paths remain as symlinks into that tree. PID1 bind-mounts only `/lib/modules/<kernelrelease>` into the matching directory on the rootfs, read-only, before `switch_root`. Other module releases already present in the rootfs remain visible. This lets systemd services resolve modules for the running kernel by `uname -r`.

The selected map includes the full WCN7850 `ath12k_wifi7` dependency closure, the QMP PCIe PHY, the PCI power-sequence provider, QRTR-over-MHI, `qcom_pd_mapper`, and the read-only MAX77775 battery driver. Battery telemetry comes directly from the MAX77775 MFD regmaps. The driver registers separate battery and USB input supplies without writing PMIC registers; the path does not depend on the Qualcomm charger service. BOOT `d2b58fd1` was physically tested: UPower reported USB input online and the system off battery; the battery reported `Full` at 99%, while charge current remains unexposed. WCN firmware remains a separate user-provided rootfs or allowlisted initramfs input.

The S3916 report-to-input module is built from `kernel/external/e3q-s3916/` against the locked kernel build and installed into that module tree before packaging. Its source files are checked against `source-lock.json`. Each module is hash-checked; debug sections are removed from copies before packing. ELF symbol tables are stripped from generated static early-boot binaries, leaving their executable code intact. Source/package hashes, symlinks, dependency closure, and module metadata are verified. The fixed CPIO slot is never enlarged to accommodate oversized modules.

After the stage log opens, PID1 records the DRM connector list, matching platform-device driver bindings, and filtered kernel messages containing DRM, DSI, panel, DPU, or MDSS terms. This is diagnostic data written to the per-attempt stage log; it does not change the kernel log or flood the serial console.

The touch module exposes `e3q_trigger` and `e3q_stop` on the SPI device. The report session is deliberately not started in the initramfs; start it only after Linux userspace is available and stop it explicitly when finished. See [Testing](TESTING.md).

## Local inputs and privacy

`config/device.example.json` is a template. The real device config contains identifiers and must remain under the ignored `local/` directory. The generated header is created only under `BUILD_DIR`. Firmware payloads are optional local inputs, not source files.
