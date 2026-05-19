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

#include <errno.h>
#include <fcntl.h>
#include <libgen.h>
#include <unistd.h>
#include <sys/stat.h>
#ifndef FNDELAY
#define FNDELAY O_NDELAY
#endif

#include "../../common/header/common.h"

void registerHandler(void);
void setCustomCfgDir(const char* dir);

int
main(int argc, char **argv)
{
	// register signal handler
	registerHandler();

	// Setup FPU if necessary
	Sys_SetupFPU();

	// Implement command line options that the rather
	// crappy argument parser can't parse.
	for (int i = 0; i < argc; i++)
	{
		// Are we portable?
		if (strcmp(argv[i], "-portable") == 0)
		{
			is_portable = true;
		}

		// Inject a custom data dir.
		if (strcmp(argv[i], "-datadir") == 0)
		{
			// Mkay, did the user give us an argument?
			if (i != (argc - 1))
			{
				// Check if it exists.
				struct stat sb;

				if (stat(argv[i + 1], &sb) == 0)
				{
					if (!S_ISDIR(sb.st_mode))
					{
						printf("-datadir %s is not a directory\n", argv[i + 1]);
						return 1;
					}

					if(realpath(argv[i + 1], datadir) == NULL)
					{
						printf("realpath(datadir) failed: %s\n", strerror(errno));
						datadir[0] = '\0';
					}
				}
				else
				{
					printf("-datadir %s could not be found\n", argv[i + 1]);
					return 1;
				}
			}
			else
			{
				printf("-datadir needs an argument\n");
				return 1;
			}
		}

		// Inject a custom config dir.
		if (strcmp(argv[i], "-cfgdir") == 0)
		{
			// We need an argument.
			if (i != (argc - 1))
			{
				setCustomCfgDir(argv[i + 1]);
			}
			else
			{
				printf("-cfgdir needs an argument\n");
				return 1;
			}

		}
	}

	/* Prevent running Quake II as root. Only very mad
	   minded or stupid people even think about it. :) */
	if (getuid() == 0)
	{
		printf("Quake II shouldn't be run as root! Backing out to save your ass. If\n");
		printf("you really know what you're doing, edit src/backends/linux/main.c and remove\n");
		printf("this check. But don't complain if Quake II eats your dog afterwards!\n");

		return 1;
	}

	// Enforce the real UID to prevent setuid crap
	if (getuid() != geteuid())
	{
		printf("The effective UID is not the real UID! Your binary is probably marked\n");
		printf("'setuid'. That is not good idea, please fix it :) If you really know\n");
		printf("what you're doing edit src/unix/main.c and remove this check. Don't\n");
		printf("complain if Quake II eats your dog afterwards!\n");

		return 1;
	}

	// enforce C locale
	setenv("LC_ALL", "C", 1);

	/// Do not delay reads on stdin
	if (fcntl(fileno(stdin), F_SETFL, fcntl(fileno(stdin), F_GETFL, NULL) | FNDELAY))
	{
		Com_Printf("%s: change stdin to nodeleay %s\n",
			__func__, strerror(errno));
	}

	// Initialize ramcast memory system (Software/PC mode)
#ifndef PC_RAM_MB
#define PC_RAM_MB 1024
#endif
	Mem_Init(MEM_MB(PC_RAM_MB));

	size_t total_ram = MEM_MB(PC_RAM_MB);
	size_t sys_size, globals_size, heap_size, hunk_size;

	if (total_ram >= MEM_MB(512)) {
		Sys_DebugPrintf("RAMCAST: PC Architecture detected. Using 'Ultra Detail' memory profile.\n");
		sys_size = MEM_MB(4);
		globals_size = MEM_MB(16);
		heap_size = MEM_MB(128);
		hunk_size = MEM_MB(256);
	} else if (total_ram >= MEM_MB(256)) {
		Sys_DebugPrintf("RAMCAST: PC Architecture detected. Using 'Medium Detail' memory profile.\n");
		sys_size = MEM_MB(4);
		globals_size = MEM_MB(16);
		heap_size = MEM_MB(64);
		hunk_size = MEM_MB(128);
	} else {
		Sys_DebugPrintf("RAMCAST: PC Architecture detected. Using 'Low Detail' memory profile.\n");
		sys_size = MEM_MB(2);
		globals_size = MEM_MB(8);
		heap_size = MEM_MB(16);
		hunk_size = MEM_MB(32);
	}

	/* --- LAYER 1: CRITICAL SYSTEM --- */
	sys_island = Mem_CreateIsland("SystemPool", sys_size, TAG_SYSTEM, ISL_STATIC);

	/* --- LAYER 2: PERSISTENT GLOBALS --- */
	globals_island = Mem_CreateIsland("GlobalPersist", globals_size, TAG_GLOBALS, ISL_STATIC);

	/* --- LAYER 3: MANAGED HEAP (ZONE) --- */
	Mem_InitManagedHeap(heap_size);

	/* --- LAYER 4: THE HUNK (Level Data) --- */
	hunk_island = Mem_CreateSequentialIsland("HunkPool", hunk_size, TAG_MAP, ISL_TRANSIENT);

	Sys_DebugPrintf("DEBUG: Memory Islands Initialized (PC):\n");
	Sys_DebugPrintf("  SystemPool:    %p (%zu MB)\n", sys_island, sys_size / MEM_MB(1));
	Sys_DebugPrintf("  GlobalPersist: %p (%zu MB)\n", globals_island, globals_size / MEM_MB(1));
	Sys_DebugPrintf("  HunkPool:      %p (%zu MB)\n", hunk_island, hunk_size / MEM_MB(1));

	// Initialize the game.
	// Never returns.
	Qcommon_Init(argc, argv);

	return 0;
}

