<!-- SPDX-License-Identifier: CC-BY-4.0 -->
# Architecture

## From BOOT to systemd

1. The Samsung bootloader loads an Android BOOT v4 image. Its kernel payload contains `Image.gz` followed by the e3q DTB. The initramfs is built into the kernel, so the separate ramdisk is empty. The [packaging script](../scripts/build-release.sh) adds AVB metadata.
2. The kernel starts `/e3q-init`. This shell wrapper loads the Bluetooth and touchscreen modules and runs [PID 1](../initramfs/src/e3q-init.c).
3. PID 1 finds a single `userdata` partition, checks its parent disk and geometry through sysfs and block ioctls, then mounts F2FS read/write. It writes boot stages to the kernel log and a file on userdata.
4. PID 1 attaches the ext4 image to a loop device and checks the filesystem UUID and marker against the [local configuration](BUILD.md). It prepares `/run` and `/tmp`, moves the system mounts and switches to the new root.
5. The root filesystem starts systemd. In alpha 2, the [ZAP loader](FIRMWARE.md) verifies the GPU firmware from Android vendor and puts it in RAM before greetd starts Phosh and Phoc. The kernel and initramfs do not depend on this desktop.

If the kernel cannot execute `/e3q-init`, its default init path can reach the BusyBox inittab shell. Once the C PID 1 takes over, a fatal error requests a reboot into Download mode and retries if the request returns. There is no reboot timer. See [initramfs layout and checks](INITRAMFS.md).

## USB and touch

PID 1 records the USB gadget state. The rootfs runs [`serial-getty@ttyGS0.service`](USB-CDC.md) for authenticated serial access. Log in with the configured account and use `sudo`. The root account is locked. Moving the session into systemd removes the early interactive shell that [delayed shutdown](SHUTDOWN-REBOOT.md).

The device tree supplies the S3916 SPI node and regulators. The Qualcomm GENI controller and [external T5 module](../kernel/external/e3q-s3916/) register the input device. A rootfs service starts polling. The driver retries transient failures with backoff and a systemd timer reloads the module if the worker exits. See [touch recovery](TOUCHSCREEN.md) for the swipe tests and differences from the earlier T6 experiment.

## Graphics and connectivity

DRM/KMS drives the internal DSI panel. Phoc combines two planes to compensate for striping in single-plane scanout. Mesa uses Freedreno for OpenGL ES and Turnip for Vulkan on the Adreno 750. The USB-C DisplayPort path still needs an external monitor test.

The WCN7850 uses PCIe/MHI for Wi-Fi and UART/HCI for Bluetooth. Both need [firmware](FIRMWARE.md). Bluetooth audio uses A2DP. The built-in speakers use a separate Qualcomm DSP and CS35L43 playback path.

## Power

The MAX77775 MFD core exposes the charger and fuel-gauge regmaps. The battery driver reads them to report presence, capacity, voltage, status and USB input. It neither writes PMIC registers nor measures charging current.

On BOOT `d2b58fd1`, UPower reported USB online, `on-battery: no` and `Full` at 99%. The PDR mapper did not find `charger_pd` during the Qualcomm battmgr test. MAX77775 monitoring works independently of that service.

## Kernel source

The [kernel tree](https://github.com/eltunx/s24ultra-linux-kernel) starts from a Linux 7.2.0 snapshot. Its [comparison with upstream](https://github.com/eltunx/s24ultra-linux-kernel/blob/main/SOURCE_PROVENANCE.md) documents the differences and gaps in the original Git history.
