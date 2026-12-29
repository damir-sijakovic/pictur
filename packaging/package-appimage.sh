#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Damir Sijakovic
# SPDX-License-Identifier: GPL-3.0-only
#
# Builds Pictur's AppImage, dist/Pictur-x86_64.AppImage, in an Ubuntu 22.04 container (podman), so it runs on
# Linux with glibc 2.35 or newer. The container image (packaging/appimage/Containerfile) is made the first time.
#
# Needs: podman (sudo apt install podman), and in ~/tools/appimage (or APPIMAGE_TOOLS):
#   linuxdeploy-x86_64.AppImage, appimagetool-x86_64.AppImage
#
#   packaging/package-appimage.sh          build and pack
#   packaging/package-appimage.sh image    remake the container image first (after changing the Containerfile)
set -euo pipefail

cd "$(dirname "$(readlink -f "$0")")/.."
root=$PWD
tools=${APPIMAGE_TOOLS:-$HOME/tools/appimage}
image=pictur-appimage-builder
for tool in linuxdeploy-x86_64.AppImage appimagetool-x86_64.AppImage; do
    [[ -x $tools/$tool ]] || { echo "Missing $tools/$tool (see the top of this script)." >&2; exit 1; }
done
# Remade too when it is from before Pictur was built with make.
if [[ ${1:-} == image ]] || ! podman image exists "$image" || ! podman run --rm "$image" which make >/dev/null; then
    podman build -t "$image" -f packaging/appimage/Containerfile packaging/appimage
fi
# The AppImage tools run unpacked: there is no FUSE in the container.
podman run --rm -v "$root:/src" -v "$tools:/appimage-tools:ro" -e APPIMAGE_EXTRACT_AND_RUN=1 "$image" \
    bash /src/packaging/appimage/build-inside.sh
echo "Packed $root/dist/Pictur-x86_64.AppImage ($(du -h "$root/dist/Pictur-x86_64.AppImage" | cut -f1))"
