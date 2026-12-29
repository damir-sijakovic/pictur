#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Damir Sijakovic
# SPDX-License-Identifier: GPL-3.0-only
#
# Runs in the AppImage container (see package-appimage.sh): /src is the project, /appimage-tools holds
# linuxdeploy and appimagetool.
set -euo pipefail
build=/src/build/appimage
appdir=$build/AppDir

cmake -S /src -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=gcc-13 -DCMAKE_CXX_COMPILER=g++-13 \
    -DCMAKE_EXE_LINKER_FLAGS="-static-libstdc++ -static-libgcc" >/dev/null
cmake --build "$build" --target pictur

# usr/bin/pictur, and usr/share/pictur/resources (with the icons), where Pictur looks beside its bin folder.
rm -rf "$appdir"
mkdir -p "$appdir/usr/bin" "$appdir/usr/share/pictur"
cp "$build/pictur" "$appdir/usr/bin/"
strip "$appdir/usr/bin/pictur"
cp -r /src/resources "$appdir/usr/share/pictur/resources"
find "$appdir/usr/share/pictur/resources" \( -name '*~' -o -name '* (Copy*' \) -exec rm -rf {} +
cp -r /src/vendor/tabler-icons-main/icons "$appdir/usr/share/pictur/resources/icons"
cp /src/LICENSE /src/THIRD_PARTY.md "$appdir/usr/share/pictur/"

cat > "$build/pictur.desktop" <<'DESKTOP'
[Desktop Entry]
Type=Application
Name=Pictur
Comment=Paint Shop Pro 7 style image editor
Exec=pictur %F
Icon=pictur
Categories=Graphics;RasterGraphics;2DGraphics;
MimeType=image/png;image/jpeg;image/bmp;image/gif;image/webp;image/jxl;image/x-tga;
DESKTOP
icon=""
for size in 256 128 64; do
    [[ -f /src/resources/images/icon-$size.png ]] && { icon=/src/resources/images/icon-$size.png; break; }
done
[[ -n $icon ]] || { echo "No resources/images/icon-*.png for the AppImage's icon." >&2; exit 1; }
cp "$icon" "$build/pictur.png"

# The libraries Pictur needs, except the graphics driver's (libGL, libEGL, libGLESv2 come from the system).
/appimage-tools/linuxdeploy-x86_64.AppImage --appdir "$appdir" -e "$appdir/usr/bin/pictur" \
    -d "$build/pictur.desktop" -i "$build/pictur.png" \
    --exclude-library 'libGL*' --exclude-library 'libEGL*' --exclude-library 'libGLES*' --exclude-library 'libGLX*' \
    --exclude-library 'libGLdispatch*'
mkdir -p /src/dist
ARCH=x86_64 /appimage-tools/appimagetool-x86_64.AppImage "$appdir" /src/dist/Pictur-x86_64.AppImage
