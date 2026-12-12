<!-- SPDX-License-Identifier: CC-BY-4.0 -->
# S3916 driver provenance and licensing

The S3916 module connects the Galaxy S24 Ultra touchscreen to Linux input over
the Qualcomm GENI SPI controller. This note records the source lineage,
Samsung-derived parser code, and license details.

## Finding

The module is a project-developed Linux input integration. Its surviving
source chain starts with read-only S3916 protocol probes, then adds a
report-to-input driver, Samsung SEC C1 coordinate-event handling, and the
continuous worker/recovery path. The release does not contain Samsung's
Synaptics driver. The parser adapts GPL-2 code for Samsung's 16-byte SEC
coordinate-event layout and field semantics, plus the bit/chunk ordering used
by Samsung's TouchComm report-field extractor.

The recovered development files are untracked artifacts, not commits in the
available Git history. They contain no named individual author or file-level
copyright claimant. Project-original code uses GPL-2.0-only. The Samsung-derived
parser remains under GPL version 2 with Samsung's copyright attribution
retained. The release import commit records the snapshot importer, not the
author of every source file.

## Project source lineage

The following source copies and saved build records were inspected on the
read-only Lexar research volume. Hashes identify file contents, not authors.

| Stage | Source identity | What it establishes |
| --- | --- | --- |
| R7A read-only header probe | `e3q_s3916_ro_header.c`, SHA-256 `c503cbd2fb522da7a13b4ca7f2859e5fac2ad53f44e7dd59574cec799f201df3` | Earliest located project helper for the S3916 TCM/SPI path; read-only probe, not a Linux input driver. |
| R7F1 | `e3q_s3916_report_input.c`, SHA-256 `c9a3449cd96f603525ca59a7df80130ff7a731cf8b78a17f27f97ad90853ea03` | First located report-to-Linux-input implementation. |
| R7F5 | source SHA-256 `9efc706bf8df38387b2cf12d89918cef5011f86fd61ab6e9d543dc8957833e8c`; parser SHA-256 `0acaeb102059d7709b7efcf5166caddf6d1bf2952288920af4aaf642af336163` | Adds C1 SEC coordinate-event handling. The pinned source gate records the Samsung layout analysis and fail-closed parser/build criteria. |
| T3/T4 | T3 source SHA-256 `9a15648733ee0e14ca643b7cb3776d069baa25cafd8288947bab2e5afc6cdce5`; T4 variants include `7bbd33f4a95187f1ec86791c82f2f6f89655fe1babfcb0daf156d3ec84e2e3b9` and `4f2c05930b0a35a66ce39044e9a9b066291a4e6613fddc0b3309fb4c29beb6f5` | Project iterations around report draining, slot semantics, and controller lifecycle. T3's parser is byte-identical to the R7F5 parser. |
| T5 recovered source | C SHA-256 `4c9379b6eef36cdd04793a2580b8d5e6bd2aee0d381ebb651ac66b9c77f7a2ca` (46,276 bytes); parser SHA-256 `0acaeb102059d7709b7efcf5166caddf6d1bf2952288920af4aaf642af336163`; Makefile SHA-256 `6b2859f1aee10b33bcca39de6feb57d458c16fc9523c2f933c70d99d5ce18a61` | Exact recovered source, parser, and build rule from the T5 bundle. The bundle has no source Git commit or named author. |
| T6 retry experiment | source SHA-256 `7e525c047194566b214615bb57bc548b78e73ef9e39a01fcc2e0d686547aa14b` | Separate experiment; its transport retry path was inconclusive and is not the basis for claiming current release behavior. |
| Current release driver/parser | C SHA-256 `3069f3a6c64a08e2be64ffac2ba065fb2a412089b9f4934e7548e4ec709df6a5`; parser SHA-256 `711a4cb3edfed803f6465115c42ce89fbe4630cf21571df748dd7571bd64bab0`; C source 49,697 bytes | T5-derived project driver with a named four-byte command-frame constant, heap-backed diagnostic formatting storage, and bounded retry/recovery for transient SPI errors. |

The T5 build script's variable called `source_sha` contains the T4 parent's
hash and is checked with an inequality (`actual source hash != parent hash`).
It is a stale-parent rejection guard, not a T5 source pin. The T5
`offline-verification.txt` records the actual source hash as
`4c9379b6...`, matching the recovered C file. The source lock labels this as
`recovered_t5_source_sha256`; the T5 project copy is not an upstream source
file.

The Samsung source gate used commit `6be2ff6f6c271b2ffd3295a572439a16c6c513d8`,
tree `e948bd262483dbcf905b554c8296800056c07cc8`, and hashed the compared
inputs.

## Samsung-derived parser boundary

The pinned source is a Samsung S928B OSS snapshot mirrored in the
[`samsung-sm8650/opensource` repository](https://github.com/samsung-sm8650/opensource),
a community mirror rather than Samsung's official GitHub organization.
The compared source files identify their own Samsung copyright and GPL-2
license:

| Samsung source file at the pinned commit | SHA-256 | Use in the release parser |
| --- | --- | --- |
| [`synaptics_reg.h`](https://github.com/samsung-sm8650/opensource/blob/6be2ff6f6c271b2ffd3295a572439a16c6c513d8/kernel_platform/msm-kernel/drivers/input/sec_input/synaptics/synaptics_reg.h) | `0156fd6003a37c2eb8d417921d7ca76fbfe8bd81fa9d00fbcb91ab7a53a414aa` | Defines SEC C1 coordinate-event and C2 status-event identifiers. |
| [`synaptics_dev.h`](https://github.com/samsung-sm8650/opensource/blob/6be2ff6f6c271b2ffd3295a572439a16c6c513d8/kernel_platform/msm-kernel/drivers/input/sec_input/synaptics/synaptics_dev.h) | `4397ef99c6e67f4e1281fa674cd82fe1d23814057c42834bc2561f30ce1fe141` | Defines packed `sec_touch_event_data`, a 16-byte record with TID/action, packed X/Y low bits, major/minor, Z, and touch type. |
| [`synaptics_interrupt.c`](https://github.com/samsung-sm8650/opensource/blob/6be2ff6f6c271b2ffd3295a572439a16c6c513d8/kernel_platform/msm-kernel/drivers/input/sec_input/synaptics/synaptics_interrupt.c) | `1b6f80159a8ca143eeb87876ef002c04bd9e62f09afd6f8bcbedcbdb42dee541` | `synaptics_ts_coord_parsing()` maps the structure to coordinates and contact semantics; the report-field extractor supplies the bit/chunk ordering used by project `e3q_report_get_bits()`. |
| [`sec_input.h`](https://github.com/samsung-sm8650/opensource/blob/6be2ff6f6c271b2ffd3295a572439a16c6c513d8/kernel_platform/msm-kernel/drivers/input/sec_input/sec_input.h) | `b25b299397d53213bb08b700b5888eb4d0b389ce3045c06a25761f04a0ae1547` | Shared SEC input types and constants used to check semantics. |
| [`sec_input.c`](https://github.com/samsung-sm8650/opensource/blob/6be2ff6f6c271b2ffd3295a572439a16c6c513d8/kernel_platform/msm-kernel/drivers/input/sec_input/sec_input.c) | `a276aad60aa018f4aeab769c044b40eb2430709f86ec6718ab740fc7b78d46ea` | Shared slot/event handling used to compare Samsung's contact lifecycle. |

In `e3q_s3916_report_parser.h`, `e3q_parse_sec_coordinate_payload()` converts
the Samsung SEC field layout using explicit byte masks instead of C
implementation-defined bitfields. `e3q_report_get_bits()` adapts Samsung's
bit/chunk walk for report fields. The project adds fail-closed payload-length,
capacity, TID-range, duplicate-TID, and report-shape checks. The records
identify derivation; they are not a verbatim copy of Samsung's driver or
parser. Samsung's 2022 copyright notice now appears in the release parser
header beside its GPL-2.0-only SPDX identifier.

The Samsung source uses the SPDX identifier `GPL-2.0` and says redistribution
is under GNU GPL version 2. The release uses the more explicit
`GPL-2.0-only` identifier for the derived parser and carries the root GPL-2.0
license text. No firmware, calibration, NVM, OTP, or proprietary Samsung
touch payload is included in this driver.

## Comparison with the upstream proposal

The recent [Linux `synaptics_tcm_i2c` proposal](https://lkml.iu.edu/2609.1/06647.html) is a Generation-1 Synaptics
TouchComm implementation for I2C controllers such as S3908 on OnePlus devices.
Its transport, target controller, and driver architecture differ from this
S24 Ultra S3916 SPI/GENI integration. The development dates overlap, so dates
alone do not establish source direction. The release module uses the e3q
SPI/GENI path and Samsung C1 semantics; no code from that patch series appears
in the release source. The implementations share the TouchComm protocol family
and Linux input API.

## Authorship, license, and distribution status

- **Project driver and Makefile:** project-developed source. The recovered
  artifacts and available Git history contain no individual author or
  file-level copyright claimant. The existing project SPDX notices are
  retained, and the code is distributed under GPL-2.0-only.
- **Samsung-derived parser portions:** GPL version 2 with Samsung's 2022
  copyright preserved. The parser's project-specific checks and adaptations
  remain under the same GPL-2.0-only file license. The attribution and exact
  source identity are present in the source header, this document, and
  `kernel/configs/source-lock.json`.
- **Git commit identity:** the parentless release commit records who imported
  the source snapshot; it does not attribute the S3916 module or Samsung-derived
  parser to one author.
- **Redistribution:** the source retains Samsung's GPL-2 attribution, and the
  project driver uses GPL-2.0-only. The original individual author is unknown.

## Available source records

The original T5 C file is untracked in the available research Git tree, and
`git log --all --full-history` contains no commit for that path. The recovered
source files, hashes, build manifests, and reports identify the development
chain, but do not name the original individual author.

The T5 host build and November 3 evdev capture document earlier development.
The later recovery test and touch response are recorded in
[`TOUCHSCREEN.md`](../TOUCHSCREEN.md).
