# ----------
# Makroncast Object Definitions
# ----------

# Backend / Dreamcast Specific
DREAMCAST_OBJS_ := \
	src/backends/dreamcast/main.o \
	src/backends/dreamcast/system.o \
	src/backends/dreamcast/misc.o \
	src/backends/dreamcast/network.o

# Common Jobs
COMMON_OBJS_ := \
	src/common/argproc.o \
	src/common/clientserver.o \
	src/common/cmdparser.o \
	src/common/collision.o \
	src/common/crc.o \
	src/common/cvar.o \
	src/common/filesystem.o \
	src/common/frame.o \
	src/common/glob.o \
	src/common/md4.o \
	src/common/memory.o \
	src/common/metrics.o \
	src/common/movemsg.o \
	src/common/netchan.o \
	src/common/pmove.o \
	src/common/shared/rand.o \
	src/common/shared/flash.o \
	src/common/shared/shared.o

# Game Code
GAME_OBJS_ := \
	src/game/g_ai.o \
	src/game/g_chase.o \
	src/game/g_combat.o \
	src/game/g_cmds.o \
	src/game/g_func.o \
	src/game/g_items.o \
	src/game/g_main.o \
	src/game/g_misc.o \
	src/game/g_monster.o \
	src/game/g_phys.o \
	src/game/g_spawn.o \
	src/game/g_svcmds.o \
	src/game/g_target.o \
	src/game/g_trigger.o \
	src/game/g_turret.o \
	src/game/g_utils.o \
	src/game/g_weapon.o \
	src/game/monster/berserker/berserker.o \
	src/game/monster/boss2/boss2.o \
	src/game/monster/boss3/boss3.o \
	src/game/monster/boss3/boss31.o \
	src/game/monster/boss3/boss32.o \
	src/game/monster/brain/brain.o \
	src/game/monster/chick/chick.o \
	src/game/monster/flipper/flipper.o \
	src/game/monster/float/float.o \
	src/game/monster/flyer/flyer.o \
	src/game/monster/gladiator/gladiator.o \
	src/game/monster/gunner/gunner.o \
	src/game/monster/hover/hover.o \
	src/game/monster/infantry/infantry.o \
	src/game/monster/insane/insane.o \
	src/game/monster/medic/medic.o \
	src/game/monster/mutant/mutant.o \
	src/game/monster/parasite/parasite.o \
	src/game/monster/soldier/soldier.o \
	src/game/monster/supertank/supertank.o \
	src/game/monster/tank/tank.o \
	src/game/monster/misc/move.o \
	src/game/player/client.o \
	src/game/player/hud.o \
	src/game/player/trail.o \
	src/game/player/view.o \
	src/game/player/weapon.o \
	src/game/savegame/savegame.o

# Client Jobs
CLIENT_OBJS_ := \
	src/client/cl_cin.o \
	src/client/cl_console.o \
	src/client/cl_download.o \
	src/client/cl_effects.o \
	src/client/cl_entities.o \
	src/client/cl_image.o \
	src/client/cl_input.o \
	src/client/cl_inventory.o \
	src/client/cl_keyboard.o \
	src/client/cl_lights.o \
	src/client/cl_main.o \
	src/client/cl_memory.o \
	src/client/cl_metrics.o \
	src/client/cl_network.o \
	src/client/cl_parse.o \
	src/client/cl_particles.o \
	src/client/cl_prediction.o \
	src/client/cl_screen.o \
	src/client/cl_tempentities.o \
	src/client/cl_view.o \
	src/client/menu/ui_main.o \
	src/client/menu/ui_script.o \
	src/client/input/maple.o \
	src/client/vid/vid_dc_impl.o \
	src/client/vid/vid.o

# Server Jobs
SERVER_OBJS_ := \
	src/server/sv_cmd.o \
	src/server/sv_conless.o \
	src/server/sv_entities.o \
	src/server/sv_game.o \
	src/server/sv_init.o \
	src/server/sv_main.o \
	src/server/sv_save.o \
	src/server/sv_send.o \
	src/server/sv_user.o \
	src/server/sv_world.o

# Sound used by the client
ifeq ($(WITH_SOUND), yes)
	SOUND_OBJS_ := \
		src/client/sound/snd_kos.o \
		src/client/sound/adpcm.o \
		src/client/sound/ogg.o \
		src/client/sound/wave.o \
		src/client/sound/sound.o
else
	SOUND_OBJS_ := \
		src/client/sound/s_null.o
endif

# Definition of Renderer Specific Objects
ifeq ($(WITH_VIDEO), yes)
	SOFT_REFRESH_OBJS_ := \
		src/client/refresh/soft/sw_aclip.o \
		src/client/refresh/soft/sw_alias.o \
		src/client/refresh/soft/sw_bsp.o \
		src/client/refresh/soft/sw_draw.o \
		src/client/refresh/soft/sw_edge.o \
		src/client/refresh/soft/sw_image.o \
		src/client/refresh/soft/sw_light.o \
		src/client/refresh/soft/sw_main.o \
		src/client/refresh/soft/sw_misc.o \
		src/client/refresh/soft/sw_model.o \
		src/client/refresh/soft/sw_part.o \
		src/client/refresh/soft/sw_poly.o \
		src/client/refresh/soft/sw_polyset.o \
		src/client/refresh/soft/sw_rast.o \
		src/client/refresh/soft/sw_scan.o \
		src/client/refresh/soft/sw_sprite.o \
		src/client/refresh/soft/sw_surf.o

	GL_REFRESH_OBJS_ := \
		src/client/refresh/gl/gl_buffer.o \
		src/client/refresh/gl/gl_draw.o \
		src/client/refresh/gl/gl_image.o \
		src/client/refresh/gl/gl_light.o \
		src/client/refresh/gl/gl_lightmap.o \
		src/client/refresh/gl/gl_main.o \
		src/client/refresh/gl/gl_mesh.o \
		src/client/refresh/gl/gl_misc.o \
		src/client/refresh/gl/gl_model.o \
		src/client/refresh/gl/gl_scrap.o \
		src/client/refresh/gl/gl_surf.o \
		src/client/refresh/gl/gl_warp.o \
		src/client/refresh/gl/gl_kos.o \
		src/client/refresh/gl/qgl.o
else
	SOFT_REFRESH_OBJS_ := \
		src/client/vid/ref_null.o
	GL_REFRESH_OBJS_ := \
		src/client/vid/ref_null.o
endif

# Refresh files (Common to both)
REFRESH_FILES_OBJS_ := \
	src/client/refresh/files/palette.o \
	src/client/refresh/files/common.o \
	src/client/refresh/files/surf.o \
	src/client/refresh/files/models.o \
	src/client/refresh/files/pcx.o \
	src/client/refresh/files/wal.o \
	src/client/refresh/files/pvs.o \
	src/client/refresh/files/stb.o

# Composite lists
CORE_OBJS_LIST = $(DREAMCAST_OBJS_) $(COMMON_OBJS_) $(CLIENT_OBJS_) $(GAME_OBJS_) $(SERVER_OBJS_) $(SOUND_OBJS_) $(REFRESH_FILES_OBJS_)
