# ----------
# Makroncast Object Definitions
# ----------

YQUAKE2_SRC := yquake2/src
MAKRONCAST_SRC := src

# ----------
# Ramcast PC Support
# ----------
RAMCAST_PC_OBJS_ := \
	../ramcast/src/core.o \
	../ramcast/src/island.o \
	../ramcast/src/managed.o \
	../ramcast/src/stats.o \
	../ramcast/src/audit.o \
	../ramcast/src/entity.o \
	../ramcast/src/asset.o

# Override Configuration for Makroncast
# Makroncast optimized headers (Include these FIRST)
WRAP_INC := -I$(MAKRONCAST_SRC)/common/header \
	-I$(MAKRONCAST_SRC)/client \
	-I$(MAKRONCAST_SRC)/client/header \
	-I$(MAKRONCAST_SRC)/client/refresh \
	-I$(MAKRONCAST_SRC)/client/sound \
	-I$(MAKRONCAST_SRC)/client/sound/header \
	-I$(MAKRONCAST_SRC)/client/vid \
	-I$(MAKRONCAST_SRC)/client/vid/header \
	-I$(MAKRONCAST_SRC)/client/input \
	-I$(MAKRONCAST_SRC)/client/menu \
	-I$(MAKRONCAST_SRC)/game/header \
	-I$(MAKRONCAST_SRC)/server \
	-I$(MAKRONCAST_SRC)/backends/system \
	-I$(MAKRONCAST_SRC)/backends/filesystem \
	-I$(MAKRONCAST_SRC)/backends/video \
	-I$(MAKRONCAST_SRC)/backends/input \
	-I$(MAKRONCAST_SRC)/backends/sound \
	-I$(MAKRONCAST_SRC)/backends/sound/header \
	-I$(MAKRONCAST_SRC)/backends/net \
	-I$(MAKRONCAST_SRC)/backends/os \
	-I$(MAKRONCAST_SRC)/backends/cpu

# Yamagi fallback headers and specific modules
WRAP_INC += -I$(YQUAKE2_SRC)/common/header \
	-I$(YQUAKE2_SRC)/server \
	-I$(YQUAKE2_SRC)/client \
	-I$(YQUAKE2_SRC)/client/header \
	-I$(YQUAKE2_SRC)/client/sound/header \
	-I$(YQUAKE2_SRC)/client/input/header \
	-I$(YQUAKE2_SRC)/client/vid \
	-I$(YQUAKE2_SRC)/client/vid/header \
	-I$(YQUAKE2_SRC)/client/curl/header \
	-I$(YQUAKE2_SRC)/common/unzip \
	-I$(MAKRONCAST_SRC)/client/refresh/soft/header \
	-I$(YQUAKE2_SRC)/client/refresh/soft/header \
	-I$(YQUAKE2_SRC)/client/refresh/files \
	-I$(YQUAKE2_SRC)/client/refresh/constants \
	-I$(YQUAKE2_SRC)/qcommon

# Global header override (forces all files to use our optimized common/shared definitions)
WRAP_CFLAGS := -include $(MAKRONCAST_SRC)/common/header/common.h \
	-DIOAPI_NO_64 -Dz_off64_t=off_t

# Linker flags for overrides
WRAP_LDFLAGS :=


# Backend / Dreamcast Specific
DREAMCAST_OBJS_ := \
	$(MAKRONCAST_SRC)/backends/os/main_dc.o \
	$(MAKRONCAST_SRC)/backends/system/sys_dc.o \
	$(MAKRONCAST_SRC)/backends/filesystem/fs_dc.o \
	$(MAKRONCAST_SRC)/backends/os/os_misc_dc.o \
	$(MAKRONCAST_SRC)/backends/net/net_dc.o \
	$(MAKRONCAST_SRC)/backends/cpu/cpu_dc.o \
	$(MAKRONCAST_SRC)/backends/input/in_dc.o

# Common Jobs
COMMON_OBJS_ := \
	$(YQUAKE2_SRC)/common/argproc.o \
	$(MAKRONCAST_SRC)/common/clientserver.o \
	$(YQUAKE2_SRC)/common/cmdparser.o \
	$(MAKRONCAST_SRC)/common/collision.o \
	$(YQUAKE2_SRC)/common/crc.o \
	$(YQUAKE2_SRC)/common/cvar.o \
	$(MAKRONCAST_SRC)/backends/filesystem/fs_main.o \
	$(MAKRONCAST_SRC)/common/frame.o \
	$(YQUAKE2_SRC)/common/glob.o \
	$(YQUAKE2_SRC)/common/md4.o \
	$(MAKRONCAST_SRC)/backends/system/sys_main.o \
	$(MAKRONCAST_SRC)/backends/cpu/cpu_main.o \
	$(YQUAKE2_SRC)/common/unzip/unzip.o \
	$(YQUAKE2_SRC)/common/unzip/ioapi.o \
	$(YQUAKE2_SRC)/common/unzip/miniz/miniz.o \
	$(YQUAKE2_SRC)/common/unzip/miniz/miniz_tdef.o \
	$(YQUAKE2_SRC)/common/unzip/miniz/miniz_tinfl.o \
	$(MAKRONCAST_SRC)/common/memory.o \
	$(MAKRONCAST_SRC)/common/metrics.o \
	$(YQUAKE2_SRC)/common/movemsg.o \
	$(YQUAKE2_SRC)/common/netchan.o \
	$(YQUAKE2_SRC)/common/pmove.o \
	$(MAKRONCAST_SRC)/common/shared/rand.o \
	$(YQUAKE2_SRC)/common/shared/flash.o \
	$(YQUAKE2_SRC)/common/shared/shared.o \
	$(MAKRONCAST_SRC)/common/shared/shared.o

# Game Code
GAME_OBJS_ := \
	$(YQUAKE2_SRC)/game/g_ai.o \
	$(YQUAKE2_SRC)/game/g_chase.o \
	$(YQUAKE2_SRC)/game/g_combat.o \
	$(YQUAKE2_SRC)/game/g_cmds.o \
	$(YQUAKE2_SRC)/game/g_func.o \
	$(YQUAKE2_SRC)/game/g_items.o \
	$(MAKRONCAST_SRC)/game/g_main.o \
	$(YQUAKE2_SRC)/game/g_misc.o \
	$(YQUAKE2_SRC)/game/g_monster.o \
	$(YQUAKE2_SRC)/game/g_phys.o \
	$(YQUAKE2_SRC)/game/g_spawn.o \
	$(YQUAKE2_SRC)/game/g_svcmds.o \
	$(YQUAKE2_SRC)/game/g_target.o \
	$(YQUAKE2_SRC)/game/g_trigger.o \
	$(YQUAKE2_SRC)/game/g_turret.o \
	$(YQUAKE2_SRC)/game/g_utils.o \
	$(YQUAKE2_SRC)/game/g_weapon.o \
	$(YQUAKE2_SRC)/game/monster/berserker/berserker.o \
	$(YQUAKE2_SRC)/game/monster/boss2/boss2.o \
	$(YQUAKE2_SRC)/game/monster/boss3/boss3.o \
	$(YQUAKE2_SRC)/game/monster/boss3/boss31.o \
	$(YQUAKE2_SRC)/game/monster/boss3/boss32.o \
	$(YQUAKE2_SRC)/game/monster/brain/brain.o \
	$(YQUAKE2_SRC)/game/monster/chick/chick.o \
	$(YQUAKE2_SRC)/game/monster/flipper/flipper.o \
	$(YQUAKE2_SRC)/game/monster/float/float.o \
	$(YQUAKE2_SRC)/game/monster/flyer/flyer.o \
	$(YQUAKE2_SRC)/game/monster/gladiator/gladiator.o \
	$(YQUAKE2_SRC)/game/monster/gunner/gunner.o \
	$(YQUAKE2_SRC)/game/monster/hover/hover.o \
	$(YQUAKE2_SRC)/game/monster/infantry/infantry.o \
	$(YQUAKE2_SRC)/game/monster/insane/insane.o \
	$(YQUAKE2_SRC)/game/monster/medic/medic.o \
	$(YQUAKE2_SRC)/game/monster/mutant/mutant.o \
	$(YQUAKE2_SRC)/game/monster/parasite/parasite.o \
	$(YQUAKE2_SRC)/game/monster/soldier/soldier.o \
	$(YQUAKE2_SRC)/game/monster/supertank/supertank.o \
	$(YQUAKE2_SRC)/game/monster/tank/tank.o \
	$(YQUAKE2_SRC)/game/monster/misc/move.o \
	$(YQUAKE2_SRC)/game/player/client.o \
	$(YQUAKE2_SRC)/game/player/hud.o \
	$(YQUAKE2_SRC)/game/player/trail.o \
	$(YQUAKE2_SRC)/game/player/view.o \
	$(YQUAKE2_SRC)/game/player/weapon.o \
	$(YQUAKE2_SRC)/game/savegame/savegame.o

# Client Jobs
# Client Common
CLIENT_COMMON_OBJS_ := \
	$(MAKRONCAST_SRC)/backends/video/files/cin.o \
	$(MAKRONCAST_SRC)/backends/video/files/roq.o \
	$(MAKRONCAST_SRC)/client/cl_console.o \
	$(YQUAKE2_SRC)/client/cl_download.o \
	$(YQUAKE2_SRC)/client/cl_effects.o \
	$(YQUAKE2_SRC)/client/cl_entities.o \
	$(YQUAKE2_SRC)/client/cl_image.o \
	$(MAKRONCAST_SRC)/client/cl_input.o \
	$(YQUAKE2_SRC)/client/cl_inventory.o \
	$(MAKRONCAST_SRC)/client/cl_keyboard.o \
	$(MAKRONCAST_SRC)/client/cl_lights.o \
	$(MAKRONCAST_SRC)/client/cl_main.o \
	$(MAKRONCAST_SRC)/client/cl_memory.o \
	$(MAKRONCAST_SRC)/client/cl_metrics.o \
	$(YQUAKE2_SRC)/client/cl_network.o \
	$(YQUAKE2_SRC)/client/cl_parse.o \
	$(YQUAKE2_SRC)/client/cl_particles.o \
	$(YQUAKE2_SRC)/client/cl_prediction.o \
	$(MAKRONCAST_SRC)/client/cl_screen.o \
	$(YQUAKE2_SRC)/client/cl_tempentities.o \
	$(YQUAKE2_SRC)/client/cl_view.o \
	$(MAKRONCAST_SRC)/client/menu/ui_main.o \
	$(MAKRONCAST_SRC)/client/menu/ui_script.o \
	$(MAKRONCAST_SRC)/client/vid/vid.o \
	$(MAKRONCAST_SRC)/backends/video/vid_main.o \
	$(MAKRONCAST_SRC)/backends/input/in_main.o

# Client Platform Specific
CLIENT_DC_OBJS_ := \
	$(MAKRONCAST_SRC)/backends/input/in_sdl.o \
	$(MAKRONCAST_SRC)/backends/video/vid_sdl_common.o \
	$(MAKRONCAST_SRC)/backends/video/vid_sdl_dc.o \
	$(MAKRONCAST_SRC)/backends/video/gfx_pvr_dc.o

CLIENT_PC_OBJS_ := \
	$(MAKRONCAST_SRC)/backends/input/in_sdl.o \
	$(YQUAKE2_SRC)/client/input/gyro.o \
	$(MAKRONCAST_SRC)/backends/video/vid_sdl_common.o \
	$(MAKRONCAST_SRC)/backends/video/vid_sdl_pc.o \
	$(MAKRONCAST_SRC)/backends/video/gfx_gl_pc.o

# Server Jobs
SERVER_OBJS_ := \
	$(YQUAKE2_SRC)/server/sv_cmd.o \
	$(YQUAKE2_SRC)/server/sv_conless.o \
	$(MAKRONCAST_SRC)/server/sv_entities.o \
	$(YQUAKE2_SRC)/server/sv_game.o \
	$(YQUAKE2_SRC)/server/sv_init.o \
	$(MAKRONCAST_SRC)/server/sv_main.o \
	$(YQUAKE2_SRC)/server/sv_save.o \
	$(YQUAKE2_SRC)/server/sv_send.o \
	$(YQUAKE2_SRC)/server/sv_user.o \
	$(YQUAKE2_SRC)/server/sv_world.o

# Sound used by the client
ifeq ($(WITH_SOUND), yes)
	SOUND_COMMON_OBJS_ := \
		$(MAKRONCAST_SRC)/client/sound/sound.o \
		$(MAKRONCAST_SRC)/backends/sound/files/ogg.o \
		$(MAKRONCAST_SRC)/backends/sound/files/wav.o \
		$(MAKRONCAST_SRC)/backends/sound/stb_vorbis.o \
		$(MAKRONCAST_SRC)/backends/sound/snd_main.o \
		$(MAKRONCAST_SRC)/backends/sound/snd_openal_common.o \
		$(MAKRONCAST_SRC)/backends/sound/files/adpcm.o

	ifeq ($(PLATFORM), dreamcast)
		SOUND_PLATFORM_OBJS_ := $(MAKRONCAST_SRC)/backends/sound/snd_openal_dc.o
	else
		SOUND_PLATFORM_OBJS_ := \
			$(MAKRONCAST_SRC)/backends/sound/snd_openal_pc.o \
			$(MAKRONCAST_SRC)/backends/sound/snd_qal.o
	endif

	SOUND_OBJS_ := $(SOUND_COMMON_OBJS_) $(SOUND_PLATFORM_OBJS_)
else
	SOUND_OBJS_ := \
		$(MAKRONCAST_SRC)/backends/sound/snd_null.o
endif

# Definition of Renderer Specific Objects
SOFT_REFRESH_OBJS_ := \
	$(MAKRONCAST_SRC)/client/refresh/soft/sw_aclip.o \
	$(MAKRONCAST_SRC)/client/refresh/soft/sw_alias.o \
	$(MAKRONCAST_SRC)/client/refresh/soft/sw_bsp.o \
	$(MAKRONCAST_SRC)/client/refresh/soft/sw_cvar.o \
	$(MAKRONCAST_SRC)/client/refresh/soft/sw_draw.o \
	$(MAKRONCAST_SRC)/client/refresh/soft/sw_edge.o \
	$(MAKRONCAST_SRC)/client/refresh/soft/sw_image.o \
	$(MAKRONCAST_SRC)/client/refresh/soft/sw_light.o \
	$(MAKRONCAST_SRC)/client/refresh/soft/sw_lut.o \
	$(MAKRONCAST_SRC)/client/refresh/soft/sw_main.o \
	$(MAKRONCAST_SRC)/client/refresh/soft/sw_misc.o \
	$(MAKRONCAST_SRC)/client/refresh/soft/sw_model.o \
	$(MAKRONCAST_SRC)/client/refresh/soft/sw_part.o \
	$(MAKRONCAST_SRC)/client/refresh/soft/sw_poly.o \
	$(MAKRONCAST_SRC)/client/refresh/soft/sw_polyset.o \
	$(MAKRONCAST_SRC)/client/refresh/soft/sw_rast.o \
	$(MAKRONCAST_SRC)/client/refresh/soft/sw_scan.o \
	$(MAKRONCAST_SRC)/client/refresh/soft/sw_sprite.o \
	$(MAKRONCAST_SRC)/client/refresh/soft/sw_surf.o

# Backend / Linux Specific
LINUX_OBJS_ := \
	$(MAKRONCAST_SRC)/backends/os/main_pc.o \
	$(MAKRONCAST_SRC)/backends/system/sys_pc.o \
	$(MAKRONCAST_SRC)/backends/filesystem/fs_pc.o \
	$(MAKRONCAST_SRC)/backends/net/net_pc.o \
	$(MAKRONCAST_SRC)/backends/os/os_sig_pc.o \
	$(MAKRONCAST_SRC)/backends/cpu/cpu_pc.o

GL_COMMON_OBJS_ := \
	$(MAKRONCAST_SRC)/client/refresh/gl1/gl1_buffer.o \
	$(MAKRONCAST_SRC)/client/refresh/gl1/gl1_cvar.o \
	$(MAKRONCAST_SRC)/client/refresh/gl1/gl1_draw.o \
	$(MAKRONCAST_SRC)/client/refresh/gl1/gl1_image.o \
	$(MAKRONCAST_SRC)/client/refresh/gl1/gl1_light.o \
	$(MAKRONCAST_SRC)/client/refresh/gl1/gl1_lightmap.o \
	$(MAKRONCAST_SRC)/client/refresh/gl1/gl1_main.o \
	$(MAKRONCAST_SRC)/client/refresh/gl1/gl1_mesh.o \
	$(MAKRONCAST_SRC)/client/refresh/gl1/gl1_misc.o \
	$(MAKRONCAST_SRC)/client/refresh/gl1/gl1_model.o \
	$(MAKRONCAST_SRC)/client/refresh/gl1/gl1_scrap.o \
	$(MAKRONCAST_SRC)/client/refresh/gl1/gl1_surf.o \
	$(MAKRONCAST_SRC)/client/refresh/gl1/gl1_warp.o

GL1_REFRESH_OBJS_ := $(GL_COMMON_OBJS_) $(MAKRONCAST_SRC)/client/refresh/gl1/gl1_bridge_backend.o

# Refresh files (Common to both)
REFRESH_FILES_OBJS_ := \
	$(MAKRONCAST_SRC)/backends/video/files/common.o \
	$(MAKRONCAST_SRC)/backends/video/files/palette.o \
	$(MAKRONCAST_SRC)/backends/video/files/models.o \
	$(MAKRONCAST_SRC)/backends/video/files/pcx.o \
	$(MAKRONCAST_SRC)/backends/video/files/wal.o \
	$(YQUAKE2_SRC)/client/refresh/files/pvs.o \
	$(MAKRONCAST_SRC)/backends/video/files/stb.o \
	$(MAKRONCAST_SRC)/backends/video/files/particles.o

# Refresh Managers (Common to both)
REFRESH_MANAGER_OBJS_ := \
	$(MAKRONCAST_SRC)/client/refresh/r_image.o \
	$(MAKRONCAST_SRC)/client/refresh/r_model.o \
	$(MAKRONCAST_SRC)/client/refresh/r_light.o \
	$(MAKRONCAST_SRC)/client/refresh/r_cull.o \
	$(MAKRONCAST_SRC)/client/refresh/r_sky.o \
	$(MAKRONCAST_SRC)/client/refresh/r_warp.o \
	$(MAKRONCAST_SRC)/client/refresh/r_misc.o \
	$(MAKRONCAST_SRC)/client/refresh/r_cvar.o

# Composite lists
CORE_OBJS_LIST = \
	$(PLATFORM_OBJS_) \
	$(COMMON_OBJS_) \
	$(CLIENT_COMMON_OBJS_) \
	$(CLIENT_PLATFORM_OBJS_) \
	$(GAME_OBJS_) \
	$(SERVER_OBJS_) \
	$(SOUND_OBJS_) \
	$(REFRESH_FILES_OBJS_) \
	$(REFRESH_MANAGER_OBJS_)
