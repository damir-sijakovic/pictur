#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Damir Sijakovic
# SPDX-License-Identifier: GPL-3.0-only
#
# Builds both release packages in one go: the Windows build (dist/Pictur-windows-x64.zip and, with NSIS,
# dist/Pictur-Setup-x64.exe) and the Linux AppImage (dist/Pictur-x86_64.AppImage). Each script's needs are listed at
# its top (package-windows.sh, package-appimage.sh).
#
#   ./create_winexe_appimage.sh          build both
#   ./create_winexe_appimage.sh clean    start the Windows build folder afresh first
set -uo pipefail

cd "$(dirname "$(readlink -f "$0")")"

status=0
echo "== Windows =="
if ! ./package-windows.sh "$@"; then
    echo "Windows package failed." >&2
    status=1
fi
echo
echo "== AppImage =="
if ! ./package-appimage.sh; then
    echo "AppImage failed." >&2
    status=1
fi

echo
echo "== Made =="
for f in dist/Pictur-Setup-x64.exe dist/Pictur-windows-x64.zip dist/Pictur-x86_64.AppImage; do
    if [[ -e $f ]]; then
        printf '%-32s %6s  %s\n' "$f" "$(du -h "$f" | cut -f1)" "$(date -r "$f" '+%Y-%m-%d %H:%M')"
    else
        printf '%-32s missing\n' "$f"
    fi
done
exit $status
