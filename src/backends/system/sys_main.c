#include "../../common/header/common.h"
#include "../hal_system.h"
#include "../filesystem/header/filesystem.h"
#include <stdarg.h>
#include <stdlib.h>
#include <stdio.h>

#ifdef PLATFORM_DC
#include "../hal_fs.h"
#if ENABLE_METRICS
/* cl_diag.c, debug-only. */
extern void Frz_CrashReport(const char *kind, const char *text) __attribute__((weak));
#endif
#endif

/*
 * Sys_Init
 */
void Sys_Init(void)
{
	OS_Init();
}

/*
 * Sys_Milliseconds
 */
int Sys_Milliseconds(void)
{
	return OS_Milliseconds();
}

/*
 * Sys_DebugPrintf
 */
void Sys_DebugPrintf(const char *fmt, ...)
{
	va_list args;
	va_start(args, fmt);
	OS_DebugPrintf(fmt, args);
	va_end(args);
}

/*
 * Sys_Error
 */
void Sys_Error(const char *error, ...)
{
	va_list argptr;
	static char string[1024];

	va_start(argptr, error);
	vsnprintf(string, 1024, error, argptr);
	va_end(argptr);

#ifdef PLATFORM_DC
	/* Flush fatal text first so CRASH can record the qconsole status,
	 * then let the crash report append to the console log and flush/close
	 * before OS_Error. Com_Error(ERR_FATAL) already closed it. */
	if (!Com_LogIsClosed())
	{
		Com_Printf("FATAL ERROR: %s\n", string);
		(void)Com_LogFlush(1);
#if ENABLE_METRICS
		if (Frz_CrashReport)
			Frz_CrashReport("sys_error", string);
#endif
		(void)Com_LogFlush(1);
		Com_LogFlushClose();
	}
#else
	Com_LogFlushClose();
#endif

	/* Give queued async VMU writes a chance to finish before dying. */
	FS_VMU_WaitWrites();
	OS_Error(string);
	abort();
}

/*
 * Sys_Quit
 */
void Sys_Quit(void)
{
#ifdef DEBUG_BUILD
	extern void MEM_PrintPeaks(void);
	MEM_PrintPeaks();
#endif
	FS_VMU_WaitWrites();
	OS_Quit();
	exit(0);
}

/*
 * Sys_Reboot
 */
void Sys_Reboot(void)
{
	OS_Reboot();
}

/*
 * STUBS and Passthrough for now
 */
void Sys_ConsoleOutput(char *string) {
	OS_ConsoleOutput(string);
}

/* Add other Sys_ functions as needed, calling Bridge_HW versions */
