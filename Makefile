# ------------------------------------------------------ #
# Makefile for the "Makroncast Quake 2 Client"           #
# ------------------------------------------------------ #

ifeq ($(wildcard config.mk),)
$(info config.mk not found, using config.mk.example defaults - copy it to config.mk to customize)
include config.mk.example
else
include config.mk
endif

# Safety net: wrapping third-party malloc/free through ramcast is the
# documented default (AGENTS.md, config.mk.example). Never let a local
# config.mk without the flag silently disable it: unwrapped third-party
# allocations (e.g. libdreamroq decode frames) bypass the managed heap
# accounting and the cinema arena, failing on fragmented heaps.
WITH_RAMCAST_WRAP ?= yes

# ------------------------------------------------------ #
# Toolchain & sources                                     #
# ------------------------------------------------------ #
TARGET := makroncast

ifdef KOS_BASE
  include $(KOS_BASE)/Makefile.rules
endif

ifdef VERBOSE
  Q :=
else
  Q := @
endif

include objs_common.mk
include objs_$(PLATFORM).mk

BUILD_DIR := build

# Common to all translation units
BASE_CFLAGS := -Wall -fno-strict-aliasing -fwrapv \
               -fdiagnostics-color=always -fcommon -DIOAPI_NO_64

# Optional MCMD2 compressed alias-model support (default off, opt-in
# make MCMD2=1 / MCMD2=yes / ./mkdc ... --mcmd2). Same binary name either way;
# the cflags stamp forces a full recompile when toggling, like EDITOR=1.
MCMD2 ?= no

# Release codegen tuning (see sh4zam docs: LTO allows cross-TU inlining of
# MSG_Write*/collision helpers; per-TU -O3 keeps hot server paths aggressive
# without inflating the whole binary). Both can be disabled in config.mk.
WITH_LTO ?= yes
WITH_HOT_O3 ?= yes
ifneq ($(filter 1 yes,$(MCMD2)),)
  BASE_CFLAGS += -DWITH_MCMD2
  MCMD2_OBJS_ := $(MAKRONCAST_SRC)/backends/video/models/mcmd2.o
else
  MCMD2_OBJS_ :=
endif

# Address Sanitizer (use: make pc ASAN=1)

ifeq ($(ASAN),1)
  SAN_FLAGS := -fsanitize=address -fno-omit-frame-pointer
  SAN_LDFLAGS := -fsanitize=address
endif

# ------------------------------------------------------ #
# Build mode                                              #
# ------------------------------------------------------ #
LTO_LDFLAGS :=
ifeq ($(MODE), debug)
  MODE_CFLAGS := -DDC_DEBUG -DDEBUG_BUILD -g -DENABLE_METRICS=1
else
  MODE := release
  MODE_CFLAGS := -O2 -DNDEBUG   # ENABLE_METRICS stays 0 (default in metrics.h)
  ifneq ($(filter 1 yes,$(WITH_LTO)),)
    MODE_CFLAGS += -flto -fipa-pta
    # Link with -flto=auto so GCC parallelizes the LTRANS jobs (jobserver /
    # nproc) instead of falling back to serial compilation.
    LTO_LDFLAGS := -flto=auto -fipa-pta -fno-strict-aliasing
  endif
endif

# ------------------------------------------------------ #
# Platform (PC / Dreamcast)                               #
# ------------------------------------------------------ #
ifeq ($(PLATFORM), pc)
  PLATFORM_PC := 1
  CC            := gcc
  # SND_BACKEND is a Dreamcast switch (config.mk.example defaults to aica).
  # On PC the desktop OpenAL backend is the only sound option, so map a
  # config-file aica to aldc; an explicit `make pc SND_BACKEND=aica` on the
  # command line still hits the Dreamcast-only error below.
  ifeq ($(SND_BACKEND),aica)
    SND_BACKEND := aldc
  endif
  # PLATFORM_LINUX is kept for external headers/compat; source code checks PLATFORM_PC.
  PLAT_CFLAGS   := -DPLATFORM_PC -DPLATFORM_LINUX -DPC_RAM_MB=$(PC_RAM_MB)
  PLAT_CFLAGS   += -DCFGDIRNAME=\"makroncast\" -DCFGDIRNAME_SHORT=\"makroncast\"
  PLAT_CFLAGS   += -DYQ2OSTYPE=\"Linux\"
  # unzip/miniz (PK3/ZIP, PC-only) built without legacy ZipCrypto.
  PLAT_CFLAGS   += -DNOUNCRYPT
  PLAT_LDFLAGS  := -Wl,--allow-multiple-definition

ifeq ($(PC_ARCH), 32)
  PLAT_CFLAGS   += -m32 -DYQ2ARCH=\"i386\"
  PLAT_LDFLAGS  += -m32
  PLAT_RAMCAST  := -lramcast_pc32
  PLAT_RAMCAST_WRAP := -lramcast_wrap_pc32
  ifeq ($(WITH_RAMCAST_DEBUG), yes)
    PLAT_RAMCAST_DEBUG := -Wl,--whole-archive -lramcast_debug_pc32 -Wl,--no-whole-archive
  endif
  include $(KOSAIO_MK)/sdl2-std32.mk
  SDL2_CFLAGS   := $(SDL2_STD32_CFLAGS)
  SDL2_LDFLAGS  := $(SDL2_STD32_LDFLAGS)
  TARGET_PREFIX = $(TARGET)_pc32
else
  PLAT_CFLAGS   += -DYQ2ARCH=\"x86_64\"
  PLAT_RAMCAST  := -lramcast_pc
  PLAT_RAMCAST_WRAP := -lramcast_wrap_pc
  ifeq ($(WITH_RAMCAST_DEBUG), yes)
    PLAT_RAMCAST_DEBUG := -Wl,--whole-archive -lramcast_debug_pc -Wl,--no-whole-archive
  endif
  # 64-bit (native PC): SDL2 from kosaio .mk system.
  include $(KOSAIO_MK)/sdl2-std.mk
  SDL2_CFLAGS   := $(SDL2_STD_CFLAGS)
  SDL2_LDFLAGS  := $(SDL2_STD_LDFLAGS)
  TARGET_PREFIX = $(TARGET)_pc64
endif

  PLAT_INC      := $(SDL2_CFLAGS)
  PLAT_LIBS     := $(SDL2_LDFLAGS) \
                   $(PLAT_RAMCAST_DEBUG) \
                   $(PLAT_RAMCAST_WRAP) \
                   $(PLAT_RAMCAST) \
                   $(WRAP_LDFLAGS) -lz -lGL
  RENDER_LIBS   :=
  # Same archive-tracking as the DC branch (installed ramcast only;
  # system libs like SDL2/OpenAL are the distro's business).
  # realpath drops anything that doesn't resolve (see DC branch).
  LINK_PREREQS := $(realpath $(wildcard /usr/local/lib/libramcast*.a))
else
  PLATFORM_DC := 1

  # Compiler for DC is KOS

  # Input/video backend: native Maple (default) or SDL2-DC (fallback).
  # Route B: default no; local config.mk files without the flag fall into
  # the Maple branch and the link breaks on purpose until F1 (this
  # breakage is the test proving the flag governs). WITH_SDL2=yes builds
  # exactly like before the flag existed.
  WITH_SDL2 ?= no
  # Sound backend: native KOS AICA (aica, default, Dreamcast only:
  # aica/aica_dc.o instead of AL/, no -lAL/-lpthread), ALDC wrapper
  # (aldc, fallback) or silent (off). Orthogonal to BUILD_TYPE (renderer).
  SND_BACKEND ?= aica
  ifeq ($(filter off aldc aica,$(SND_BACKEND)),)
    $(error SND_BACKEND must be off, aldc or aica (got '$(SND_BACKEND)'))
  endif
  # Raw KOS heap headroom above the ramcast pool (KB, from config.mk).
  # Backward compat: old configs used KOS_HEADROOM_MB.
  ifdef KOS_HEADROOM_MB
    ifeq ($(origin KOS_HEADROOM_KB),undefined)
      KOS_HEADROOM_KB := $(shell expr $(KOS_HEADROOM_MB) \* 1024)
    endif
  endif
  KOS_HEADROOM_KB ?= 4096

  # PLATFORM_DREAMCAST is kept for external headers/compat (ramcast); source checks PLATFORM_DC.
  PLAT_CFLAGS   := -DPLATFORM_DC -DPLATFORM_DREAMCAST
  PLAT_CFLAGS   += -DKOS_HEADROOM_KB=$(KOS_HEADROOM_KB)
  PLAT_LDFLAGS  := -Wl,--allow-multiple-definition
  # Loose-SD directory index: intercept libkosfat's path lookup (fs_dc.c).
  PLAT_LDFLAGS  += -Wl,--wrap=fat_find_dentry
  # kos-ports archives (zlib, sh4zam fallback) live in $(KOS_PORTS)/lib,
  # which KOS_LDFLAGS does not search (only kos/lib, addons/lib, sysroot).
  # LINK_PREREQS below already watches that dir; without this -L the link
  # dies with "cannot find -lz".
  PLAT_LDFLAGS  += $(if $(KOS_PORTS),-L$(KOS_PORTS)/lib)

  ifeq ($(WITH_RAMCAST_DEBUG), yes)
    PLAT_RAMCAST_DEBUG := -Wl,--whole-archive -lramcast_debug_dc -Wl,--no-whole-archive
  endif

ifeq ($(WITH_SDL2),yes)
  PLAT_CFLAGS   += -DUSE_SDL2

  # SDL2 for KOS from kosaio .mk system.
  include $(KOSAIO_MK)/sdl2-dc.mk
  SDL2_CFLAGS   := $(SDL2_DC_CFLAGS)
  SDL2_LDFLAGS  := $(SDL2_DC_LDFLAGS)

  PLAT_INC      := $(SDL2_CFLAGS)
  PLAT_LIBS     := $(SDL2_LDFLAGS) \
                   $(PLAT_RAMCAST_DEBUG) \
                   -lramcast_wrap_dc -lramcast_dc -lsh4zam -ldreamroq -lkosfat -lppp \
                   $(WRAP_LDFLAGS) -lz
else
  PLAT_INC      :=
  PLAT_LIBS     := $(PLAT_RAMCAST_DEBUG) \
                   -lramcast_wrap_dc -lramcast_dc -lsh4zam -ldreamroq -lkosfat -lppp \
                   $(WRAP_LDFLAGS) -lz
endif

  TARGET_PREFIX := $(TARGET)_dc
  RENDER_LIBS   :=

  # Static-archive link prerequisites. make tracks game objects and flag
  # changes (cflags.stamp) but NOT the archives it links against: rebuilding
  # KOS/kos-ports/ramcast and then the game silently kept the old archive
  # bytes with zero warning (found during the Dec-2026 KOS PVR bisection:
  # two KOS reverts never reached any test binary). Listing the archives
  # as link prerequisites forces a relink whenever any of them is newer
  # than the .elf. Relink is seconds; over-triggering is harmless.
  # Wildcard: survives KOS addon churn, and missing dirs/vars expand to
  # nothing (never an error on hosts without the toolchain layout).
  # realpath: drops dangling symlinks (e.g. kos-ports' unbuilt libGLU.a),
  # which wildcard matches but make cannot stat -- without the filter the
  # build dies with "No rule to make target".
  LINK_PREREQS := $(realpath $(wildcard $(KOS_BASE)/lib/dreamcast/*.a \
                                         $(KOS_BASE)/addons/lib/dreamcast/*.a \
                                         $(KOS_PORTS)/lib/*.a \
                                         $(KOS_SYSROOT)/lib/*.a))
endif

# ------------------------------------------------------ #
# Serial debug output (Dreamcast SCIF/dbgio)              #
# ------------------------------------------------------ #
# Opt-in via config.mk WITH_SERIAL. Forces the dbgio backend to SCIF
# (outside dcload-ip) and gates OS_DebugPrintf plus the early boot
# breadcrumbs. The in-game console (Com_Printf) is unaffected.
# WITH_SERIAL=no (default) is safe for DreamShell / SD-adapter boots;
# use yes for Flycast terminal / dcload-serial.
ifeq ($(WITH_SERIAL), yes)
  BASE_CFLAGS += -DWITH_SERIAL
endif

# ------------------------------------------------------ #
# Sound (single switch: SND_BACKEND=off|aldc|aica)            #
# ------------------------------------------------------ #
# Pure-clean goals don't compile: skip validation so `make cleanall'
# works with any config.mk combo (mkdc clean runs bare `make cleanall').
_CLEAN_GOALS := $(strip $(if $(MAKECMDGOALS),$(filter-out clean cleanall clean-pc32 clean-pc64 clean-dc config,$(MAKECMDGOALS)),build))
# Binary/object suffix: aldc keeps the legacy suffix-less names; aica/off
# carry a suffix so all variants (binaries AND object dirs) coexist.
# (Rule mirrored in stuff/tools/python/lib/naming.py; keep both in sync.)
SND_SUFFIX := $(if $(filter aica,$(SND_BACKEND)),_aica,$(if $(filter off,$(SND_BACKEND)),_off))
ifeq ($(SND_BACKEND),aica)
  ifneq ($(PLATFORM_DC), 1)
    ifneq ($(_CLEAN_GOALS),)
      $(error SND_BACKEND=aica is Dreamcast-only)
    endif
  endif
endif
ifeq ($(SND_BACKEND),off)
  # Silent build: null backends, no sound defines or libs.
else
  BASE_CFLAGS += -DUSE_OPENAL
  ifeq ($(PLATFORM_PC), 1)
    BASE_CFLAGS += -DDEFAULT_OPENAL_DRIVER='"libopenal.so.1"' -DNO_ALEXT
    # Desktop OpenAL linked from the system (dlopen at runtime); silent
    # builds (off) skip it so `off` really means no sound dependency.
    PLAT_LIBS += -lopenal
  endif
  ifeq ($(PLATFORM_DC), 1)
    ifeq ($(SND_BACKEND),aica)
      # Native AICA: same hardware-mixer engine path (USE_OPENAL stays, so
      # sound.c keeps calling AL_*), implemented by aica/ with KOS snd_sfx_*.
      # No ALDC, no libAL, no pthread device thread.
      BASE_CFLAGS += -DUSE_AICA
    else
      BASE_CFLAGS += -DDEFAULT_OPENAL_DRIVER='"libopenal.so"'
      PLAT_LIBS   += -lAL -lpthread
    endif
  endif
endif

# HTTP downloads via libcurl (PC only)
ifeq ($(USE_CURL), yes)
  ifeq ($(PLATFORM_PC), 1)
    BASE_CFLAGS += -DUSE_CURL
    PLAT_LIBS += -lcurl
  endif
endif

# RoQ cinematics on PC decode through the libdreamroq core (pull API,
# see cin/roq_pc.c). objs_pc.mk compiles the core object straight
# from the sibling checkout (DREAMROQ_DIR), so no installed archive
# has to match PC_ARCH; only its headers need a path here.
ifeq ($(USE_ROQ), yes)
  ifeq ($(PLATFORM_PC), 1)
    PLAT_INC += -I$(DREAMROQ_DIR)/include
  endif
endif

# Classic savegames (original PC system). VMU-only by default (no):
# opt in per build with USE_CLASSIC_SAVES=yes (./mkdc pc/dc/build
# --with-q2save) or per config file. The whole sv_save.c classic block
# plus the transition dumps and the CheckForSavegame legacy branch
# compile out when off. Unset (older config.mk) defaults to no.
USE_CLASSIC_SAVES ?= no
ifeq ($(USE_CLASSIC_SAVES),yes)
  BASE_CFLAGS += -DUSE_CLASSIC_SAVES
endif

# ------------------------------------------------------ #
# Renderer / BUILD_TYPE                                   #
# ------------------------------------------------------ #
ifeq ($(BUILD_TYPE), gl)
  RENDER_CFLAGS := -DRENDERER_GL
  OBJS_LIST     := $(CORE_OBJS_LIST) $(MCMD2_OBJS_) $(GL_OBJS_)
  # DC GLdc renombrado a gldc para distinguirlo del GL de escritorio (PC).
  TARGET_NAME   := $(if $(PLATFORM_DC),$(TARGET_PREFIX)_gldc$(SND_SUFFIX)_$(MODE),$(TARGET_PREFIX)_gl_$(MODE))
  ifeq ($(PLATFORM_DC), 1)
    RENDER_CFLAGS += -DDC_GLDC
    ifneq ($(WITH_SDL2),yes)
      # Without SDL2-DC, link GLdc directly: the SDL branch got it from
      # SDL2_DC_LDFLAGS (-lGL). GLdc only; PVR uses pvr_glstub.c.
      RENDER_LIBS += -lGL
    endif
  endif
else ifeq ($(BUILD_TYPE), pvr)
  RENDER_CFLAGS := -DRENDERER_PVR
  OBJS_LIST     := $(CORE_OBJS_LIST) $(MCMD2_OBJS_) $(PVR_OBJS_)
  TARGET_NAME   := $(TARGET_PREFIX)_pvr$(SND_SUFFIX)_$(MODE)
  # The native PVR renderer does NOT link GLdc. SDL2-DC adds -lGL to PLAT_LIBS.
  PLAT_LIBS     := $(filter-out -lGL,$(PLAT_LIBS))
endif

# ------------------------------------------------------ #
# Flare editor (PC only, make EDITOR=1 -> -DFLARE_EDITOR)    #
# ------------------------------------------------------ #
# src/editor/ links into the PC binary: JSON-first flare loading
# plus the flare_* console commands. Same target name (the editor
# IS the PC binary when requested); the cflags stamp forces a full
# recompile when toggling. DC rejects EDITOR=1 outright.
ifeq ($(EDITOR),1)
  ifneq ($(PLATFORM_PC),1)
    $(error EDITOR=1 is PC-only)
  endif
  # Only the GL build links the editor (the outer dispatcher target
  # re-invokes with BUILD_TYPE=gl; empty BUILD_TYPE just dispatches).
  ifeq ($(BUILD_TYPE),gl)
    BASE_CFLAGS += -DFLARE_EDITOR
    OBJS_LIST += $(EDITOR_OBJS_)
  endif
endif

# ------------------------------------------------------ #
# Final flag assembly                                     #
# ------------------------------------------------------ #
# Compile:
#   $(KOS_CFLAGS)     KOS toolchain (arch, cpu, optimisation, -D, -I)
#   $(FINAL_CFLAGS)   = $(BASE_CFLAGS)       (warnings, language)
#                      + $(MODE_CFLAGS)      (-g / -O2)
#                      + $(PLAT_CFLAGS)      (-DPLATFORM_DC / -DPLATFORM_PC)
#                      + $(RENDER_CFLAGS)    (-DRENDERER_GL / -DRENDERER_PVR)
#   $(FINAL_INC)      project include paths (PLAT_INC)
#   $(KOS_INC_PATHS)  KOS include paths (after project -Is to prevent shadowing)
#
# Link:
#   $(FINAL_LDFLAGS)  = $(PLAT_LDFLAGS) + $(KOS_LDFLAGS)
#   $(FINAL_LIBS)     = $(RENDER_LIBS) + $(PLAT_LIBS) + $(KOS_LIBS)
#
FINAL_CFLAGS  = $(BASE_CFLAGS) $(MODE_CFLAGS) $(PLAT_CFLAGS) $(RENDER_CFLAGS) $(SAN_FLAGS)
FINAL_INC     = $(PLAT_INC)
FINAL_LIBS    = $(RENDER_LIBS) \
                $(PLAT_LIBS) \
                $(if $(PLATFORM_PC),,$(KOS_LIBS))
FINAL_LDFLAGS = $(PLAT_LDFLAGS) $(if $(PLATFORM_PC),,$(KOS_LDFLAGS)) $(SAN_LDFLAGS) $(LTO_LDFLAGS)

# Use recursive assignment (=) instead of immediate (:=) so that
# command-line overrides like `make PC_ARCH=32` take effect. With := these
# would be frozen at parse time.
# DC objects live in dc/ (Maple default) or dc-sdl2/ (WITH_SDL2=yes): the
# object SET differs per branch, so sharing one dir let make consider a
# stale .elf up to date and skip the relink when switching branches.
# The sound backend also gets its own dir (SND_SUFFIX): off/aica/aldc
# objects and cflags differ, so sharing one dir forced a full recompile
# on every switch and left stale backend objects behind.
OBJ_PLAT   = $(if $(PLATFORM_PC),$(if $(filter 32,$(PC_ARCH)),pc32,pc64),dc$(if $(filter yes,$(WITH_SDL2)),-sdl2,))
OBJ_DIR    = $(BUILD_DIR)/$(OBJ_PLAT)/$(MODE)/$(BUILD_TYPE)$(SND_SUFFIX)
LOCAL_OBJS = $(patsubst %,$(OBJ_DIR)/%,$(OBJS_LIST))

# Hot server/collision/message TUs get -O3 in release; the rest stays -O2
# (global -O3 bloats the DC binary for little gain outside these paths).
HOT_O3_SRCS := \
	server/sv_cmd.c \
	server/sv_entities.c \
	server/sv_game.c \
	server/sv_main.c \
	server/sv_send.c \
	server/sv_user.c \
	server/sv_world.c \
	common/collision.c \
	common/movemsg.c \
	common/netchan.c \
	common/shared/shared.c
HOT_O3_OBJS := $(patsubst %,$(OBJ_DIR)/src/%.o,$(basename $(HOT_O3_SRCS)))
HOT_O3_SIG := hot_o3=$(if $(filter 1 yes,$(WITH_HOT_O3)),yes,no)
ifeq ($(MODE),release)
ifneq ($(filter 1 yes,$(WITH_HOT_O3)),)
$(HOT_O3_OBJS): FINAL_CFLAGS += -O3
endif
endif

ifeq ($(PLATFORM_PC), 1)
  FINAL_TARGET := $(BUILD_DIR)/$(TARGET_NAME)
else
  FINAL_TARGET := $(BUILD_DIR)/$(TARGET_NAME).bin
endif

# ------------------------------------------------------ #
# Build targets                                           #
# ------------------------------------------------------ #

.PHONY: pc gl debug.gl pvr debug.pvr clean cleanall config do_build
.PHONY: pc.gl pc.debug.gl
.PHONY: binaries debug.binaries
.PHONY: clean-pc32 clean-pc64 clean-dc

binaries: pvr
debug.binaries: debug.pvr

# Force the platform per target: direct `make pc`/`make pvr` must not depend
# on which PLATFORM the local config.mk happens to have (previously they only
# passed PLATFORM_PC=1, which is ignored by the PLATFORM branch selection).
pc:
	@$(MAKE) --no-print-directory PLATFORM=pc BUILD_TYPE=gl MODE=debug   do_build
	@$(MAKE) --no-print-directory PLATFORM=pc BUILD_TYPE=gl MODE=release do_build

pc.gl:
	@$(MAKE) --no-print-directory PLATFORM=pc BUILD_TYPE=gl MODE=release do_build

pc.debug.gl:
	@$(MAKE) --no-print-directory PLATFORM=pc BUILD_TYPE=gl MODE=debug   do_build

gl:
	@$(MAKE) --no-print-directory BUILD_TYPE=gl MODE=release do_build

debug.gl:
	@$(MAKE) --no-print-directory BUILD_TYPE=gl MODE=debug do_build

# Native PVR renderer (Dreamcast only). PVR_OBJS_ se define en objs_dreamcast.mk.
pvr:
	@$(MAKE) --no-print-directory PLATFORM=dreamcast BUILD_TYPE=pvr MODE=release do_build

debug.pvr:
	@$(MAKE) --no-print-directory PLATFORM=dreamcast BUILD_TYPE=pvr MODE=debug do_build

do_build: config $(FINAL_TARGET)

config:
	@echo "===> Building $(TARGET_NAME) [$(MODE)/$(BUILD_TYPE)]"
	@echo "------------------------------------------------"

# ------------------------------------------------------ #
# Build rules                                             #
# ------------------------------------------------------ #
$(BUILD_DIR)/%.bin: $(BUILD_DIR)/%.elf
	@echo "===> Converting $< to $@"
	$(Q)$(if $(KOS_OBJCOPY),$(KOS_OBJCOPY),sh-elf-objcopy) -R .stack -O binary $< $@.tmp && \
		mv -f $@.tmp $@

# DC only: the flat .elf name is shared between the Maple and SDL2
# branches (objects are per-branch via OBJ_PLAT). Without this, switching
# branches leaves a stale .elf newer than all prerequisites and make
# skips the relink. The stamp records the flags of the last link; a
# mismatch adds a phony prerequisite that forces exactly one relink.
ifdef PLATFORM_DC
BRANCH_STAMP = $(BUILD_DIR)/dc-branch.stamp
BRANCH_WANT = WITH_SDL2=$(WITH_SDL2)
BRANCH_HAVE := $(shell cat $(BRANCH_STAMP) 2>/dev/null)
BRANCH_DIRTY = $(if $(filter $(BRANCH_WANT),$(BRANCH_HAVE)),,force-relink)
.PHONY: force-relink
force-relink:
	@:
endif

# CFLAGS stamp: config.mk/Makefile edits change -D flags and include paths
# without touching sources, so incremental builds would silently mix stale
# objects (the clean-vs-incremental divergence). The stamp records the
# flags of the last compile; a mismatch rewrites it, and since every
# object depends on it, exactly one full recompile follows. Runs one cmp
# per make invocation; the rewrite is content-identical across parallel
# jobs so -j is safe.
CFLAGS_STAMP = $(OBJ_DIR)/cflags.stamp
CFLAGS_WANT = $(FINAL_CFLAGS) $(if $(PLATFORM_PC),,$(KOS_CFLAGS)) $(FINAL_INC) $(HOT_O3_SIG)
.PHONY: force-cflags-check
force-cflags-check:
	@:

$(CFLAGS_STAMP): force-cflags-check
	@mkdir -p $(@D)
	@echo '$(CFLAGS_WANT)' | cmp -s - $@ 2>/dev/null || \
		{ echo "===> CFLAGS changed, forcing recompile"; echo '$(CFLAGS_WANT)' > $@; }

$(BUILD_DIR)/$(TARGET_NAME)$(if $(PLATFORM_PC),,.elf): $(LOCAL_OBJS) $(BRANCH_DIRTY) $(LINK_PREREQS)
	@echo "Linking $@"
	$(Q)$(if $(PLATFORM_PC),$(CC),$(KOS_CC)) $(FINAL_LDFLAGS) -o $@.tmp $(LOCAL_OBJS) $(FINAL_LIBS) && \
		mv -f $@.tmp $@
	$(if $(BRANCH_STAMP),@echo "$(BRANCH_WANT)" > $(BRANCH_STAMP))

# Installed ramcast headers live under -isystem / system include paths,
# so -MMD does not track them. A ramcast upgrade can change internal
# struct layouts used directly by ramcast.c (ramcast_island_s,
# stats/map walkers); list them as prerequisites so updating the
# installed headers forces a full recompile instead of mixing layouts
# with stale objects.
RAMCAST_HDRS = $(realpath $(wildcard \
	/usr/local/include/ramcast/*.h \
	/usr/local/include/ramcast/*/*.h \
	/usr/local/include/ramcast/*/*/*.h \
	$(KOS_SYSROOT)/include/ramcast/*.h \
	$(KOS_SYSROOT)/include/ramcast/*/*.h \
	$(KOS_SYSROOT)/include/ramcast/*/*/*.h \
	$(KOS_BASE)/addons/include/ramcast/*.h \
	$(KOS_BASE)/addons/include/ramcast/*/*.h \
	$(KOS_BASE)/addons/include/ramcast/*/*/*.h))

$(OBJ_DIR)/%.o: %.c $(CFLAGS_STAMP) $(RAMCAST_HDRS)
	@mkdir -p $(@D)
	@echo "===> $(if $(PLATFORM_PC),PC-CC,DC-CC) $<"
	$(Q)$(if $(PLATFORM_PC),$(CC),$(KOS_CC)) -c \
		$(if $(PLATFORM_PC),,$(KOS_CFLAGS)) \
		$(FINAL_CFLAGS) \
		$(FINAL_INC) \
		$(if $(PLATFORM_PC),,$(KOS_INC_PATHS)) \
		-MMD -MP -o $@ $<

-include $(LOCAL_OBJS:.o=.d)

cleanall:
	rm -rf $(BUILD_DIR)

clean: clean-pc32 clean-pc64 clean-dc
	@echo "Cleaned all build artifacts for pc32, pc64, dc"

# Selective clean: removes only the build artifacts for a specific arch.
# Usage: make clean-pc32 | make clean-pc64 | make clean-dc
clean-pc32:
	rm -rf $(BUILD_DIR)/pc32
	rm -f $(BUILD_DIR)/$(TARGET)_pc32*
clean-pc64:
	rm -rf $(BUILD_DIR)/pc64
	rm -f $(BUILD_DIR)/$(TARGET)_pc64*
clean-dc:
	rm -rf $(BUILD_DIR)/dc $(BUILD_DIR)/dc-sdl2
	rm -f $(BUILD_DIR)/$(TARGET)_dc* $(BUILD_DIR)/$(TARGET).elf $(BUILD_DIR)/$(TARGET).bin
