<!-- SPDX-License-Identifier: CC-BY-4.0 -->
# Local early-boot inputs

Copy device.example.json to an ignored local file such as local/device.json and fill it from the phone and the rootfs image you intend to boot. The generator validates the identifiers and sizes and emits a header only under the build output directory. Do not commit that generated header or the device config.

The module map gives both the CPIO destination and the exact `modules_install` source path. Every module is rebuilt from the locked kernel source; the build does not reuse `.ko` artifacts. The three CS35L43-only modules are excluded because the selected kernel snapshot does not contain their reviewed source. Debug sections are stripped from copies before packaging; source and packed hashes are recorded.

Firmware entries are names only. The build accepts a user-provided directory and copies only allowlisted files. The default source checkout has no firmware blobs. The qca group enables the retained WCN7850 firmware set; adsp and audio are optional and support the experimental speaker path.
