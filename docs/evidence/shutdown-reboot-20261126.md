<!-- SPDX-License-Identifier: CC-BY-4.0 -->
# Shutdown/reboot investigation evidence — 2026-11-26

The saved pstore trace for the TERM-trap-only attempt showed `systemd-shutdown` sending SIGTERM, waiting for the interactive Bash on the USB CDC tty, and later sending SIGKILL before the kernel restarted. Pre-killing the shell removed the long wait in the comparison control. The subsequent kernel tail logged DWC3 shutdown and syscore callbacks immediately before restart; their combined duration was approximately 0.12 seconds. This does not support attributing the 90-second stall to the DWC3/syscore/PSCI tail.

The working design made PID1 supervise the interactive Bash and terminate its child directly on SIGTERM/SIGHUP. Host PTY checks exited in tens of milliseconds, and the candidate reached Phosh. Several reboots without USB completed promptly on that candidate. A later CDC integration removed the initramfs shell and enabled systemd's repeatable serial getty. That BOOT was physically booted and login/logout was tested; shutdown without USB was tested on the earlier supervisor candidate.

The pstore trace locates the measured wait in the early serial-shell process, and systemd getty is the current serial-session design. Any remaining electrical cause is unknown. No phone test was part of the release reconciliation.
