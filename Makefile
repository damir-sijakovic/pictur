# SPDX-FileCopyrightText: 2026 Damir Sijakovic
# SPDX-License-Identifier: GPL-3.0-only
#
# Builds Pictur. Each machine (and mount path) gets its own folder, build/<hostname>-<path hash>, so machines sharing
# a disk never break each other's builds. The programs are linked into build/ (build/pictur, build/gif_check, ...).
#
#   make                     Pictur and the check tools
#   make pictur              Pictur only
#   make run [ARGS="..."]    build, then start Pictur
#   make install             into ~/.local, with a menu entry
#   sudo make install        into /usr/local, for every user (run make first)
#   make uninstall           takes it out of ~/.local again (with sudo: out of /usr/local)
#   make DEBUG=1             a debug build, in a folder of its own
#   make windows             the Windows zip and installer, in dist/ (packaging/package-windows.sh)
#   make appimage            the Linux AppImage, in dist/ (packaging/package-appimage.sh)
#   make packages            both
#   make TARGET=windows pictur   only pictur.exe, cross-compiled with llvm-mingw
#
# To build from scratch, delete build/ first. CC, CXX, CFLAGS, CXXFLAGS, LDFLAGS and BUILD (the build folder) can be given
# too. New files in src/ and tools/ are found by themselves.

# Half the cores, and no more than one job per 2 GB of free memory, so the computer stays usable. make -j<N>: N jobs.
ifeq ($(MAKELEVEL)$(filter -j%,$(MAKEFLAGS)),0)
JOBS := $(shell awk -v c="$$(nproc)" 'BEGIN { m = -1 } /^MemAvailable/ { m = int($$2 / 2000000) } \
    END { j = int(c / 2); if (m >= 0 && m < j) j = m; print (j < 1 ? 1 : j) }' /proc/meminfo 2>/dev/null)
MAKEFLAGS += -j$(or $(JOBS),1)
endif

.DEFAULT_GOAL := all
.DELETE_ON_ERROR:
.SUFFIXES:
PACKAGES := windows appimage packages
.PHONY: all pictur run install uninstall FORCE $(PACKAGES)

HOST := $(shell hostname -s 2>/dev/null || hostname)
HASH := $(shell printf '%s' '$(CURDIR)' | md5sum | cut -c1-8)
BUILD ?= build/$(if $(filter windows,$(TARGET)),windows-x64,$(HOST)-$(HASH))$(if $(DEBUG),-debug)

ifeq ($(TARGET),windows)
# llvm-mingw's compiler against MSYS2's CLANG64 libraries (their .pc files' prefix is /clang64, under MSYS2_ROOT).
LLVM_MINGW ?= $(HOME)/tools/llvm-mingw
MSYS2_ROOT ?= $(HOME)/tools/msys2/root
CC := $(LLVM_MINGW)/bin/x86_64-w64-mingw32-clang
CXX := $(LLVM_MINGW)/bin/x86_64-w64-mingw32-clang++
AR := $(LLVM_MINGW)/bin/llvm-ar
WINDRES := $(LLVM_MINGW)/bin/x86_64-w64-mingw32-windres
PKG_CONFIG := env PKG_CONFIG_PATH= PKG_CONFIG_LIBDIR=$(MSYS2_ROOT)/clang64/lib/pkgconfig \
    PKG_CONFIG_SYSROOT_DIR=$(MSYS2_ROOT) pkg-config
EXE := .exe
# Windows has no OpenGL ES of its own: ANGLE (libEGL.dll, libGLESv2.dll) draws it with Direct3D.
GLES := angleproject
# One C++ runtime for Pictur and the MSYS2 DLLs: MSYS2's libc++ (its unwinder built in, which the DLLs rely on: they
# take _Unwind_Resume from libc++.dll), found before llvm-mingw's own.
SYSTEM_LDFLAGS := -L$(MSYS2_ROOT)/clang64/lib
SYSTEM_LIBS := -lkernel32 -luser32 -lgdi32 -lshell32 -lole32 -loleaut32 -luuid -lcomdlg32 -ladvapi32
# A window, no console; ws2_32 for the remote control's socket.
APP_LDFLAGS := -mwindows
APP_SYSTEM_LIBS := -lws2_32
APP_EXTRA := $(BUILD)/pictur.res.o
else
PKG_CONFIG ?= pkg-config
GLES := glesv2
SYSTEM_LIBS := -lm
endif

OPT := $(if $(DEBUG),-O0 -g,-O3 -DNDEBUG)

# --- libraries from the system ------------------------------------------------------
# zlib: Paint Shop Pro picture tubes (.tub) keep their layers deflated. libpng: iffliction's PNG writer.
DOC_PKGS := libwebp libjxl libjxl_threads libzip libpng zlib
APP_PKGS := glfw3 $(GLES)
# Not needed for the packages: they are built with libraries of their own.
ifneq ($(filter-out $(PACKAGES) uninstall,$(or $(MAKECMDGOALS),all)),)
MISSING := $(shell for p in $(DOC_PKGS) $(APP_PKGS); do $(PKG_CONFIG) --exists $$p 2>/dev/null || echo $$p; done)
ifneq ($(MISSING),)
$(error Missing libraries (pkg-config): $(MISSING). On Ubuntu or Debian: sudo apt install make g++ pkg-config \
    libglfw3-dev libgles2-mesa-dev libwebp-dev libjxl-dev libzip-dev libpng-dev zlib1g-dev)
endif
# As system headers, whose warnings are not ours.
DOC_CFLAGS := $(patsubst -I%,-isystem %,$(shell $(PKG_CONFIG) --cflags $(DOC_PKGS)))
APP_CFLAGS := $(patsubst -I%,-isystem %,$(shell $(PKG_CONFIG) --cflags $(DOC_PKGS) $(APP_PKGS)))
DOC_LIBS := $(shell $(PKG_CONFIG) --libs $(DOC_PKGS))
APP_LIBS := $(shell $(PKG_CONFIG) --libs $(DOC_PKGS) $(APP_PKGS))
endif

# --- what is compiled, and how ------------------------------------------------------
# Each group: <name>_SRC, its sources, and <name>_FLAGS, how they are compiled.
GROUPS := sqlite nanovgx pugixml rmlui quiet iff doc app tools
CXX20 := -std=gnu++20
WARN := -Wall -Wextra -Wno-unused-parameter
RMLUI := vendor/RmlUi-master

# User settings database. Single-threaded use, no loadable extensions: no pthread/dl dependencies.
sqlite_SRC := vendor/sqlite/sqlite3.c
sqlite_FLAGS := -w -DSQLITE_THREADSAFE=0 -DSQLITE_OMIT_LOAD_EXTENSION -DSQLITE_DQS=0 -DSQLITE_DEFAULT_MEMSTATUS=0

# Drawing; its fonts by the bundled stb_truetype.
nanovgx_SRC := vendor/nanovgx2/src/nanovgx.c
nanovgx_FLAGS := -w -Ivendor/nanovgx2/src

# SVG icons.
pugixml_SRC := vendor/pugixml-master/src/pugixml.cpp
pugixml_FLAGS := $(CXX20) -Ivendor/pugixml-master/src

# Layout only: fonts are measured through NanoVG, so not its FontEngineDefault. After updating RmlUi, check the
# version here, and that its CMakeLists.txt files list no other folders.
rmlui_SRC := $(wildcard $(addprefix $(RMLUI)/Source/,Core/*.cpp Core/Elements/*.cpp Core/Layout/*.cpp Debugger/*.cpp))
rmlui_FLAGS := -w -std=c++20 -DRMLUI_STATIC_LIB -DRMLUI_VERSION='"6.4-dev"' -I$(RMLUI)/Include

# The image document library (no UI), and the third-party code in it (without warnings).
doc_BASE := -Isrc -Ivendor/nanovgx2/src -isystem vendor/stb -isystem vendor/iffliction-main \
    -isystem vendor/QR-Code-generator-master/cpp $(DOC_CFLAGS)
quiet_SRC := src/doc/StbImpl.cpp vendor/QR-Code-generator-master/cpp/qrcodegen.cpp
quiet_FLAGS := $(CXX20) -w $(doc_BASE)
iff_SRC := vendor/iffliction-main/iffliction.c
iff_FLAGS := -w $(doc_BASE)
doc_SRC := $(filter-out src/app/SettingsDb.cpp $(quiet_SRC),$(wildcard src/app/*.cpp src/doc/*.cpp))
doc_FLAGS := $(CXX20) $(WARN) $(doc_BASE)

# The app.
app_SRC := src/main.cpp src/app/SettingsDb.cpp $(wildcard src/gfx/*.cpp src/ui/*.cpp) \
    $(RMLUI)/Backends/RmlUi_Platform_GLFW.cpp
app_FLAGS := $(CXX20) $(WARN) -DPICTUR_SOURCE_DIR='"$(CURDIR)"' -DRMLUI_STATIC_LIB -Isrc -I$(RMLUI)/Backends \
    -I$(RMLUI)/Include -Ivendor/nanovgx2/src -Ivendor/pugixml-master/src -isystem vendor/sqlite $(APP_CFLAGS)

# Check tools, one program per file: they run the image library, to compare it with PSP 7 and with other decoders.
tools_SRC := $(wildcard tools/*.cpp)
tools_FLAGS := $(CXX20) -Isrc -Ivendor/nanovgx2/src -isystem vendor/stb $(DOC_CFLAGS)
TOOLS := $(basename $(notdir $(tools_SRC)))

# --- rules ----------------------------------------------------------------------------
objects = $(patsubst %,$(BUILD)/obj/%.o,$($(1)_SRC))
ALL_SRC := $(foreach g,$(GROUPS),$($(g)_SRC))
VENDOR_LIB := $(BUILD)/libvendor.a
DOC_LIB := $(BUILD)/libpictur_doc.a

all: pictur $(addprefix build/,$(addsuffix $(EXE),$(TOOLS)) compile_commands.json)
pictur: build/pictur$(EXE)

$(foreach g,$(GROUPS),$(eval $(call objects,$(g)): FLAGS = $$($(g)_FLAGS)))

# Everything is compiled again when the compiler or its flags change (not at every edit of this file).
COMPILE_FLAGS := $(strip $(CC) $(CXX) $(OPT) $(CPPFLAGS) $(CFLAGS) $(CXXFLAGS) $(foreach g,$(GROUPS),$($(g)_FLAGS)))
$(BUILD)/flags.txt: FORCE
	@:$(shell mkdir -p $(@D))
	@:$(if $(subst x$(COMPILE_FLAGS)x,,x$(file <$@)x),$(file >$@,$(COMPILE_FLAGS)))

$(BUILD)/obj/%.c.o: %.c $(BUILD)/flags.txt
	@mkdir -p $(@D)
	@echo "  CC   $<"
	@$(CC) $(OPT) $(FLAGS) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/obj/%.cpp.o: %.cpp $(BUILD)/flags.txt
	@mkdir -p $(@D)
	@echo "  CXX  $<"
	@$(CXX) $(OPT) $(FLAGS) $(CPPFLAGS) $(CXXFLAGS) -MMD -MP -c $< -o $@

$(VENDOR_LIB): $(foreach g,sqlite nanovgx pugixml rmlui,$(call objects,$(g)))
$(DOC_LIB): $(foreach g,doc quiet iff,$(call objects,$(g)))
$(VENDOR_LIB) $(DOC_LIB):
	@echo "  AR   $@"
	@$(AR) rcs $@ $^

$(BUILD)/pictur$(EXE): $(call objects,app) $(APP_EXTRA) $(DOC_LIB) $(VENDOR_LIB)
	@echo "  LINK $@"
	@$(CXX) $(OPT) $(SYSTEM_LDFLAGS) $(APP_LDFLAGS) $(LDFLAGS) -o $@ $^ $(APP_LIBS) $(APP_SYSTEM_LIBS) $(SYSTEM_LIBS)

TOOL_PROGRAMS := $(addprefix $(BUILD)/,$(addsuffix $(EXE),$(TOOLS)))
$(TOOL_PROGRAMS): $(BUILD)/%$(EXE): $(BUILD)/obj/tools/%.cpp.o $(DOC_LIB) $(VENDOR_LIB)
	@echo "  LINK $@"
	@$(CXX) $(OPT) $(SYSTEM_LDFLAGS) $(LDFLAGS) -o $@ $^ $(DOC_LIBS) $(SYSTEM_LIBS)

# Windows resources: the manifest (UTF-8 paths), and the icon when package-windows.sh made one.
$(BUILD)/pictur.res.o: packaging/windows/pictur.manifest $(wildcard $(BUILD)/pictur.ico) Makefile
	@mkdir -p $(@D)
	@echo '1 24 "$(CURDIR)/packaging/windows/pictur.manifest"' > $(BUILD)/pictur.rc
	@if [ -f $(BUILD)/pictur.ico ]; then echo '1 ICON "$(abspath $(BUILD))/pictur.ico"' >> $(BUILD)/pictur.rc; fi
	@echo "  RC   $@"
	@$(WINDRES) $(BUILD)/pictur.rc -O coff -o $@

# How each file is compiled, for editors (clangd).
comma := ,
json = $(subst ",\",$(subst \,\\,$(1)))
command = $(if $(filter %.c,$(2)),$(CC),$(CXX)) $(OPT) $($(1)_FLAGS) -c $(2)
entry = {"directory": "$(CURDIR)", "file": "$(2)", "command": "$(call json,$(call command,$(1),$(2)))"}
$(BUILD)/compile_commands.json: Makefile $(ALL_SRC)
	@mkdir -p $(@D)
	$(file >$@,[)
	$(foreach g,$(GROUPS),$(foreach s,$($(g)_SRC),$(file >>$@,$(if $(filter $(firstword $(ALL_SRC)),$(s)),,$(comma))$(call entry,$(g),$(s)))))
	$(file >>$@,])
	@true

# build/<program>: a link to the last build's (a copy where links are not possible).
FORCE:
build/%: $(BUILD)/% FORCE
	@ln -sfn $(if $(filter build/%,$<),$(patsubst build/%,%,$<),$(abspath $<)) $@ 2>/dev/null || cp $< $@

run: pictur
	build/pictur$(EXE) $(ARGS)

# The scripts run make themselves, with settings of their own: not this one's.
SCRIPT := env -u MAKEFLAGS -u MFLAGS -u MAKELEVEL
windows:
	$(SCRIPT) packaging/package-windows.sh

appimage:
	$(SCRIPT) packaging/package-appimage.sh

# One after the other, not both at once.
packages:
	$(MAKE) windows
	$(MAKE) appimage

# Pictur finds its resources in ../share/pictur beside its bin folder.
# The menu entry has the icon's full path: an old icon cache cannot hide it.
# As root it installs what is already built, so the build folder gets no files of root's.
ROOT := $(filter 0,$(shell id -u))
PREFIX ?= $(if $(ROOT),/usr/local,$(HOME)/.local)
SHARE := $(DESTDIR)$(PREFIX)/share
install: $(if $(ROOT),,pictur)
	@test -x $(BUILD)/pictur || { echo "Not built yet: run make first, without sudo." >&2; exit 1; }
	install -Dm755 $(BUILD)/pictur $(DESTDIR)$(PREFIX)/bin/pictur
	mkdir -p $(SHARE)/pictur/resources/icons
	cp -r resources/. $(SHARE)/pictur/resources/
	cp -r vendor/tabler-icons-main/icons/. $(SHARE)/pictur/resources/icons/
	install -m644 LICENSE THIRD_PARTY.md $(SHARE)/pictur/
	chmod -R a+rX $(SHARE)/pictur
	install -Dm644 resources/images/icon-256.png $(SHARE)/icons/hicolor/256x256/apps/pictur.png
	mkdir -p $(SHARE)/applications
	printf '%s\n' '[Desktop Entry]' 'Type=Application' 'Name=Pictur' 'Comment=Retro image editor' \
	    'Exec=$(PREFIX)/bin/pictur %F' 'StartupWMClass=pictur' \
	    'Icon=$(PREFIX)/share/icons/hicolor/256x256/apps/pictur.png' 'Categories=Graphics;RasterGraphics;2DGraphics;' \
	    'MimeType=image/png;image/jpeg;image/bmp;image/gif;image/webp;image/jxl;image/x-tga;' \
	    > $(SHARE)/applications/pictur.desktop

# Only what install put there: anything else in share/pictur stays, and so do the user's settings.
uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/pictur $(SHARE)/applications/pictur.desktop \
	    $(SHARE)/icons/hicolor/256x256/apps/pictur.png $(SHARE)/pictur/LICENSE $(SHARE)/pictur/THIRD_PARTY.md
	rm -rf $(SHARE)/pictur/resources
	@if [ -d $(SHARE)/pictur ]; then rmdir --ignore-fail-on-non-empty $(SHARE)/pictur; fi

-include $(patsubst %,$(BUILD)/obj/%.d,$(ALL_SRC))
