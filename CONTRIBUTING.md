<!-- SPDX-License-Identifier: CC-BY-4.0 -->
# Contributing

Use the [issue forms](https://github.com/eltunx/s24ultra-linux/issues/new/choose) to report a bug, share a hardware test or propose a change. Check [known issues](KNOWN-ISSUES.md) and the [roadmap](ROADMAP.md) first.

## Reporting a problem

Include the steps to reproduce it, what you expected and what happened. For a build failure, include the command, toolchain version and first relevant error.

For phone tests, include the model, source revisions, BOOT SHA-256 and rootfs version if available. Say which functions you tried on the phone and which checks ran on the host. See [testing](docs/TESTING.md).

Trim logs to the relevant lines. Remove serial numbers, IMEIs, UUIDs, account names, network details, private paths and credentials from logs and screenshots.

## Sending patches

Send device tree and in-tree driver changes to the [kernel repository](https://github.com/eltunx/s24ultra-linux-kernel). The external S3916 module, kernel configuration, initramfs, rootfs overlay and packaging belong here.

Keep each patch focused. Explain the problem and include the command or steps you used to check the fix. Link related changes across repositories.

Keep copyright notices, SPDX identifiers and licenses intact. For borrowed code, identify the original files, revision and license. Original project code uses GPL-2.0-only and original documentation uses CC BY 4.0. See [licensing and attribution](docs/LICENSING.md).

Keep images, firmware, keys, device configurations, raw dumps and research archives out of Git.
