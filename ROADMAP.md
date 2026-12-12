<!-- SPDX-License-Identifier: CC-BY-4.0 -->
# Roadmap

## Display and input

- Fix striping in single-plane scanout so the console and other compositors also get a clean image.
- Add brightness control and reliable panel power cycling.
- Trace the SPI/GPI timeout that interrupts [S3916 touch reports](docs/TOUCHSCREEN.md).

## Audio and external displays

- Complete the playback route from the Qualcomm DSP to the CS35L43 amplifiers with speaker protection enabled.
- Test USB-C DisplayPort with a known-good cable and monitor.

## Reproducible builds

- Pin the remaining packages and post-install steps for a [complete rootfs build](docs/ROOTFS.md). Document how to supply firmware that cannot be redistributed.
- Extend the [alpha 2 boot test](docs/TESTING.md#alpha-2-boot-test) to check display, touch recovery, networking, Bluetooth, battery reporting and USB login together. Repeat shutdown and suspend tests with and without USB.

## Kernel work

Separate board support into patches suitable for upstream review. Camera, modem, NFC and S Pen support remain open.

See [known issues](KNOWN-ISSUES.md) for current limitations and [contributing](CONTRIBUTING.md) for how to share a fix or test result.
