/*
 * Makroncast - main.c 
 *
 */

#include "../../common/header/common.h"
#include <kos.h>
#include <stdio.h>
#include <string.h>

#include <dc/fmath.h>
#include "../../common/header/shared.h"

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

static void SetExecutablePath(char *exePath)
{
	exePath[0] = '\0';
}

static qboolean
Sys_GetCwd(char *buf, size_t size)
{
	if (getcwd(buf, size) == NULL)
	{
		return false;
	}

	return Q_strlcat(buf, "/", size) == 1;
}

const char *Sys_GetBinaryDir(void)
{
	static char exeDir[PATH_MAX] = {0};

	if (exeDir[0] != '\0')
	{
		return exeDir;
	}

	SetExecutablePath(exeDir);

	if (exeDir[0] == '\0')
	{
		if (Sys_GetCwd(exeDir, sizeof(exeDir)) == false)
		{
			Q_strlcpy(exeDir, "./", sizeof(exeDir));
		}

		Com_Printf("Couldn't determine executable path. Using %s instead.\n", exeDir);
	}
	else
	{
		// cut off executable name
		char *lastSlash = strrchr(exeDir, '/');

		if (lastSlash != NULL)
			lastSlash[1] = '\0'; // cut off after last (back)slash
	}

	return exeDir;
}

