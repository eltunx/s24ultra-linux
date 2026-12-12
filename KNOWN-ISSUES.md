<!-- SPDX-License-Identifier: CC-BY-4.0 -->
# Known issues

## Display

Single-plane scanout shows fine stripes, including during early boot. The Phoc workaround needs two planes and a linear-alpha bridge. Changing the scale or rotating the screen can take several attempts. The default scale is 250%.

Brightness control and panel power cycling are missing. The rootfs disables automatic blanking and suspend.

## Touch input

An SPI/GPI timeout can interrupt touch input. The S3916 driver retries with increasing delays. If the worker exits, a [systemd timer](docs/TOUCHSCREEN.md) reloads the module. Recovery can take a few seconds.

## Audio and USB-C

Bluetooth audio works, but the built-in speakers remain silent. A successful PCM stream alone does not establish a working route to the amplifiers.

DisplayPort output still needs a test with an external monitor. For the [USB serial console](docs/USB-CDC.md), repeated login and logout work with the cable connected. Reopening the host terminal does not test physical cable removal.

## Power

The battery charges over USB. The read-only MAX77775 battery driver cannot report charging current or change charging policy.

## Booting to a text console

If Phosh never starts, check the [GPU loader](docs/FIRMWARE.md) and the [recovery steps](docs/INSTALLATION.md#troubleshooting). Alpha 2 expects the vendor firmware from S928BXXU5DZDP.

See [hardware status](docs/STATUS.md) for unsupported peripherals and [device preparation](docs/INSTALLATION.md) for bootloader restrictions.
