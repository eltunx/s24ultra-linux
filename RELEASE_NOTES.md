<!-- SPDX-License-Identifier: CC-BY-4.0 -->
# Native Linux for Galaxy S24 Ultra · v0.1.0-alpha.2

Linux 7.2 boots directly into Phosh on the Galaxy S24 Ultra **SM-S928B**. This release includes a 16 GiB root filesystem based on Arch Linux ARM. Adreno 750 acceleration works with Freedreno and Turnip.

## Install alpha 2

**[Read the installation and recovery guide](docs/INSTALLATION.md) before flashing.** The tested Android build is **S928BXXU5DZDP**. You need an unlocked bootloader, root access in Android and unencrypted F2FS userdata. Preparing the phone can erase internal storage. Keep Android installed. Linux loads the GPU firmware from its vendor partition at boot.

Download only these three files for installation.

| File | Download size | Use |
| --- | ---: | --- |
| [boot.img](https://github.com/eltunx/s24ultra-linux/releases/download/v0.1.0-alpha.2/boot.img) | 96 MiB | Flash to BOOT after copying the rootfs |
| [rootfs.ext4.zst](https://github.com/eltunx/s24ultra-linux/releases/download/v0.1.0-alpha.2/rootfs.ext4.zst) | 824.8 MiB | Extract on the computer to get `rootfs.ext4` |
| [SHA256SUMS](https://github.com/eltunx/s24ultra-linux/releases/download/v0.1.0-alpha.2/SHA256SUMS) | 235 bytes | Verify the downloads and the extracted filesystem |

Back up your own Android BOOT first. Copy the extracted image to `/data/e3q-linux/rootfs.ext4` and check its SHA-256 on the phone before flashing. [Returning to Android](docs/INSTALLATION.md#8-return-to-android) requires the saved BOOT image.

Phosh starts automatically. The initial login is `e3q` with password `1234`. Run `passwd` immediately. The same account has sudo access over USB serial.

## Limitations

Built-in audio, cellular service and cameras are unavailable. Bluetooth audio works. Brightness is fixed. The console shows stripes and changing scale or orientation can take several attempts. See [hardware status](docs/STATUS.md) and [known issues](KNOWN-ISSUES.md).

## Sources and licenses

The three source archives and `SOURCES.sha256` are for developers. Verify them with `sha256sum -c SOURCES.sha256` before extraction.

- `boot-source.tar.zst` contains the exact kernel and integration snapshots for the shipped BOOT. Follow the enclosed README on a case-sensitive filesystem. GitHub’s automatic ZIP and tar.gz downloads contain only the integration repository at the tag.
- Extract `userspace.tar.zst`, then unpack `distfiles.tar.zst` inside the resulting `userspace` directory. See `README.md` for package recipes, patches and third-party notices.
- See [build provenance](docs/PROVENANCE.md) and [licensing](docs/LICENSING.md).
- Firmware in the image is for the corresponding chipsets only. The license files are in `/usr/share/licenses/e3q-firmware`. The FDK AAC notice is in `/usr/share/licenses/libfdk-aac/NOTICE`.

### Additional source downloads

These upstream archives go with the recipes and local patches in the userspace kit. Please report a broken source link in [Issues](https://github.com/eltunx/s24ultra-linux/issues).

- [GCC runtime libraries, revision 301eb08fa2c5](https://github.com/gcc-mirror/gcc/archive/301eb08fa2c5b6f3045260bf1294c2e2bacbcd90.tar.gz)
- [Ghostscript 10.08.0](https://github.com/ArtifexSoftware/ghostpdl-downloads/releases/download/gs10080/ghostscript-10.08.0.tar.xz)
- [SpiderMonkey from Firefox 140.17.0 ESR](https://archive.mozilla.org/pub/firefox/releases/140.17.0esr/source/firefox-140.17.0esr.source.tar.xz)
- [Linux 7.3 userspace headers](https://www.kernel.org/pub/linux/kernel/v7.x/linux-7.3.tar.xz)
- [NSS 3.132](https://archive.mozilla.org/pub/security/nss/releases/NSS_3_132_RTM/src/nss-3.132.tar.gz)
