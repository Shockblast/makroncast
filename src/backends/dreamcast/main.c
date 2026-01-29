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
#include <malloc.h>
#include <string.h>

#include "../../common/header/common.h"

typedef struct {
	int argc;
	char **argv;
} game_args_t;

void DC_Debug(const char *fmt, ...);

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

	// Force arguments for Dreamcast.
	char *dc_argv[] = {
		"quake2",
		NULL
	};
	
	// Count arguments dynamically to avoid errors.
	int dc_argc = 0;
	while(dc_argv[dc_argc]) { dc_argc++; }

	// Disable output buffer (stdout/stderr) so messages
	// appear immediately in the SCIF console without waiting for the block to fill.
	setbuf(stdout, NULL);
	setbuf(stderr, NULL);
	DC_Debug("DEBUG: KallistiOS initialized. SCIF output active. Starting thread...\n");

	//timer_spin_sleep(100); // Safe pause (busy loop) to give the emulator time to show the log

	// Create a thread with a larger stack (768KB) to run the game
	// The default main thread stack (32KB) is too small for Quake 2.
	// 768KB is a safer value to prevent stack overflows.
	kthread_attr_t attr;
	DC_Debug("DEBUG: Setting up thread attributes...\n");
	Mem_Set(&attr, 0, sizeof(attr)); // IMPORTANT: Clears garbage to prevent the thread from being 'detached'
	
	attr.prio = PRIO_DEFAULT; // Initialize manually.
	attr.stack_size = 768 * 1024; // Minimum safe stack size in bytes.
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
