<!-- SPDX-License-Identifier: CC-BY-4.0 -->
# BOOT d2b58 runtime evidence

**Date:** 2026-11-21
**Target:** Samsung Galaxy S24 Ultra SM-S928B
**BOOT SHA-256:** <code>d2b58fd13c998ff57e68952564a303ef6111755715a5529ccb0ae4a02576bd35</code>

The BOOT-only Heimdall operation completed, and Linux reached Phosh. The build manifest initially listed the candidate as untested; this record documents the subsequent hardware run.

## Wi-Fi

- WCN7850 interface <code>wlp1s0</code> was up and associated.
- Linux had an IPv4 address and default route.
- One IPv4 ping to <code>1.1.1.1</code> passed (6.98 ms, 0% packet loss).
- DNS resolution for <code>archlinux.org</code> succeeded.

SSID, BSSID, and the phone's local IP address are intentionally omitted.

## Battery and USB input

- MAX77775 battery supply: present, 99%, 4,348,750 µV, status <code>Full</code>.
- MAX77775 USB supply: <code>ONLINE=1</code>.
- UPower reported line power online and <code>on-battery: no</code>.
- The driver does not expose <code>current_now</code> or <code>charge_now</code>; charging current was not measured.

The capture confirms battery telemetry and USB input presence. Because the driver exposes no current field, it does not show the charging current.

## Build identity

- Kernel: <code>7.2.0-e3q+</code>.
- Kernel commit/tree: <code>62664616c831d664321be2c5689ff5310c96d7ae</code> / <code>3b8777313ed8140b2886c33e040b93c9b47e6703</code>.
- Main source commit/tree: <code>412ac05788827964aee6c1fd976a1dfc0d6314b1</code> / <code>8ab022adcc737f5577ea36411a4f7fe0aacd49a5</code>.
- BOOT: 96 MiB, Android header v4, embedded initramfs, verified SHA256_RSA4096 AVB footer, kernel and ramdisk unpack round-trip passed.

This is a sanitized summary. Build manifests and host logs remain in the local research archive.
