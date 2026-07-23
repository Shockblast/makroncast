#include "../bridge_system.h"
#include <stdarg.h>
#include <stdlib.h>
#include <stdio.h>

/*
 * Sys_Init
 */
void Sys_Init(void)
{
	Bridge_Sys_Init();
}

/*
 * Sys_Milliseconds
 */
int Sys_Milliseconds(void)
{
	return Bridge_Sys_Milliseconds();
}

/*
 * Sys_DebugPrintf
 */
void Sys_DebugPrintf(const char *fmt, ...)
{
	va_list args;
	va_start(args, fmt);
	Bridge_Sys_DebugPrintf(fmt, args);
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

	Bridge_Sys_Error(string);
	abort();
}

/*
 * Sys_Quit
 */
void Sys_Quit(void)
{
	Bridge_Sys_Quit();
	exit(0);
}

/*
 * Sys_Reboot
 */
void Sys_Reboot(void)
{
	Bridge_Sys_Reboot();
}

/*
 * STUBS and Passthrough for now
 */
void Sys_ConsoleOutput(char *string) {
	Sys_DebugPrintf("%s", string);
}

/* Add other Sys_ functions as needed, calling Bridge_HW versions */
