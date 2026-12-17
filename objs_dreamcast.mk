# ----------
# Makroncast Dreamcast Object Definitions
# ----------

# Platform Backend (Dreamcast)
PLATFORM_OBJS_ := \
	$(MAKRONCAST_SRC)/backends/os/main_dc.o \
	$(MAKRONCAST_SRC)/backends/system/sys_dc.o \
	$(MAKRONCAST_SRC)/backends/filesystem/fs_dc.o \
	$(MAKRONCAST_SRC)/backends/filesystem/fs_vmu.o \
	$(MAKRONCAST_SRC)/backends/os/os_misc_dc.o \
	$(MAKRONCAST_SRC)/backends/net/net_dc.o \
	$(MAKRONCAST_SRC)/backends/cpu/cpu_dc.o \
	$(MAKRONCAST_SRC)/backends/ram/ramcast.o

# Display layer selected by BUILD_TYPE + WITH_SDL2:
#   pvr → native PVR (vid_pvr_dc + gfx_pvr_dc, no SDL in either branch)
#   gl + WITH_SDL2=yes → GLdc via SDL (vid_sdl_dc + gfx_gl_dc)
#   gl + WITH_SDL2=no  → direct KOS GLdc (vid_kos_dc + gfx_gl_dc, F4)
ifeq ($(BUILD_TYPE), pvr)
DC_DISPLAY_OBJS_ := \
	$(MAKRONCAST_SRC)/backends/video/display/vid_pvr_dc.o \
	$(MAKRONCAST_SRC)/backends/video/display/gfx_pvr_dc.o
else
ifeq ($(WITH_SDL2),yes)
DC_DISPLAY_OBJS_ := \
	$(MAKRONCAST_SRC)/backends/video/display/vid_sdl_dc.o \
	$(MAKRONCAST_SRC)/backends/video/display/gfx_gl_dc.o
else
DC_DISPLAY_OBJS_ := \
	$(MAKRONCAST_SRC)/backends/video/display/vid_kos_dc.o \
	$(MAKRONCAST_SRC)/backends/video/display/gfx_gl_dc.o
endif
endif

# Input + common video selected by WITH_SDL2 (default no, route B):
#   yes → current SDL2 implementation (in_sdl_dc + in_sdl_common)
#   no  → native Maple (in_maple_dc, F1; vid_kos_common, F4)
ifeq ($(WITH_SDL2),yes)
INPUT_DC_OBJS_ := \
	$(MAKRONCAST_SRC)/backends/input/in_sdl_dc.o \
	$(MAKRONCAST_SRC)/backends/input/in_sdl_common.o
VID_COMMON_DC_OBJS_ := \
	$(MAKRONCAST_SRC)/backends/video/display/vid_sdl_common.o
else
INPUT_DC_OBJS_ := \
	$(MAKRONCAST_SRC)/backends/input/in_maple_dc.o
VID_COMMON_DC_OBJS_ := \
	$(MAKRONCAST_SRC)/backends/video/display/vid_kos_common.o
endif

CLIENT_PLATFORM_OBJS_ := \
	$(INPUT_DC_OBJS_) \
	$(VID_COMMON_DC_OBJS_) \
	$(DC_DISPLAY_OBJS_) \
	$(MAKRONCAST_SRC)/backends/video/textures/pvr.o

ifeq ($(USE_ROQ), yes)
CLIENT_PLATFORM_OBJS_ += $(MAKRONCAST_SRC)/backends/video/cin/roq_dc.o
else
CLIENT_PLATFORM_OBJS_ += $(MAKRONCAST_SRC)/backends/video/cin/roq_null.o
endif

# Loaders compartidos (0 GL): geometria del mundo en CPU. Viviven en
# REFRESH_LOADER_OBJS_ (objs_common.mk) y se linkan en AMBOS builds:
#   - refresh/r_bsp.c: BSP/submodelos (IBSP clasico).
#   - refresh/r_mcbsp.c: MCB1 -> msurface_t + glpoly_t.
#   - refresh/r_lightmap.c: LM_BuildPolygonFromSurface (geometria compartida).
# El upload/atlas de lightmap GL queda en gl/gl_lightmap.c (solo GL); los
# stubs PVR (LM_Begin/Create/End + R_RebuildWorldLightmaps) en pvr_lightmap.c.

# Submission PVR (reemplaza GL_OBJS_ cuando BUILD_TYPE=pvr)
PVR_OBJS_ := \
	$(MAKRONCAST_SRC)/backends/video/pvr/pvr_main.o \
	$(MAKRONCAST_SRC)/backends/video/pvr/pvr_backend.o \
	$(MAKRONCAST_SRC)/backends/video/pvr/pvr_cvar.o \
	$(MAKRONCAST_SRC)/backends/video/pvr/pvr_rmath.o \
	$(MAKRONCAST_SRC)/backends/video/pvr/pvr_context.o \
	$(MAKRONCAST_SRC)/backends/video/pvr/pvr_alloc.o \
	$(MAKRONCAST_SRC)/backends/video/pvr/pvr_image.o \
	$(MAKRONCAST_SRC)/backends/video/pvr/pvr_clip.o \
	$(MAKRONCAST_SRC)/backends/video/pvr/pvr_light.o \
	$(MAKRONCAST_SRC)/backends/video/pvr/pvr_surf.o \
	$(MAKRONCAST_SRC)/backends/video/pvr/pvr_warp.o \
	$(MAKRONCAST_SRC)/backends/video/pvr/pvr_alias.o \
	$(MAKRONCAST_SRC)/backends/video/pvr/pvr_sprite.o \
	$(MAKRONCAST_SRC)/backends/video/pvr/pvr_particle.o \
	$(MAKRONCAST_SRC)/backends/video/pvr/pvr_shadow.o \
	$(MAKRONCAST_SRC)/backends/video/pvr/pvr_flare.o \
	$(MAKRONCAST_SRC)/backends/video/pvr/pvr_sky.o \
	$(MAKRONCAST_SRC)/backends/video/pvr/pvr_draw.o \
	$(MAKRONCAST_SRC)/backends/video/pvr/pvr_lightmap.o

# SDL2-DC's static library references GLdc/GL symbols even for the native PVR
# renderer (which filters -lGL). pvr_glstub.c only exists to satisfy those
# references when WITH_SDL2=yes; default Maple/PVR builds link no SDL2 and
# don't compile/link the stub.
ifeq ($(WITH_SDL2),yes)
PVR_OBJS_ += $(MAKRONCAST_SRC)/backends/video/pvr/pvr_glstub.o
endif

# Sound backend selected by SND_BACKEND (default aica, native):
#   aica → native KOS snd_sfx_* (aica/aica_dc, no ALDC; music/cine stay in
#           kos_stream.o, longs in sfx_stream.o via SOUND_CORE_OBJS_).
#   aldc → OpenAL via ALDC (AL/al_dc + AL/al_shared, -lAL -lpthread).
#   off  → silent (no platform objects; objs_common.mk links snd_null).
ifeq ($(SND_BACKEND),aica)
SOUND_PLATFORM_OBJS_ := \
	$(MAKRONCAST_SRC)/backends/sound/kos_stream.o \
	$(MAKRONCAST_SRC)/backends/sound/aica/aica_dc.o
else ifeq ($(SND_BACKEND),aldc)
SOUND_PLATFORM_OBJS_ := \
	$(MAKRONCAST_SRC)/backends/sound/kos_stream.o \
	$(MAKRONCAST_SRC)/backends/sound/AL/al_dc.o \
	$(MAKRONCAST_SRC)/backends/sound/AL/al_shared.o
else
# SND_BACKEND=off: no platform sound objects (silent build links
# snd_null.o + music_null.o from objs_common.mk instead).
SOUND_PLATFORM_OBJS_ :=
endif
