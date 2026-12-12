#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Verify the public, source-only e3q rootfs overlay against its manifest."""

from __future__ import annotations

import hashlib
import json
import os
import stat
import sys
from pathlib import Path, PurePosixPath


ROOT = Path(__file__).resolve().parents[1]
OVERLAY = ROOT / "rootfs-overlay"
MANIFEST = ROOT / "manifests" / "rootfs-overlay-v2.json"
FORBIDDEN_NAMES = {"usb-root-shell.bash", "machine-id", "shadow", "gshadow"}
FORBIDDEN_SUFFIXES = {".img", ".ext4", ".dtb", ".ko", ".so", ".bin", ".o", ".a", ".pem", ".fw", ".key"}


def fail(message: str) -> None:
    print(f"FAIL: {message}", file=sys.stderr)
    raise SystemExit(1)


def safe_symlink_target(path: str, target: str) -> None:
    if target.startswith("/"):
        fail(f"absolute symlink target is not allowed: {path} -> {target}")
    stack = list(PurePosixPath(path).parent.parts)
    for part in PurePosixPath(target).parts:
        if part in ("", "."):
            continue
        if part == "..":
            if not stack:
                fail(f"symlink escapes the rootfs: {path} -> {target}")
            stack.pop()
        else:
            stack.append(part)


def main() -> None:
    data = json.loads(MANIFEST.read_text(encoding="utf-8"))
    entries = data.get("entries")
    if not isinstance(entries, list):
        fail("manifest entries must be a list")

    expected: dict[str, dict] = {}
    for entry in entries:
        path = entry.get("path")
        if not isinstance(path, str) or path.startswith("/") or ".." in PurePosixPath(path).parts:
            fail(f"invalid manifest path: {path!r}")
        if path in expected:
            fail(f"duplicate manifest path: {path}")
        expected[path] = entry

    actual = {
        p.relative_to(OVERLAY).as_posix()
        for p in OVERLAY.rglob("*")
        if p.is_file() or p.is_symlink()
    }
    missing = sorted(set(expected) - actual)
    unlisted = sorted(actual - set(expected))
    if missing or unlisted:
        fail(f"overlay inventory mismatch; missing={missing}, unlisted={unlisted}")

    for path, entry in sorted(expected.items()):
        if Path(path).name in FORBIDDEN_NAMES:
            fail(f"forbidden private/runtime file present: {path}")
        if Path(path).suffix.lower() in FORBIDDEN_SUFFIXES:
            fail(f"binary or secret-like file present: {path}")
        item = OVERLAY / path
        st = item.lstat()
        mode = f"{stat.S_IMODE(st.st_mode) & ~0o022:04o}"
        if mode != entry.get("mode"):
            fail(f"mode mismatch for {path}: {mode} != {entry.get('mode')}")
        if entry.get("target_mode") not in {"0440", "0644", "0755", "0777"}:
            fail(f"unsupported target install mode for {path}")

        if stat.S_ISLNK(st.st_mode):
            target = os.readlink(item)
            if entry.get("type") != "symlink" or target != entry.get("target"):
                fail(f"symlink mismatch for {path}")
            safe_symlink_target(path, target)
            continue

        if not stat.S_ISREG(st.st_mode) or entry.get("type") != "file":
            fail(f"unsupported entry type: {path}")
        payload = item.read_bytes()
        if payload.startswith(b"\x7fELF"):
            fail(f"compiled ELF payload is not allowed in the overlay: {path}")
        if len(payload) != entry.get("size_bytes"):
            fail(f"size mismatch for {path}")
        digest = hashlib.sha256(payload).hexdigest()
        if digest != entry.get("sha256"):
            fail(f"SHA-256 mismatch for {path}")

    print(f"PASS: {len(entries)} overlay entries match {MANIFEST.relative_to(ROOT)}")
    print("PASS: no one-shot CDC root shell, image, firmware, kernel module, ELF, or key payload")


if __name__ == "__main__":
    main()
