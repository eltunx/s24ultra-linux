#!/usr/bin/env python3
"""Check an extracted BusyBox source tree against a canonical content digest."""
from __future__ import annotations

import argparse
import hashlib
import os
import stat
from pathlib import Path


def tree_digest(root: Path) -> str:
    root = root.resolve(strict=True)
    digest = hashlib.sha256()
    paths = sorted((p for p in root.rglob("*") if ".git" not in p.relative_to(root).parts),
                   key=lambda p: p.relative_to(root).as_posix())
    for path in paths:
        rel = path.relative_to(root).as_posix().encode()
        info = path.lstat()
        mode = stat.S_IMODE(info.st_mode)
        if stat.S_ISLNK(info.st_mode):
            kind = b"L"
            payload = os.readlink(path).encode()
        elif stat.S_ISDIR(info.st_mode):
            kind = b"D"
            payload = b""
        elif stat.S_ISREG(info.st_mode):
            kind = b"F"
            h = hashlib.sha256()
            with path.open("rb") as source:
                for block in iter(lambda: source.read(1024 * 1024), b""):
                    h.update(block)
            payload = f"{info.st_size}:{h.hexdigest()}".encode()
        else:
            raise SystemExit(f"unsupported file type in source tree: {rel.decode(errors='replace')}")
        digest.update(rel + b"\0" + kind + b"\0" + f"{mode:o}".encode() + b"\0" + payload + b"\n")
    return digest.hexdigest()


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("source", type=Path)
    parser.add_argument("--expected")
    args = parser.parse_args()
    actual = tree_digest(args.source)
    print(actual)
    if args.expected and actual != args.expected:
        raise SystemExit("BusyBox source tree digest does not match the locked tree")


if __name__ == "__main__":
    main()
