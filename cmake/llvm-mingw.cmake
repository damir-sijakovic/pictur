# SPDX-FileCopyrightText: 2026 Damir Sijakovic
# SPDX-License-Identifier: GPL-3.0-only
#
# Cross-compiling Pictur for 64-bit Windows from Linux with llvm-mingw, against MSYS2's CLANG64 libraries
# (see package-windows.sh). LLVM_MINGW and MSYS2_ROOT default to ~/tools/llvm-mingw and ~/tools/msys2/root.
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)

if(DEFINED ENV{LLVM_MINGW})
    set(LLVM_MINGW $ENV{LLVM_MINGW})
else()
    set(LLVM_MINGW $ENV{HOME}/tools/llvm-mingw)
endif()
if(DEFINED ENV{MSYS2_ROOT})
    set(MSYS2_ROOT $ENV{MSYS2_ROOT})
else()
    set(MSYS2_ROOT $ENV{HOME}/tools/msys2/root)
endif()

set(CMAKE_C_COMPILER ${LLVM_MINGW}/bin/x86_64-w64-mingw32-clang)
set(CMAKE_CXX_COMPILER ${LLVM_MINGW}/bin/x86_64-w64-mingw32-clang++)
set(CMAKE_RC_COMPILER ${LLVM_MINGW}/bin/x86_64-w64-mingw32-windres)

# Libraries and headers from the MSYS2 packages only; programs from the build machine.
set(CMAKE_FIND_ROOT_PATH ${MSYS2_ROOT}/clang64 ${LLVM_MINGW}/x86_64-w64-mingw32)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

# One C++ runtime for Pictur and the MSYS2 DLLs: link against MSYS2's libc++ (its unwinder built in, which the DLLs
# rely on: they take _Unwind_Resume from libc++.dll), found before llvm-mingw's own.
set(CMAKE_EXE_LINKER_FLAGS_INIT "-L${MSYS2_ROOT}/clang64/lib")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "-L${MSYS2_ROOT}/clang64/lib")

# pkg-config reads the packages' .pc files (their prefix is /clang64, under MSYS2_ROOT).
set(ENV{PKG_CONFIG_LIBDIR} ${MSYS2_ROOT}/clang64/lib/pkgconfig)
set(ENV{PKG_CONFIG_SYSROOT_DIR} ${MSYS2_ROOT})
set(ENV{PKG_CONFIG_PATH} "")
