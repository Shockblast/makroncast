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

/* Global Memory Islands are now defined in common/memory.c */

// [DC] Game Thread attributes
typedef struct {
	int argc;
	char **argv;
} game_args_t;

void Sys_DebugPrintf(const char *fmt, ...);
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
	Sys_DebugPrintf("DEBUG: Execution halted (atexit). Entering infinite loop to read logs.\n");
	while(1) { timer_spin_sleep(1000); }
}

static void *game_thread(void *param) {
	game_args_t *args = (game_args_t *)param;

	Sys_DebugPrintf("DEBUG: Starting game_thread. Calling Qcommon_Init...\n");
	Sys_DebugPrintf("DEBUG: Address of Qcommon_Init: %p\n", Qcommon_Init);
	
	// Setup FPU for optimized performance on Dreamcast
	Sys_SetupFPU();

	// Initialize the game (never returns)
	Qcommon_Init(args->argc, args->argv);
	Sys_DebugPrintf("DEBUG: Qcommon_Init returned unexpectedly. The game has finished or crashed.\n");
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
	size_t stack_size = MEM_MB(2);
	size_t safety_margin = MEM_KB(512); // 512KB margin for KOS main thread safety.

	// NEW: Reserve 2MB for KOS native heap before ramcast takes over.
	// This ensures KOS has room for thread structs, file handles, etc.
	void *kos_safe_heap = malloc(MEM_MB(2));
	if (kos_safe_heap) {
		Sys_DebugPrintf("DEBUG: Reserved 2MB for KOS native heap at %p\n", kos_safe_heap);
	}

	// Initialize ramcast memory system
	Mem_SetStackSafetyMargin(safety_margin);
	Mem_Init(0);

	/* --- DYNAMIC RAM DETECTION (Fase 5: RAM Architecture) --- */
	size_t total_ram = (size_t)_arch_mem_top - 0x8c000000;
	qboolean is_32mb = (total_ram > MEM_MB(16));

	size_t sys_size, globals_size, heap_size, hunk_size;

	if (is_32mb) {
		Sys_DebugPrintf("RAMCAST: 32MB detected. Using 'High Detail' memory profile.\n");
		sys_size     = MEM_KB(1024);
		stack_size   = MEM_MB(2);
		globals_size = MEM_MB(6);
		heap_size    = MEM_MB(10);
		hunk_size    = MEM_MB(10); // Initial hunk, can grow if sequential
	} else {
		Sys_DebugPrintf("RAMCAST: 16MB detected. Using 'Compatibility' memory profile.\n");
		sys_size     = MEM_KB(256);
		stack_size   = MEM_MB(1);
		globals_size = MEM_MB(2);
		heap_size    = MEM_MB(3);
		hunk_size    = MEM_MB(8);
	}

	/* --- LAYER 1: CRITICAL SYSTEM --- */
	sys_island = Mem_CreateIsland("SystemPool", sys_size, TAG_SYSTEM, ISL_STATIC);

	/* --- LAYER 2: PROTECTED STACK --- */
	stack_island = Mem_CreateIsland("StackPool", stack_size, RC_TAG_SYSTEM, ISL_STATIC);

	/* --- LAYER 3: PERSISTENT GLOBALS --- */
	globals_island = Mem_CreateIsland("GlobalPersist", globals_size, TAG_GLOBALS, ISL_STATIC);

	/* --- LAYER 4: MANAGED HEAP (ZONE) --- */
	Mem_InitManagedHeap(heap_size);

	/* --- LAYER 5: THE HUNK (Level Data) --- */
	hunk_island = Mem_CreateSequentialIsland("HunkPool", hunk_size, TAG_MAP, ISL_TRANSIENT);

	Sys_DebugPrintf("DEBUG: Memory Islands Adjusted for %d MB:\n", (int)(total_ram / MEM_MB(1)));
	Sys_DebugPrintf("  SystemPool:    %p (%zu KB)\n", sys_island, sys_size / 1024);
	Sys_DebugPrintf("  StackPool:     %p (%zu MB)\n", stack_island, stack_size / MEM_MB(1));
	Sys_DebugPrintf("  GlobalPersist: %p (%zu MB)\n", globals_island, globals_size / MEM_MB(1));
	Sys_DebugPrintf("  HunkPool:      %p (%zu MB)\n", hunk_island, hunk_size / MEM_MB(1));

	Sys_DebugPrintf("Islands initialized: sys=%p, stack=%p, globals=%p, hunk=%p\n", 
			 (void*)sys_island, (void*)stack_island, (void*)globals_island, (void*)hunk_island);

	/* 
	 * Safety Padding:
	 * Many legacy Quake II systems (like the software renderer) use 1-based 
	 * indexing by decrementing pointers (e.g., surfaces--). We allocate 
	 * a small padding at the start of islands to ensure these decremented 
	 * pointers still land within safe, allocated memory.
	 */
	Mem_IslandAlloc(sys_island, 256);
	Mem_IslandAlloc(hunk_island, 256);
	
	if (!stack_island || !sys_island || !globals_island || !hunk_island) {
		Sys_DebugPrintf("CRITICAL ERROR: Could not create Memory Islands.\n");
		return -1;
	}
	
	/* 
	 * Stack Pointer Allocation:
	 * We now allocate the stack buffer directly from our monitored island.
	 */
	void *thread_stack = Mem_IslandAlloc(stack_island, stack_size);
	if (!thread_stack) {
		Sys_DebugPrintf("CRITICAL ERROR: Could not allocate stack from StackPool.\n");
		return -1;
	}

	/* FS Cache remains in SystemPool */
	void *fs_cache = Mem_IslandAlloc(sys_island, MEM_KB(256));
	if (!fs_cache) {
		Sys_DebugPrintf("CRITICAL ERROR: Could not allocate FS Cache.\n");
		return -1;
	}

	// Force arguments for Dreamcast.
	char *dc_argv[] = {
		"quake2",
		NULL
	};
	
	// Count arguments dynamically to avoid errors.
	int dc_argc = 0;
	while(dc_argv[dc_argc]) { dc_argc++; }

	Sys_DebugPrintf("DEBUG: KallistiOS initialized. SCIF output active. Starting thread...\n");

	//timer_spin_sleep(100); // Safe pause (busy loop) to give the emulator time to show the log

	// Create a thread with the managed stack
	kthread_attr_t attr;
	Sys_DebugPrintf("DEBUG: Setting up thread attributes...\n");
	Mem_Set(&attr, 0, sizeof(attr)); 
	
	attr.prio = PRIO_DEFAULT;
	attr.stack_size = stack_size;
	attr.stack_ptr = thread_stack; // Pass BASE address to KOS (it calculates Top internally)
	attr.label = "Quake2";

	game_args_t args = { dc_argc, dc_argv };
	
	Sys_DebugPrintf("DEBUG: Calling thd_create_ex...\n");
	kthread_t *thd = thd_create_ex(&attr, game_thread, &args);

	if (!thd) {
		Sys_DebugPrintf("CRITICAL ERROR: Could not create game thread. Out of memory?\n");
		return -1;
	}

	Sys_DebugPrintf("DEBUG: Thread created (%p). Waiting for termination with thd_join...\n", thd);
	thd_join(thd, NULL);

	Sys_DebugPrintf("DEBUG: Game thread finished correctly (thd_join). Main returning...\n");
	return 0;
}

size_t KOS_GetSystemUsedRam(void)
{
	// Returns total memory allocated by malloc (system heap)
	struct mallinfo mi = mallinfo();
	return mi.uordblks;
}
