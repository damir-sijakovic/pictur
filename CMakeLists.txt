# SPDX-FileCopyrightText: 2026 Damir Sijakovic
# SPDX-License-Identifier: GPL-3.0-only
#
cmake_minimum_required(VERSION 3.20)
project(pictur LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

find_package(PkgConfig REQUIRED)
pkg_check_modules(GLFW REQUIRED IMPORTED_TARGET glfw3)
if(WIN32)
    # Windows has no OpenGL ES of its own: ANGLE (libEGL.dll, libGLESv2.dll) draws it with Direct3D.
    pkg_check_modules(GLES REQUIRED IMPORTED_TARGET angleproject)
else()
    pkg_check_modules(GLES REQUIRED IMPORTED_TARGET glesv2)
endif()

# --- vendor: nanovgx2 ---------------------------------------------------------
set(NANOVGX_BUILD_EXAMPLE OFF CACHE BOOL "" FORCE)
set(NANOVGX_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(NANOVGX_FREETYPE OFF CACHE BOOL "" FORCE)
add_subdirectory(vendor/nanovgx2 EXCLUDE_FROM_ALL)

# --- vendor: RmlUi (layout only, fonts are measured through NanoVG) ------------
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(RMLUI_SAMPLES OFF CACHE BOOL "" FORCE)
set(RMLUI_FONT_ENGINE "none" CACHE STRING "" FORCE)
set(RMLUI_PRECOMPILED_HEADERS OFF CACHE BOOL "" FORCE)
add_subdirectory(vendor/RmlUi-master EXCLUDE_FROM_ALL)

# --- vendor: pugixml (SVG icons) ------------------------------------------------
add_subdirectory(vendor/pugixml-master EXCLUDE_FROM_ALL)

# --- vendor: SQLite (user settings database) ------------------------------------
add_library(sqlite3 STATIC vendor/sqlite/sqlite3.c)
target_include_directories(sqlite3 SYSTEM PUBLIC vendor/sqlite)
# Single-threaded use, no loadable extensions: no pthread/dl dependencies.
target_compile_definitions(sqlite3 PRIVATE SQLITE_THREADSAFE=0 SQLITE_OMIT_LOAD_EXTENSION SQLITE_DQS=0 SQLITE_DEFAULT_MEMSTATUS=0)
target_compile_options(sqlite3 PRIVATE -w)

# --- image document library (no UI) ----------------------------------------------
add_library(pictur_doc STATIC
    src/app/Config.cpp
    src/app/Json.cpp
    src/app/McpBridge.cpp
    src/app/Platform.cpp
    src/app/Remote.cpp
    src/doc/Blend.cpp
    src/doc/Channels.cpp
    src/doc/Document.cpp
    src/doc/Deform.cpp
    src/doc/Gradient.cpp
    src/doc/ImageFile.cpp
    src/doc/Paint.cpp
    src/doc/Pattern.cpp
    src/doc/Retouch.cpp
    src/doc/Texture.cpp
    src/doc/Tube.cpp
    src/doc/Transform.cpp
    src/doc/Adjust.cpp
    src/doc/Palette.cpp
    src/doc/GifAnimation.cpp
    src/doc/Plaid.cpp
    src/doc/QrCode.cpp
    vendor/QR-Code-generator-master/cpp/qrcodegen.cpp
    src/doc/Filter.cpp
    src/doc/Artistic.cpp
    src/doc/Illumination.cpp
    src/doc/Reflection.cpp
    src/doc/TextureEffects.cpp
    src/doc/PhotoFix.cpp
    src/doc/Inpaint.cpp
    src/doc/ArtBrush.cpp
    src/doc/InkBrush.cpp
    src/doc/OilPaint.cpp
    src/doc/EdgeEffects.cpp
    src/doc/Extrude.cpp
    src/doc/BevelAdvanced.cpp
    src/doc/GradientGlow.cpp
    src/doc/Glass.cpp
    src/doc/PerspectiveShadow.cpp
    src/doc/Smoke.cpp
    src/doc/Clouds.cpp
    src/doc/Landscape.cpp
    src/doc/Wood.cpp
    src/doc/Skin.cpp
    src/doc/Model3D.cpp
    src/doc/Selection.cpp
    src/doc/EditOps.cpp
    src/doc/StbImpl.cpp
    src/doc/PicturFile.cpp
    src/doc/JxlFile.cpp
    vendor/iffliction-main/iffliction.c
)
target_include_directories(pictur_doc PUBLIC src)
target_include_directories(pictur_doc SYSTEM PRIVATE vendor/stb)
pkg_check_modules(WEBP REQUIRED IMPORTED_TARGET libwebp)
pkg_check_modules(JXL REQUIRED IMPORTED_TARGET libjxl libjxl_threads)
pkg_check_modules(LIBZIP REQUIRED IMPORTED_TARGET libzip)
# Amiga IFF images and .info icons (vendor/iffliction-main; libpng for its PNG writer).
pkg_check_modules(PNG REQUIRED IMPORTED_TARGET libpng)
# Paint Shop Pro picture tubes (.tub) keep their layers deflated.
pkg_check_modules(ZLIB REQUIRED IMPORTED_TARGET zlib)
target_include_directories(pictur_doc SYSTEM PRIVATE vendor/iffliction-main)
# QR codes (Effects > QR Code): Project Nayuki's QR Code generator library, MIT licence.
target_include_directories(pictur_doc SYSTEM PRIVATE vendor/QR-Code-generator-master/cpp)
set_source_files_properties(vendor/QR-Code-generator-master/cpp/qrcodegen.cpp PROPERTIES COMPILE_OPTIONS -w)
set_source_files_properties(vendor/iffliction-main/iffliction.c PROPERTIES COMPILE_OPTIONS -w)
target_link_libraries(pictur_doc PUBLIC nanovgx2 PkgConfig::WEBP PkgConfig::JXL PkgConfig::LIBZIP PkgConfig::PNG PkgConfig::ZLIB)
target_compile_options(pictur_doc PRIVATE -Wall -Wextra -Wno-unused-parameter)
set_source_files_properties(src/doc/StbImpl.cpp PROPERTIES COMPILE_OPTIONS -w)

# Prints brush tips as numbers, to compare with measurements of PSP 7.
add_executable(brush_tip_dump tools/brush_tip_dump.cpp)
target_link_libraries(brush_tip_dump PRIVATE pictur_doc)
# Applies Retouch dabs to an image, to compare with PSP 7 screenshots.
add_executable(retouch_check tools/retouch_check.cpp)
target_link_libraries(retouch_check PRIVATE pictur_doc)
target_include_directories(retouch_check SYSTEM PRIVATE vendor/stb)
# Paints textured strokes, to compare with PSP 7 screenshots.
add_executable(texture_check tools/texture_check.cpp)
target_link_libraries(texture_check PRIVATE pictur_doc)
target_include_directories(texture_check SYSTEM PRIVATE vendor/stb)
# Applies Deform warps to an image, to compare with PSP 7 screenshots.
add_executable(deform_check tools/deform_check.cpp)
target_link_libraries(deform_check PRIVATE pictur_doc)
target_include_directories(deform_check SYSTEM PRIVATE vendor/stb)
# Resizes and rotates images as the Image menu does, to compare with PSP 7.
add_executable(transform_check tools/transform_check.cpp)
target_link_libraries(transform_check PRIVATE pictur_doc)
target_include_directories(transform_check SYSTEM PRIVATE vendor/stb)
# Renders gradient fills, to compare with PSP 7 screenshots.
add_executable(gradient_check tools/gradient_check.cpp)
target_link_libraries(gradient_check PRIVATE pictur_doc)
target_include_directories(gradient_check SYSTEM PRIVATE vendor/stb)
# Saves and opens a .pictur file with every layer type, and times the JPEG XL efforts.
add_executable(pictur_file_check tools/pictur_file_check.cpp)
target_link_libraries(pictur_file_check PRIVATE pictur_doc)

# Writes animated GIFs with File > Export > GIF Animation's encoder, to check them with other decoders.
add_executable(gif_check tools/gif_check.cpp)
target_link_libraries(gif_check PRIVATE pictur_doc)

# --- app ------------------------------------------------------------------------
add_executable(pictur
    src/main.cpp
    src/app/SettingsDb.cpp
    src/gfx/NvgFontEngine.cpp
    src/gfx/NvgRenderer.cpp
    src/gfx/SvgIcons.cpp
    src/gfx/Painters.cpp
    src/ui/App.cpp
    src/ui/MenuController.cpp
    src/ui/WindowManager.cpp
    src/ui/ToolOptions.cpp
    src/ui/CanvasController.cpp
    src/ui/SkinTool.cpp
    src/ui/ModelDialog.cpp
    src/ui/GifDialog.cpp
    src/ui/FileDialog.cpp
    src/ui/GradientEditor.cpp
    src/ui/LayerPalette.cpp
    src/ui/ColorDialog.cpp
    src/ui/StylePalette.cpp
    src/ui/VectorDialog.cpp
    src/ui/TextDialog.cpp
    src/ui/ImageDialogs.cpp
    src/ui/AdjustDialogs.cpp
    src/ui/PaletteDialogs.cpp
    src/ui/SwatchPalette.cpp
    src/ui/HistogramPalette.cpp
    src/ui/ColorSchemeDialog.cpp
    src/ui/RemoteControl.cpp
    src/gfx/HtmlLayer.cpp
    src/gfx/ModelRenderer.cpp
    src/gfx/SvgDraw.cpp
    src/gfx/Syntax.cpp
    src/gfx/Scheme.cpp
    src/gfx/SvgTree.cpp
    src/gfx/LineStyles.cpp
    src/gfx/GpuEffects.cpp
    src/gfx/GpuOilPaint.cpp
    src/gfx/FontLibrary.cpp
    src/gfx/ShapeLibrary.cpp
    vendor/RmlUi-master/Backends/RmlUi_Platform_GLFW.cpp
)
target_include_directories(pictur PRIVATE src vendor/RmlUi-master/Backends)
target_compile_definitions(pictur PRIVATE
    PICTUR_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_options(pictur PRIVATE -Wall -Wextra -Wno-unused-parameter)
target_link_libraries(pictur PRIVATE RmlUi::RmlUi nanovgx2 pugixml::pugixml sqlite3 pictur_doc PkgConfig::GLFW PkgConfig::GLES)
if(WIN32)
    # A window, no console; the program icon when package-windows.sh made one (pictur.ico in the build folder).
    set_target_properties(pictur PROPERTIES WIN32_EXECUTABLE TRUE)
    target_link_libraries(pictur PRIVATE ws2_32) # the remote control's socket
    # Resources: the manifest (UTF-8 paths, see packaging/windows/pictur.manifest), and the icon when there is one.
    set(rc "1 24 \"${CMAKE_CURRENT_SOURCE_DIR}/packaging/windows/pictur.manifest\"\n")
    if(EXISTS ${CMAKE_BINARY_DIR}/pictur.ico)
        string(APPEND rc "1 ICON \"${CMAKE_BINARY_DIR}/pictur.ico\"\n")
    endif()
    file(WRITE ${CMAKE_BINARY_DIR}/pictur.rc "${rc}")
    target_sources(pictur PRIVATE ${CMAKE_BINARY_DIR}/pictur.rc)
endif()
