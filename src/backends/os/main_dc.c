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
#include <dc/scif.h>
#include <stdlib.h>
#include <string.h>

#include "../../common/header/common.h"

/* Global Memory Islands are now defined in common/memory.c */

void Sys_DebugPrintf(const char *fmt, ...);
extern uint32_t _arch_mem_top;

/* ramcast internals for managed-heap verification (Step 3) */
struct                         ramcast_block_s;
extern uint8_t                *ramcast_pool;
extern size_t                  ramcast_pool_total;
extern struct ramcast_block_s *ramcast_fast_head;
extern uint8_t                *ramcast_managed_heap_end;

// Initialize KallistiOS flags in global scope to be visible at startup.
// We deliberately exclude INIT_NET: the BBA hardware detection that KOS runs
// during arch_init_net/eth_init can hang or crash on emulators without
// emulated broadband adapter, and our net_dc.c only uses loopback anyway.
// Network IP sockets are lazily opened via NET_OpenIP() if the user
// explicitly enables multiplayer.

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
    INIT_CDROM         0x01000000  // Enable CD-ROM support (fs_iso9660)
    
    INIT_MAPLE_ALL     (All Maple Drivers)
    INIT_DEFAULT_ARCH  (INIT_MAPLE_ALL | INIT_CDROM)
 */

KOS_INIT_FLAGS(
	INIT_IRQ |
	INIT_FS_ALL |
	INIT_CDROM |
	INIT_CONTROLLER
);

static void halt_execution(void) {
	Sys_DebugPrintf("DEBUG: Execution halted (atexit). Entering infinite loop to read logs.\n");
	while(1) { thd_sleep(1000); }
}

/* Debug output via write(1,...) — avoids newlib stdout init (which calls
   malloc, crashing when dlmalloc's BSS was zeroed after arch_exec). */
static void early_puts(const char *s) {
	write(1, s, strlen(s));
}

int main(int argc, char **argv)
{
	/* Select SCIF FIRST — before any output. The default dbgio handler
	 * is the framebuffer (added by arch_auto_init), but the launcher
	 * shut down the PVR via vid_shutdown(), so any write to the
	 * framebuffer handler may crash or silently disappear. */
	dbgio_dev_select("scif");
	early_puts("=== Makroncast main() START ===\n");

	atexit(halt_execution);

	/* --- DYNAMIC RAM DETECTION --- */
	size_t total_ram = (size_t)_arch_mem_top - 0x8c000000;
	early_puts("--- Bridge_RAM_Init begin ---\n");

	Bridge_RAM_SetStackSafetyMargin(THD_KERNEL_STACK_SIZE + 64);
	early_puts("--- Bridge_RAM_Init(0) ... ---\n");

	Bridge_RAM_Init(0);
	early_puts("--- Bridge_RAM_Init OK ---\n");

	early_puts("--- Bridge_RAM_InitIslands ... ---\n");
	if (Bridge_RAM_InitIslands(total_ram) != 0) {
		early_puts("CRITICAL ERROR: Could not create Memory Islands.\n");
		return -1;
	}
	early_puts("--- Bridge_RAM_InitIslands OK ---\n");

	/* See whether the managed heap came up */
	early_puts("--- checking ramcast_fast_head ... ---\n");
	if (!ramcast_fast_head) {
		early_puts("CRITICAL ERROR: Managed heap not initialized!\n");
		return -1;
	}
	early_puts("--- Managed heap OK ---\n");

	/* Safety padding for legacy 1-based indexing */
	Bridge_RAM_IslandAlloc(globals_island, 256);
	Bridge_RAM_IslandAlloc(hunk_island, 256);

	/* FS Cache (from StaticPool) */
	void *fs_cache = Bridge_RAM_IslandAlloc(globals_island, MEM_KB(256));
	if (!fs_cache) {
		early_puts("CRITICAL ERROR: Could not allocate FS Cache.\n");
		return -1;
	}
	early_puts("--- calling Qcommon_Init ... ---\n");

	char *dc_argv[] = { "quake2", NULL };
	int dc_argc = 1;
	setbuf(stdout, NULL);
	setbuf(stderr, NULL);
	Sys_SetupFPU();
	Qcommon_Init(dc_argc, dc_argv);

	early_puts("=== main() returned (UNEXPECTED) ===\n");

	return 0;
}

size_t KOS_GetSystemUsedRam(void)
{
	// Returns total memory allocated by malloc (system heap)
	struct mallinfo mi = mallinfo();
	return mi.uordblks;
}
