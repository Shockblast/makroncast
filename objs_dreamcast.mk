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

# Display layer seleccionada por BUILD_TYPE + WITH_SDL2:
#   pvr → PVR nativo (vid_pvr_dc + gfx_pvr_dc, sin SDL en ambos branches)
#   gl + WITH_SDL2=yes → GLdc via SDL (vid_sdl_dc + gfx_gl_dc)
#   gl + WITH_SDL2=no  → GLdc directo KOS (vid_kos_dc + gfx_gl_dc, F4)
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

# Input + video comun seleccionados por WITH_SDL2 (default no, ruta B):
#   yes → implementacion SDL2 actual (in_sdl_dc + in_sdl_common)
#   no  → Maple nativo (in_maple_dc, F1; vid_kos_common, F4)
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
	$(MAKRONCAST_SRC)/backends/video/pvr/pvr_lightmap.o \
	$(MAKRONCAST_SRC)/backends/video/pvr/pvr_glstub.o

SOUND_PLATFORM_OBJS_ := \
	$(MAKRONCAST_SRC)/backends/sound/kos_stream.o \
	$(MAKRONCAST_SRC)/backends/sound/AL/al_dc.o \
	$(MAKRONCAST_SRC)/backends/sound/AL/al_shared.o
