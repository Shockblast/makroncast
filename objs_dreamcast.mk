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

# Display layer seleccionada por BUILD_TYPE:
#   gl  → GLdc (vid_sdl_dc + gfx_gl_dc)
#   pvr → PVR nativo (vid_pvr_dc + gfx_pvr_dc)
ifeq ($(BUILD_TYPE), pvr)
DC_DISPLAY_OBJS_ := \
	$(MAKRONCAST_SRC)/backends/video/display/vid_pvr_dc.o \
	$(MAKRONCAST_SRC)/backends/video/display/gfx_pvr_dc.o
else
DC_DISPLAY_OBJS_ := \
	$(MAKRONCAST_SRC)/backends/video/display/vid_sdl_dc.o \
	$(MAKRONCAST_SRC)/backends/video/display/gfx_gl_dc.o
endif

CLIENT_PLATFORM_OBJS_ := \
	$(MAKRONCAST_SRC)/backends/input/in_dc.o \
	$(MAKRONCAST_SRC)/backends/input/in_sdl_common.o \
	$(MAKRONCAST_SRC)/backends/video/display/vid_sdl_common.o \
	$(DC_DISPLAY_OBJS_) \
	$(MAKRONCAST_SRC)/backends/video/textures/pvr.o

ifeq ($(USE_ROQ), yes)
CLIENT_PLATFORM_OBJS_ += $(MAKRONCAST_SRC)/backends/video/cin/roq_dc.o
else
CLIENT_PLATFORM_OBJS_ += $(MAKRONCAST_SRC)/backends/video/cin/roq_null.o
endif

# Loaders compartidos (0-1 GL calls): geometria del mundo en CPU, sin submission.
# Se linkan en el build PVR para no reimplementar la carga del BSP.
#   - gl_mcbsp.c: MCB1 -> msurface_t + glpoly_t (0 GL).
#   - gl_model.c: BSP/submodelos (1 GL: glDefragmentTextureMemory_KOS, stub RENDERER_PVR).
#   - gl_lightmap.c: LM_BuildPolygonFromSurface; upload/atlas #ifdef RENDERER_PVR no-op.
PVR_LOADER_OBJS_ := \
	$(MAKRONCAST_SRC)/backends/video/gl/gl_mcbsp.o \
	$(MAKRONCAST_SRC)/backends/video/gl/gl_model.o \
	$(MAKRONCAST_SRC)/backends/video/gl/gl_lightmap.o

# Submission PVR (reemplaza GL_OBJS_ cuando BUILD_TYPE=pvr)
PVR_OBJS_ := \
	$(MAKRONCAST_SRC)/backends/video/pvr/pvr_main.o \
	$(MAKRONCAST_SRC)/backends/video/pvr/pvr_backend.o \
	$(MAKRONCAST_SRC)/backends/video/pvr/pvr_rmath.o \
	$(MAKRONCAST_SRC)/backends/video/pvr/pvr_context.o \
	$(MAKRONCAST_SRC)/backends/video/pvr/pvr_alloc.o \
	$(MAKRONCAST_SRC)/backends/video/pvr/pvr_image.o \
	$(MAKRONCAST_SRC)/backends/video/pvr/pvr_clip.o \
	$(MAKRONCAST_SRC)/backends/video/pvr/pvr_surf.o \
	$(MAKRONCAST_SRC)/backends/video/pvr/pvr_alias.o \
	$(MAKRONCAST_SRC)/backends/video/pvr/pvr_sprite.o \
	$(MAKRONCAST_SRC)/backends/video/pvr/pvr_particle.o \
	$(MAKRONCAST_SRC)/backends/video/pvr/pvr_sky.o \
	$(MAKRONCAST_SRC)/backends/video/pvr/pvr_draw.o \
	$(MAKRONCAST_SRC)/backends/video/pvr/pvr_glstub.o \
	$(PVR_LOADER_OBJS_)

SOUND_PLATFORM_OBJS_ := \
	$(MAKRONCAST_SRC)/backends/sound/AL/al_dc.o \
	$(MAKRONCAST_SRC)/backends/sound/AL/al_shared.o
