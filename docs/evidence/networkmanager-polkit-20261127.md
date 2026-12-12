# NetworkManager Polkit dialog diagnosis

Date: 2026-11-27 (client local date). The device wall clock reported 2026-10-18 during this session, so device journal timestamps are not used for ordering events.

## Finding

The recurring `Authentication required` dialogs were Polkit administrator challenges for NetworkManager operations, not the Wi-Fi passphrase prompt and not a lost `e3q` password. The installed network rule previously allowed only `settings.modify.system`, and only when Polkit marked the subject both local and active. The Phosh process could not satisfy that session-context condition. The other observed actions, `network-control` and `wifi.scan`, had no matching project rule and fell back to administrator authentication. Repeated failed administrator challenges then caused PAM `faillock` to reject further authentication attempts.

The project rule now allows only members of the dedicated `e3q-network` group to perform these three observed NetworkManager actions:

- `org.freedesktop.NetworkManager.settings.modify.system`
- `org.freedesktop.NetworkManager.network-control`
- `org.freedesktop.NetworkManager.wifi.scan`

The rule does not depend on Polkit's local/active session classification and does not grant general administrator privileges. On the live phone, `e3q` is a member of `e3q-network`. The same rule was installed into the active rootfs and is present in the release overlay.

## Device-side verification

- `pkcheck` for each of the three actions against the running Phosh process returned `polkit.result=yes` with exit status 0 after the rule update.
- NetworkManager remained active.
- After the authorization policy was fixed, the `e3q` faillock tally was reset and the unchanged lock-screen password worked.
- A Polkit helper from the failed-authentication period remained active. Stopping it started another helper; a 20-second D-Bus monitor saw no new `CheckAuthorization` calls. One socket-activated helper was still waiting when the check ended, but its action ID was unavailable. After the rule update, the repeated dialogs stopped and the UI returned to normal. No D-Bus trace for that follow-up was retained.

No network profile or password was changed, no service or device was rebooted, and no firmware or boot partition was touched. A Wi-Fi connection attempt was not part of this policy verification.

## Release files

- `rootfs-overlay/etc/polkit-1/rules.d/49-e3q-network.rules`
- `scripts/refresh-rootfs-overlay-manifest.py`
- `manifests/rootfs-overlay-v2.json`
- `kernel/configs/source-lock.json`
- `docs/ROOTFS.md`

