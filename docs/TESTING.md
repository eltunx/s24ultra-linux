<!-- SPDX-License-Identifier: CC-BY-4.0 -->
# Testing

## Host-side checks

The release build performs these checks before returning a BOOT candidate:

- Exact kernel, BusyBox, Android-tool, compiler, linker, gzip, and module-strip inputs.
- Successful kernel modules, `vmlinux`, and e3q DTB build.
- Explicit module-source mapping, source hashes, and packaged-module hashes.
- Fixed CPIO length, valid newc archive, zero-only trailer padding, and embedded gzip round trip.
- Exactly one embedded initramfs stream and e3q DTB in the uncompressed Image, with locked sizes and offsets.
- Android BOOT v4 size, AVB footer verification, and byte-for-byte kernel/ramdisk unpack round trip.

The generated `verification/build-manifest.json`, `image-invariants.json`, and `boot-package.json` record the results and hashes. AVB keys are local inputs and are never copied into the repository.

## Hardware checks

The BOOT in alpha 2, SHA-256 `8ecdcffd924975d3ceb4fb9278ff371afbfacc0ac7c40ab1f96f9c6df99d0e79`, reached Phosh and passed repeated authenticated USB CDC login/logout. Its exact source commits are in `boot-source.tar.zst` on the release page. The source lock in the integration repository pins the kernel snapshot used for ongoing development. Subsystem results and the alpha 2 runtime checks are listed in [STATUS.md](STATUS.md); include the BOOT hash in new hardware reports.

No phone commands, flashing utilities, or automatic partition-write steps are part of the release build scripts.

## Alpha 2 boot test

The distributed pair booted on an SM-S928B running S928BXXU5DZDP. The raw ext4 digest matched before boot. Phosh, Phoc and Squeekboard started. There were no failed system units. The ZAP loader read the expected Samsung firmware from vendor into RAM. Freedreno returned a red pixel (RGBA 255, 0, 0, 255). Turnip completed 16 Vulkan submissions and verified 65,536 bytes. The saved Android BOOT was restored and read back with the original digest. This run used the serial console. No new visual or gesture test was performed.

## Wi-Fi and battery

Alpha 2 includes the Wi-Fi service. For a custom rootfs, apply [`rootfs-overlay`](../rootfs-overlay) before boot. Its `multi-user.target.wants` link enables `e3q-wifi-modules.service`, which loads `pci_pwrctrl_pwrseq`, `phy_qcom_qmp_pcie`, `qrtr_mhi`, and `ath12k_wifi7` before NetworkManager. The WCN7850 firmware is not shipped here; the matching `amss.bin`, `m3.bin`, and `board-2.bin` must be present under `/usr/lib/firmware/ath12k/WCN7850/hw2.0/`.

After boot, record these separately:

```sh
systemctl status e3q-wifi-modules.service
lsmod | grep -E 'ath12k|pci_pwrctrl_pwrseq|phy_qcom_qmp_pcie|qrtr_mhi|mhi'
iw dev
journalctl -b -k | grep -Ei 'ath12k|WCN7850|firmware|mhi'
nmcli device wifi list
```

Driver loading and interface creation are not association. Confirm a scan, connect through the Phosh panel, and verify an address and usable network before calling Wi-Fi working on that BOOT.

On BOOT `d2b58fd1`, the WCN7850 associated, received an IPv4 address and default route, and passed an IPv4 ping and DNS lookup. The same checks passed after the MAX77775 USB-input update. The `qrtr_mhi` module is required for this startup sequence; the previous candidate stopped before interface creation when that module was absent.

For battery and charging, inspect `/sys/class/power_supply/` and `upower -d`. On BOOT `d2b58fd1`, `max77775-battery` reported `present=1`, 99% capacity, and about 4.35 V. The separate `max77775-usb` supply reported `ONLINE=1`; UPower showed line power online and `on-battery: no`. Battery status was `Full` at 99%. Charging has worked in earlier Linux tests; this telemetry capture did not measure current because the driver does not expose `current_now` or `charge_now`. The path reads the MAX77775 directly and does not depend on the optional Qualcomm charger service. Earlier PDR-mapper testing did not expose the separate Qualcomm charger service; the direct PMIC path worked independently.

## Touch input session

The initramfs loads the SPI GENI and S3916 input modules, but leaves the report session stopped. From a root shell after Linux userspace is up, start and inspect the T5 session with:

```sh
dev=/sys/bus/spi/devices/spi0.0
cat "$dev/e3q_status"
printf '1\n' > "$dev/e3q_trigger"
cat "$dev/e3q_status"
```

The session polls until stopped or an I/O error. Stop it through the driver's cleanup path:

```sh
printf '1\n' > "$dev/e3q_stop"
cat "$dev/e3q_status"
```

The stop path releases any active Linux multitouch slots, disables the volatile report, and turns off the two controller supply rails. The driver does not write firmware, calibration, NVM, or reset controls. This procedure describes the T5 interface. On BOOT `8ecdcffd`, the touch service and recovery timer were active; the trigger/stop procedure was exercised on BOOT `2436f0eb` (see [touchscreen recovery](TOUCHSCREEN.md)).
