#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Enable the e3q StartupNotify user units in a prepared rootfs tree."""
from __future__ import annotations
import argparse
import os
from pathlib import Path

UNITS = (
    ("e3q-startup-notify-sync.service", "default.target"),
    ("e3q-startup-notify-sync.path", "default.target"),
    ("e3q-startup-notify-sync.timer", "timers.target"),
)
UNIT_DIRS = ("usr/local/lib/systemd/user", "usr/lib/systemd/user", "etc/systemd/user")

def fail(message: str) -> None:
    raise SystemExit(f"activation failed: {message}")

def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--rootfs", type=Path, required=True, help="prepared rootfs directory")
    ap.add_argument("--user", default="e3q", help="existing non-root account (default: e3q)")
    args = ap.parse_args()
    root = args.rootfs.resolve(strict=True)
    if not root.is_dir(): fail("rootfs path is not a directory")
    passwd = root / "etc/passwd"
    if not passwd.is_file(): fail("rootfs etc/passwd is missing")
    account = None
    for line in passwd.read_text().splitlines():
        fields = line.split(":")
        if len(fields) >= 7 and fields[0] == args.user:
            account = fields
            break
    if account is None: fail(f"account {args.user!r} does not exist")
    try: uid, gid = int(account[2]), int(account[3])
    except ValueError: fail("account UID/GID is invalid")
    if uid == 0: fail("refusing to enable per-user units for root")
    home_rel = Path(account[5].lstrip("/"))
    if not account[5].startswith("/") or ".." in home_rel.parts:
        fail("account home must be an absolute path inside the rootfs")
    home = root / home_rel
    home.mkdir(parents=True, exist_ok=True)
    if not home.resolve().is_relative_to(root): fail("account home resolves outside the rootfs")
    config = home / ".config/systemd/user"
    directories = (home / ".config", home / ".config/systemd", config)
    for directory in directories:
        directory.mkdir(parents=True, exist_ok=True)
        if not directory.resolve().is_relative_to(root): fail("user config path escapes the rootfs")
        os.chown(directory, uid, gid)
        os.chmod(directory, 0o755)
    for unit, target in UNITS:
        unit_file = next((root / d / unit for d in UNIT_DIRS if (root / d / unit).is_file()), None)
        if unit_file is None: fail(f"required user unit is missing: {unit}")
        wants = config / f"{target}.wants"
        wants.mkdir(parents=True, exist_ok=True)
        if not wants.resolve().is_relative_to(root): fail("unit activation path escapes the rootfs")
        os.chown(wants, uid, gid)
        os.chmod(wants, 0o755)
        link = wants / unit
        relative_target = os.path.relpath(unit_file, wants)
        if link.is_symlink():
            if os.readlink(link) != relative_target:
                fail(f"unexpected existing symlink for {unit}; inspect it before replacement")
        elif link.exists():
            fail(f"refusing to replace non-symlink activation entry for {unit}")
        else:
            os.symlink(relative_target, link)
            os.chown(link, uid, gid, follow_symlinks=False)
    print(f"Enabled {len(UNITS)} StartupNotify user units for {args.user} in {root}")

if __name__ == "__main__":
    main()
