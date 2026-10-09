/*
 * Makroncast - ramview.c
 *
 * [Native Makroncast Module]
 *
 * RAMView debug companion hook (PC-only). Starts the ramcast IPC debug
 * server over a Unix socket so the external `ramview_cli` / `ramview_gui`
 * tools can inspect the engine's live memory tree live.
 *
 * Threading: `Mem_DebugServerStartUnix` spawns its own service thread
 * internally, so no per-frame work is required; `RAMView_Poll` calls
 * `Mem_DebugServerPoll` which is a no-op in threaded mode (future-proof if
 * ramcast ever exposes a poll-mode selection).
 *
 * Lifecycle hooks live in frame.c.
 * In release / Dreamcast builds (or when the debug lib is not linked) the
 * weak stubs in ramcast make every call a safe no-op / -1.
 */

#include <stdio.h>

#ifndef __always_inline
#define __always_inline
#endif
#include <ramcast/ramcast_debug.h>

#include "../../common/header/common.h"

#ifdef PLATFORM_PC

static cvar_t *ramview_enable = NULL;
static cvar_t *ramview_socket = NULL;
static qboolean ramview_started = false;
static char     ramview_started_path[96];

void RAMView_Init(void)
{
	if (!ramview_enable)
		ramview_enable = Cvar_Get("ramview_enable", "0", 0);
	if (!ramview_socket)
		ramview_socket = Cvar_Get("ramview_socket", "/tmp/ramcast_test.sock", 0);

	/* One-time hint: without ramview_enable the IPC server never starts and
	   the external RAMView tools show an empty tree with no error. If the
	   debug lib is not linked, StartUnix below fails and Poll reports it. */
	Com_Printf("RAMView: %s (set ramview_enable 1, socket %s)\n",
		ramview_enable->value ? "enabled" : "disabled",
		ramview_socket->string);
}

void RAMView_Poll(void)
{
	if (!ramview_enable)
	{
		/* cvar not registered yet (shouldn't happen after Init) */
		return;
	}

	int want = (ramview_enable->value != 0);

	/* Socket path may be rebound at runtime; treat a change as a restart. */
	const char *path = ramview_socket->string;
	if (want && ramview_started &&
		strcmp(path, ramview_started_path) != 0)
	{
		Mem_DebugServerStop();
		ramview_started = false;
		ramview_started_path[0] = 0;
	}

	if (want && !ramview_started)
	{
		if (path && path[0] && Mem_DebugServerStartUnix(path) == 0)
		{
			Com_Printf("RAMView: server listening on %s (connect with tools/ramview)\n",
				path);
			Q_strlcpy(ramview_started_path, path, sizeof(ramview_started_path));
			ramview_started = true;
		}
		else
		{
			Com_Printf("RAMView: server start on %s failed (is libramcast_debug linked?)\n", path ? path : "(null)");
		}
	}
	else if (!want && ramview_started)
	{
		Mem_DebugServerStop();
		ramview_started = false;
		ramview_started_path[0] = 0;
	}

	/* no-op while the internal service thread is running (future-proof if
	   ramcast ever exposes a poll-mode selection). */
	Mem_DebugServerPoll();
}

void RAMView_Shutdown(void)
{
	if (ramview_started)
	{
		Mem_DebugServerStop();
		ramview_started = false;
	}
}

#else /* !PLATFORM_PC */

void RAMView_Init(void) { }
void RAMView_Poll(void) { }
void RAMView_Shutdown(void) { }

#endif /* PLATFORM_PC */