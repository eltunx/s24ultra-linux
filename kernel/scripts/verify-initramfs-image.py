#!/usr/bin/env python3
"""Fail-closed checks for the built-in initramfs slot and e3q DTB."""
from __future__ import annotations

import argparse
import gzip
import hashlib
import json
from pathlib import Path
import zlib


def fail(message: str) -> None:
    raise SystemExit("image verification failed: " + message)


def sha(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def newc_active_length(data: bytes) -> int:
    off = 0
    while off + 110 <= len(data):
        header = data[off:off + 110]
        if header[:6] not in (b"070701", b"070702"):
            fail(f"invalid newc header at byte {off}")
        try:
            values = [int(header[i:i + 8], 16) for i in range(6, 110, 8)]
        except ValueError:
            fail(f"invalid newc numeric field at byte {off}")
        filesize = values[6]
        namesize = values[11]
        off += 110
        if namesize < 1 or off + namesize > len(data):
            fail("invalid newc name length")
        name = data[off:off + namesize - 1]
        off = (off + namesize + 3) & ~3
        if off + filesize > len(data):
            fail("newc member exceeds slot")
        off = (off + filesize + 3) & ~3
        if name == b"TRAILER!!!":
            return off
    fail("newc archive has no TRAILER!!!")
    return 0


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--image-gz", type=Path, required=True)
    ap.add_argument("--cpio", type=Path, required=True)
    ap.add_argument("--embedded-initramfs-gz", type=Path, required=True,
                    help="Kbuild's compressed initramfs payload linked into Image")
    ap.add_argument("--dtb", type=Path, required=True)
    ap.add_argument("--profile", type=Path, required=True)
    ap.add_argument("--manifest", type=Path, required=True)
    ap.add_argument("--lock-profile", action="store_true",
                    help="record the first successful source baseline's fixed sizes and offsets")
    args = ap.parse_args()

    profile = json.loads(args.profile.read_text())
    slot = int(profile["initramfs_slot_bytes"])
    cpio = args.cpio.read_bytes()
    if len(cpio) != slot:
        fail(f"CPIO slot size {len(cpio)} != locked size {slot}")
    active = newc_active_length(cpio)
    if any(cpio[active:]):
        fail("bytes after the CPIO trailer are not all zero")
    embedded_gz = args.embedded_initramfs_gz.read_bytes()
    try:
        embedded_cpio = gzip.decompress(embedded_gz)
    except (OSError, EOFError, zlib.error) as exc:
        fail(f"embedded initramfs gzip stream is invalid ({type(exc).__name__})")
    if embedded_cpio != cpio:
        fail("Kbuild's embedded initramfs does not decompress to the fixed CPIO slot")
    raw = gzip.decompress(args.image_gz.read_bytes())
    if raw.count(embedded_gz) != 1:
        fail("the exact compressed initramfs stream does not occur exactly once in Image")
    initramfs_offset = raw.find(embedded_gz)
    dtb = args.dtb.read_bytes()
    if raw.count(dtb) != 1:
        fail("the e3q built-in DTB does not occur exactly once in Image")
    dtb_offset = raw.find(dtb)
    image_bytes = len(raw)

    expected = (
        profile.get("expected_uncompressed_image_bytes"),
        profile.get("expected_initramfs_gzip_offset"),
        profile.get("expected_dtb_offset"),
    )
    current = (image_bytes, initramfs_offset, dtb_offset)
    if args.lock_profile:
        if profile.get("lock_state") != "pending first clean source build":
            fail("--lock-profile is allowed only for the initial source baseline")
        profile["expected_uncompressed_image_bytes"] = image_bytes
        profile["expected_initramfs_gzip_offset"] = initramfs_offset
        profile["expected_dtb_offset"] = dtb_offset
        profile["lock_state"] = "locked after clean source build"
        args.profile.write_text(json.dumps(profile, indent=2) + "\n")
    else:
        if None in expected:
            fail("profile has no first-build locks; run the explicit initial lock check")
        if current != expected:
            fail(f"image size/offset changed: observed {current}, expected {expected}")

    result = {
        "image_gz_sha256": sha(args.image_gz.read_bytes()),
        "uncompressed_image_bytes": image_bytes,
        "cpio_sha256": sha(cpio),
        "cpio_slot_bytes": len(cpio),
        "cpio_active_bytes_through_trailer": active,
        "cpio_zero_padding_bytes": len(cpio) - active,
        "cpio_zero_padding_verified": True,
        "embedded_initramfs_gzip_sha256": sha(embedded_gz),
        "embedded_initramfs_gzip_bytes": len(embedded_gz),
        "embedded_initramfs_gzip_offset": initramfs_offset,
        "dtb_sha256": sha(dtb),
        "dtb_bytes": len(dtb),
        "dtb_offset": dtb_offset,
        "fixed_offsets_verified": not args.lock_profile,
        "gzip_integrity": True,
    }
    args.manifest.parent.mkdir(parents=True, exist_ok=True)
    args.manifest.write_text(json.dumps(result, indent=2, sort_keys=True) + "\n")
    print(f"Image={image_bytes} CPIO-slot={len(cpio)} initramfs-gzip-offset={initramfs_offset} DTB-offset={dtb_offset}")
    print(f"Image.gz sha256={result['image_gz_sha256']}")


if __name__ == "__main__":
    main()
