# ----------
# Makroncast PC/Linux Object Definitions
# ----------

# libdreamroq checkout holding the PC RoQ core (compiled below when
# USE_ROQ; see cin/roq_pc.c). Override in config.mk or on the command
# line if the checkout lives elsewhere.
DREAMROQ_DIR ?= ../reference/libdreamroq

# Platform Backend (PC/Linux)
PLATFORM_OBJS_ := \
	$(MAKRONCAST_SRC)/backends/os/main_pc.o \
	$(MAKRONCAST_SRC)/backends/system/sys_pc.o \
	$(MAKRONCAST_SRC)/backends/filesystem/fs_pc.o \
	$(MAKRONCAST_SRC)/backends/filesystem/fs_vmu.o \
	$(MAKRONCAST_SRC)/backends/os/os_sig_pc.o \
	$(MAKRONCAST_SRC)/backends/net/net_pc.o \
	$(MAKRONCAST_SRC)/backends/cpu/cpu_pc.o \
	$(MAKRONCAST_SRC)/backends/ram/ramcast.o

CLIENT_PLATFORM_OBJS_ := \
	$(MAKRONCAST_SRC)/backends/input/in_pc.o \
	$(MAKRONCAST_SRC)/backends/input/in_sdl_common.o \
	$(MAKRONCAST_SRC)/backends/video/display/vid_sdl_common.o \
	$(MAKRONCAST_SRC)/backends/video/display/vid_sdl_pc.o \
	$(MAKRONCAST_SRC)/backends/video/display/gfx_gl_pc.o \
	$(MAKRONCAST_SRC)/backends/video/textures/dds.o

ifeq ($(USE_ROQ), yes)
CLIENT_PLATFORM_OBJS_ += $(MAKRONCAST_SRC)/backends/video/cin/roq_pc.o
# libdreamroq core, compiled from the sibling checkout with this
# build's own flags (arch included) instead of an installed archive.
CLIENT_PLATFORM_OBJS_ += $(DREAMROQ_DIR)/src/dreamroqlib.o
else
CLIENT_PLATFORM_OBJS_ += $(MAKRONCAST_SRC)/backends/video/cin/roq_null.o
endif

SOUND_PLATFORM_OBJS_ := \
	$(MAKRONCAST_SRC)/backends/sound/AL/al_pc.o \
	$(MAKRONCAST_SRC)/backends/sound/AL/al_shared.o

# HTTP downloads via libcurl (PC-only, guarded by #ifdef USE_CURL)
CLIENT_PLATFORM_OBJS_ += \
	$(MAKRONCAST_SRC)/backends/filesystem/curl/qcurl.o \
	$(MAKRONCAST_SRC)/backends/filesystem/curl/download.o

# PK3/ZIP support: PC-only (Dreamcast ships PAK only; see objs_common.mk).
PK3_OBJS_ := \
	$(MAKRONCAST_SRC)/backends/filesystem/files/pk3.o \
	$(MAKRONCAST_SRC)/backends/filesystem/unzip/unzip.o \
	$(MAKRONCAST_SRC)/backends/filesystem/unzip/ioapi.o \
	$(MAKRONCAST_SRC)/backends/filesystem/unzip/miniz/miniz.o \
	$(MAKRONCAST_SRC)/backends/filesystem/unzip/miniz/miniz_tdef.o \
	$(MAKRONCAST_SRC)/backends/filesystem/unzip/miniz/miniz_tinfl.o
BACKEND_OBJS_ += $(PK3_OBJS_)

# In-game flare editor (PC-only, linked when make EDITOR=1)
EDITOR_OBJS_ := \
	$(MAKRONCAST_SRC)/editor/ed_main.o \
	$(MAKRONCAST_SRC)/editor/ed_pick.o \
	$(MAKRONCAST_SRC)/editor/ed_json.o \
	$(MAKRONCAST_SRC)/editor/ed_cmd.o
