#include "../../common/header/common.h"
#include "../hal_system.h"
#include <stdarg.h>
#include <stdlib.h>
#include <stdio.h>

#ifdef PLATFORM_DC
/* cl_metrics.c, weak: absent in dedicated builds. */
extern void Frz_CrashReport(const char *kind, const char *text) __attribute__((weak));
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
	if (Frz_CrashReport)
		Frz_CrashReport("sys_error", string);
#endif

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
	Sys_DebugPrintf("%s", string);
}

/* Add other Sys_ functions as needed, calling Bridge_HW versions */
