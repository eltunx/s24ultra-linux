#!/usr/bin/env bash
set -euo pipefail

repo_root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
: "${KERNEL_SOURCE:?set KERNEL_SOURCE to the kernel companion checkout}"
: "${KERNEL_OUT:?set KERNEL_OUT to the kernel O= directory}"
: "${BUSYBOX_SOURCE:?set BUSYBOX_SOURCE to verified BusyBox 1.38.0 source}"
: "${DEVICE_CONFIG:?set DEVICE_CONFIG to an ignored local JSON file}"
: "${INITRAMFS_OUT:?set INITRAMFS_OUT to a new output directory}"

command -v aarch64-linux-gnu-gcc >/dev/null || { echo "missing aarch64-linux-gnu-gcc" >&2; exit 1; }
command -v make >/dev/null || { echo "missing make" >&2; exit 1; }
command -v python3 >/dev/null || { echo "missing python3" >&2; exit 1; }
command -v depmod >/dev/null || { echo "missing depmod (kmod)" >&2; exit 1; }
command -v modprobe >/dev/null || { echo "missing modprobe (kmod)" >&2; exit 1; }

if [[ ! -f "$KERNEL_OUT/.config" ]]; then
  echo "kernel configuration has not been prepared" >&2
  exit 1
fi
if [[ ! -f "$BUSYBOX_SOURCE/Makefile" ]]; then
  echo "BUSYBOX_SOURCE must contain the verified BusyBox source" >&2
  exit 1
fi

mkdir -p "$INITRAMFS_OUT"
build="$INITRAMFS_OUT/build"
if [[ -e "$build" ]]; then
  if [[ "${RESUME_INITRAMFS_BUILD:-0}" != 1 || ! -f "$build/.e3q-initramfs-build" ]]; then
    echo "refusing to overwrite existing initramfs build output: $build" >&2
    exit 1
  fi
else
  mkdir -p "$build"
  printf 'e3q-initramfs-build-v1\n' > "$build/.e3q-initramfs-build"
fi

kernel_release=$(make -s -C "$KERNEL_SOURCE" O="$KERNEL_OUT" ARCH=arm64 LLVM=1 kernelrelease)
mkdir -p "$build/generated"
python3 "$repo_root/scripts/mk-early-boot-config.py" \
  --config "$DEVICE_CONFIG" --kernel-release "$kernel_release" \
  --output "$build/generated/e3q-build-config.h"

busybox_tree_digest=$(python3 - "$repo_root/kernel/configs/source-lock.json" <<'PY'
import json, pathlib, sys
print(json.loads(pathlib.Path(sys.argv[1]).read_text())["busybox"]["source_tree_sha256"])
PY
)
if [[ -L "$build/busybox-src" ]]; then
  echo "refusing symlinked BusyBox build source: $build/busybox-src" >&2
  exit 1
fi
python3 "$repo_root/scripts/verify-busybox-source.py" \
  "$BUSYBOX_SOURCE" --expected "$busybox_tree_digest" \
  >"$build/busybox-input-source-check.log"
if [[ ! -d "$build/busybox-src" ]]; then
  mkdir -p "$build/busybox-src"
  cp -aL "$BUSYBOX_SOURCE/." "$build/busybox-src/"
elif ! python3 "$repo_root/scripts/verify-busybox-source.py" \
  "$build/busybox-src" --expected "$busybox_tree_digest" \
  >"$build/busybox-build-source-check.log" 2>&1; then
  if [[ "${RESUME_INITRAMFS_BUILD:-0}" != 1 ]]; then
    cat "$build/busybox-build-source-check.log" >&2
    echo "refusing to replace a modified BusyBox build source without RESUME_INITRAMFS_BUILD=1" >&2
    exit 1
  fi
  failed_copy="$build/busybox-src.failed-resume"
  suffix=1
  while [[ -e "$failed_copy" ]]; do
    failed_copy="$build/busybox-src.failed-resume-$suffix"
    suffix=$((suffix + 1))
  done
  mv "$build/busybox-src" "$failed_copy"
  mkdir -p "$build/busybox-src"
  cp -aL "$BUSYBOX_SOURCE/." "$build/busybox-src/"
fi
python3 "$repo_root/scripts/verify-busybox-source.py" \
  "$build/busybox-src" --expected "$busybox_tree_digest"
if ! grep -Eq '^PATCHLEVEL[[:space:]]*=[[:space:]]*38$' "$build/busybox-src/Makefile"; then
  echo "BusyBox source is not the locked 1.38.0 release" >&2
  exit 1
fi
if ! grep -Eq '^VERSION[[:space:]]*=[[:space:]]*1$' "$build/busybox-src/Makefile" || \
   ! grep -Eq '^SUBLEVEL[[:space:]]*=[[:space:]]*0$' "$build/busybox-src/Makefile"; then
  echo "BusyBox source is not the locked 1.38.0 release" >&2
  exit 1
fi
export SOURCE_DATE_EPOCH="${SOURCE_DATE_EPOCH:-1795046400}"
export KBUILD_BUILD_TIMESTAMP="${KBUILD_BUILD_TIMESTAMP:-2026-11-19 00:00:00 UTC}"
export KBUILD_BUILD_USER=builder
export KBUILD_BUILD_HOST=build
export KCONFIG_NOTIMESTAMP=1
cp "$repo_root/initramfs/config/busybox.config" "$build/busybox-src/.config"
set +e
yes '' | make -C "$build/busybox-src" oldconfig >"$build/busybox-oldconfig.log" 2>&1
busybox_config_status=${PIPESTATUS[1]}
set -e
if [[ "$busybox_config_status" -ne 0 ]]; then
  echo "BusyBox oldconfig failed; inspect busybox-oldconfig.log" >&2
  exit "$busybox_config_status"
fi
grep -q '^CONFIG_STATIC=y$' "$build/busybox-src/.config"
grep -q '^CONFIG_ASH=y$' "$build/busybox-src/.config"
grep -q '^CONFIG_INSMOD=y$' "$build/busybox-src/.config"
make -C "$build/busybox-src" -j"${JOBS:-$(nproc)}" \
  CROSS_COMPILE=aarch64-linux-gnu- >"$build/busybox-build.log" 2>&1
busybox="$build/busybox-src/busybox"
if ! file "$busybox" | grep -q 'ARM aarch64.*statically linked'; then
  echo "BusyBox output is not a static AArch64 executable" >&2
  exit 1
fi
busybox_runtime="$build/busybox"
cp "$busybox" "$busybox_runtime"
llvm-strip --strip-all "$busybox_runtime"

aarch64-linux-gnu-gcc -std=gnu11 -static -O2 -g0 -fno-ident \
  -ffile-prefix-map="$repo_root"=. -I"$build/generated" \
  -Wl,--build-id=sha1 -Wall -Wextra \
  "$repo_root/initramfs/src/e3q-init.c" -o "$build/e3q-init" \
  >"$build/pid1-build.log" 2>&1
llvm-strip --strip-all "$build/e3q-init"
for early_binary in "$busybox_runtime" "$build/e3q-init"; do
  if ! file "$early_binary" | grep -q 'ARM aarch64.*statically linked'; then
    echo "stripped early-boot output is not a static AArch64 executable: $early_binary" >&2
    exit 1
  fi
done

module_root="${KERNEL_MODULE_ROOT:-$KERNEL_OUT/modules/lib/modules/$kernel_release}"
if [[ ! -d "$module_root" ]]; then
  echo "missing installed kernel modules: $module_root" >&2
  exit 1
fi

firmware_args=()
if [[ -n "${FIRMWARE_DIR:-}" ]]; then
  firmware_args+=(--firmware-dir "$FIRMWARE_DIR")
fi
for group in ${REQUIRE_FIRMWARE_GROUPS:-}; do
  firmware_args+=(--require-firmware-group "$group")
done
python3 "$repo_root/initramfs/build-initramfs.py" \
  --busybox "$busybox_runtime" \
  --pid1 "$build/e3q-init" \
  --wrapper "$repo_root/initramfs/src/e3q-init.sh" \
  --inittab "$repo_root/initramfs/src/inittab" \
  --kernel-module-root "$module_root" \
  --modules-list "$repo_root/initramfs/config/modules.list" \
  --firmware-allowlist "$repo_root/initramfs/config/firmware-allowlist.txt" \
  --slot-bytes 26567988 \
  "${firmware_args[@]}" \
  --output "$INITRAMFS_OUT/initramfs.cpio"

echo "kernel_release=$kernel_release"
echo "initramfs=$INITRAMFS_OUT/initramfs.cpio"
