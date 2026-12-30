/*
 * Makroncast - hal_system.h
 *
 * Copyright (C) 2026 Makroncast
 *
 * This file is part of Makroncast, a Dreamcast-focused fork of Yamagi
 * Quake II. It is distributed under the GNU General Public License,
 * version 2 or later; see LICENSE for details.
 */

#ifndef BRIDGE_SYSTEM_H
#define BRIDGE_SYSTEM_H

#include <stdarg.h>

/*
 * System Backend Interface (Bridge)
 * Implemented by platform backends (sys_dc.c, sys_pc.c)
 */

void OS_Init(void);
void OS_Shutdown(void);
int  OS_Milliseconds(void);
void OS_DebugPrintf(const char *fmt, va_list args);
void OS_ConsoleOutput(const char *string);
void OS_Error(const char *string);
void OS_Quit(void);
void OS_Reboot(void);

#endif /* BRIDGE_SYSTEM_H */
