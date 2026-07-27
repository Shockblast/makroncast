# ----------
# Makroncast PC/Linux Object Definitions
# ----------

# Platform Backend (PC/Linux)
PLATFORM_OBJS_ := \
	$(MAKRONCAST_SRC)/backends/os/main_pc.o \
	$(MAKRONCAST_SRC)/backends/system/sys_pc.o \
	$(MAKRONCAST_SRC)/backends/filesystem/fs_pc.o \
	$(MAKRONCAST_SRC)/backends/os/os_sig_pc.o \
	$(MAKRONCAST_SRC)/backends/net/net_pc.o \
	$(MAKRONCAST_SRC)/backends/cpu/cpu_pc.o \
	$(MAKRONCAST_SRC)/backends/ram/ram_pc.o

CLIENT_PLATFORM_OBJS_ := \
	$(MAKRONCAST_SRC)/backends/input/in_pc.o \
	$(MAKRONCAST_SRC)/backends/input/in_sdl_common.o \
	$(MAKRONCAST_SRC)/backends/video/display/vid_sdl_common.o \
	$(MAKRONCAST_SRC)/backends/video/display/vid_sdl_pc.o \
	$(MAKRONCAST_SRC)/backends/video/display/gfx_gl_pc.o \
	$(MAKRONCAST_SRC)/backends/video/textures/dds.o

SOUND_PLATFORM_OBJS_ := \
	$(MAKRONCAST_SRC)/backends/sound/AL/al_pc.o \
	$(MAKRONCAST_SRC)/backends/sound/AL/al_shared.o

# HTTP downloads via libcurl (PC-only, guarded by #ifdef USE_CURL)
CLIENT_PLATFORM_OBJS_ += \
	$(MAKRONCAST_SRC)/backends/filesystem/curl/qcurl.o \
	$(MAKRONCAST_SRC)/backends/filesystem/curl/download.o
