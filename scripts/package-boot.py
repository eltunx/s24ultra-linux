#!/usr/bin/env python3
"""Create and verify a fixed-size Android BOOT image using pinned AOSP tools."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
from pathlib import Path


def sha(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for block in iter(lambda: f.read(1024 * 1024), b""):
            h.update(block)
    return h.hexdigest()


def run(command: list[str], log: Path) -> str:
    log.parent.mkdir(parents=True, exist_ok=True)
    with log.open("wb") as out:
        result = subprocess.run(command, stdout=out, stderr=subprocess.STDOUT)
    if result.returncode:
        raise SystemExit(f"packaging tool failed; inspect {log.name}")
    return log.read_text(errors="replace")


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--kernel", type=Path, required=True)
    ap.add_argument("--ramdisk", type=Path, required=True)
    ap.add_argument("--cmdline", type=Path, required=True)
    ap.add_argument("--mkbootimg", type=Path, required=True)
    ap.add_argument("--unpack-bootimg", type=Path, required=True)
    ap.add_argument("--avbtool", type=Path, required=True)
    ap.add_argument("--key", type=Path, required=True)
    ap.add_argument("--partition-bytes", type=int, default=100663296)
    ap.add_argument("--output", type=Path, required=True)
    ap.add_argument("--manifest", type=Path, required=True)
    ap.add_argument("--log-dir", type=Path, required=True)
    args = ap.parse_args()

    for p in (args.kernel, args.ramdisk, args.cmdline, args.mkbootimg,
              args.unpack_bootimg, args.avbtool, args.key):
        if not p.is_file():
            raise SystemExit(f"missing packaging input: {p.name}")
    if args.partition_bytes != 100663296:
        raise SystemExit("BOOT partition size is locked to 100663296 bytes")
    cmdline = args.cmdline.read_text().strip()
    if not cmdline or "\n" in cmdline or "\r" in cmdline:
        raise SystemExit("kernel command line must be a single nonempty line")

    args.output.parent.mkdir(parents=True, exist_ok=True)
    unsigned = args.output.with_name(args.output.name + ".unsigned")
    composite_hash = sha(args.kernel)
    run([
        "python3", str(args.mkbootimg),
        "--header_version", "4",
        "--os_version", "14.0.0",
        "--os_patch_level", "2026-04",
        "--kernel", str(args.kernel),
        "--ramdisk", str(args.ramdisk),
        "--cmdline", cmdline,
        "--output", str(unsigned),
    ], args.log_dir / "mkbootimg.log")

    run([
        "python3", str(args.avbtool), "add_hash_footer",
        "--image", str(unsigned),
        "--partition_size", str(args.partition_bytes),
        "--partition_name", "boot",
        "--algorithm", "SHA256_RSA4096",
        "--salt", composite_hash,
        "--key", str(args.key),
        "--rollback_index", "0",
    ], args.log_dir / "avb-add-footer.log")
    os.replace(unsigned, args.output)

    public_key = args.log_dir / "avb-public-key.bin"
    run([
        "python3", str(args.avbtool), "extract_public_key",
        "--key", str(args.key), "--output", str(public_key),
    ], args.log_dir / "avb-extract-public-key.log")
    run([
        "python3", str(args.avbtool), "verify_image",
        "--image", str(args.output),
        "--key", str(args.key),
    ], args.log_dir / "avb-verify.log")

    unpack_dir = args.log_dir / "unpacked"
    if unpack_dir.exists():
        raise SystemExit("refusing to overwrite BOOT unpack directory")
    unpack_dir.mkdir(parents=True)
    unpack_output = run([
        "python3", str(args.unpack_bootimg),
        "--boot_img", str(args.output),
        "--out", str(unpack_dir),
    ], args.log_dir / "unpack.log")

    if args.output.stat().st_size != args.partition_bytes:
        raise SystemExit("BOOT image size differs from the locked partition size")
    if (unpack_dir / "kernel").read_bytes() != args.kernel.read_bytes():
        raise SystemExit("BOOT kernel round-trip mismatch")
    if (unpack_dir / "ramdisk").read_bytes() != args.ramdisk.read_bytes():
        raise SystemExit("BOOT ramdisk round-trip mismatch")
    if cmdline not in unpack_output:
        raise SystemExit("unpacked BOOT command line differs from the selected command line")

    manifest = {
        "boot_bytes": args.output.stat().st_size,
        "boot_sha256": sha(args.output),
        "partition_bytes": args.partition_bytes,
        "header_version": 4,
        "kernel_sha256": composite_hash,
        "ramdisk_bytes": args.ramdisk.stat().st_size,
        "cmdline_sha256": hashlib.sha256(cmdline.encode()).hexdigest(),
        "avb_algorithm": "SHA256_RSA4096",
        "avb_footer_verified": True,
        "kernel_round_trip": True,
        "ramdisk_round_trip": True,
        "physical_boot_tested": False,
        "signing_key_included": False,
    }
    args.manifest.parent.mkdir(parents=True, exist_ok=True)
    args.manifest.write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n")
    print(f"BOOT bytes={manifest['boot_bytes']} sha256={manifest['boot_sha256']}")
    print("AVB verification and kernel/ramdisk round-trip passed")


if __name__ == "__main__":
    main()
