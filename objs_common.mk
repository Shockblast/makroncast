# ----------
# Makroncast Common Object Definitions
# ----------

MAKRONCAST_SRC := src

WRAP_LDFLAGS := -Wl,--wrap=malloc -Wl,--wrap=free -Wl,--wrap=calloc -Wl,--wrap=realloc

# Backend infrastructure (always-linked)
BACKEND_OBJS_ := \
	$(MAKRONCAST_SRC)/backends/filesystem/fs_api.o \
	$(MAKRONCAST_SRC)/backends/filesystem/files/pak.o \
	$(MAKRONCAST_SRC)/backends/filesystem/files/pk3.o \
	$(MAKRONCAST_SRC)/backends/filesystem/unzip/unzip.o \
	$(MAKRONCAST_SRC)/backends/filesystem/unzip/ioapi.o \
	$(MAKRONCAST_SRC)/backends/filesystem/unzip/miniz/miniz.o \
	$(MAKRONCAST_SRC)/backends/filesystem/unzip/miniz/miniz_tdef.o \
	$(MAKRONCAST_SRC)/backends/filesystem/unzip/miniz/miniz_tinfl.o \
	$(MAKRONCAST_SRC)/backends/system/sys_main.o \
	$(MAKRONCAST_SRC)/backends/ram/ram_main.o

# Common Jobs
COMMON_OBJS_ := \
	$(MAKRONCAST_SRC)/common/argproc.o \
	$(MAKRONCAST_SRC)/common/clientserver.o \
	$(MAKRONCAST_SRC)/common/cmdparser.o \
	$(MAKRONCAST_SRC)/common/collision.o \
	$(MAKRONCAST_SRC)/common/crc.o \
	$(MAKRONCAST_SRC)/common/cvar.o \
	$(MAKRONCAST_SRC)/common/engine_cvar.o \
	$(MAKRONCAST_SRC)/common/frame.o \
	$(MAKRONCAST_SRC)/common/glob.o \
	$(MAKRONCAST_SRC)/common/md4.o \
	$(MAKRONCAST_SRC)/common/memory.o \
	$(MAKRONCAST_SRC)/common/wrappers.o \
	$(MAKRONCAST_SRC)/common/movemsg.o \
	$(MAKRONCAST_SRC)/common/netchan.o \
	$(MAKRONCAST_SRC)/common/pmove.o \
	$(MAKRONCAST_SRC)/common/shared/rand.o \
	$(MAKRONCAST_SRC)/common/shared/flash.o \
	$(MAKRONCAST_SRC)/common/shared/shared.o

# Game Code
GAME_OBJS_ := \
	$(MAKRONCAST_SRC)/game/g_ai.o \
	$(MAKRONCAST_SRC)/game/g_chase.o \
	$(MAKRONCAST_SRC)/game/g_combat.o \
	$(MAKRONCAST_SRC)/game/g_cmds.o \
	$(MAKRONCAST_SRC)/game/g_func.o \
	$(MAKRONCAST_SRC)/game/g_items.o \
	$(MAKRONCAST_SRC)/game/g_main.o \
	$(MAKRONCAST_SRC)/game/g_misc.o \
	$(MAKRONCAST_SRC)/game/g_monster.o \
	$(MAKRONCAST_SRC)/game/g_phys.o \
	$(MAKRONCAST_SRC)/game/g_spawn.o \
	$(MAKRONCAST_SRC)/game/g_svcmds.o \
	$(MAKRONCAST_SRC)/game/g_target.o \
	$(MAKRONCAST_SRC)/game/g_trigger.o \
	$(MAKRONCAST_SRC)/game/g_turret.o \
	$(MAKRONCAST_SRC)/game/g_utils.o \
	$(MAKRONCAST_SRC)/game/g_weapon.o \
	$(MAKRONCAST_SRC)/game/monster/berserker/berserker.o \
	$(MAKRONCAST_SRC)/game/monster/boss2/boss2.o \
	$(MAKRONCAST_SRC)/game/monster/boss3/boss3.o \
	$(MAKRONCAST_SRC)/game/monster/boss3/boss31.o \
	$(MAKRONCAST_SRC)/game/monster/boss3/boss32.o \
	$(MAKRONCAST_SRC)/game/monster/brain/brain.o \
	$(MAKRONCAST_SRC)/game/monster/chick/chick.o \
	$(MAKRONCAST_SRC)/game/monster/flipper/flipper.o \
	$(MAKRONCAST_SRC)/game/monster/float/float.o \
	$(MAKRONCAST_SRC)/game/monster/flyer/flyer.o \
	$(MAKRONCAST_SRC)/game/monster/gladiator/gladiator.o \
	$(MAKRONCAST_SRC)/game/monster/gunner/gunner.o \
	$(MAKRONCAST_SRC)/game/monster/hover/hover.o \
	$(MAKRONCAST_SRC)/game/monster/infantry/infantry.o \
	$(MAKRONCAST_SRC)/game/monster/insane/insane.o \
	$(MAKRONCAST_SRC)/game/monster/medic/medic.o \
	$(MAKRONCAST_SRC)/game/monster/mutant/mutant.o \
	$(MAKRONCAST_SRC)/game/monster/parasite/parasite.o \
	$(MAKRONCAST_SRC)/game/monster/soldier/soldier.o \
	$(MAKRONCAST_SRC)/game/monster/supertank/supertank.o \
	$(MAKRONCAST_SRC)/game/monster/tank/tank.o \
	$(MAKRONCAST_SRC)/game/monster/misc/move.o \
	$(MAKRONCAST_SRC)/game/player/client.o \
	$(MAKRONCAST_SRC)/game/player/hud.o \
	$(MAKRONCAST_SRC)/game/player/trail.o \
	$(MAKRONCAST_SRC)/game/player/view.o \
	$(MAKRONCAST_SRC)/game/player/weapon.o \
	$(MAKRONCAST_SRC)/game/savegame/savegame.o

# Client
CLIENT_OBJS_ := \
	$(MAKRONCAST_SRC)/backends/video/cin/cin.o \
	$(MAKRONCAST_SRC)/backends/video/cin/format_cin.o \
	$(MAKRONCAST_SRC)/backends/video/cin/roq_software.o \
	$(MAKRONCAST_SRC)/backends/video/cin/roq.o \
	$(MAKRONCAST_SRC)/client/cl_console.o \
	$(MAKRONCAST_SRC)/client/cl_cvar.o \
	$(MAKRONCAST_SRC)/client/cl_download.o \
	$(MAKRONCAST_SRC)/client/cl_effects.o \
	$(MAKRONCAST_SRC)/client/cl_entities.o \
	$(MAKRONCAST_SRC)/client/cl_image.o \
	$(MAKRONCAST_SRC)/client/cl_input.o \
	$(MAKRONCAST_SRC)/client/cl_inventory.o \
	$(MAKRONCAST_SRC)/client/cl_keyboard.o \
	$(MAKRONCAST_SRC)/client/cl_lights.o \
	$(MAKRONCAST_SRC)/client/cl_main.o \
	$(MAKRONCAST_SRC)/client/cl_metrics.o \
	$(MAKRONCAST_SRC)/client/cl_network.o \
	$(MAKRONCAST_SRC)/client/cl_parse.o \
	$(MAKRONCAST_SRC)/client/cl_particles.o \
	$(MAKRONCAST_SRC)/client/cl_prediction.o \
	$(MAKRONCAST_SRC)/client/cl_screen.o \
	$(MAKRONCAST_SRC)/client/cl_tempentities.o \
	$(MAKRONCAST_SRC)/client/cl_view.o \
	$(MAKRONCAST_SRC)/client/menu/ui_main.o \
	$(MAKRONCAST_SRC)/client/menu/ui_script.o \
	$(MAKRONCAST_SRC)/backends/video/vid.o \
	$(MAKRONCAST_SRC)/backends/video/display/vid_main.o \
	$(MAKRONCAST_SRC)/backends/input/in_main.o

# Server Jobs
SERVER_OBJS_ := \
	$(MAKRONCAST_SRC)/server/sv_cmd.o \
	$(MAKRONCAST_SRC)/server/sv_conless.o \
	$(MAKRONCAST_SRC)/server/sv_entities.o \
	$(MAKRONCAST_SRC)/server/sv_game.o \
	$(MAKRONCAST_SRC)/server/sv_init.o \
	$(MAKRONCAST_SRC)/server/sv_main.o \
	$(MAKRONCAST_SRC)/server/sv_save.o \
	$(MAKRONCAST_SRC)/server/sv_send.o \
	$(MAKRONCAST_SRC)/server/sv_user.o \
	$(MAKRONCAST_SRC)/server/sv_world.o

# Sound
ifeq ($(WITH_SOUND), yes)
	SOUND_CORE_OBJS_ := \
		$(MAKRONCAST_SRC)/client/sound/sound.o \
		$(MAKRONCAST_SRC)/backends/sound/snd_cvar.o \
		$(MAKRONCAST_SRC)/backends/sound/files/ogg.o \
		$(MAKRONCAST_SRC)/backends/sound/files/wav.o \
		$(MAKRONCAST_SRC)/backends/sound/codecs/stb_vorbis.o \
		$(MAKRONCAST_SRC)/backends/sound/snd_main.o \
		$(MAKRONCAST_SRC)/backends/sound/music/music_main.o \
		$(MAKRONCAST_SRC)/backends/sound/files/adpcm.o \
		$(MAKRONCAST_SRC)/backends/sound/codecs/adpcm_sfx.o \
		$(MAKRONCAST_SRC)/backends/sound/codecs/adpcm_music.o

	SOUND_OBJS_ = $(SOUND_CORE_OBJS_) $(SOUND_PLATFORM_OBJS_)
	else
		SOUND_OBJS_ := \
			$(MAKRONCAST_SRC)/backends/sound/snd_null.o \
			$(MAKRONCAST_SRC)/backends/sound/music/music_null.o
	endif

# Software Refresh
SOFT_REFRESH_OBJS_ := \
	$(MAKRONCAST_SRC)/backends/video/soft/sw_aclip.o \
	$(MAKRONCAST_SRC)/backends/video/soft/sw_alias.o \
	$(MAKRONCAST_SRC)/backends/video/soft/sw_bsp.o \
	$(MAKRONCAST_SRC)/backends/video/soft/sw_cvar.o \
	$(MAKRONCAST_SRC)/backends/video/soft/sw_draw.o \
	$(MAKRONCAST_SRC)/backends/video/soft/sw_edge.o \
	$(MAKRONCAST_SRC)/backends/video/soft/sw_image.o \
	$(MAKRONCAST_SRC)/backends/video/soft/sw_light.o \
	$(MAKRONCAST_SRC)/backends/video/soft/sw_lut.o \
	$(MAKRONCAST_SRC)/backends/video/soft/sw_main.o \
	$(MAKRONCAST_SRC)/backends/video/soft/sw_misc.o \
	$(MAKRONCAST_SRC)/backends/video/soft/sw_model.o \
	$(MAKRONCAST_SRC)/backends/video/soft/sw_part.o \
	$(MAKRONCAST_SRC)/backends/video/soft/sw_poly.o \
	$(MAKRONCAST_SRC)/backends/video/soft/sw_polyset.o \
	$(MAKRONCAST_SRC)/backends/video/soft/sw_rast.o \
	$(MAKRONCAST_SRC)/backends/video/soft/sw_scan.o \
	$(MAKRONCAST_SRC)/backends/video/soft/sw_sprite.o \
	$(MAKRONCAST_SRC)/backends/video/soft/sw_surf.o

# GL Refresh
GL_OBJS_ := \
	$(MAKRONCAST_SRC)/backends/video/gl1/gl1_atlas.o \
	$(MAKRONCAST_SRC)/backends/video/gl1/gl1_buffer.o \
	$(MAKRONCAST_SRC)/backends/video/gl1/gl1_cvar.o \
	$(MAKRONCAST_SRC)/backends/video/gl1/gl1_draw.o \
	$(MAKRONCAST_SRC)/backends/video/gl1/gl1_image.o \
	$(MAKRONCAST_SRC)/backends/video/gl1/gl1_light.o \
	$(MAKRONCAST_SRC)/backends/video/gl1/gl1_lightmap.o \
	$(MAKRONCAST_SRC)/backends/video/gl1/gl1_main.o \
	$(MAKRONCAST_SRC)/backends/video/gl1/gl1_mesh.o \
	$(MAKRONCAST_SRC)/backends/video/gl1/gl1_misc.o \
	$(MAKRONCAST_SRC)/backends/video/gl1/gl1_model.o \
	$(MAKRONCAST_SRC)/backends/video/gl1/gl1_scrap.o \
	$(MAKRONCAST_SRC)/backends/video/gl1/gl1_surf.o \
	$(MAKRONCAST_SRC)/backends/video/gl1/gl1_warp.o

# Refresh files (Common to both)
REFRESH_FILES_OBJS_ := \
	$(MAKRONCAST_SRC)/backends/video/utils/common.o \
	$(MAKRONCAST_SRC)/backends/video/textures/palette.o \
	$(MAKRONCAST_SRC)/backends/video/models/models.o \
	$(MAKRONCAST_SRC)/backends/video/textures/pcx.o \
	$(MAKRONCAST_SRC)/backends/video/textures/wal.o \
	$(MAKRONCAST_SRC)/backends/video/models/pvs.o \
	$(MAKRONCAST_SRC)/backends/video/textures/stb.o \
	$(MAKRONCAST_SRC)/backends/video/models/particles.o

# Refresh Managers (Common to both)
REFRESH_MANAGER_OBJS_ := \
	$(MAKRONCAST_SRC)/backends/video/refresh/r_image.o \
	$(MAKRONCAST_SRC)/backends/video/refresh/r_model.o \
	$(MAKRONCAST_SRC)/backends/video/refresh/r_light.o \
	$(MAKRONCAST_SRC)/backends/video/refresh/r_cull.o \
	$(MAKRONCAST_SRC)/backends/video/refresh/r_sky.o \
	$(MAKRONCAST_SRC)/backends/video/refresh/r_warp.o \
	$(MAKRONCAST_SRC)/backends/video/refresh/r_misc.o \
	$(MAKRONCAST_SRC)/backends/video/refresh/r_cvar.o \
	$(MAKRONCAST_SRC)/backends/video/refresh/r_shadows.o

# Bridge metrics (debug-only objects)
ifeq ($(MODE),debug)
	METRICS_OBJS_ := \
		$(MAKRONCAST_SRC)/backends/metrics/metrics.o \
		$(MAKRONCAST_SRC)/backends/metrics/metrics_dispatcher.o \
		$(MAKRONCAST_SRC)/backends/ram/metrics_ram.o \
		$(MAKRONCAST_SRC)/backends/video/display/metrics_vram.o
else
	METRICS_OBJS_ :=
endif

# cvars_stub siempre-enlazado (los 100+ callsites referencian cl_stats_*)
METRICS_STUB_OBJS_ := \
	$(MAKRONCAST_SRC)/backends/metrics/cvars_stub.o

# Composite lists
CORE_OBJS_LIST = \
	$(PLATFORM_OBJS_) \
	$(BACKEND_OBJS_) \
	$(COMMON_OBJS_) \
	$(METRICS_OBJS_) \
	$(METRICS_STUB_OBJS_) \
	$(CLIENT_OBJS_) \
	$(CLIENT_PLATFORM_OBJS_) \
	$(GAME_OBJS_) \
	$(SERVER_OBJS_) \
	$(SOUND_OBJS_) \
	$(REFRESH_FILES_OBJS_) \
	$(REFRESH_MANAGER_OBJS_)
