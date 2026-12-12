<!-- SPDX-License-Identifier: CC-BY-4.0 -->
# Earlier hardware test results

These results document functions exercised on Linux builds before the release-source snapshot. They complement the current [hardware status](../STATUS.md).

| Component | Test result | Notes |
| --- | --- | --- |
| S3916 T5 touchscreen | A synchronized swipe on 2026-11-03 produced 271 evdev events, including X/Y coordinates and touch down/up. | The report-to-input module is included. Later touch and recovery tests are summarized in [touchscreen runtime results](touchscreen-runtime-20261123.md) and [S3916 recovery](s3916-recovery-20261127.md). |
| Adreno 750 | Mesa Freedreno OpenGL ES and Turnip Vulkan acceleration ran on the phone; a GPU benchmark was also run. | The benchmark result is not published here. |
| Bluetooth | A2DP audio played through Bluetooth headphones and an external speaker. | This is Bluetooth playback; built-in speaker audio is a separate, unsupported path. |
| Charging | Charging worked while Linux was running. | A later `d2b58` capture showed USB input online and battery status `Full` at 99%, but did not measure charge current. |
| DisplayPort | Kernel configuration, e3q DTS, Type-C alternate-mode support, and QMP USB/DP PHY integration are present. | No physical monitor test has been performed. |

Raw lab logs and captures are not included; this page summarizes the recorded results.
