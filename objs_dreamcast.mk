# ----------
# Makroncast Dreamcast Object Definitions
# ----------

# Platform Backend (Dreamcast)
PLATFORM_OBJS_ := \
	$(MAKRONCAST_SRC)/backends/os/main_dc.o \
	$(MAKRONCAST_SRC)/backends/system/sys_dc.o \
	$(MAKRONCAST_SRC)/backends/filesystem/fs_dc.o \
	$(MAKRONCAST_SRC)/backends/os/os_misc_dc.o \
	$(MAKRONCAST_SRC)/backends/net/net_dc.o \
	$(MAKRONCAST_SRC)/backends/cpu/cpu_dc.o \
	$(MAKRONCAST_SRC)/backends/ram/ramcast.o

CLIENT_PLATFORM_OBJS_ := \
	$(MAKRONCAST_SRC)/backends/input/in_dc.o \
	$(MAKRONCAST_SRC)/backends/input/in_sdl_common.o \
	$(MAKRONCAST_SRC)/backends/video/display/vid_sdl_common.o \
	$(MAKRONCAST_SRC)/backends/video/display/vid_sdl_dc.o \
	$(MAKRONCAST_SRC)/backends/video/display/gfx_gl_dc.o \
	$(MAKRONCAST_SRC)/backends/video/textures/pvr.o

ifeq ($(USE_ROQ), yes)
CLIENT_PLATFORM_OBJS_ += $(MAKRONCAST_SRC)/backends/video/cin/roq_dc.o
else
CLIENT_PLATFORM_OBJS_ += $(MAKRONCAST_SRC)/backends/video/cin/roq_null.o
endif

SOUND_PLATFORM_OBJS_ := \
	$(MAKRONCAST_SRC)/backends/sound/AL/al_dc.o \
	$(MAKRONCAST_SRC)/backends/sound/AL/al_shared.o
