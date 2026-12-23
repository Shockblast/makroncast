# ----------
# Makroncast Common Object Definitions
# ----------

MAKRONCAST_SRC := src

ifeq ($(WITH_RAMCAST_WRAP), yes)
# Linker --wrap routing: third-party malloc/free/calloc/realloc/memalign go
# through libramcast_wrap_* (generic interceptors, ramcast repo) with
# Makroncast policy (TAG_LIBS + cinema fallback) registered by
# MEM_WrapInit() in wrappers.c. WITH_RAMCAST_WRAP=no keeps the libs linked
# but drops the --wrap flags (pure libc: Valgrind/ASAN clean).
WRAP_LDFLAGS := -Wl,--wrap=malloc -Wl,--wrap=free -Wl,--wrap=calloc -Wl,--wrap=realloc -Wl,--wrap=memalign
else
WRAP_LDFLAGS :=
endif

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
	$(MAKRONCAST_SRC)/common/vmusave.o \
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
	$(MAKRONCAST_SRC)/game/savegame/savegame.o \
	$(MAKRONCAST_SRC)/game/savegame/savegame_vmu.o \
	$(MAKRONCAST_SRC)/game/savegame/savegame_vmubuild.o \
	$(MAKRONCAST_SRC)/game/savegame/savegame_vmuapply.o

# Client
CLIENT_OBJS_ := \
	$(MAKRONCAST_SRC)/backends/video/cin/player.o \
	$(MAKRONCAST_SRC)/backends/video/cin/cin.o \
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
	$(MAKRONCAST_SRC)/server/sv_savevmu.o \
	$(MAKRONCAST_SRC)/server/sv_send.o \
	$(MAKRONCAST_SRC)/server/sv_user.o \
	$(MAKRONCAST_SRC)/server/sv_world.o

# Sound: off → null backends (silent) plus cvar registration; otherwise the
# core engine plus the platform backend (ALDC/AICA on DC, desktop OpenAL).
ifeq ($(SND_BACKEND),off)
	SOUND_OBJS_ := \
		$(MAKRONCAST_SRC)/backends/sound/snd_cvar.o \
		$(MAKRONCAST_SRC)/backends/sound/snd_null.o \
		$(MAKRONCAST_SRC)/backends/sound/music/music_null.o
else
	SOUND_CORE_OBJS_ := \
		$(MAKRONCAST_SRC)/client/sound/sound.o \
		$(MAKRONCAST_SRC)/backends/sound/snd_cvar.o \
		$(MAKRONCAST_SRC)/backends/sound/files/wav.o \
		$(MAKRONCAST_SRC)/backends/sound/snd_main.o \
		$(MAKRONCAST_SRC)/backends/sound/music/music_main.o \
		$(MAKRONCAST_SRC)/backends/sound/files/adpcm.o \
		$(MAKRONCAST_SRC)/backends/sound/codecs/adpcm_sfx.o \
		$(MAKRONCAST_SRC)/backends/sound/codecs/adpcm_music.o \
		$(MAKRONCAST_SRC)/backends/sound/sfx_stream.o

	SOUND_OBJS_ = $(SOUND_CORE_OBJS_) $(SOUND_PLATFORM_OBJS_)
endif

# GL Refresh
GL_OBJS_ := \
	$(MAKRONCAST_SRC)/backends/video/gl/gl_atlas.o \
	$(MAKRONCAST_SRC)/backends/video/gl/gl_buffer.o \
	$(MAKRONCAST_SRC)/backends/video/gl/gl_cvar.o \
	$(MAKRONCAST_SRC)/backends/video/gl/gl_draw.o \
	$(MAKRONCAST_SRC)/backends/video/gl/gl_flare.o \
	$(MAKRONCAST_SRC)/backends/video/gl/gl_image.o \
	$(MAKRONCAST_SRC)/backends/video/gl/gl_light.o \
	$(MAKRONCAST_SRC)/backends/video/gl/gl_lightmap.o \
	$(MAKRONCAST_SRC)/backends/video/gl/gl_main.o \
	$(MAKRONCAST_SRC)/backends/video/gl/gl_mesh.o \
	$(MAKRONCAST_SRC)/backends/video/gl/gl_misc.o \
	$(MAKRONCAST_SRC)/backends/video/gl/gl_scrap.o \
	$(MAKRONCAST_SRC)/backends/video/gl/gl_surf.o \
	$(MAKRONCAST_SRC)/backends/video/gl/gl_warp.o

# Refresh files (Common to both)
REFRESH_FILES_OBJS_ := \
	$(MAKRONCAST_SRC)/backends/video/models/models.o \
	$(MAKRONCAST_SRC)/backends/video/models/model_validate.o \
	$(MAKRONCAST_SRC)/backends/video/models/fanstrip.o \
	$(MAKRONCAST_SRC)/backends/video/models/mcmd2.o \
	$(MAKRONCAST_SRC)/backends/video/models/particles.o \
	$(MAKRONCAST_SRC)/backends/video/models/pvs.o \
	$(MAKRONCAST_SRC)/backends/video/textures/pcx.o \
	$(MAKRONCAST_SRC)/backends/video/textures/loader.o \
	$(MAKRONCAST_SRC)/backends/video/textures/wal.o \
	$(MAKRONCAST_SRC)/backends/video/utils/resize.o \
	$(MAKRONCAST_SRC)/backends/video/utils/common.o \

# Refresh Managers (Common to both)
REFRESH_MANAGER_OBJS_ := \
	$(MAKRONCAST_SRC)/backends/video/refresh/r_flare.o \
	$(MAKRONCAST_SRC)/backends/video/refresh/r_palette.o \
	$(MAKRONCAST_SRC)/backends/video/refresh/r_image.o \
	$(MAKRONCAST_SRC)/backends/video/refresh/r_model.o \
	$(MAKRONCAST_SRC)/backends/video/refresh/r_light.o \
	$(MAKRONCAST_SRC)/backends/video/refresh/r_lmatlas.o \
	$(MAKRONCAST_SRC)/backends/video/refresh/r_lmdyn.o \
	$(MAKRONCAST_SRC)/backends/video/refresh/r_cull.o \
	$(MAKRONCAST_SRC)/backends/video/refresh/r_sky.o \
	$(MAKRONCAST_SRC)/backends/video/refresh/r_warp.o \
	$(MAKRONCAST_SRC)/backends/video/refresh/r_world.o \
	$(MAKRONCAST_SRC)/backends/video/refresh/r_alias.o \
	$(MAKRONCAST_SRC)/backends/video/refresh/r_misc.o \
	$(MAKRONCAST_SRC)/backends/video/refresh/r_cvar.o \
	$(MAKRONCAST_SRC)/backends/video/refresh/r_particle.o \
	$(MAKRONCAST_SRC)/backends/video/refresh/r_shadows.o

# Refresh Loaders (Common to both): BSP/IBSP + MCB1 + lightmap geometry.
# Renderer-agnostic geometry builders shared by the GL and native-PVR builds.
REFRESH_LOADER_OBJS_ := \
	$(MAKRONCAST_SRC)/backends/video/refresh/r_bsp.o \
	$(MAKRONCAST_SRC)/backends/video/refresh/r_mcbsp.o \
	$(MAKRONCAST_SRC)/backends/video/refresh/r_lightmap.o

# Diagnostics + metrics (debug-only objects; release has none of this)
ifeq ($(MODE),debug)
	DIAG_OBJS_ := \
		$(MAKRONCAST_SRC)/backends/diag/diag.o \
		$(MAKRONCAST_SRC)/backends/diag/diag_report.o \
		$(MAKRONCAST_SRC)/client/cl_diag.o \
		$(MAKRONCAST_SRC)/client/cl_metrics.o \
		$(MAKRONCAST_SRC)/backends/filesystem/fs_sd.o
	METRICS_OBJS_ := \
		$(MAKRONCAST_SRC)/backends/metrics/metrics.o \
		$(MAKRONCAST_SRC)/backends/metrics/metrics_load.o \
		$(MAKRONCAST_SRC)/backends/metrics/metrics_dispatcher.o \
		$(MAKRONCAST_SRC)/backends/metrics/cvars_stub.o \
		$(MAKRONCAST_SRC)/backends/ram/metrics_ram.o \
		$(MAKRONCAST_SRC)/backends/video/display/metrics_vram.o \
		$(MAKRONCAST_SRC)/backends/video/display/metrics_pvr.o \
		$(MAKRONCAST_SRC)/backends/video/display/metrics_perfctr.o
else
	DIAG_OBJS_ :=
	METRICS_OBJS_ :=
endif

# Composite lists
CORE_OBJS_LIST = \
	$(PLATFORM_OBJS_) \
	$(BACKEND_OBJS_) \
	$(COMMON_OBJS_) \
	$(DIAG_OBJS_) \
	$(METRICS_OBJS_) \
	$(CLIENT_OBJS_) \
	$(CLIENT_PLATFORM_OBJS_) \
	$(GAME_OBJS_) \
	$(SERVER_OBJS_) \
	$(SOUND_OBJS_) \
	$(REFRESH_FILES_OBJS_) \
	$(REFRESH_LOADER_OBJS_) \
	$(REFRESH_MANAGER_OBJS_)
