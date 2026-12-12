<!-- SPDX-License-Identifier: CC-BY-4.0 -->
# USB CDC terminal access

The Linux root filesystem enables systemd's `serial-getty@ttyGS0.service` on
the USB CDC ACM gadget port. The getty displays the normal Linux login prompt
and returns to it after logout. The kernel/initramfs no longer starts a single
root shell before systemd, which previously left no replacement shell after
that process exited.

On macOS, find the current device node and open it with `screen`:

```sh
ls /dev/cu.usbmodem*
screen /dev/cu.usbmodem2101 115200
```

On Linux, look for `/dev/ttyACM*` and use the corresponding port, for example `screen /dev/ttyACM0 115200`. Use only one serial client at a time.

The port number can change on reconnect. Press Enter if the screen is blank. On alpha 2, log in as `e3q` with the [Linux password](INSTALLATION.md#7-first-linux-boot). Use `sudo` for administrative
commands; the root account remains locked and SSH is not required. Close the
`screen` session with `Ctrl-A`, then `\`, and confirm. Open the command again
afterward; a fresh login prompt is provided by systemd.

The rootfs overlay enables this using a symlink to the distro's
`serial-getty@.service` template. It does not ship a custom getty binary or
store credentials. The BusyBox inittab provides a shell only as the kernel's
default-init fallback when `/e3q-init` itself cannot be started. Once the C
PID1 is running, its failure path requests a Download-mode reboot and retries
if the request returns; it does not hand off to the inittab shell.

## Repeat login test before alpha 2

On 2026-11-27, BOOT
`8ecdcffd924975d3ceb4fb9278ff371afbfacc0ac7c40ab1f96f9c6df99d0e79` was
physically booted on SM-S928B. Two serial login sessions were opened from
macOS; each authenticated as the configured `e3q` account, ran a shell on
`/dev/ttyGS0`, and returned to `e3q login:` after logout. The first `screen`
process was closed and a new one opened while USB stayed connected. Physical
USB cable removal/reconnection was not tested. The device used its existing
rootfs with the release getty-enable symlink installed; the complete local
rootfs candidate was not copied onto the phone. See
[`usb-cdc-repeatability-20261127.md`](evidence/usb-cdc-repeatability-20261127.md)
for the serial test procedure and results.
