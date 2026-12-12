#!/usr/bin/env python3
"""Build the fixed-slot, deterministic e3q early-userspace newc archive."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import posixpath
import re
import shutil
import stat
import subprocess
import tempfile
from pathlib import Path, PurePosixPath

DEFAULT_SLOT_BYTES = 26_567_988
SAFE_CPIO_PATH = re.compile(r"^[A-Za-z0-9._+ /-]+$")


def sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def fail(message: str) -> None:
    raise SystemExit(f"initramfs: {message}")


def validate_relative(value: str, label: str) -> str:
    p = PurePosixPath(value)
    if value.startswith("/") or not value or not SAFE_CPIO_PATH.fullmatch(value):
        fail(f"unsafe {label}: {value!r}")
    if any(part in ("", ".", "..") for part in p.parts):
        fail(f"unsafe path component in {label}")
    return value


def align4(n: int) -> int:
    return (n + 3) & ~3


def cpio_record(name: str, mode: int, data: bytes = b"", *,
                nlink: int = 1, rdevmajor: int = 0, rdevminor: int = 0,
                ino: int) -> bytes:
    name_b = name.encode("utf-8") + b"\0"
    values = [
        ino, mode, 0, 0, nlink, 0, len(data),
        0, 0, rdevmajor, rdevminor, len(name_b), 0,
    ]
    if any(v < 0 or v > 0xffffffff for v in values):
        fail(f"newc field overflow for {name}")
    header = b"070701" + b"".join(f"{v:08x}".encode("ascii") for v in values)
    record = header + name_b
    record += b"\0" * (align4(len(record)) - len(record))
    record += data
    record += b"\0" * (align4(len(record)) - len(record))
    return record


def read_lines(path: Path) -> list[str]:
    result = []
    for raw in path.read_text().splitlines():
        line = raw.strip()
        if line and not line.startswith("#"):
            result.append(line)
    return result


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--busybox", type=Path, required=True)
    ap.add_argument("--pid1", type=Path, required=True)
    ap.add_argument("--wrapper", type=Path, required=True)
    ap.add_argument("--inittab", type=Path, required=True)
    ap.add_argument("--kernel-module-root", type=Path, required=True,
                    help="modules_install/lib/modules/<kernelrelease>")
    ap.add_argument("--modules-list", type=Path, required=True)
    ap.add_argument("--firmware-allowlist", type=Path, required=True)
    ap.add_argument("--firmware-dir", type=Path)
    ap.add_argument("--require-firmware-group", action="append", default=[])
    ap.add_argument("--slot-bytes", type=int, default=DEFAULT_SLOT_BYTES)
    ap.add_argument("--output", type=Path, required=True)
    args = ap.parse_args()

    for p in (args.busybox, args.pid1, args.wrapper, args.inittab,
              args.modules_list, args.firmware_allowlist):
        if not p.is_file():
            fail(f"missing source input: {p.name}")
    if args.slot_bytes != DEFAULT_SLOT_BYTES:
        fail(f"slot size is locked to {DEFAULT_SLOT_BYTES} bytes")
    if not args.kernel_module_root.is_dir():
        fail("kernel modules are not installed at the requested path")
    kernel_release = args.kernel_module_root.name
    if not re.fullmatch(r"[A-Za-z0-9._+-]+", kernel_release):
        fail("invalid kernel release directory name")
    dep_file = args.kernel_module_root / "modules.dep"
    if not dep_file.is_file():
        fail("modules_install did not produce modules.dep")
    strip_tool = shutil.which("llvm-strip")
    if not strip_tool:
        fail("llvm-strip is required to remove debug sections from initramfs modules")
    depmod_tool = shutil.which("depmod")
    modprobe_tool = shutil.which("modprobe")
    if not depmod_tool or not modprobe_tool:
        fail("depmod and modprobe are required to build and verify runtime module indexes")

    entries: dict[str, tuple[int, bytes, int, int]] = {}

    def add_dir(name: str, mode: int = 0o755) -> None:
        if name not in entries:
            entries[name] = (stat.S_IFDIR | mode, b"", 0, 0)

    def add_file(name: str, data: bytes, mode: int) -> None:
        validate_relative(name, "archive member")
        if name in entries:
            fail(f"duplicate archive member: {name}")
        entries[name] = (stat.S_IFREG | mode, data, 0, 0)

    def add_link(name: str, target: str) -> None:
        validate_relative(name, "symlink")
        if name in entries:
            fail(f"duplicate archive member: {name}")
        entries[name] = (stat.S_IFLNK | 0o777, target.encode(), 0, 0)

    def add_node(name: str, major: int, minor: int) -> None:
        validate_relative(name, "device node")
        entries[name] = (stat.S_IFCHR | 0o600, b"", major, minor)

    for path in (".", "bin", "dev", "etc", "lib", "lib/firmware",
                 "lib/modules", "mnt", "proc", "root", "sbin", "sys", "tmp"):
        add_dir(path, 0o1777 if path == "tmp" else 0o755)
    add_dir("lib/modules/e3q-bt")
    add_dir("lib/modules/e3q-touch")
    add_dir("lib/modules/dp")
    add_dir("lib/modules/e3q-audio")

    add_file("bin/busybox", args.busybox.read_bytes(), 0o755)
    add_link("bin/sh", "busybox")
    add_link("sbin/init", "../bin/busybox")
    add_link("sbin/insmod", "../bin/busybox")
    add_link("sbin/modprobe", "../bin/busybox")
    add_file("e3q-init", args.wrapper.read_bytes(), 0o755)
    add_file("sbin/e3q-init", args.pid1.read_bytes(), 0o755)
    add_file("etc/inittab", args.inittab.read_bytes(), 0o644)
    add_node("dev/null", 1, 3)
    add_node("dev/console", 5, 1)
    add_node("dev/kmsg", 1, 11)

    module_manifest = []
    seen_targets: set[str] = set()
    seen_sources: set[str] = set()
    target_by_source: dict[str, str] = {}
    for line in read_lines(args.modules_list):
        fields = line.split()
        if len(fields) != 2:
            fail("module list lines must be: CPIO_RELATIVE_PATH MODULES_INSTALL_RELATIVE_PATH")
        target_rel = validate_relative(fields[0], "module archive path")
        source_rel = validate_relative(fields[1], "module install path")
        if not target_rel.endswith(".ko") or not source_rel.endswith(".ko"):
            fail("module list paths must end in .ko")
        if target_rel in seen_targets or source_rel in seen_sources:
            fail("duplicate module target or source path")
        seen_targets.add(target_rel)
        seen_sources.add(source_rel)
        target_by_source[source_rel] = target_rel

    dependencies: dict[str, list[str]] = {}
    for raw in dep_file.read_text().splitlines():
        module, separator, required = raw.partition(":")
        if not separator:
            fail("malformed modules.dep entry")
        module = validate_relative(module.strip(), "modules.dep module path")
        if not module.endswith(".ko") or module in dependencies:
            fail("duplicate or unsupported module path in modules.dep")
        dependencies[module] = [
            validate_relative(value, "modules.dep dependency path")
            for value in required.split()
        ]

    module_by_name: dict[str, str] = {}
    for source_rel in dependencies:
        name = PurePosixPath(source_rel).name[:-3].replace("-", "_")
        if name in module_by_name and module_by_name[name] != source_rel:
            fail(f"ambiguous module name in modules.dep: {name}")
        module_by_name[name] = source_rel

    builtin_file = args.kernel_module_root / "modules.builtin"
    builtin_names: set[str] = set()
    if builtin_file.is_file():
        for raw in builtin_file.read_text().splitlines():
            value = raw.strip()
            if value.endswith(".ko"):
                builtin_names.add(PurePosixPath(value).name[:-3].replace("-", "_"))

    softdeps: dict[str, list[str]] = {}
    softdep_file = args.kernel_module_root / "modules.softdep"
    if softdep_file.is_file():
        for raw in softdep_file.read_text().splitlines():
            fields = raw.split()
            if len(fields) < 2 or fields[0] != "softdep":
                continue
            softdeps[fields[1].replace("-", "_")] = [
                value.replace("-", "_") for value in fields[2:]
                if value not in ("pre:", "post:")
            ]

    module_sources: set[str] = set()

    def add_dependency_closure(source_rel: str) -> None:
        if source_rel in module_sources:
            return
        if source_rel not in dependencies:
            fail(f"built module is missing from modules.dep: {source_rel}")
        source = args.kernel_module_root.joinpath(*PurePosixPath(source_rel).parts)
        if not source.is_file() or source.is_symlink():
            fail(f"missing dependency module: {source_rel}")
        module_sources.add(source_rel)
        for required in dependencies[source_rel]:
            add_dependency_closure(required)
        name = PurePosixPath(source_rel).name[:-3].replace("-", "_")
        for required_name in softdeps.get(name, []):
            required_source = module_by_name.get(required_name)
            if required_source:
                add_dependency_closure(required_source)
            elif required_name not in builtin_names:
                fail(f"soft dependency for {name} is unavailable: {required_name}")

    for source_rel in sorted(seen_sources):
        add_dependency_closure(source_rel)

    def add_parent_dirs(path: str) -> None:
        parent = PurePosixPath(path).parent
        parents = []
        while str(parent) not in (".", ""):
            parents.append(str(parent))
            parent = parent.parent
        for directory in reversed(parents):
            add_dir(directory)

    archive_path_by_source = {
        source_rel: "e3q/" + PurePosixPath(source_rel).name
        for source_rel in module_sources
    }
    if len(set(archive_path_by_source.values())) != len(archive_path_by_source):
        fail("module basenames are not unique in the selected module closure")

    for source_rel in sorted(module_sources):
        source = args.kernel_module_root.joinpath(*PurePosixPath(source_rel).parts)
        source_data = source.read_bytes()
        with tempfile.TemporaryDirectory(prefix="e3q-module-strip-") as temp_dir:
            stripped = Path(temp_dir) / f"{len(module_manifest):04d}-{source.name}"
            stripped.write_bytes(source_data)
            result = subprocess.run(
                [strip_tool, "--strip-debug", str(stripped)],
                stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
            )
            if result.returncode:
                fail(f"llvm-strip failed for {source_rel}: {result.stderr.strip()}")
            data = stripped.read_bytes()
        release_path = archive_path_by_source[source_rel]
        target = f"lib/modules/{kernel_release}/{release_path}"
        add_parent_dirs(target)
        add_file(target, data, 0o644)
        alias_rel = target_by_source.get(source_rel)
        alias_path = None
        alias_target = None
        if alias_rel:
            alias_path = "lib/modules/" + alias_rel
            add_parent_dirs(alias_path)
            alias_target = posixpath.relpath(
                target, start=posixpath.dirname(alias_path)
            )
            add_link(alias_path, alias_target)
        module_manifest.append({"path": target, "alias_path": alias_path,
                                "alias_target": alias_target,
                                "release_path": release_path,
                                "source_path": source_rel,
                                "source_sha256": sha256(source_data),
                                "sha256": sha256(data), "bytes": len(data),
                                "source_bytes": len(source_data),
                                "stripped_debug_sections": True})

    module_names = {
        PurePosixPath(source_rel).name[:-3].replace("-", "_")
        for source_rel in module_sources
    }
    module_dep_lines = []
    for source_rel in sorted(module_sources):
        required = [value for value in dependencies[source_rel]
                    if value in module_sources]
        relative_path = archive_path_by_source[source_rel]
        required_paths = [archive_path_by_source[value] for value in required]
        module_dep_lines.append(relative_path + ":" +
                                (" " + " ".join(required_paths) if required_paths else ""))
    metadata: dict[str, bytes] = {
        "modules.dep": ("\n".join(module_dep_lines) + "\n").encode()
    }
    known_names = module_names | builtin_names
    for filename in ("modules.alias", "modules.symbols"):
        source = args.kernel_module_root / filename
        if not source.is_file():
            continue
        selected = []
        for raw in source.read_text().splitlines():
            fields = raw.split()
            if fields and fields[-1].replace("-", "_") in known_names:
                selected.append(raw)
        if selected:
            metadata[filename] = ("\n".join(selected) + "\n").encode()
    softdep_file = args.kernel_module_root / "modules.softdep"
    if softdep_file.is_file():
        selected = []
        for raw in softdep_file.read_text().splitlines():
            fields = raw.split()
            if len(fields) < 2 or fields[0] != "softdep":
                continue
            names = [field for field in fields[2:] if field not in ("pre:", "post:")]
            if (fields[1].replace("-", "_") in known_names and
                    all(name.replace("-", "_") in known_names
                        for name in names)):
                selected.append(raw)
        if selected:
            metadata["modules.softdep"] = ("\n".join(selected) + "\n").encode()
    if builtin_file.is_file():
        metadata["modules.builtin"] = builtin_file.read_bytes()

    # Generate the binary indexes consumed by the rootfs kmod. Its kmod 34.3
    # does not use a text-only modules.dep when modules.dep.bin is absent.
    # Stage only this CPIO's selected module closure so the generated index
    # cannot refer to modules that are not present in the fixed early-userspace
    # slot. modules.order and an empty builtin.modinfo are depmod inputs only;
    # the full builtin.modinfo blob is intentionally not shipped.
    depmod_version = subprocess.check_output(
        [depmod_tool, "--version"], text=True
    ).splitlines()[0]
    depmod_warnings: list[str] = []
    with tempfile.TemporaryDirectory(prefix="e3q-module-index-") as temp_dir:
        index_root = Path(temp_dir)
        index_dir = index_root / "lib/modules" / kernel_release
        index_dir.mkdir(parents=True)
        for source_rel in sorted(module_sources):
            relative_path = archive_path_by_source[source_rel]
            target = f"lib/modules/{kernel_release}/{relative_path}"
            staged_module = index_dir / relative_path
            staged_module.parent.mkdir(parents=True, exist_ok=True)
            staged_module.write_bytes(entries[target][1])
        for filename in ("modules.alias", "modules.symbols", "modules.softdep",
                         "modules.builtin"):
            if filename in metadata:
                (index_dir / filename).write_bytes(metadata[filename])
        (index_dir / "modules.order").write_text(
            "".join(path + "\n" for path in sorted(archive_path_by_source.values()))
        )
        (index_dir / "modules.builtin.modinfo").write_bytes(b"")
        result = subprocess.run(
            [depmod_tool, "-b", str(index_root), kernel_release],
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
        )
        if result.returncode:
            fail(f"depmod failed: {result.stderr.strip() or result.stdout.strip()}")
        depmod_warnings = [line for line in result.stderr.splitlines() if line.strip()]
        required_indexes = ("modules.dep.bin", "modules.alias.bin",
                            "modules.symbols.bin")
        missing_indexes = [name for name in required_indexes
                           if not (index_dir / name).is_file()]
        if missing_indexes:
            fail("depmod did not generate required binary indexes: " +
                 ", ".join(missing_indexes))
        for filename in required_indexes + ("modules.builtin.alias.bin",):
            generated = index_dir / filename
            if generated.is_file():
                metadata[filename] = generated.read_bytes()

        module_index_names = sorted({
            PurePosixPath(source_rel).name[:-3].replace("-", "_")
            for source_rel in module_sources
        })
        for module_name in module_index_names:
            checked = subprocess.run(
                [modprobe_tool, "-d", str(index_root), "-S", kernel_release,
                 "--show-depends", module_name],
                stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
            )
            if checked.returncode or not checked.stdout.strip():
                fail(f"modprobe cannot resolve indexed module {module_name}: "
                     f"{checked.stderr.strip() or checked.stdout.strip()}")

    # modules.builtin.modinfo and modules.order are depmod/build inputs. The
    # binary builtin alias index is empty when no builtin modalias metadata is
    # selected; modules.builtin text remains the portable fallback. Shipping
    # the full builtin modinfo table would break the fixed BOOT profile.
    for filename, data in sorted(metadata.items()):
        target = f"lib/modules/{kernel_release}/{filename}"
        add_parent_dirs(target)
        add_file(target, data, 0o644)

    allowed_by_group: dict[str, list[str]] = {}
    for raw in args.firmware_allowlist.read_text().splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        fields = line.split(None, 1)
        if len(fields) != 2:
            fail("firmware allowlist lines must be: GROUP RELATIVE_PATH")
        group, rel = fields
        rel = validate_relative(rel, "firmware path")
        if not re.fullmatch(r"[a-z0-9_-]+", group):
            fail("invalid firmware group name")
        allowed_by_group.setdefault(group, []).append(rel)

    firmware_manifest = []
    missing_by_group: dict[str, list[str]] = {k: [] for k in allowed_by_group}
    if args.firmware_dir:
        firmware_root = args.firmware_dir.resolve()
        if not firmware_root.is_dir():
            fail("firmware directory does not exist")
        for group, paths in allowed_by_group.items():
            for rel in paths:
                source = (firmware_root / rel).resolve()
                if firmware_root not in source.parents or not source.is_file():
                    missing_by_group[group].append(rel)
                    continue
                data = source.read_bytes()
                target = "lib/firmware/" + rel
                parent = str(PurePosixPath(target).parent)
                parents = []
                while parent not in (".", ""):
                    parents.append(parent)
                    parent = str(PurePosixPath(parent).parent)
                for directory in reversed(parents):
                    add_dir(directory)
                add_file(target, data, 0o644)
                firmware_manifest.append({
                    "group": group, "path": target,
                    "sha256": sha256(data), "bytes": len(data),
                })
    else:
        for group, paths in allowed_by_group.items():
            missing_by_group[group].extend(paths)

    required_groups = set(args.require_firmware_group)
    unknown = required_groups.difference(allowed_by_group)
    if unknown:
        fail("unknown required firmware group: " + ", ".join(sorted(unknown)))
    missing_required = {g: missing_by_group[g] for g in sorted(required_groups) if missing_by_group[g]}
    if missing_required:
        fail("required firmware group is incomplete: " + ", ".join(sorted(missing_required)))

    records = []
    next_ino = 1
    for name in ["."] + sorted(n for n in entries if n != "."):
        mode, data, rdevmajor, rdevminor = entries[name]
        nlink = 2 if stat.S_ISDIR(mode) else 1
        records.append(cpio_record(name, mode, data, nlink=nlink,
                                   rdevmajor=rdevmajor, rdevminor=rdevminor, ino=next_ino))
        next_ino += 1
    trailer = cpio_record("TRAILER!!!", 0, b"", nlink=1, ino=next_ino)
    active = b"".join(records) + trailer
    if len(active) > args.slot_bytes:
        fail(f"archive payload {len(active)} exceeds fixed slot {args.slot_bytes}")
    padded = active + b"\0" * (args.slot_bytes - len(active))
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(padded)

    manifest = {
        "format": "newc",
        "kernel_release": kernel_release,
        "slot_bytes": args.slot_bytes,
        "archive_bytes_through_trailer": len(active),
        "zero_padding_bytes": len(padded) - len(active),
        "zero_padding_verified": not any(padded[len(active):]),
        "member_count_including_trailer": len(records) + 1,
        "module_count": len(module_manifest),
        "modules": module_manifest,
        "module_metadata": [
            {"path": f"lib/modules/{kernel_release}/{name}",
             "sha256": sha256(data), "bytes": len(data)}
            for name, data in sorted(metadata.items())
        ],
        "module_indexer": {
            "tool": str(Path(depmod_tool).resolve()),
            "version": depmod_version,
            "warnings": depmod_warnings,
            "binary_indexes": sorted(name for name in metadata if name.endswith(".bin")),
            "modprobe_verified_module_count": len(module_names),
        },
        "firmware_included_count": len(firmware_manifest),
        "firmware": firmware_manifest,
        "firmware_missing_by_group": missing_by_group,
        "sha256": sha256(padded),
    }
    manifest_path = args.output.with_suffix(args.output.suffix + ".manifest.json")
    manifest_path.write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n")
    print(f"initramfs bytes={len(padded)} active={len(active)} modules={len(module_manifest)} firmware={len(firmware_manifest)}")
    print(f"initramfs sha256={manifest['sha256']}")


if __name__ == "__main__":
    main()
