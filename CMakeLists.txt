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
pkg_check_modules(GLES REQUIRED IMPORTED_TARGET glesv2)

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

# --- app ------------------------------------------------------------------------
add_executable(pictur
    src/main.cpp
    src/app/Config.cpp
    src/app/SettingsDb.cpp
    src/doc/Blend.cpp
    src/doc/Document.cpp
    src/doc/Paint.cpp
    src/doc/Selection.cpp
    src/doc/EditOps.cpp
    src/doc/StbImpl.cpp
    src/gfx/NvgFontEngine.cpp
    src/gfx/NvgRenderer.cpp
    src/gfx/SvgIcons.cpp
    src/gfx/Painters.cpp
    src/ui/App.cpp
    src/ui/MenuController.cpp
    src/ui/WindowManager.cpp
    src/ui/ToolOptions.cpp
    src/ui/CanvasController.cpp
    src/ui/FileDialog.cpp
    src/ui/LayerPalette.cpp
    src/ui/ColorDialog.cpp
    vendor/RmlUi-master/Backends/RmlUi_Platform_GLFW.cpp
)
target_include_directories(pictur PRIVATE src vendor/RmlUi-master/Backends)
target_include_directories(pictur SYSTEM PRIVATE vendor/stb)
set_source_files_properties(src/doc/StbImpl.cpp PROPERTIES COMPILE_OPTIONS -w)
target_compile_definitions(pictur PRIVATE
    PICTUR_RESOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/resources"
    PICTUR_ICON_DIR="${CMAKE_CURRENT_SOURCE_DIR}/vendor/tabler-icons-main/icons")
target_compile_options(pictur PRIVATE -Wall -Wextra -Wno-unused-parameter)
target_link_libraries(pictur PRIVATE RmlUi::RmlUi nanovgx2 pugixml::pugixml sqlite3 PkgConfig::GLFW PkgConfig::GLES)
