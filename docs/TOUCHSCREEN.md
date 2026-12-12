<!-- SPDX-License-Identifier: CC-BY-4.0 -->
# S3916 touchscreen

The SM-S928B touchscreen is a Samsung S3916 T5 connected over the Qualcomm
GENI SPI controller. The device tree provides the panel supply rails; the
external `e3q_s3916_report_input` module identifies/configures the controller
and maps Samsung coordinate reports to Linux multitouch input. The initramfs
loads the GENI SPI and S3916 modules. The rootfs `e3q-touch.service` triggers
the report worker after boot.

The project-specific SPI/GENI driver and its recovery lineage are documented in
[S3916 source provenance](evidence/s3916-source-provenance-20261127.md). Its
coordinate and TouchComm bit parsing adapts Samsung GPL-2 source and preserves
Samsung's copyright notice in the parser header; the transport and Linux input
integration were developed in this project. No individual author is claimed
where the surviving source bundle has no author record.

## Intermittent failure and recovery

A live failure capture showed the S3916 worker stop after an SPI transfer
returned `-ETIMEDOUT` (`-110`). The kernel logged a SPI transfer timeout,
followed by GPI channel STOP completion timeouts while the SPI driver cleaned
up the failed DMA transfer. The capture shows the cleanup timeouts after the
failed transfer; it does not identify why GENI/GPI stalled.
The worker previously moved to terminal `DONE`, while its `Type=oneshot`
systemd unit remained `active (exited)`, leaving no process to restart touch.

The driver now retries only transport failures `-ETIMEDOUT` and `-EIO`. Each
attempt completes the existing cleanup path (including releasing any active
input slots, attempting report-disable, and turning off the S3916 rails), waits
with capped exponential backoff (1, 2, 4, 8, 16, then at most 30 seconds), and
runs controller identification/configuration again. It does not reboot Linux
or reset the unrelated SPI controller. Sysfs status reports cumulative
`recovery_attempts`, `recovery_successes`, `recovery_streak`, and
`last_recovery_spi_rc`.

The rootfs overlay also supplies `e3q-touch-recover.timer` as a fallback for a
worker that reaches terminal `DONE` for a non-retryable reason. If enabled,
the timer checks that the touch service is active, serializes recovery with a
lock, rate-limits module reloads, reloads only S3916, and waits for
`RUNNING/ARMED`. It does not reboot the phone. This fallback is included in
the rootfs assembly recipe; it was not installed by the temporary module test.

## Recovery tests

The on-device capture recorded `response_header_spi_rc=-110` after 457,604
touch polls and 5,290 touch reports. Reloading only the S3916 module and
restarting its service restored touch response.

The new external module was built against the existing ARM64 `7.2.0-e3q+`
kernel build tree. A separate test-only build injected one synthetic
`-ETIMEDOUT` after three touch polls. On the phone it completed cleanup,
retried automatically, and reported `RUNNING/ARMED`, one recovery attempt,
one recovery success, and `last_recovery_spi_rc=-110`; taps and swipes worked
again. The synthetic injection tests the worker recovery
path but does not simulate a real GENI/GPI DMA timeout.

The production build (without the injection hook) then ran on the phone for
17 minutes, sampled every 30 seconds. All 35 samples remained
`RUNNING/ARMED`, with zero recovery attempts and no new SPI/GPI timeout in the
kernel journal. Touch responded after both the injected-fault recovery and the
final production-module reload.

The rootfs recovery script was exercised by a temporary timer under `/run` in
an earlier module test. On 2026-11-27 the release BOOT
`2436f0ebb4d5b04149d21384a626e460199c6969c39abe76f922925b3b463d31` was
physically booted on SM-S928B with the recovery overlay installed in the
existing active rootfs. The device rootfs identity matched the local release
rootfs candidate; the active image was not replaced wholesale. Phosh and the
touch worker started normally. A controlled stop through the existing
`e3q-touch-stop` interface reached terminal worker state; the enabled systemd
timer reloaded only S3916 and journaled `S3916 worker re-armed successfully`.
After 18 seconds the worker was back at `RUNNING/ARMED`, the service and timer
were active, and the phone had not rebooted. Taps and swipes worked after this
recovery. This validates the terminal-worker fallback
on the release BOOT; it is not a new reproduction of a physical SPI/GPI fault.

On the same boot, WCN7850 association, IPv4 traffic and DNS passed; the
MAX77775 battery and USB-input supplies were visible; Bluetooth controller,
Phosh/Phoc, USB CDC root shell, and the userdata UFS/F2FS mount were present.
No GPU benchmark or DisplayPort test was performed as part of this S3916
validation.

The initiating controller/DMA fault is still unlocalized. No change was made
to the in-tree SPI/GPI controller, interrupt routing, or device-tree wiring.
The recovery path mitigates a detected transfer error; it does not claim to
remove the underlying hardware/driver trigger. See the matching kernel source
and recovery units under `kernel/external/e3q-s3916/` and
`rootfs-overlay/usr/lib/systemd/system/`.
