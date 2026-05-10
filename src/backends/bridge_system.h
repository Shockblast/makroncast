#ifndef BRIDGE_SYSTEM_H
#define BRIDGE_SYSTEM_H

#include <stdarg.h>

/*
 * System Backend Interface (Bridge)
 * Implemented by platform backends (sys_dc.c, sys_pc.c)
 */

void Bridge_Sys_Init(void);
void Bridge_Sys_Shutdown(void);
int  Bridge_Sys_Milliseconds(void);
void Bridge_Sys_DebugPrintf(const char *fmt, va_list args);
void Bridge_Sys_Error(const char *string);
void Bridge_Sys_Quit(void);
void Bridge_Sys_Reboot(void);

#endif /* BRIDGE_SYSTEM_H */
