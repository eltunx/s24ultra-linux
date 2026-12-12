#!/usr/bin/env bash
set -euo pipefail

repo_root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
: "${DEPS_DIR:?set DEPS_DIR to a new or existing local dependency directory}"
mkdir -p "$DEPS_DIR/downloads"

lock="$repo_root/kernel/configs/source-lock.json"
busybox_archive="$DEPS_DIR/downloads/busybox-1.38.0.tar.bz2"
busybox_url=$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["busybox"]["url"])' "$lock")
busybox_sha=$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["busybox"]["archive_sha256"])' "$lock")
if [[ ! -f "$busybox_archive" ]]; then
  curl -fL --retry 3 -o "$busybox_archive.part" "$busybox_url"
  printf '%s  %s\n' "$busybox_sha" "$busybox_archive.part" | sha256sum -c -
  mv "$busybox_archive.part" "$busybox_archive"
else
  printf '%s  %s\n' "$busybox_sha" "$busybox_archive" | sha256sum -c -
fi

busybox_dir="$DEPS_DIR/busybox-1.38.0"
if [[ ! -d "$busybox_dir" ]]; then
  temp="$DEPS_DIR/.busybox-extract.$$"
  mkdir "$temp"
  tar -xjf "$busybox_archive" -C "$temp" --no-same-owner
  mv "$temp/busybox-1.38.0" "$busybox_dir"
  rmdir "$temp"
fi
expected_tree=$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["busybox"]["source_tree_sha256"])' "$lock")
python3 "$repo_root/scripts/verify-busybox-source.py" "$busybox_dir" --expected "$expected_tree"

clone_locked() {
  local key="$1" url="$2" commit="$3" dest="$4"
  if [[ -e "$dest" ]]; then
    [[ -d "$dest/.git" ]] || { echo "refusing to overwrite existing non-Git path: $dest" >&2; return 1; }
    local actual
    actual=$(git -C "$dest" rev-parse HEAD)
    [[ "$actual" == "$commit" ]] || { echo "$key checkout is at $actual, expected $commit" >&2; return 1; }
    [[ -z "$(git -C "$dest" status --porcelain)" ]] || { echo "$key checkout has local changes" >&2; return 1; }
    return 0
  fi
  local temp="${dest}.clone.$$"
  git clone "$url" "$temp"
  git -C "$temp" checkout --detach "$commit"
  [[ "$(git -C "$temp" rev-parse HEAD)" == "$commit" ]]
  mv "$temp" "$dest"
}

mkbootimg_url=$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["android_tools"]["mkbootimg_repository"])' "$lock")
mkbootimg_commit=$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["android_tools"]["mkbootimg_commit"])' "$lock")
avb_url=$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["android_tools"]["avb_repository"])' "$lock")
avb_commit=$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["android_tools"]["avb_commit"])' "$lock")
clone_locked mkbootimg "$mkbootimg_url" "$mkbootimg_commit" "$DEPS_DIR/mkbootimg"
clone_locked avb "$avb_url" "$avb_commit" "$DEPS_DIR/avb"
echo "Pinned build sources are ready under $DEPS_DIR"
