<!-- SPDX-License-Identifier: CC-BY-4.0 -->
# Installing Linux and returning to Android

This guide covers the **Galaxy S24 Ultra SM-S928B** (`e3q`). Android stays installed. Linux uses an ext4 image on the existing `userdata` partition. The bootloader starts whichever image is in `BOOT`, so switching systems means flashing that one partition. There is no boot menu and no need to repartition UFS.

**Alpha 2 requires an unlocked SM-S928B.** The tested Android build is **S928BXXU5DZDP**. Keep Android installed. The [GPU loader](FIRMWARE.md) reads a specific Samsung firmware file from the vendor partition. A different build can leave you at a text console.

[Prepare Android](#2-prepare-android) · [Back up BOOT](#4-back-up-android-boot) · [Copy the rootfs](#5-copy-the-rootfs) · [Boot Linux](#6-flash-linux-boot) · [Return to Android](#8-return-to-android)

## 1. Check the phone and prepare the files

- Check the model in **Settings → About phone** and the bootloader state in Download mode. This procedure requires an **already unlocked** bootloader. OEM unlocking availability varies by region, carrier and One UI version. The toggle alone does not mean the device is unlocked. Stop if it is locked or KG blocks custom binaries.
- Check the bootloader revision (BIT / SW REV) in Download mode. Keep a complete compatible Samsung firmware package for your model and CSC on the computer. Never downgrade a fused revision or select a BL from the Android build string alone.
- Back up your data off the phone. Unlocking normally wipes the device. The clean installation below **erases internal storage and disables userdata encryption**. Custom firmware can permanently trip the [Knox Warranty Bit](https://docs.samsungknox.com/admin/knox-platform-for-enterprise/faq/).
- Use a charged phone, a reliable USB data cable and a direct connection to the computer. Confirm you can enter Download mode with the buttons before writing anything.

### Choose your route

- **Already on the tested build with root and unencrypted F2FS userdata?** Verify the images below, then go straight to [step 3](#3-connect-from-the-host). Do not format data again.
- **Starting with stock Android?** Read [step 2](#2-prepare-android) in full before changing anything. The clean setup uses Odin on Windows and wipes the phone.
- **Only switching back to Android?** Go to [step 8](#8-return-to-android) with the backup from this phone.

### Entering Download mode

With the phone powered off, hold **Volume Up + Volume Down** while connecting USB to a computer. At the warning screen, release both buttons and briefly press **Volume Up** to continue. Do not long-press it to enter the bootloader unlock menu.

If the phone hangs, keep USB connected and hold **Side + Volume Down** until the screen goes black. Immediately switch to both volume keys and follow the same prompt. Never force a restart during a flash.

### Linux image requirements

Use a macOS or Linux shell for the commands below. Install Android Platform Tools (`adb`), Heimdall, Zstandard (`zstd`) and `shasum` before starting. The BOOT flash was tested with Heimdall 2.2.2 on macOS. Allow at least 18 GiB on the computer for Linux, plus space for Android recovery files. Keep more than 16 GiB free on the phone.

Get these three files from [alpha 2](https://github.com/eltunx/s24ultra-linux/releases/tag/v0.1.0-alpha.2) and open a terminal in the download directory. Leave the filenames unchanged.

| Download | Purpose |
| --- | --- |
| [boot.img](https://github.com/eltunx/s24ultra-linux/releases/download/v0.1.0-alpha.2/boot.img) | 96 MiB Linux BOOT image for step 6 |
| [rootfs.ext4.zst](https://github.com/eltunx/s24ultra-linux/releases/download/v0.1.0-alpha.2/rootfs.ext4.zst) | Compressed root filesystem for step 5 |
| [SHA256SUMS](https://github.com/eltunx/s24ultra-linux/releases/download/v0.1.0-alpha.2/SHA256SUMS) | Checksums for both downloads and the extracted image |

Check the downloads first, then decompress and verify all three entries. Use an empty directory so an older image cannot be mistaken for the new one.

```sh
grep -E '  (boot[.]img|rootfs[.]ext4[.]zst)$' SHA256SUMS | shasum -a 256 -c - &&
zstd -d rootfs.ext4.zst -o rootfs.ext4 &&
shasum -a 256 -c SHA256SUMS
```

Stop on any error. The final check must report `OK` for all three files. Compare with the [recorded hashes](../manifests/alpha2.sha256). Copy only the **extracted** `rootfs.ext4` to Android. Keep `boot.img` on the computer.

<details>
<summary>Building your own images instead of using alpha 2</summary>

The commands below use the default path `/data/e3q-linux/rootfs.ext4`. Prepare an uncompressed, unmounted ext4 image with the [device overlay](../rootfs-overlay/), [firmware](FIRMWARE.md) and an account you can log into. The reference image was 16 GiB. Leave additional space for Android.

Before [building BOOT](BUILD.md), check these values against [PID 1](../initramfs/src/e3q-init.c) and your ignored `local/device.json`.

| Input | Required value |
| --- | --- |
| `rootfs_uuid` | UUID of the ext4 filesystem inside the image. On Linux use `blkid -p -s UUID -o value rootfs.ext4`. |
| `rootfs_marker` | Exact bytes of `/etc/e3q-rootfs.id` in the image, without a trailing newline. |
| `rootfs_image_relative` | `e3q-linux/rootfs.ext4` relative to the root of userdata. |
| `stage_dir_relative` | A writable log directory, normally `e3q-linux/boot-attempt-001`. |
| Init and runtime | `/sbin/init` must point to `../lib/systemd/systemd`. PID 1 checks for executable `/usr/lib/systemd/systemd`, `/usr/bin/bash` and `/lib/ld-linux-aarch64.so.1`. |

Use your own AVB key and the kernel revision pinned by the integration checkout. Verify `package/boot.img` against `verification/build-manifest.json` in the build output. A host test image built with dummy configuration will fail the phone’s rootfs checks. The [build records](STATUS.md) distinguish the BOOT used on the phone from the clean build tested on the host.

</details>

## 2. Prepare Android

The Linux initramfs mounts the physical partition without Android’s decryption stack. Magisk alone does not make encrypted userdata readable. Metadata encryption can prevent the mount, and an fscrypt policy on the image can prevent access even if F2FS mounts.

### One-time clean setup used on the test phone

This is the One UI 8.5 configuration used on one SM-S928B. Check [jrkruse’s original USERDATA_AIO instructions and downloads](https://xdaforums.com/t/4660645/) for your exact firmware before proceeding. The package names below identify the tested combination. If your bootloader revision or package instructions differ, stop here. The KEEP_OEM_UNLOCK package cannot unlock a locked phone.

Download the matching stock firmware and the corresponding BL and USERDATA packages. Extract the outer ZIP or 7z archives on the computer. Keep the Odin `.tar` or `.tar.md5` files intact. Save the original stock BL with the recovery files.

| Odin slot | File used for the clean Android setup |
| --- | --- |
| BL | `BL_S928BXXU5DZDP_BIT_5_KEEP_OEM_UNLOCK_UI_8_5` from jrkruse, in place of the stock BL |
| AP | Stock AP from `S928BXXU5DZDP` |
| CP | Stock CP from the same package |
| CSC | Regular stock `CSC_…` from the matching regional package |
| USERDATA | `USERDATA_AIO_S928B_UI_9_FORCE_WIPE_VM_BOOTSYS_10_21_26_TWRP.tar.md5` |

The `UI_9` label is part of the AIO filename used with this DZDP build. Do not infer compatibility with other builds from the filename. The clean setup pairs regular CSC with FORCE_WIPE. Do not mix it with HOME_CSC or a NO_WIPE package.

1. Enter Download mode and open Odin on Windows. Wait for the connected device to appear in ID:COM.
2. Load the five files above. Leave PIT empty and **Re-Partition** off. Check the model and every slot before selecting **Start**.
3. Wait for **PASS**. Allow the AIO package to complete its automatic recovery reboots. If Odin reports a security or rollback error, stop and check the exact failed partition and firmware revision. Do not substitute a different BL by trial and error.
4. Once TWRP stays open, the reference setup used **Make RW (Ext4)**, waited for TWRP to restart, then ran **DFE**. Make RW changes Android system partitions. Linux only needs readable userdata. Make RW alone does not disable encryption.
5. For this clean FORCE_WIPE setup, select **Wipe → Format Data**, type `yes` and wait for completion. This erases internal storage. Follow the package instructions for Magisk, reboot to Android and finish setup.
6. Confirm Android boots normally and root works before installing Linux. Do not repeat this firmware procedure when switching systems.

## 3. Connect from the host

Run these commands on the computer in the directory from step 1. Use a single connected device. Enable USB debugging in Android, authorize the computer and grant the shell root access in Magisk.

```sh
adb devices
adb shell getprop ro.product.model
adb shell getprop ro.build.PDA
adb shell "su -c 'id'"
adb shell "su -c 'df -h /data'"
adb shell "su -c 'cat /proc/mounts'" | grep ' /data '
```

For alpha 2, check for one device listed as `device`, model `SM-S928B`, PDA `S928BXXU5DZDP` and `uid=0`. Stop if any check fails. The mount line should show `f2fs`. Android can mount encrypted storage too. This check alone cannot establish that the initramfs can read it. Use the same host shell for the following steps. Set the two paths to your actual files.

```sh
ROOTFS="$PWD/rootfs.ext4"
LINUX_BOOT="$PWD/boot.img"
wc -c "$ROOTFS" "$LINUX_BOOT"
shasum -a 256 "$ROOTFS" "$LINUX_BOOT"
```

The [BOOT profile](../kernel/configs/boot-profile.json) requires **100663296 bytes**. Compare the Linux BOOT hash with `SHA256SUMS` for alpha 2 or `boot_sha256` in your own build manifest. Stop on any mismatch.

## 4. Back up Android BOOT

Save the partition **after** Android setup and rooting. The stock image from AP may differ from the boot image that starts your current Android installation.

```sh
BACKUP=$(mktemp -d "$HOME/e3q-android-boot.XXXXXXXX")
printf 'Recovery directory: %s\n' "$BACKUP"
```

Check that the directory was created. Save its absolute path somewhere accessible while the phone is offline.

```sh
adb shell "su -c 'blockdev --getsize64 /dev/block/by-name/boot'"
adb exec-out "su -c 'cat /dev/block/by-name/boot'" > "$BACKUP/android-boot.img"
wc -c < "$BACKUP/android-boot.img"
adb shell "su -c 'sha256sum /dev/block/by-name/boot'"
shasum -a 256 "$BACKUP/android-boot.img"
```

Both sizes must equal **100663296** and both SHA-256 values must match. If the partition path is missing, stop. Do not guess a block device. Record the verified checksum, phone model and firmware build alongside the backup.

```sh
(cd "${BACKUP:?Set BACKUP to the saved recovery directory}" && shasum -a 256 android-boot.img > android-boot.sha256)
adb shell getprop ro.product.model > "$BACKUP/model.txt"
adb shell getprop ro.build.PDA > "$BACKUP/firmware.txt"
```

Keep this directory on the computer. Make a fresh backup after any Android update or change to BOOT.

## 5. Copy the rootfs

From Android, check the destination before transferring anything.

```sh
adb shell "su -c 'mkdir -p /data/e3q-linux && cd /data/e3q-linux && test ! -e rootfs.ext4 && test ! -e rootfs.ext4.partial && echo READY'"
```

Continue only if you see `READY`. An existing image may contain your Linux home directory. A `.partial` file may be an interrupted transfer. Inspect either before proceeding.

Stream the image directly to the destination without a second copy in shared storage. `-T` disables terminal processing and `set -C` prevents overwriting an existing regular file.

```sh
adb shell -T "su -c 'umask 077; set -C; cat > /data/e3q-linux/rootfs.ext4.partial'" < "$ROOTFS"
adb shell "su -c 'cd /data/e3q-linux && chown 0:0 rootfs.ext4.partial && chmod 0600 rootfs.ext4.partial && stat -c \"%u %g %a %h %s\" rootfs.ext4.partial && sha256sum rootfs.ext4.partial'"
```

The first four values must be `0 0 600 1` (owner, group, mode and link count). The fifth is the byte count, `17179869184` for a 16 GiB image. Compare the byte count and SHA-256 with the **host rootfs** from step 3. If either differs, leave the file under its partial name and do not flash.

```sh
adb shell "su -c 'cd /data/e3q-linux && test ! -e rootfs.ext4 && mv rootfs.ext4.partial rootfs.ext4 && sync && ls -l rootfs.ext4'"
```

Check that the final file is `/data/e3q-linux/rootfs.ext4`. PID 1 checks the file type, ownership, mode, link count, encryption, ext4 UUID and marker. A successful Android copy alone cannot establish that Linux can read encrypted storage.

## 6. Flash Linux BOOT

Check the recovery copy one last time. If you opened a new terminal, set `BACKUP` to the directory saved in step 4 and restore the `LINUX_BOOT` path from step 3.

```sh
(cd "${BACKUP:?Set BACKUP to the saved recovery directory}" && shasum -a 256 -c android-boot.sha256)
shasum -a 256 "$LINUX_BOOT"
```

Confirm `OK` for Android and the expected Linux hash. Close Odin and any other flashing tool. From Android, run the following command and wait for the Download screen.

```sh
adb reboot download
```

Flash **only BOOT**. Leave the cable connected until Heimdall finishes.

```sh
heimdall flash --BOOT "$LINUX_BOOT" --verbose
```

Look for `BOOT upload successful` and a normal session end. The phone should reboot automatically. Do not supply a PIT, enable repartitioning or flash BL, recovery, vbmeta or userdata during this step.

<details>
<summary>Odin or Brokkr packaging</summary>

The hardware test used raw `boot.img` with Heimdall. For Odin or Brokkr, use a verified BOOT-only `.tar` or `.tar.md5` containing exactly one entry named `boot.img` in **AP**. Verify the embedded image against the original SHA-256. Leave every other slot empty and Re-Partition off. Renaming a raw image does not create a tar archive. This package format was checked on the host only.

</details>

## 7. First Linux boot

The kernel starts the initramfs, mounts userdata and switches to the ext4 image. With the reference desktop, Phosh appears after the kernel console. Fine stripes during early boot are a [known display issue](../KNOWN-ISSUES.md).

Alpha 2 starts Phosh automatically as `e3q`. The initial password is `1234` for the lock screen, sudo and USB serial login. Open Terminal and run `passwd` immediately. Anyone with USB access and the default password can log in and use sudo. Automatic login and unencrypted storage still leave your files accessible to someone with the phone.

From a Linux terminal on the phone or the [USB serial console](USB-CDC.md), check the running system.

```sh
uname -r
findmnt /
systemctl --failed
```

Expect an ext4 root on a loop device. A text login prompt means Linux reached userspace. If Phosh does not start, inspect `systemctl status greetd` and `journalctl -b -u greetd` before reflashing.

## 8. Return to Android

In a **Linux terminal on the phone** or an authenticated USB serial session, run

```sh
sudo reboot download
```

If Linux cannot start, use the [hardware buttons](#entering-download-mode). There is no timed reboot. Once the Download screen appears, switch to the **host computer**. In a new terminal, set `BACKUP` to your actual directory from step 4. For example, replace `XXXXXXXX` below with the suffix printed when you made the backup.

```sh
BACKUP="$HOME/e3q-android-boot.XXXXXXXX"
cat "$BACKUP/model.txt" "$BACKUP/firmware.txt"
```

Confirm that the model and firmware match your phone. The command below checks the image before writing it.

```sh
(cd "${BACKUP:?Set BACKUP to the saved recovery directory}" && shasum -a 256 -c android-boot.sha256 && heimdall flash --BOOT android-boot.img --verbose)
```

Wait for Android to start. Check the firmware version and access to your files. With the other partitions unchanged, restoring BOOT leaves the Linux image in place. To boot Linux again on the same setup, repeat step 6. No further formatting or copying is needed. Restoring BOOT does not re-enable encryption, relock the bootloader or reset Knox.

## Troubleshooting

If the console works but Phosh never starts, check `systemctl status e3q-android-zap` and `journalctl -b -u e3q-android-zap`. The [firmware loader](FIRMWARE.md) stops the desktop when vendor metadata or the Samsung GPU firmware does not match. Restore your Android BOOT using step 8.

| Symptom | What to check |
| --- | --- |
| Phone returns to Download mode | A fatal PID 1 error can request Download mode. Restore Android BOOT and inspect the stage log below. A failure before userdata mounts may leave no new log. |
| Rootfs rejected | Check the exact filename, F2FS access, fscrypt, owner, mode, link count, ext4 UUID and marker. A trailing newline in the marker fails the comparison. |
| No serial login | Check [CDC setup](USB-CDC.md) and the getty service in the rootfs. The early boot code does not start a root shell. |
| Android fails after restoring BOOT | Confirm the backup belongs to this phone and firmware. If other partitions changed, BOOT alone may be insufficient. Use the matching full firmware recovery procedure. A full restore can erase userdata, including Linux. |

After returning to Android, read the log for the `stage_dir_relative` used at build time. With the example configuration, run

```sh
adb shell "su -c 'cat /data/e3q-linux/boot-attempt-001/pid1-stage.log'"
```

Check that the log belongs to the latest attempt. Remove device identifiers and personal paths before [sharing a report](../CONTRIBUTING.md).
