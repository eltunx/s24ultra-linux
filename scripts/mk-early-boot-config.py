#!/usr/bin/env python3
"""Generate the local-only header consumed by the early userspace PID1."""
from __future__ import annotations

import argparse
import json
import re
from pathlib import Path, PurePosixPath

UUID = re.compile(r"^[0-9a-fA-F]{8}-(?:[0-9a-fA-F]{4}-){3}[0-9a-fA-F]{12}$")
KERNEL_RELEASE = re.compile(r"^[A-Za-z0-9._+-]{1,80}$")
SAFE_PATH_PART = re.compile(r"^[A-Za-z0-9._+-]+$")
SAFE_MARKER = re.compile(r"^[A-Za-z0-9._-]{1,96}$")


def fail(message: str) -> None:
    raise SystemExit(f"boot config: {message}")


def relative_path(value: object, key: str) -> str:
    if not isinstance(value, str) or not value or value.startswith("/"):
        fail(f"{key} must be a nonempty relative path")
    p = PurePosixPath(value)
    if any(part in ("", ".", "..") or not SAFE_PATH_PART.fullmatch(part) for part in p.parts):
        fail(f"{key} contains an unsafe path component")
    if len(value) > 180:
        fail(f"{key} is too long")
    return value


def c_string(value: str) -> str:
    return json.dumps(value, ensure_ascii=True)


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--config", type=Path, required=True, help="local, untracked device configuration")
    ap.add_argument("--kernel-release", required=True)
    ap.add_argument("--output", type=Path, required=True)
    args = ap.parse_args()

    if not KERNEL_RELEASE.fullmatch(args.kernel_release):
        fail("invalid kernel release string")

    try:
        data = json.loads(args.config.read_text())
    except (OSError, json.JSONDecodeError) as exc:
        fail(f"cannot read local config ({type(exc).__name__})")
    if not isinstance(data, dict):
        fail("top-level JSON value must be an object")

    root_uuid = data.get("rootfs_uuid")
    if not isinstance(root_uuid, str) or not UUID.fullmatch(root_uuid):
        fail("rootfs_uuid must be a UUID")
    if root_uuid.lower() == "00000000-0000-0000-0000-000000000000":
        fail("rootfs_uuid is a test placeholder, not a filesystem identifier")

    image_rel = relative_path(data.get("rootfs_image_relative"), "rootfs_image_relative")
    stage_rel = relative_path(data.get("stage_dir_relative"), "stage_dir_relative")
    marker = data.get("rootfs_marker")
    if not isinstance(marker, str) or not SAFE_MARKER.fullmatch(marker):
        fail("rootfs_marker must contain only ASCII letters, digits, dot, underscore, or hyphen")
    if "fixture" in marker.lower():
        fail("rootfs_marker identifies a fixture, not the installed root filesystem")

    root_uuid_bytes = bytes.fromhex(root_uuid.replace("-", ""))
    uuid_initializer = "{ " + ", ".join(f"0x{x:02x}" for x in root_uuid_bytes) + " }"
    text = "\n".join([
        "/* Local image binding: rootfs UUID, path, marker, and kernel release. */",
        "#ifndef E3Q_BUILD_CONFIG_H",
        "#define E3Q_BUILD_CONFIG_H",
        f"#define E3Q_KERNEL_RELEASE {c_string(args.kernel_release)}",
        f"#define E3Q_ROOTFS_UUID_BYTES {uuid_initializer}",
        f"#define E3Q_ROOTFS_IMAGE_RELATIVE {c_string(image_rel)}",
        f"#define E3Q_STAGE_DIR_RELATIVE {c_string(stage_rel)}",
        f"#define E3Q_ROOTFS_MARKER {c_string(marker)}",
        "#endif",
        "",
    ])
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(text)
    print(f"generated local early-boot config header: {args.output.name}")


if __name__ == "__main__":
    main()
