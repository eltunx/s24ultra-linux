<!-- SPDX-License-Identifier: CC-BY-4.0 -->
# Shutdown and reboot behavior

## Diagnosis

The long delay came from `systemd-shutdown` waiting for the initramfs-started interactive Bash attached to `/dev/ttyGS0`. A pstore trace showed Bash still present during the remaining-process wait; it was killed after roughly 80 seconds. DWC3 shutdown, syscore callbacks, and restart then completed in about 0.12 seconds. The measured delay was before the kernel device/syscore/restart sequence, not in DWC3 runtime PM or PSCI.

A Bash `SIGTERM` trap alone did not fix the blocked serial input case. A small PID1 supervisor that killed its Bash child on shutdown signals reached Phosh, and several reboots without USB completed promptly. That implementation remains in the research history, not in the current CDC BOOT.

## Serial login under systemd

The CDC BOOT removes the early one-shot root shell. PID1 records gadget state and hands over to systemd; the rootfs enables `serial-getty@ttyGS0.service`. Logout returns to a fresh login prompt, and systemd manages the serial-session lifecycle.

BOOT `8ecdcffd924975d3ceb4fb9278ff371afbfacc0ac7c40ab1f96f9c6df99d0e79` was booted and its getty passed repeated login/logout cycles. The no-USB reboot tests were performed on the earlier supervisor candidate, not this BOOT. No kernel DWC3, syscore, or PSCI code changed for the fix.

See the sanitized [shutdown investigation evidence](evidence/shutdown-reboot-20261126.md) and [USB CDC validation](evidence/usb-cdc-repeatability-20261127.md).
