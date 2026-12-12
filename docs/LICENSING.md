<!-- SPDX-License-Identifier: CC-BY-4.0 -->
# Licensing and attribution

## Integration repository

Project-original code and tooling use **GPL-2.0-only**; see [`LICENSE`](../LICENSE). Original documentation uses **CC BY 4.0**; see [`LICENSE-DOCS`](../LICENSE-DOCS). Existing per-file SPDX identifiers, copyright notices, and third-party licenses remain in force. The repository-wide licenses do not relicense upstream code.

## Kernel companion

The kernel repository preserves Linux `COPYING`, per-file SPDX identifiers, copyright lines, and other notices. It is a source snapshot with a parentless Git history, not a sole-authored or ancestry-verified kernel fork. See the kernel [`SOURCE_PROVENANCE.md`](https://github.com/eltunx/s24ultra-linux-kernel/blob/main/SOURCE_PROVENANCE.md).

## S3916 T5 input module

The `e3q_s3916_report_input.c` module implements SPI/GENI transport, controller lifecycle, recovery, and Linux input integration. The surviving R7A→R7F→T3/T4/T5 source chain contains no original Git commit or named author. The driver uses the repository's GPL-2.0-only license and retains its existing SPDX identifier.

The parser adapts Samsung's GPL version 2 Synaptics e3q implementation: its 16-byte `sec_touch_event_data` layout, coordinate mapping, and TouchComm report-field extraction order. These sections were compared with the Samsung SM8650 source snapshot at commit `6be2ff6f6c271b2ffd3295a572439a16c6c513d8`. The parser uses explicit byte masks rather than compiler bitfields and adds payload-length, capacity, TID, and duplicate-record checks. The parser header retains Samsung's `Copyright (C) 2022 Samsung Electronics Co., Ltd.` notice and GPL-2.0-only SPDX identifier. See [S3916 source provenance](evidence/s3916-source-provenance-20261127.md) for source paths and hashes.

The recovered T5 C source was 46,276 bytes with SHA-256 `4c9379b6eef36cdd04793a2580b8d5e6bd2aee0d381ebb651ac66b9c77f7a2ca`. The release driver adds a named four-byte command-frame constant, moves diagnostic hex buffers from a large kernel stack frame into a `kzalloc`-backed structure, and adds bounded retry/recovery for transient SPI `-ETIMEDOUT`/`-EIO`. The T5 parser baseline SHA-256 is `0acaeb102059d7709b7efcf5166caddf6d1bf2952288920af4aaf642af336163`; its release header now includes Samsung's attribution. The recovered Makefile SHA-256 is `6b2859f1aee10b33bcca39de6feb57d458c16fc9523c2f933c70d99d5ce18a61`, and its build rule is unchanged. The T5 build recipe's `source_sha` value rejects the T4 parent; it is not a T5 source hash. The saved verification record identifies the T5 C source hash above.

The public Linux `synaptics_tcm_i2c` driver is a separate Generation-1 I2C implementation, not the source of this e3q SPI/GENI module. Runtime captures document behavior; source lineage and licensing are documented separately.

## MAX77775

The MFD and read-only battery driver retain their existing `GPL-2.0-only` identifiers and `Copyright 2026 Eltun Mamedov` notices. The release snapshot does not include the original feature-branch Git objects, so its import commit does not identify the author of every line. The placeholder module-author string `codex@local` has been removed; the verified author name remains. The driver is read-only: it reads battery and USB-input telemetry and does not write PMIC registers or control charging.

## TUSB2E11

The e3q DTS contains a `ti,tusb2e11` node referenced by the USB PHY, and the kernel configuration enables `CONFIG_PHY_TI_TUSB2E11`. The driver and binding are required by this integration. The Generic PHY implementation adapts the Samsung e3q register/tuning contract and TI's public datasheet. Earlier notes cited two short hashes as upstream additions, but neither resolves in `torvalds/linux` and the files are absent from official Linux v7.2; those hashes are not used as provenance. The binding keeps its `(GPL-2.0-only OR BSD-2-Clause)` identifier and the driver keeps its GPL-2.0 notice. The invalid local maintainer placeholder was replaced by the project GitHub account as a contact, not as an authorship statement. Historical compile and schema checks passed; physical repeater operation has not been tested.

## Upstream and third-party materials

- Kernel files retain their original SPDX identifiers and copyright notices; no kernel-wide relicensing is implied.
- BusyBox, AOSP `mkbootimg`, and AOSP AVB tools are pinned fetch-only dependencies and are not copied into this repository.
- Credential-shaped examples and test keys in the kernel tree are upstream test material, not project credentials. Their blob identities were checked during the release security review, and they remain under the kernel source-tree licenses.
- The Git trees contain no Samsung/Qualcomm firmware payloads, Android or rootfs images, private keys, device dumps, real storage identifiers, or local machine configuration. Alpha 2 attaches the BOOT and rootfs images to its release and includes the required source and firmware notices.


## Alpha 2 downloads

The [release](https://github.com/eltunx/s24ultra-linux/releases/tag/v0.1.0-alpha.2) pairs the images with source archives and direct links to pinned upstream sources. See `userspace/packages.json` for the package versions and recipes. The BOOT archive includes matching kernel and integration trees, plus BusyBox and glibc sources. Use the archive to study the shipped image and the repositories for new builds.

The wireless and GPU firmware is for compatible chipsets only. Keep the firmware terms and notices in `/usr/share/licenses/e3q-firmware` with the files. The FDK AAC license and patent terms are in `/usr/share/licenses/libfdk-aac/NOTICE`. Samsung ZAP comes from the phone at boot. See [Firmware](FIRMWARE.md).
