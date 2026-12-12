<!-- SPDX-License-Identifier: CC-BY-4.0 -->
# Firmware

Firmware payloads are not included in these source repositories. The allowlist at `initramfs/config/firmware-allowlist.txt` contains names accepted by the initramfs builder; it does not grant redistribution permission or mean every listed file is needed by every root filesystem.

## Android vendor firmware

The alpha 2 rootfs uses the Samsung Adreno ZAP file already on the phone. Keep Android installed. The tested combination is SM-S928B with PDA `S928BXXU5DZDP`. The service reads `super` through a temporary read-only loop mapping and uses debugfs without mounting vendor. It checks both copies of the LP metadata, the extent bounds and the 12,088-byte payload before placing it in RAM. No Samsung ZAP file is included.

The loader accepts LP 10.0 with two metadata slots, one physical device and a single ext4 vendor extent. A different layout or hash stops greetd. Log in over [USB serial](USB-CDC.md) and run `journalctl -b -u e3q-android-zap`. Return to [Android](INSTALLATION.md#8-return-to-android) if the firmware is incompatible.

For custom rootfs builds, install Python 3, util-linux, e2fsprogs and systemd. Apply the overlay and link `/usr/lib/firmware/qcom/sm8650/gen70900_zap.mbn` to `/run/e3q-zap/gen70900_zap.mbn`. The greetd drop-in starts the service. The accepted ZAP hash lives in [the loader](../rootfs-overlay/usr/local/libexec/e3q-android-zap).

## Files supplied by the rootfs

The WCN7850 uses `amss.bin`, `board-2.bin` and `m3.bin` under `ath12k/WCN7850/hw2.0`. Adreno uses `qcom/gen70900_sqe.fw` and `qcom/gmu_gen70900.bin`. These files match linux-firmware revision `575bbe3f83565d18caa73e9b9458f754dd286f48`. Preserve the Qualcomm notices under `/usr/share/licenses/e3q-firmware`. See the [firmware checksums](../manifests/alpha2-firmware.json).
