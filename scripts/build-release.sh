#!/usr/bin/env bash
set -euo pipefail

repo_root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
source_lock="$repo_root/kernel/configs/source-lock.json"
python3 "$repo_root/scripts/verify-rootfs-overlay.py"
python3 - "$source_lock" "$repo_root" <<'PY'
import hashlib, json, pathlib, sys
lock=json.loads(pathlib.Path(sys.argv[1]).read_text())
root=pathlib.Path(sys.argv[2])
for rel, field in (("manifests/rootfs-overlay-v2.json", "rootfs_overlay_manifest_sha256"),
                   ("initramfs/config/firmware-allowlist.txt", "firmware_allowlist_sha256")):
    actual=hashlib.sha256((root/rel).read_bytes()).hexdigest()
    expected=lock.get(field)
    if not expected or actual != expected:
        raise SystemExit(f"{rel} differs from source-lock.json: {actual}")
PY
: "${KERNEL_SOURCE:?set KERNEL_SOURCE to the separate kernel companion checkout}"
: "${BUSYBOX_SOURCE:?set BUSYBOX_SOURCE to verified BusyBox 1.38.0 source}"
: "${DEVICE_CONFIG:?set DEVICE_CONFIG to an ignored, local JSON file}"
: "${AVB_KEY:?set AVB_KEY to a local signing key}"
: "${MKBOOTIMG_DIR:?set MKBOOTIMG_DIR to a pinned AOSP mkbootimg checkout}"
: "${AVB_DIR:?set AVB_DIR to a pinned AOSP external/avb checkout}"
: "${BUILD_DIR:?set BUILD_DIR to a new output directory}"
: "${JOBS:=8}"

if [[ -e "$BUILD_DIR" ]]; then
  if [[ "${RESUME_BUILD:-0}" != 1 || ! -f "$BUILD_DIR/.e3q-release-build" ]]; then
    echo "refusing to overwrite existing build directory: $BUILD_DIR" >&2
    exit 1
  fi
else
  mkdir -p "$BUILD_DIR"
  printf 'e3q-release-build-v1\n' > "$BUILD_DIR/.e3q-release-build"
fi
BUILD_DIR=$(cd "$BUILD_DIR" && pwd -P)

# Reject example and fixture identifiers before spending time compiling the
# kernel. The generated header stays in the private build directory and is
# replaced by the final initramfs build with the actual kernel release.
mkdir -p "$BUILD_DIR/verification"
python3 "$repo_root/scripts/mk-early-boot-config.py" \
  --config "$DEVICE_CONFIG" --kernel-release preflight \
  --output "$BUILD_DIR/verification/device-config-preflight.h" \
  >"$BUILD_DIR/verification/device-config-preflight.log"

for tool in git make clang ld.lld llvm-strip gzip depmod modprobe aarch64-linux-gnu-gcc python3 file readelf; do
  command -v "$tool" >/dev/null || { echo "missing build tool: $tool" >&2; exit 1; }
done

expected_commit=$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["kernel_companion"]["source_commit"])' "$source_lock")
actual_commit=$(git -C "$KERNEL_SOURCE" rev-parse HEAD)
if [[ "$expected_commit" == PENDING || "$expected_commit" != "$actual_commit" ]]; then
  echo "kernel source revision does not match source-lock.json" >&2
  exit 1
fi
expected_tree=$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["kernel_companion"].get("source_tree", ""))' "$source_lock")
actual_tree=$(git -C "$KERNEL_SOURCE" rev-parse 'HEAD^{tree}')
if [[ -n "$expected_tree" && "$expected_tree" != "$actual_tree" ]]; then
  echo "kernel source tree does not match source-lock.json" >&2
  exit 1
fi
if [[ -n "$(git -C "$KERNEL_SOURCE" status --porcelain)" ]]; then
  echo "kernel source checkout has local changes" >&2
  exit 1
fi
main_commit=$(git -C "$repo_root" rev-parse HEAD)
if [[ -n "$(git -C "$repo_root" status --porcelain)" ]]; then
  echo "main source checkout has local changes" >&2
  exit 1
fi
python3 - "$source_lock" <<'PY'
import hashlib, json, pathlib, shutil, subprocess, sys
lock=json.load(open(sys.argv[1]))
for key, command in {
    "clang": ["clang", "--version"],
    "linker": ["ld.lld", "--version"],
    "cross_compiler": ["aarch64-linux-gnu-gcc", "--version"],
}.items():
    actual=subprocess.check_output(command,text=True).splitlines()[0]
    if actual != lock["toolchain"][key]:
        raise SystemExit(f"{key} version differs from source-lock.json: {actual}")
strip=pathlib.Path(shutil.which("llvm-strip")).resolve()
strip_sha=hashlib.sha256(strip.read_bytes()).hexdigest()
if strip_sha != lock["toolchain"]["llvm_strip_binary_sha256"]:
    raise SystemExit(f"llvm-strip binary differs from source-lock.json: {strip_sha}")
gzip=pathlib.Path(shutil.which("gzip")).resolve()
gzip_sha=hashlib.sha256(gzip.read_bytes()).hexdigest()
if gzip_sha != lock["toolchain"]["gzip_binary_sha256"]:
    raise SystemExit(f"gzip binary differs from source-lock.json: {gzip_sha}")
actual=subprocess.check_output(["gzip","--version"],text=True).splitlines()[0]
if actual != lock["toolchain"]["gzip_version"]:
    raise SystemExit(f"gzip version differs from source-lock.json: {actual}")
kmod=pathlib.Path(shutil.which("depmod")).resolve()
kmod_sha=hashlib.sha256(kmod.read_bytes()).hexdigest()
if kmod_sha != lock["toolchain"]["kmod_binary_sha256"]:
    raise SystemExit(f"kmod binary differs from source-lock.json: {kmod_sha}")
actual=subprocess.check_output(["depmod","--version"],text=True).splitlines()[0]
if actual != lock["toolchain"]["kmod_version"]:
    raise SystemExit(f"kmod version differs from source-lock.json: {actual}")
PY
python3 - "$source_lock" "$BUSYBOX_SOURCE" "$MKBOOTIMG_DIR" "$AVB_DIR" "$repo_root" <<'PY'
import hashlib, json, pathlib, re, subprocess, sys
lock=json.loads(pathlib.Path(sys.argv[1]).read_text())
busybox=pathlib.Path(sys.argv[2])
mkbootimg=pathlib.Path(sys.argv[3])
avb=pathlib.Path(sys.argv[4])
repo=pathlib.Path(sys.argv[5])
makefile=busybox/"Makefile"
def value(name):
    m=re.search(rf"^{name}\s*=\s*(.+)$", makefile.read_text(), re.M)
    return m.group(1).strip() if m else None
if (value("VERSION"), value("PATCHLEVEL"), value("SUBLEVEL")) != ("1","38","0"):
    raise SystemExit("BusyBox must be exactly version 1.38.0")
subprocess.run(["python3", str(repo/"scripts/verify-busybox-source.py"),
                str(busybox), "--expected", lock["busybox"]["source_tree_sha256"]], check=True)
def sha(path): return hashlib.sha256(path.read_bytes()).hexdigest()
for root, name in ((mkbootimg,"mkbootimg"),(avb,"avb")):
    expected_commit=lock["android_tools"][name+"_commit"]
    actual_commit=subprocess.check_output(["git","-C",str(root),"rev-parse","HEAD"],text=True).strip()
    status=subprocess.check_output(["git","-C",str(root),"status","--porcelain"],text=True)
    if actual_commit != expected_commit or status:
        raise SystemExit("Android packaging checkout is not the locked clean commit: " + name)
tool_hashes=lock["android_tools"]["files"]
for rel, expected in tool_hashes.items():
    root=mkbootimg if rel.startswith("mkbootimg/") else avb
    path=root/rel.split("/",1)[1]
    if not path.is_file() or sha(path) != expected:
        raise SystemExit("pinned Android packaging tool mismatch: " + path.name)
PY
python3 - "$source_lock" "$repo_root/initramfs/config/modules.list" <<'PY'
import hashlib, json, pathlib, sys
lock=json.loads(pathlib.Path(sys.argv[1]).read_text())
path=pathlib.Path(sys.argv[2])
expected=lock.get("initramfs_modules_sha256")
actual=hashlib.sha256(path.read_bytes()).hexdigest()
if not expected or expected != actual:
    raise SystemExit(f"initramfs module map differs from source-lock.json: {actual}")
PY

export SOURCE_DATE_EPOCH="${SOURCE_DATE_EPOCH:-1795046400}"
export KBUILD_BUILD_TIMESTAMP="${KBUILD_BUILD_TIMESTAMP:-2026-11-19 00:00:00 UTC}"
export KBUILD_BUILD_USER=builder
export KBUILD_BUILD_HOST=build
export KBUILD_BUILD_VERSION=1
export KCONFIG_NOTIMESTAMP=1

kernel_out="$BUILD_DIR/kernel"
mkdir -p "$kernel_out"
kernel_source_for_debug=$(cd "$KERNEL_SOURCE" && pwd -P)
kernel_out_for_debug=$(cd "$kernel_out" && pwd -P)
# Normalize absolute checkout and object paths embedded in C and assembly
# DWARF. The linker computes build IDs before debug sections are stripped, so
# unmapped paths otherwise make identical module and kernel inputs differ.
export KCFLAGS="-fdebug-prefix-map=${kernel_source_for_debug}=/usr/src/linux -fdebug-prefix-map=${kernel_out_for_debug}=/usr/src/linux-build"
export KAFLAGS="-fdebug-prefix-map=${kernel_source_for_debug}=/usr/src/linux -fdebug-prefix-map=${kernel_out_for_debug}=/usr/src/linux-build"
initramfs_source_name=".e3q-release-initramfs.cpio"
initramfs_source_link="$kernel_source_for_debug/$initramfs_source_name"
initramfs_source_link_owned=0
initramfs_source_target=""
cleanup_initramfs_source() {
  if (( initramfs_source_link_owned )); then
    if [[ -L "$initramfs_source_link" && "$(readlink "$initramfs_source_link")" == "$initramfs_source_target" ]]; then
      unlink "$initramfs_source_link"
    else
      echo "refusing to remove changed initramfs source link: $initramfs_source_link" >&2
    fi
  fi
}
trap cleanup_initramfs_source EXIT
cp "$repo_root/kernel/configs/e3q_defconfig" "$kernel_out/.config"
"$KERNEL_SOURCE/scripts/config" --file "$kernel_out/.config" \
  --set-str INITRAMFS_SOURCE "" \
  --set-str EXTRA_FIRMWARE "" \
  --set-str EXTRA_FIRMWARE_DIR "" \
  --set-str LOCALVERSION "-e3q" \
  --disable LOCALVERSION_AUTO \
  --enable INITRAMFS_COMPRESSION_GZIP \
  --disable INITRAMFS_COMPRESSION_NONE
make -C "$KERNEL_SOURCE" O="$kernel_out" ARCH=arm64 LLVM=1 olddefconfig \
  >"$BUILD_DIR/configure.log" 2>&1

echo "Building modules and e3q DTB from locked source..."
make -C "$KERNEL_SOURCE" O="$kernel_out" ARCH=arm64 LLVM=1 -j"$JOBS" \
  modules qcom/sm8650-samsung-e3q.dtb \
  >"$BUILD_DIR/kernel-modules-dtb.log" 2>&1
echo "Linking vmlinux for module metadata..."
make -C "$KERNEL_SOURCE" O="$kernel_out" ARCH=arm64 LLVM=1 -j"$JOBS" \
  vmlinux \
  >"$BUILD_DIR/kernel-vmlinux.log" 2>&1
kernel_release=$(make -s -C "$KERNEL_SOURCE" O="$kernel_out" ARCH=arm64 LLVM=1 kernelrelease)
make -C "$KERNEL_SOURCE" O="$kernel_out" ARCH=arm64 LLVM=1 \
  INSTALL_MOD_PATH="$kernel_out/modules" modules_install \
  >"$BUILD_DIR/modules-install.log" 2>&1

touch_module_source="$repo_root/kernel/external/e3q-s3916"
python3 - "$source_lock" "$touch_module_source" <<'PY'
import hashlib, json, pathlib, sys
lock=json.loads(pathlib.Path(sys.argv[1]).read_text())
root=pathlib.Path(sys.argv[2])
for rel, expected in lock["external_modules"]["e3q_s3916_report_input"]["files"].items():
    path=root/rel
    if not path.is_file():
        raise SystemExit("missing locked touchscreen source: " + rel)
    actual=hashlib.sha256(path.read_bytes()).hexdigest()
    if actual != expected:
        raise SystemExit("touchscreen source hash mismatch: " + rel)
PY
touch_module_out="$BUILD_DIR/e3q-s3916-module"
mkdir -p "$touch_module_out"
touch_module_source_for_debug=$(cd "$touch_module_source" && pwd -P)
touch_module_out_for_debug=$(cd "$touch_module_out" && pwd -P)
touch_module_kcflags="$KCFLAGS -fdebug-prefix-map=${touch_module_source_for_debug}=/usr/src/e3q-s3916 -fdebug-prefix-map=${touch_module_out_for_debug}=/usr/src/e3q-s3916-build"
echo "Building the locked S3916 input module..."
KCFLAGS="$touch_module_kcflags" make -C "$KERNEL_SOURCE" O="$kernel_out" ARCH=arm64 LLVM=1 \
  M="$touch_module_source" MO="$touch_module_out" -j"$JOBS" modules \
  >"$BUILD_DIR/e3q-s3916-module.log" 2>&1
touch_module_install="$kernel_out/modules/lib/modules/$kernel_release/extra/e3q/e3q_s3916_report_input.ko"
mkdir -p "$(dirname "$touch_module_install")"
install -m 0644 "$touch_module_out/e3q_s3916_report_input.ko" "$touch_module_install"
# modules_install ran before this out-of-tree module was added, so its depmod
# indexes do not contain the touchscreen driver. Regenerate them before the
# initramfs builder resolves the selected module closure.
depmod -a -b "$kernel_out/modules" "$kernel_release" \
  >"$BUILD_DIR/modules-depmod.log" 2>&1

initramfs_out="$BUILD_DIR/initramfs"
KERNEL_SOURCE="$KERNEL_SOURCE" KERNEL_OUT="$kernel_out" \
  BUSYBOX_SOURCE="$BUSYBOX_SOURCE" DEVICE_CONFIG="$DEVICE_CONFIG" \
  INITRAMFS_OUT="$initramfs_out" JOBS="$JOBS" \
  RESUME_INITRAMFS_BUILD="${RESUME_BUILD:-0}" \
  FIRMWARE_DIR="${FIRMWARE_DIR:-}" \
  REQUIRE_FIRMWARE_GROUPS="${REQUIRE_FIRMWARE_GROUPS:-}" \
  "$repo_root/initramfs/build-initramfs.sh"

cpio="$initramfs_out/initramfs.cpio"
if [[ -e "$initramfs_source_link" || -L "$initramfs_source_link" ]]; then
  echo "temporary kernel initramfs source path already exists: $initramfs_source_link" >&2
  exit 1
fi
initramfs_source_target=$(cd "$(dirname "$cpio")" && pwd -P)/$(basename "$cpio")
ln -s "$initramfs_source_target" "$initramfs_source_link"
initramfs_source_link_owned=1
"$KERNEL_SOURCE/scripts/config" --file "$kernel_out/.config" \
  --set-str INITRAMFS_SOURCE "$initramfs_source_name" \
  --enable INITRAMFS_COMPRESSION_GZIP \
  --disable INITRAMFS_COMPRESSION_NONE
make -C "$KERNEL_SOURCE" O="$kernel_out" ARCH=arm64 LLVM=1 olddefconfig \
  >"$BUILD_DIR/configure-with-initramfs.log" 2>&1

echo "Building final Image.gz, modules, and e3q DTB..."
make -C "$KERNEL_SOURCE" O="$kernel_out" ARCH=arm64 LLVM=1 -j"$JOBS" \
  Image.gz modules qcom/sm8650-samsung-e3q.dtb \
  >"$BUILD_DIR/kernel-final.log" 2>&1
make -C "$KERNEL_SOURCE" O="$kernel_out" ARCH=arm64 LLVM=1 \
  INSTALL_MOD_PATH="$kernel_out/modules" modules_install \
  >"$BUILD_DIR/modules-install-final.log" 2>&1
mkdir -p "$(dirname "$touch_module_install")"
install -m 0644 "$touch_module_out/e3q_s3916_report_input.ko" "$touch_module_install"
depmod -a -b "$kernel_out/modules" "$kernel_release" \
  >"$BUILD_DIR/modules-depmod-final.log" 2>&1
cleanup_initramfs_source
initramfs_source_link_owned=0
if [[ -n "$(git -C "$KERNEL_SOURCE" status --porcelain)" ]]; then
  echo "kernel source checkout is dirty after removing the temporary initramfs link" >&2
  exit 1
fi

python3 - "$initramfs_out/initramfs.cpio.manifest.json" "$kernel_out/modules/lib/modules/$kernel_release" "$initramfs_out/initramfs.cpio" <<'PY'
import hashlib, json, pathlib, posixpath, stat, sys
manifest=json.loads(pathlib.Path(sys.argv[1]).read_text())
root=pathlib.Path(sys.argv[2])
archive=pathlib.Path(sys.argv[3]).read_bytes()
members={}
off=0
while off + 110 <= len(archive):
    header=archive[off:off+110]
    if header[:6] != b"070701":
        raise SystemExit(f"invalid newc header at byte {off}")
    values=[int(header[i:i+8],16) for i in range(6,110,8)]
    mode=values[1]; size=values[6]; namesize=values[11]
    off += 110
    name=archive[off:off+namesize-1].decode()
    off=(off+namesize+3)&~3
    data=archive[off:off+size]
    if len(data) != size:
        raise SystemExit("truncated newc member: " + name)
    off=(off+size+3)&~3
    if name == "TRAILER!!!":
        break
    if name in members:
        raise SystemExit("duplicate newc member: " + name)
    members[name]=(mode,data)
expected_module_paths={module["path"] for module in manifest["modules"]}
actual_module_paths={name for name,(mode,_) in members.items()
                      if name.endswith(".ko") and stat.S_IFMT(mode)==stat.S_IFREG}
if actual_module_paths != expected_module_paths:
    raise SystemExit("CPIO regular module paths differ from the pinned module manifest")
expected_aliases={module["alias_path"] for module in manifest["modules"]
                  if module.get("alias_path")}
actual_aliases={name for name,(mode,_) in members.items()
                if name.endswith(".ko") and stat.S_IFMT(mode)==stat.S_IFLNK}
if actual_aliases != expected_aliases:
    raise SystemExit("CPIO module aliases differ from the pinned module manifest")
for module in manifest["modules"]:
    rel=pathlib.PurePosixPath(module["source_path"])
    path=root.joinpath(*rel.parts)
    if not path.is_file() or path.is_symlink():
        raise SystemExit("final modules_install is missing CPIO module source: " + str(rel))
    digest=hashlib.sha256(path.read_bytes()).hexdigest()
    if digest != module["source_sha256"]:
        raise SystemExit("CPIO module source differs from final modules_install: " + str(rel))
    archive_path=module["path"]
    payload=members.get(archive_path)
    if (payload is None or stat.S_IFMT(payload[0]) != stat.S_IFREG or
            hashlib.sha256(payload[1]).hexdigest() != module["sha256"]):
        raise SystemExit("CPIO module payload differs from its manifest: " + archive_path)
    alias_path=module.get("alias_path")
    if alias_path:
        alias=members.get(alias_path)
        if (alias is None or stat.S_IFMT(alias[0]) != stat.S_IFLNK or
                alias[1].decode() != module["alias_target"] or
                posixpath.normpath(posixpath.join(posixpath.dirname(alias_path),
                                                 module["alias_target"])) != archive_path):
            raise SystemExit("CPIO module alias is invalid: " + alias_path)
for metadata in manifest.get("module_metadata", []):
    member=members.get(metadata["path"])
    if (member is None or stat.S_IFMT(member[0]) != stat.S_IFREG or
            len(member[1]) != metadata["bytes"] or
            hashlib.sha256(member[1]).hexdigest() != metadata["sha256"]):
        raise SystemExit("CPIO module metadata differs from its manifest: " + metadata["path"])
dep_paths={module["release_path"] for module in manifest["modules"]}
dep_path=f"lib/modules/{manifest['kernel_release']}/modules.dep"
dep_member=members.get(dep_path)
if dep_member is None or stat.S_IFMT(dep_member[0]) != stat.S_IFREG:
    raise SystemExit("CPIO is missing the standard modules.dep index")
for line in dep_member[1].decode().splitlines():
    module, separator, required=line.partition(":")
    if not separator or module not in dep_paths or any(path not in dep_paths for path in required.split()):
        raise SystemExit("CPIO modules.dep references a missing module: " + line)
print("CPIO module payload hashes and final modules_install source hashes verified")
PY

mkdir -p "$BUILD_DIR/package" "$BUILD_DIR/verification"
image_gz="$kernel_out/arch/arm64/boot/Image.gz"
dtb="$kernel_out/arch/arm64/boot/dts/qcom/sm8650-samsung-e3q.dtb"
cp "$image_gz" "$BUILD_DIR/package/Image.gz"
cp "$dtb" "$BUILD_DIR/package/e3q.dtb"
python3 "$repo_root/kernel/scripts/verify-initramfs-image.py" \
  --image-gz "$BUILD_DIR/package/Image.gz" \
  --cpio "$cpio" --dtb "$BUILD_DIR/package/e3q.dtb" \
  --embedded-initramfs-gz "$kernel_out/usr/initramfs_inc_data" \
  --profile "$repo_root/kernel/configs/boot-profile.json" \
  --manifest "$BUILD_DIR/verification/image-invariants.json" \
  ${LOCK_BOOT_PROFILE:+--lock-profile}

cat "$BUILD_DIR/package/Image.gz" "$BUILD_DIR/package/e3q.dtb" > "$BUILD_DIR/package/composite-kernel"
: > "$BUILD_DIR/package/empty-ramdisk"
boot_partition_bytes=$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["boot_partition_bytes"])' \
  "$repo_root/kernel/configs/boot-profile.json")
python3 "$repo_root/scripts/package-boot.py" \
  --kernel "$BUILD_DIR/package/composite-kernel" \
  --ramdisk "$BUILD_DIR/package/empty-ramdisk" \
  --cmdline "$repo_root/kernel/configs/cmdline.txt" \
  --mkbootimg "$MKBOOTIMG_DIR/mkbootimg.py" \
  --unpack-bootimg "$MKBOOTIMG_DIR/unpack_bootimg.py" \
  --avbtool "$AVB_DIR/avbtool.py" \
  --key "$AVB_KEY" \
  --partition-bytes "$boot_partition_bytes" \
  --output "$BUILD_DIR/package/boot.img" \
  --manifest "$BUILD_DIR/verification/boot-package.json" \
  --log-dir "$BUILD_DIR/verification/boot-tool-logs"

python3 - "$repo_root" "$BUILD_DIR" "$kernel_release" "$actual_commit" "$MKBOOTIMG_DIR" "$AVB_DIR" "$KERNEL_SOURCE" "$main_commit" "$DEVICE_CONFIG" <<'PY'
import hashlib, json, pathlib, re, subprocess, sys
repo=pathlib.Path(sys.argv[1]); root=pathlib.Path(sys.argv[2]); release=sys.argv[3]; commit=sys.argv[4]
mkbootimg=pathlib.Path(sys.argv[5]); avb=pathlib.Path(sys.argv[6])
kernel=pathlib.Path(sys.argv[7])
main_commit=sys.argv[8]
device_config=pathlib.Path(sys.argv[9])
def sha(path): return hashlib.sha256(path.read_bytes()).hexdigest()
def sha_bytes(data): return hashlib.sha256(data).hexdigest()
def version(command):
    return subprocess.check_output(command, text=True).splitlines()[0]
config=(root/"kernel/.config").read_text()
config=re.sub(r'^CONFIG_INITRAMFS_SOURCE=.*$', 'CONFIG_INITRAMFS_SOURCE="<built-in-cpio>"', config, flags=re.M)
tool_lock=json.loads((repo/"kernel/configs/source-lock.json").read_text())
source_lock_bytes=(repo/"kernel/configs/source-lock.json").read_bytes()
tool_files={}
for rel in tool_lock["android_tools"]["files"]:
    base=mkbootimg if rel.startswith("mkbootimg/") else avb
    path=base/rel.split("/",1)[1]
    tool_files[rel]=sha(path)
busybox_config=(root/"initramfs/build/busybox-src/.config").read_text()
busybox_config=re.sub(r'^# .* on .*$', '', busybox_config, flags=re.M)
out={
 "main_source_commit":main_commit,
 "main_source_tree":subprocess.check_output(["git","-C",str(repo),"rev-parse","HEAD^{tree}"],text=True).strip(),
 "device_config_sha256":sha(device_config),
 "kernel_source_commit":commit,
 "kernel_source_tree":subprocess.check_output(["git","-C",str(kernel),"rev-parse","HEAD^{tree}"],text=True).strip(),
 "kernel_release":release,
 "source_lock_sha256":hashlib.sha256(source_lock_bytes).hexdigest(),
 "module_map_sha256":sha(repo/"initramfs/config/modules.list"),
 "cmdline_sha256":sha(repo/"kernel/configs/cmdline.txt"),
 "firmware_allowlist_sha256":sha(repo/"initramfs/config/firmware-allowlist.txt"),
 "kernel_defconfig_sha256":sha(repo/"kernel/configs/e3q_defconfig"),
 "kernel_config_normalized_sha256":sha_bytes(config.encode()),
 "kernel_debug_prefix_maps":{"source":"/usr/src/linux","object":"/usr/src/linux-build"},
 "kernel_image_gz_sha256":sha(root/"package/Image.gz"),
 "e3q_dtb_sha256":sha(root/"package/e3q.dtb"),
 "initramfs_sha256":sha(root/"initramfs/initramfs.cpio"),
 "busybox_version":"1.38.0",
 "busybox_source_tree_sha256":tool_lock["busybox"]["source_tree_sha256"],
 "busybox_config_normalized_sha256":sha_bytes(busybox_config.encode()),
 "boot_sha256":sha(root/"package/boot.img"),
 "boot_bytes":(root/"package/boot.img").stat().st_size,
 "mkbootimg_source_commit":tool_lock["android_tools"]["mkbootimg_commit"],
 "avb_source_commit":tool_lock["android_tools"]["avb_commit"],
 "android_tool_file_sha256":tool_files,
 "compiler":version(["clang","--version"]),
 "linker":version(["ld.lld","--version"]),
 "cross_compiler":version(["aarch64-linux-gnu-gcc","--version"]),
 "llvm_strip_binary_sha256":tool_lock["toolchain"]["llvm_strip_binary_sha256"],
 "gzip_version":version(["gzip","--version"]),
 "gzip_binary_sha256":tool_lock["toolchain"]["gzip_binary_sha256"],
 "kmod_version":version(["depmod","--version"]),
 "kmod_binary_sha256":tool_lock["toolchain"]["kmod_binary_sha256"],
 "module_strip":"llvm-strip --strip-debug",
 "build_host_python":version(["python3","--version"]),
 "build_host_make":version(["make","--version"]),
 "firmware_payloads_in_initramfs":json.loads((root/"initramfs/initramfs.cpio.manifest.json").read_text())["firmware_included_count"],
 "boot_profile_sha256":sha(repo/"kernel/configs/boot-profile.json"),
 "image_invariants":json.loads((root/"verification/image-invariants.json").read_text()),
 "boot_package":json.loads((root/"verification/boot-package.json").read_text()),
 "hardware_tested":False
}
(root/"verification/build-manifest.json").write_text(json.dumps(out,indent=2,sort_keys=True)+"\n")
print("Build manifest written; see verification/build-manifest.json")
PY

echo "Built release candidate inputs under: $BUILD_DIR"
