<!-- SPDX-License-Identifier: CC-BY-4.0 -->
# Hardware and userspace status

## Hardware

| Area | Status | Notes |
| --- | --- | --- |
| Linux boot | **Working** | Linux 7.2.0 reaches Phosh on the SM-S928B. |
| UFS storage | **Working** | Initramfs finds the existing userdata partition and mounts the Linux ext4 rootfs image stored on it. No repartitioning is used. |
| Internal display | **Working (with workaround)** | DRM/KMS drives the 1440×3120, 120 Hz DSI panel. Phosh uses two-plane hatch compensation to hide the visible stripes. Single-plane scanout, brightness control, and display power cycling remain incomplete. |
| S3916 T5 touchscreen | **Working** | Linux multitouch input works. Bounded driver retries and a systemd recovery timer can restore the report worker without rebooting. The underlying SPI/GPI timeout is not fixed. |
| Adreno 750 GPU | **Working** | Mesa Freedreno provides OpenGL ES; Turnip provides Vulkan. Both have run on the phone. |
| Wi-Fi WCN7850 | **Working** | Association, IPv4 networking, ping, and DNS work. The Alpha 2 rootfs includes the [Wi-Fi firmware](FIRMWARE.md). |
| Bluetooth | **Working** | A2DP playback through Bluetooth headphones and a speaker works. |
| USB gadget / CDC ACM | **Working** | systemd `serial-getty@ttyGS0.service` provides repeatable login and returns to a fresh prompt after logout. |
| Battery monitoring | **Working** | MAX77775 reports battery presence, capacity, voltage, status, and USB input presence. |
| Charging | **Working** | The battery charges over USB under Linux. The read-only MAX77775 driver does not expose charge current or charging controls. |
| Built-in speaker audio | **Not working** | Linux playback through the phone's built-in speakers is unavailable. |
| USB-C DisplayPort | **Implemented, not tested** | Kernel and device tree support is in place. External display output still needs a monitor test. |
| Other hardware | **Not supported** | Cameras, cellular, NFC, S Pen, fingerprint reader, sensors, haptics, etc. |

Charging operation was confirmed in earlier testing. The later `d2b58` telemetry capture showed USB input online and the battery at `Full`/99%; it did not measure charging current. The MAX77775 integration reports status only and does not control the charging path.

## Userspace integration

| Area | Status | Notes |
| --- | --- | --- |
| Phosh | **Working** | The Arch Linux ARM bring-up reaches the Phosh mobile desktop. |
| Squeekboard | **Working** | The e3q package provides Shift and Ctrl shortcuts, US/Russian short-tap switching, a long-press layout chooser, Russian URL/email layouts, and an English terminal layout. |
| Overview thumbnails | **Working** | Phoc `0.59.0-4` uses the render-node allocator patch; app previews appear in the overview. |
| Application launch notification | **Working** | A user service, path watcher and five-minute timer keep `StartupNotify=false` launcher overrides in sync with installed applications. |
| Display scale and orientation | **Incomplete** | The default scale is 250%. Applying later scale or orientation changes through the linear-alpha bridge is intermittent. |
| Network authentication | **Working** | The rootfs Polkit rule allows the dedicated `e3q-network` group to manage the listed NetworkManager actions without administrator prompts. |

## BOOT and rootfs records

The alpha 2 BOOT has SHA-256 `8ecdcffd924975d3ceb4fb9278ff371afbfacc0ac7c40ab1f96f9c6df99d0e79`. It reached Phosh on the phone and passed repeated authenticated USB CDC login/logout. The exact source commits and trees used for that image are in `boot-source.tar.zst` on the release page.

The source repository history starts from a clean import. Its source lock points to the current kernel companion snapshot. A separate host-only BOOT candidate passed structure, AVB and unpack round-trip checks but was not flashed; it is not the image shipped in alpha 2.

RC2 booted twice on S928BXXU5DZDP. Both boots loaded the Samsung ZAP from vendor, started Phosh and passed an OpenGL ES pixel check and 16 Vulkan buffer submissions on Adreno 750. The initial 16 GiB image matched its host hash before first boot.

The [alpha 2 release](../manifests/alpha2.sha256) uses the same BOOT. It booted on the same phone. The serial login reported BUILD_ID=alpha2. Phosh, Phoc, Squeekboard, the touch recovery timer, NetworkManager and Bluetooth were active. GLES returned the expected red pixel on FD750. Turnip completed 16 Vulkan submissions with 65,536 bytes verified. The Android BOOT readback matched the original after recovery. The compressed image expands to the recorded ext4 hash. See [rootfs integration](ROOTFS.md).
