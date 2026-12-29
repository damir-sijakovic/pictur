#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Damir Sijakovic
# SPDX-License-Identifier: GPL-3.0-only
#
# Builds Pictur for 64-bit Windows from Linux and packs it as dist/Pictur-windows-x64.zip: pictur.exe, the
# DLLs it needs, and resources/ (with the icons). Unzip anywhere and run pictur.exe. With NSIS installed, also
# dist/Pictur-Setup-x64.exe, an installer (see packaging/windows/pictur.nsi).
#
# Needs:
#   ~/tools/llvm-mingw   llvm-mingw (UCRT, x86_64 host), or set LLVM_MINGW
#   ~/tools/msys2/root   MSYS2 CLANG64 packages unpacked (glfw, libwebp, libjxl, libzip, libpng, zlib, angleproject
#                        and their dependencies, libc++ among them: Pictur and the DLLs share MSYS2's), or set MSYS2_ROOT
#   ~/tools/msys2/angle-old  optional: MSYS2's angleproject r21358 unpacked; its libEGL/libGLESv2 run on Windows 7
#                        (the current ones need Windows 8: WaitOnAddress). Used when there, or set ANGLE_DIR.
#   python3 with Pillow  for the program icon (skipped without it)
#   makensis             NSIS, for the installer (skipped without it)
#
#   ./package-windows.sh          build and pack
#   ./package-windows.sh clean    start the Windows build folder afresh
set -euo pipefail

cd "$(dirname "$(readlink -f "$0")")"
root=$PWD
export LLVM_MINGW=${LLVM_MINGW:-$HOME/tools/llvm-mingw}
export MSYS2_ROOT=${MSYS2_ROOT:-$HOME/tools/msys2/root}
build=$root/build/windows-x64
dist=$root/dist/Pictur-windows-x64

for need in "$LLVM_MINGW/bin/x86_64-w64-mingw32-clang++" "$MSYS2_ROOT/clang64/lib/pkgconfig/glfw3.pc" "$MSYS2_ROOT/clang64/bin/libc++.dll"; do
    [[ -e $need ]] || { echo "Missing $need (see the top of this script)." >&2; exit 1; }
done
[[ ${1:-} == clean ]] && rm -rf "$build"
mkdir -p "$build"

# The program icon, from the largest icon PNG there is.
icon=""
for size in 256 128 64 32; do
    [[ -f resources/images/icon-$size.png ]] && { icon=resources/images/icon-$size.png; break; }
done
if [[ -n $icon ]] && python3 -c 'import PIL' 2>/dev/null; then
    python3 -I - "$icon" "$build/pictur.ico" <<'EOF'
import sys
from PIL import Image
Image.open(sys.argv[1]).convert('RGBA').save(sys.argv[2], sizes=[(16, 16), (24, 24), (32, 32), (48, 48), (64, 64), (128, 128), (256, 256)])
EOF
fi

cmake -S . -B "$build" -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/llvm-mingw.cmake -DCMAKE_BUILD_TYPE=Release >/dev/null
cmake --build "$build" --target pictur

# pictur.exe and every DLL it loads, found by following the imports through the MSYS2 and llvm-mingw DLLs.
# GLFW loads ANGLE's libEGL.dll by name at run time, so it is added by hand. Windows' own DLLs are not found
# in either folder and stay out.
rm -rf "$dist"
mkdir -p "$dist"
cp "$build/pictur.exe" "$dist/"
"$LLVM_MINGW/bin/x86_64-w64-mingw32-strip" "$dist/pictur.exe"
angle=${ANGLE_DIR:-$HOME/tools/msys2/angle-old/clang64/bin}
search=("$MSYS2_ROOT/clang64/bin" "$LLVM_MINGW/x86_64-w64-mingw32/bin")
[[ -f $angle/libGLESv2.dll ]] && search=("$angle" "${search[@]}")
queue=("$dist/pictur.exe" "libEGL.dll")
declare -A done=()
while ((${#queue[@]})); do
    item=${queue[0]}
    queue=("${queue[@]:1}")
    if [[ $item != */* ]]; then
        name=$item
        [[ -n ${done[${name,,}]:-} ]] && continue
        done[${name,,}]=1
        found=""
        for dir in "${search[@]}"; do
            # ANGLE's folder only for ANGLE: the rest from the current packages.
            [[ $dir == "$angle" && ${name,,} != libegl.dll && ${name,,} != libglesv2.dll ]] && continue
            match=$(find "$dir" -maxdepth 1 -iname "$name" -print -quit)
            [[ -n $match ]] && { found=$match; break; }
        done
        [[ -z $found ]] && continue
        cp "$found" "$dist/"
        item=$dist/$(basename "$found")
    fi
    while read -r dll; do
        queue+=("$dll")
    done < <("$LLVM_MINGW/bin/llvm-objdump" -p "$item" | sed -n 's/^ *DLL Name: //p')
done

# The resources, and the icons a packaged Pictur finds in resources/icons.
mkdir -p "$dist/resources"
cp -r resources/. "$dist/resources/"
find "$dist/resources" \( -name '*~' -o -name '* (Copy*' \) -exec rm -rf {} +
cp -r vendor/tabler-icons-main/icons "$dist/resources/icons"

# Pictur's licence, the third-party notices, and the licences of the DLLs' libraries.
cp LICENSE "$dist/LICENSE.txt"
cp THIRD_PARTY.md "$dist/"
mkdir -p "$dist/licenses"
for lib in angleproject brotli bzip2 glfw highway lcms2 libc++ libjxl libpng libunwind libwebp libzip xz zlib zstd; do
    cp -r "$MSYS2_ROOT/clang64/share/licenses/$lib" "$dist/licenses/"
done

rm -f "$root/dist/Pictur-windows-x64.zip"
(cd "$root/dist" && zip -qr Pictur-windows-x64.zip Pictur-windows-x64)
echo "Packed $root/dist/Pictur-windows-x64.zip ($(du -h "$root/dist/Pictur-windows-x64.zip" | cut -f1))"

# The installer (packaging/windows/pictur.nsi), when NSIS is there. The version: $PICTUR_VERSION, else today's date.
if command -v makensis >/dev/null; then
    version=${PICTUR_VERSION:-$(date +%Y.%-m.%-d)}
    setup=$root/dist/Pictur-Setup-x64.exe
    nsis=(-V2 -DDIST="$dist" -DVERSION="$version" -DOUTFILE="$setup")
    [[ -f $build/pictur.ico ]] && nsis+=(-DICON="$build/pictur.ico")
    makensis "${nsis[@]}" packaging/windows/pictur.nsi
    echo "Installer $setup ($(du -h "$setup" | cut -f1)), version $version"
else
    echo "No installer: NSIS is not installed (sudo apt install nsis)."
fi
