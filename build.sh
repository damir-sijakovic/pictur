#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Damir Sijakovic
# SPDX-License-Identifier: GPL-3.0-only
#
# Builds Pictur. Works on any PC and wherever the disk is mounted: each machine (and mount path) gets its
# own CMake folder, build/<hostname>-<path hash>, so machines never share or break each other's builds.
# The programs are linked into build/ (build/pictur, build/deform_check, ...) after each build.
#
#   ./build.sh            build (configures the first time on this machine)
#   ./build.sh clean      delete this machine's build folder, then build from scratch
#   ./build.sh cleanall   delete build/ for every machine, then build
#   ./build.sh run [args] build, then start Pictur with args
#   ./build.sh debug      build with debug info (-O0 -g) into its own folder
#
# Needs: sudo apt install cmake g++ pkg-config libglfw3-dev libgles2-mesa-dev libwebp-dev libjxl-dev libzip-dev libpng-dev
set -euo pipefail

cd "$(dirname "$(readlink -f "$0")")"
root=$PWD

type=Release
action=build
while [[ $# -gt 0 ]]; do
    case "$1" in
    clean | cleanall | run) action=$1 ;;
    debug) type=Debug ;;
    *) break ;;
    esac
    shift
    [[ $action == run ]] && break
done

host=$(hostname -s 2>/dev/null || hostname)
hash=$(printf '%s' "$root" | md5sum | cut -c1-8)
dir="build/$host-$hash"
[[ $type == Debug ]] && dir="$dir-debug"

case "$action" in
clean) rm -rf "$dir" ;;
cleanall) rm -rf build ;;
esac

# Libraries found through pkg-config: name what to install instead of a CMake error.
missing=()
for lib in glfw3:libglfw3-dev glesv2:libgles2-mesa-dev libwebp:libwebp-dev libjxl:libjxl-dev libjxl_threads:libjxl-dev libzip:libzip-dev libpng:libpng-dev; do
    pkg-config --exists "${lib%%:*}" 2>/dev/null || missing+=("${lib#*:}")
done
if [[ ${#missing[@]} -gt 0 ]]; then
    echo "Missing libraries. Install them with:" >&2
    echo "    sudo apt install $(printf '%s\n' "${missing[@]}" | sort -u | tr '\n' ' ')" >&2
    exit 1
fi

mkdir -p build
if [[ ! -f "$dir/CMakeCache.txt" ]]; then
    gen=()
    command -v ninja >/dev/null && gen=(-G Ninja)
    cmake -S . -B "$dir" "${gen[@]}" -DCMAKE_BUILD_TYPE="$type" -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
fi
cmake --build "$dir" -j"$(nproc)"

# Link the programs (and compile_commands.json for editors) into build/; copy where links are not possible.
for f in "$dir"/*; do
    # Programs are ELF files (on NTFS every file looks executable).
    [[ -f $f ]] || continue
    [[ $(head -c4 "$f") == $'\x7fELF' || $(basename "$f") == compile_commands.json ]] || continue
    name=$(basename "$f")
    rm -f "build/$name"
    ln -s "${f#build/}" "build/$name" 2>/dev/null || cp "$f" "build/$name"
done
echo "Built in $dir"

if [[ $action == run ]]; then
    exec "$dir/pictur" "$@"
fi
