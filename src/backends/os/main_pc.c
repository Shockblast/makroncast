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
	CPU_SetupFPU();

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

					char *rp = realpath(argv[i + 1], NULL);
					if (rp == NULL)
					{
						printf("realpath(datadir) failed: %s\n", strerror(errno));
						datadir[0] = '\0';
					}
					else
					{
						Q_strlcpy(datadir, rp, sizeof(datadir));
						free(rp);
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

	// Initialize bridge RAM backend (PC mode)
#ifndef PC_RAM_MB
#define PC_RAM_MB 512
#endif

	size_t total_ram = MEM_MB(PC_RAM_MB);
	Sys_DebugPrintf("Memory: PC native - pool=%lu MB, islands sized for PC\n", (unsigned long)PC_RAM_MB);

	if (MEM_InitIslands(total_ram, 0, 0) != 0) {
		Sys_DebugPrintf("CRITICAL ERROR: Could not create Memory Islands.\n");
		return -1;
	}

	Sys_DebugPrintf("DEBUG: Memory Islands Initialized (PC):\n");
	Sys_DebugPrintf("  StaticPool:    %p\n", globals_island);
	Sys_DebugPrintf("  HunkPool:      %p\n", hunk_island);

	/* Verify allocations land in valid user-space */
	{
		void *test_malloc  = MEM_Alloc(64);
		void *test_ctagged = MEM_AllocTagged(64, TAG_CVAR);
		void *test_hunk    = MEM_IslandAlloc(hunk_island, 64);
		void *test_global  = MEM_IslandAlloc(globals_island, 64);

		Sys_DebugPrintf("DEBUG: Alloc probes -> heap:%p cvar:%p hunk:%p glob:%p\n",
			test_malloc, test_ctagged, test_hunk, test_global);

		MEM_Free(test_malloc);
		MEM_Free(test_ctagged);

		/* Dump /proc/self/maps on 32-bit for memory layout visibility */
#ifndef __x86_64__
		{
			FILE *f = fopen("/proc/self/maps", "r");
			if (f)
			{
				char line[256];
				Sys_DebugPrintf("--- /proc/self/maps (32-bit process) ---\n");
				while (fgets(line, sizeof(line), f))
				{
					Sys_DebugPrintf("  %s", line);
				}
				fclose(f);
				Sys_DebugPrintf("--- end /proc/self/maps ---\n");
			}
		}
#endif
	}

	// Initialize the game.
	// Never returns.
	Qcommon_Init(argc, argv);

	return 0;
}

