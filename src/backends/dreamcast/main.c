/*
 * Copyright (C) 1997-2001 Id Software, Inc.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA
 * 02111-1307, USA.
 *
 * =======================================================================
 *
 * This file is the starting point of the program. It does some platform
 * specific initialization stuff and calls the common initialization code.
 *
 * =======================================================================
 */

#include <kos.h>
#include <kos/dbgio.h>
#include <stdlib.h>
#include <string.h>

#include "../../common/header/common.h"
#include <dc/pvr.h>
#include <dc/maple/controller.h>
#include <dc/sound/sound.h>

#include "../../common/header/metrics.h"
#include "../../common/header/memory.h"

/* Global Memory Islands */
mem_island_t sys_island;
mem_island_t map_island;
mem_island_t renderer_island;
mem_island_t framebuffer_island;
mem_island_t renderer_temp_island;
mem_island_t surface_cache_island;
mem_island_t texture_island;
mem_island_t ui_island;
mem_island_t temp_island;
mem_island_t cinematic_island;
mem_island_t sound_island;
mem_island_t model_island;
mem_island_t libs_island;
mem_island_t client_island;
mem_island_t cvar_island;
mem_island_t cmd_island;
mem_island_t var_island;
mem_island_t game_island;
mem_island_t level_island;
mem_island_t managed_island;
mem_island_t stack_island;     /* Island for the main thread stack */
mem_island_t globals_island;   /* Island for converted global arrays */

// [DC] Game Thread attributes
typedef struct {
	int argc;
	char **argv;
} game_args_t;

void DC_Debug(const char *fmt, ...);
extern uint32_t _arch_mem_top; /* From KOS arch.h */

// Initialize KallistiOS flags in global scope to be visible at startup
// Removed INIT_DEFAULT to prevent potential implicit video initialization
// We need IRQ, THD_PREEMPT (threading), and potentially NET.
// We avoid INIT_VIDEO or things that might trigger pvr_init_defaults.

/*
    KOS Initialization Flags (Source: kos/init.h & arch/init_flags.h)
    -----------------------------------------------------------------
    INIT_NONE          0x00000000  // Don't init optional things
    INIT_IRQ           0x00000001  // Enable IRQs at startup
    INIT_NET           0x00000002  // Enable built-in networking
    INIT_MALLOCSTATS   0x00000004  // Enable malloc statistics
    INIT_QUIET         0x00000008  // Disable dbgio
    INIT_EXPORT        0x00000010  // Export kernel symbols/dynamic libs

    INIT_FS_ROMDISK    0x00000020  // Enable support for romdisks
    INIT_FS_RAMDISK    0x00000040  // Enable support for ramdisk VFS
    INIT_FS_PTY        0x00000080  // Enable support for PTY VFS
    INIT_FS_NULL       0x00000100  // Enable support for /dev/null VFS
    INIT_FS_RND        0x00000200  // Enable support for /dev/urandom VFS
    INIT_NO_SHUTDOWN   0x00000400  // Disable hardware shutdown

    Arch Specific (Dreamcast)
    -------------------------
    INIT_CONTROLLER    0x00004000  // Enable Controller maple driver
    INIT_KEYBOARD      0x00008000  // Enable Keyboard maple driver
    INIT_MOUSE         0x00010000  // Enable Mouse maple driver
    INIT_LIGHTGUN      0x00020000  // Enable Lightgun maple driver
    INIT_VMU           0x00040000  // Enable VMU maple driver
    INIT_PURUPURU      0x00080000  // Enable Puru Puru maple driver
    INIT_SIP           0x00100000  // Enable Sound input maple driver
    INIT_DREAMEYE      0x00200000  // Enable DreamEye maple driver
    INIT_CDROM         0x00100000  // Enable CD-ROM support (fs_iso9660)
    
    INIT_MAPLE_ALL     (All Maple Drivers)
    INIT_DEFAULT_ARCH  (INIT_MAPLE_ALL | INIT_CDROM)
*/

KOS_INIT_FLAGS(
	INIT_IRQ |
	INIT_NET |
	INIT_THD_PREEMPT |
	INIT_CDROM |
	INIT_CONTROLLER
);

// Safety handler: executed whenever the program terminates (exit or return)
void halt_execution(void) {
	DC_Debug("DEBUG: Execution halted (atexit). Entering infinite loop to read logs.\n");
	while(1) { timer_spin_sleep(1000); }
}

static void *game_thread(void *param) {
	game_args_t *args = (game_args_t *)param;

	DC_Debug("DEBUG: Starting game_thread. Calling Qcommon_Init...\n");
	DC_Debug("DEBUG: Address of Qcommon_Init: %p\n", Qcommon_Init);
	// Initialize the game (never returns)
	Qcommon_Init(args->argc, args->argv);
	DC_Debug("DEBUG: Qcommon_Init returned unexpectedly. The game has finished or crashed.\n");
	return NULL;
}

int main(int argc, char **argv)
{
	// Register stop function to prevent automatic restarts
	atexit(halt_execution);

	// Use "scif" for serial port output (visible in emulator log).
	dbgio_init();
	dbgio_dev_select("scif");

	// Disable output buffer (stdout/stderr) so messages
	// appear immediately in the SCIF console.
	setbuf(stdout, NULL);
	setbuf(stderr, NULL);

	/* 0. Protect Binary and Stack regions */
	size_t stack_size = MEM_MB(1) + MEM_KB(512);
	size_t safety_margin = MEM_KB(128); // 128KB margin for KOS main thread. Reclaims ~900KB.

	// Initialize ramcast memory system
	Mem_SetStackSafetyMargin(safety_margin);
	Mem_Init();

	/* --- LAYER 1: STATIC DATA (Never cleared) --- */

	/* Create Stack Island to monitor health */
	stack_island = Mem_CreateIsland("StackPool", stack_size, RC_TAG_SYSTEM, ISL_STATIC);

	/* Globals Island: Centralizing fixed chunks from BSS */
	globals_island = Mem_CreateIsland("GlobalPersist", MEM_MB(1) + MEM_KB(512), TAG_GLOBALS, ISL_STATIC);

	/* System Pool - FS Cache and internal buffers */
	sys_island = Mem_CreateIsland("SystemPool", MEM_KB(384), TAG_SYSTEM, ISL_STATIC);
	
	/* RenderPersist: Truly persistent data (Colormaps, Gamma tables, etc). */
	renderer_island = Mem_CreateIsland("RenderPersist", MEM_MB(1), TAG_RENDER_STATIC, ISL_STATIC);
	
	/* UIPool: Persistent pics, fonts and icons (never cleared) */
	ui_island = Mem_CreateIsland("UIPool", MEM_KB(512), TAG_UI, ISL_STATIC);

	/* Cvar and Cmd Pools */
	cvar_island = Mem_CreateIsland("CvarPool", MEM_KB(64), TAG_CVAR, ISL_STATIC);
	cmd_island = Mem_CreateIsland("CmdPool", MEM_KB(64), TAG_CMD, ISL_STATIC);
	libs_island = Mem_CreateIsland("LibsPool", MEM_KB(64), TAG_LIBS, ISL_STATIC);

	if (!stack_island || !sys_island || !renderer_island || !ui_island || !globals_island || !cvar_island || !cmd_island || !libs_island) {
		DC_Debug("CRITICAL ERROR: Could not create Static Layer Islands.\n");
		return -1;
	}

	/* --- LAYER 2: TRANSIENT DATA (Cleared per level) --- */

	/* Map Island (4.5MB) - Map/BSP data */
	map_island = Mem_CreateSequentialIsland("MapPool", MEM_MB(6), TAG_MAP, ISL_TRANSIENT);
	
	/* ModelPool: External and Alias models (per-map) */
	model_island = Mem_CreateIsland("ModelPool", MEM_MB(2), TAG_MODEL, ISL_TRANSIENT);

	/* Texture: Per-map textures (cleared per map) */
	texture_island = Mem_CreateIsland("TexturePool", MEM_MB(4), TAG_TEXTURE, ISL_TRANSIENT);
	
	/* SoundMicroCache: Tiny cache for UI/Essential sounds until AICA is ready */
	sound_island = Mem_CreateIsland("SoundMicroCache", MEM_KB(8), TAG_SOUND, ISL_TRANSIENT);

	/* ClientPool: Client-side game state */
	client_island = Mem_CreateIsland("ClientPool", MEM_KB(64), TAG_CLIENT, ISL_TRANSIENT);

	/* RenderTemp: Dedicated for map-specific working buffers (Edges, Surfs). */
	renderer_temp_island = Mem_CreateIsland("RenderTemp", MEM_MB(1), TAG_RENDER_TEMP, ISL_TRANSIENT);
	
	/* SurfaceCache: Dedicated island for the custom Quake 2 surface cache allocator. */
	surface_cache_island = Mem_CreateIsland("SurfaceCache", MEM_MB(2) + MEM_KB(512), TAG_SURFACE_CACHE, ISL_TRANSIENT);
	
	/* Cinematic Pool (1MB) - Pre-allocated for RoQ playback */
	cinematic_island = Mem_CreateIsland("CinematicPool", MEM_MB(1) + MEM_KB(128), TAG_CINEMATIC, ISL_TRANSIENT);

	/* Game and Level Pools: For game module allocations */
	game_island = Mem_CreateIsland("GamePool", MEM_MB(1), TAG_GAME, ISL_STATIC);
	level_island = Mem_CreateIsland("LevelPool", MEM_KB(512), TAG_LEVEL, ISL_TRANSIENT);

	/* VarPool: Small volatile strings/vars */
	var_island = Mem_CreateIsland("VarPool", MEM_KB(128), TAG_VAR, ISL_TRANSIENT);

	if (!map_island || !model_island || !texture_island || !sound_island || !client_island || 
	    !renderer_temp_island || !surface_cache_island || !cinematic_island || !game_island || 
	    !level_island || !var_island) {
		DC_Debug("CRITICAL ERROR: Could not create Transient Layer Islands.\n");
		return -1;
	}

	/* --- LAYER 3: VOLATILE / EMERGENCY (Cleared on res-change or overflow) --- */

	/* FramebufferPool: Dedicated for resolution-dependent buffers (FB, ZB). */
	framebuffer_island = Mem_CreateIsland("FramebufferPool", MEM_MB(1), TAG_FRAMEBUFFER, ISL_TRANSIENT);

	/* Global Temp Island (2MB) - General transients & fallback spillover */
	temp_island = Mem_CreateIsland("TempPool", MEM_MB(2), TAG_TEMP, ISL_TRANSIENT);

	if (!framebuffer_island || !temp_island) {
		DC_Debug("CRITICAL ERROR: Could not create Volatile Layer Islands.\n");
		return -1;
	}

	/* Link Fallbacks: If specialized islands fill up, they spill into Temp */
	Mem_SetFallback(model_island, temp_island);
	Mem_SetFallback(texture_island, temp_island);
	Mem_SetFallback(sound_island, temp_island);
	Mem_SetFallback(renderer_temp_island, temp_island);
	Mem_SetFallback(surface_cache_island, temp_island);
	Mem_SetFallback(framebuffer_island, temp_island);
	Mem_SetFallback(cinematic_island, temp_island);
	Mem_SetFallback(level_island, temp_island);

	/* --- LAYER 4: MANAGED HEAP (REMAINDER) --- */
	/* Total allocated in islands: ~28.5MB. */
	/* Managed Heap safely using 3MB. Total ~30.1MB. Binary + OS = ~1.4MB. */
	Mem_InitManagedHeap(MEM_MB(3));
	
	/* 
	 * Stack Pointer Allocation:
	 * We now allocate the stack buffer directly from our monitored island.
	 */
	void *thread_stack = Mem_IslandAlloc(stack_island, stack_size);
	if (!thread_stack) {
		DC_Debug("CRITICAL ERROR: Could not allocate stack from StackPool.\n");
		return -1;
	}

	/* FS Cache remains in SystemPool */
	void *fs_cache = Mem_IslandAlloc(sys_island, MEM_KB(256));
	if (!fs_cache) {
		DC_Debug("CRITICAL ERROR: Could not allocate FS Cache.\n");
		return -1;
	}

	Mem_DumpMap(); // Output the complete memory layout to console

	// Force arguments for Dreamcast.
	char *dc_argv[] = {
		"quake2",
		NULL
	};
	
	// Count arguments dynamically to avoid errors.
	int dc_argc = 0;
	while(dc_argv[dc_argc]) { dc_argc++; }

	DC_Debug("DEBUG: KallistiOS initialized. SCIF output active. Starting thread...\n");

	//timer_spin_sleep(100); // Safe pause (busy loop) to give the emulator time to show the log

	// Create a thread with the managed stack
	kthread_attr_t attr;
	DC_Debug("DEBUG: Setting up thread attributes...\n");
	Mem_Set(&attr, 0, sizeof(attr)); 
	
	attr.prio = PRIO_DEFAULT;
	attr.stack_size = stack_size;
	attr.stack_ptr = thread_stack; // Pass BASE address to KOS (it calculates Top internally)
	attr.label = "Quake2";

	game_args_t args = { dc_argc, dc_argv };
	
	DC_Debug("DEBUG: Calling thd_create_ex...\n");
	kthread_t *thd = thd_create_ex(&attr, game_thread, &args);

	if (!thd) {
		DC_Debug("CRITICAL ERROR: Could not create game thread. Out of memory?\n");
		return -1;
	}

	DC_Debug("DEBUG: Thread created (%p). Waiting for termination with thd_join...\n", thd);
	thd_join(thd, NULL);

	DC_Debug("DEBUG: Game thread finished correctly (thd_join). Main returning...\n");
	return 0;
}

size_t KOS_GetSystemUsedRam(void)
{
	// Returns total memory allocated by malloc (system heap)
	struct mallinfo mi = mallinfo();
	return mi.uordblks;
}
