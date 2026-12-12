#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Regenerate the hash and purpose manifest for the public rootfs overlay."""

from __future__ import annotations

import hashlib
import json
import os
import stat
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
OVERLAY = ROOT / "rootfs-overlay"
OUTPUT = ROOT / "manifests" / "rootfs-overlay-v2.json"

PURPOSES = {
    "etc/systemd/system/greetd.service.d/10-android-zap.conf": "Load and verify Samsung GPU firmware from Android before starting greetd.",
    "usr/lib/systemd/system/e3q-android-zap.service": "Load and verify Samsung GPU firmware from Android before starting greetd.",
    "usr/local/libexec/e3q-android-zap": "Load and verify Samsung GPU firmware from Android before starting greetd.",
    "etc/NetworkManager/NetworkManager.conf": "Use NetworkManager keyfiles and systemd-resolved; keep scan MAC randomization enabled.",
    "etc/NetworkManager/conf.d/e3q-wifi.conf": "Explicitly avoid embedding an SSID or device-specific MAC policy.",
    "etc/dconf/db/local.d/01-e3q-device-ux": "Set the mobile keyboard, US/Russian layouts, e3q display scale policy, and Phosh quick settings.",
    "etc/dconf/db/local.d/02-e3q-no-auto-blank-suspend": "Disable idle screen blanking, locking, dimming, and automatic suspend.",
    "etc/dconf/profile/user": "Load the system-local DConf defaults for user sessions.",
    "etc/fstab": "Avoid carrying per-device mount identifiers; early userspace owns the Android userdata/rootfs handoff.",
    "etc/greetd/config.toml": "Start the configured Phosh session through greetd.",
    "etc/hostname": "Set the generic e3q Linux hostname.",
    "etc/hosts": "Provide loopback names and the generic e3q hostname mapping.",
    "etc/locale.conf": "Set the generic en_US.UTF-8 system locale.",
    "etc/locale.gen": "Generate the en_US.UTF-8 locale required by the session.",
    "etc/pacman.conf": "Require package signatures and use Arch Linux ARM repositories.",
    "etc/pacman.d/mirrorlist": "Use the official Arch Linux ARM mirror endpoint without personal mirror data.",
    "etc/phosh/phoc.ini": "Select the e3q Phoc/DSI scale configuration.",
    "etc/polkit-1/rules.d/49-e3q-network.rules": "Allow only the dedicated e3q-network group to modify system connections, control networking, and scan Wi-Fi without depending on Polkit session classification.",
    "etc/systemd/user/mobi.phosh.OSK.service.d/override.conf": "Select the source-built Squeekboard executable without modifying package-owned files.",
    "usr/local/libexec/e3q-startup-notify-sync": "Maintain StartupNotify=false launcher shadows as apps are installed, updated, or removed.",
    "usr/local/lib/systemd/user/e3q-startup-notify-sync.service": "Run the idempotent per-user StartupNotify reconciler.",
    "usr/local/lib/systemd/user/e3q-startup-notify-sync.path": "Watch application launcher directories for StartupNotify changes.",
    "usr/local/lib/systemd/user/e3q-startup-notify-sync.timer": "Periodically reconcile in-place launcher updates missed by directory watches.",
    "usr/local/share/e3q-startup-notify/legacy-overrides.json": "Adopt exact known legacy launcher overrides without importing user data.",
    "etc/shells": "Register the package-provided Bash and Zsh login shells.",
    "etc/sudoers.d/10-wheel": "Enable password-gated sudo for wheel members.",
    "etc/systemd/journald.conf": "Bound journal storage for the mobile rootfs.",
    "etc/systemd/logind.conf.d/60-e3q-no-auto-idle.conf": "Disable logind idle actions while preserving explicit power-button handling.",
    "etc/systemd/system/NetworkManager.service.d/e3q-wifi.conf": "Start the WCN7850 module dependency service before NetworkManager.",
    "etc/systemd/system/default.target": "Boot to the graphical systemd target.",
    "etc/systemd/system/getty.target.wants/serial-getty@ttyGS0.service": "Enable the standard repeatable authenticated USB CDC serial getty.",
    "etc/systemd/system/graphical.target.wants/greetd.service": "Start greetd as the graphical login manager.",
    "etc/systemd/system/multi-user.target.wants/NetworkManager.service": "Enable NetworkManager.",
    "etc/systemd/system/multi-user.target.wants/bluetooth.service": "Enable the standard BlueZ controller service.",
    "etc/systemd/system/multi-user.target.wants/e3q-pacman-keyring-init.service": "Initialize package-owned Arch trust keys on first boot.",
    "etc/systemd/system/multi-user.target.wants/e3q-touch.service": "Start the S3916 T5 input worker.",
    "etc/systemd/system/multi-user.target.wants/e3q-wifi-modules.service": "Load the WCN7850 PCIe/QRTR/MHI module chain.",
    "etc/systemd/system/multi-user.target.wants/systemd-resolved.service": "Enable the local DNS resolver used by NetworkManager.",
    "etc/systemd/system/sysinit.target.wants/systemd-timesyncd.service": "Obtain a valid system clock for signed package database and TLS operations.",
    "etc/systemd/system/timers.target.wants/e3q-touch-recover.timer": "Enable the rate-limited S3916 terminal-worker recovery guard.",
    "etc/systemd/user/mobi.phosh.Shell.service.d/93-gmobile-panel.conf": "Apply the e3q GMobile panel/session override.",
    "etc/systemd/user/pipewire-session-manager.service": "Provide the distro WirePlumber alias for PipeWire session management.",
    "etc/systemd/user/pipewire.service.wants/wireplumber.service": "Activate the standard WirePlumber session manager for BlueZ profile registration.",
    "etc/systemd/user/sockets.target.wants/pipewire-pulse.socket": "Enable the standard per-user PipeWire PulseAudio compatibility socket.",
    "etc/systemd/user/sockets.target.wants/pipewire.socket": "Enable the standard per-user PipeWire socket.",
    "usr/lib/systemd/system/e3q-pacman-keyring-init.service": "Run first-boot package keyring initialization before normal administration.",
    "usr/lib/systemd/system/e3q-touch-recover.service": "Reload only the S3916 module when the bounded recovery guard detects a terminal worker.",
    "usr/lib/systemd/system/e3q-touch-recover.timer": "Poll the S3916 worker state at the rate-limited interval.",
    "usr/lib/systemd/system/e3q-touch.service": "Own S3916 startup and clean shutdown through systemd.",
    "usr/lib/systemd/system/e3q-wifi-modules.service": "Load the WCN7850 device dependencies before the network manager.",
    "usr/lib/systemd/system/multi-user.target.wants/e3q-wifi-modules.service": "Enable the WCN7850 module dependency service.",
    "usr/local/libexec/e3q-pacman-keyring-init": "Create and populate a fresh package-manager trust database without copying local key state.",
    "usr/local/libexec/e3q-phoc-preload": "Set up the Phoc linear-alpha bridge hook from packaging/bridge.",
    "usr/local/libexec/e3q-phosh-launcher": "Prepare a clean per-user Phosh session environment and launch the session wrapper.",
    "usr/local/libexec/e3q-phosh-session": "Start Phoc, select GTK3's Wayland input method with a per-session module cache, export graphical session identity and services, and launch Phosh.",
    "usr/local/libexec/e3q-touch-recover": "Rate-limit and verify module-only recovery of a stopped S3916 worker.",
    "usr/local/libexec/e3q-touch-start": "Load the S3916 module and explicitly arm its input worker.",
    "usr/local/libexec/e3q-touch-stop": "Stop the S3916 worker cleanly during service shutdown.",
    "usr/share/gmobile-overrides/devices/display-panels/samsung,e3q.json": "Provide the GMobile display geometry override for the tested e3q panel.",
}


def portable_mode(st: os.stat_result) -> str:
    # Git tracks executable state, not group/other write bits. A guest umask
    # may add 0020 during checkout; normalize only those write bits so the
    # manifest remains stable across macOS and Linux while retaining read/exec.
    return f"{stat.S_IMODE(st.st_mode) & ~0o022:04o}"


def sha256(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            h.update(block)
    return h.hexdigest()


def main() -> None:
    entries = []
    actual_paths = set()
    for path in sorted(OVERLAY.rglob("*")):
        if not (path.is_file() or path.is_symlink()):
            continue
        rel = path.relative_to(OVERLAY).as_posix()
        actual_paths.add(rel)
        if rel not in PURPOSES:
            raise SystemExit(f"No purpose/provenance record for rootfs-overlay/{rel}")
        st = path.lstat()
        entry = {
            "path": rel,
            "type": "symlink" if stat.S_ISLNK(st.st_mode) else "file",
            "mode": portable_mode(st),
            "target_mode": "0440" if rel == "etc/sudoers.d/10-wheel" else portable_mode(st),
            "purpose": PURPOSES[rel],
            "provenance": "Reviewed rootfs migration and post-deployment stable integration; see docs/ROOTFS.md.",
        }
        if stat.S_ISLNK(st.st_mode):
            entry["target"] = os.readlink(path)
        else:
            entry["size_bytes"] = st.st_size
            entry["sha256"] = sha256(path)
        entries.append(entry)

    missing = sorted(set(PURPOSES) - actual_paths)
    if missing:
        raise SystemExit(f"Purpose map contains paths absent from overlay: {missing}")

    manifest = {
        "schema_version": 2,
        "revision": "alpha2-2026-12-12",
        "generated_from": "rootfs-overlay/",
        "mode_policy": "POSIX mode with group/other write bits normalized away because Git does not preserve them; target_mode is the intended installed mode.",
        "entry_count": len(entries),
        "evidence": {
            "initial_clean_rootfs_sha256": "5f7917b7acddf15f9779ffa3ebdb95abbb18abb6f49ff93694f296867ad8e47f",
            "initial_adapted_boot_sha256": "9c10ab427c258b951a08af54f1493aac2c06b65255a4a1de0dd8e0001fcb61af",
            "later_s3916_rootfs_candidate_sha256": "0911cee5865559b2cc6e00a54e4bb9cc3e29402984b2727bcc2589483087aacb",
            "latest_local_rootfs_sha256": "2cf87bbe1dd68c5e1febb03077ff3a415e9e3b1be0fcd52001329f062200f2b2",
            "latest_local_rootfs_bytes": 17179869184,
            "latest_rootfs_hash_readback_from_phone": False,
            "latest_physically_tested_boot_sha256": "8ecdcffd924975d3ceb4fb9278ff371afbfacc0ac7c40ab1f96f9c6df99d0e79",
            "latest_physically_tested_boot_main_commit": "25bec84ca0cc86a8b759192f3ce7190f1bb0a752",
            "latest_physically_tested_boot_kernel_commit": "6a216fd007166a3e0424ee74eefdfea629249984",
            "later_rootfs_candidates_copied_wholesale": False,
            "latest_rootfs_components_updated_in_place": ["Squeekboard 1.43.1 custom source build", "Phoc 0.59.0-4", "StartupNotify service/path/timer", "250% Phoc scale", "pacman IgnorePkg for three modified packages"]
        },
        "release_boundary": {
            "rootfs_image_included": False,
            "firmware_or_compiled_modules_included": False,
            "phoc_linear_alpha_bridge_binary_included": False,
            "account_database_or_default_password_hash_included": False,
            "one_shot_usb_root_shell_included": False,
            "rootfs_builder_reproducible_from_public_signed_packages": False,
            "compiled_squeekboard_included": False,
            "compiled_phoc_package_included": False,
        },
        "custom_components": {
            "phoc": {
                "version": "0.59.0-4",
                "source_lock": "packaging/phoc-overview-thumbnails/sources-lock.json",
                "patches_in_verified_build": ["0001-phoc-allocate-thumbnails-on-render-node.patch"],
                "binary_included": False,
                "runtime_evidence": "Every overview preview appeared",
            },
            "squeekboard": {
                "upstream": "v1.43.1",
                "source_lock": "packaging/squeekboard-e3q/sources-lock.json",
                "patch_count": 3,
                "local_binary_included": False,
                "clean_byte_identical_rebuild_demonstrated": False,
            },
            "startup_notify": {
                "units": ["e3q-startup-notify-sync.service", "e3q-startup-notify-sync.path", "e3q-startup-notify-sync.timer"],
                "activation_helper": "scripts/enable-startup-notify-user-units.py",
                "runtime_evidence": "Chromium opens immediately after managed override",
            },
            "held_shell_packages": {
                "phosh": "0.57.0-2",
                "gnome-control-center": "51.1-1",
                "reason": "See packaging/shell for patches and build settings.",
            },
            "phoc_linear_alpha_bridge": {
                "source_provenance": "packaging/bridge",
                "binary_included": False,
            },
            "pacman_ignored_packages": ["gnome-control-center", "phoc", "phosh"],
        },
        "entries": entries,
    }
    OUTPUT.parent.mkdir(parents=True, exist_ok=True)
    OUTPUT.write_text(json.dumps(manifest, indent=2, sort_keys=False) + "\n", encoding="utf-8")
    print(f"Wrote {OUTPUT.relative_to(ROOT)}: {len(entries)} entries")


if __name__ == "__main__":
    main()
