#!/usr/bin/env bash
# Assemble a ready-to-copy PengVIn mod package:
#   dist/x3gps/{mod.toml, x3gps.so, README.md, icon.png}
#
# Usage: scripts/package.sh [out_root]   (default: <repo>/dist)
set -euo pipefail

repo_root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
out_root=${1:-"$repo_root/dist"}
pkg="$out_root/x3gps"

# Start from a clean package folder so old libraries cannot linger.
rm -rf "$pkg"
mkdir -p "$pkg"
"$repo_root/scripts/build.sh" "$pkg"
cp "$repo_root/PACKAGE_README.md" "$pkg/README.md"
if [[ -f "$repo_root/icon.png" ]]; then
    cp "$repo_root/icon.png" "$pkg/icon.png"
fi
if [[ -d "$repo_root/assets" ]]; then
    cp -r "$repo_root/assets" "$pkg/assets"
fi

if [[ ! -f "$pkg/x3gps.so" || ! -f "$pkg/mod.toml" ]]; then
    echo "error: build did not produce $pkg/x3gps.so and $pkg/mod.toml" >&2
    exit 1
fi
echo "package ready: $pkg"
echo "copy that folder into PengVIn's mods folder (title.mods), enable it in the Launcher Mods tab, then launch."
