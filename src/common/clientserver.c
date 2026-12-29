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
 * Client / Server interactions
 *
 * =======================================================================
 */

#include "header/common.h"
#include <stdlib.h>
#include <setjmp.h>
#include <errno.h>

#ifdef PLATFORM_DC
#include <kos.h>
#include "../backends/hal_fs.h"
#if ENABLE_METRICS
/* cl_diag.c, debug-only. */
extern void Frz_CrashReport(const char *kind, const char *text) __attribute__((weak));
#endif
#endif

// [DC] Reduced to 1024 to save stack space on Dreamcast
#define MAXPRINTMSG 1024

FILE *logfile;
cvar_t *logfile_active;  /* 0 = off, 1 = overwrite, 2 = append */
cvar_t *log_sync;        /* 1 = flush/sync after each log line (expensive on DC) */
cvar_t *log_serial;      /* 1 = echo Com_Printf to serial (SCIF is slow:
                          * ~87us/char blocking -- set 0 for clean HW perf runs) */
jmp_buf abortframe; /* an ERR_DROP occured, exit the entire frame */
int server_state;
cvar_t *color_terminal;

/* qconsole.log backend shared by PC and DC.
 *
 * DC: buffered in RAM and written from the game thread only. No background
 * log thread and no periodic FAT sync: the SCIF SPI SD driver bit-bangs
 * block transfers without preemption protection, so another SD thread can
 * wedge the card; syncs also hold io_mutex ~1.5 s and stall music and lazy
 * loads. The buffer is flushed to disk on fill, explicit commands, fatal
 * errors and exit; IO_FSync is only used on explicit/fatal/exit paths.
 * PC: stdio file; same logfile/log_sync semantics.
 */
static qboolean log_closed;
static qboolean log_last_flush_valid;
static int log_last_flush_rc;
static int log_last_flush_errno;
static qboolean log_ready;

#define LOG_EARLY_SIZE (2 * 1024)
static char log_early[LOG_EARLY_SIZE];
static int log_early_len;

#ifdef PLATFORM_DC
#define LOG_PENDING_SIZE (4 * 1024)
static char log_pending[LOG_PENDING_SIZE];
static int log_pending_len;

#if ENABLE_METRICS
/* Debug-only RAM ring with recent console text (savelogs/crash diagnostics). */
#define LOG_RING_SIZE (16 * 1024)
static char log_ring[LOG_RING_SIZE];
static int log_ring_pos;
static int log_ring_len;

static void
Com_LogRingAppend(const char *s)
{
	if (!s)
	{
		return;
	}
	while (*s)
	{
		log_ring[log_ring_pos] = *s++;
		log_ring_pos++;
		if (log_ring_pos >= LOG_RING_SIZE)
		{
			log_ring_pos = 0;
		}
		if (log_ring_len < LOG_RING_SIZE)
		{
			log_ring_len++;
		}
	}
}
#endif

#if ENABLE_METRICS
void
Com_LogRingChunks(const char **first, size_t *first_len,
	const char **second, size_t *second_len)
{
	int start;

	*first = NULL;
	*first_len = 0;
	*second = NULL;
	*second_len = 0;
	if (log_ring_len <= 0)
	{
		return;
	}
	start = log_ring_pos - log_ring_len;
	if (start < 0)
	{
		start += LOG_RING_SIZE;
	}
	if (start + log_ring_len <= LOG_RING_SIZE)
	{
		*first = log_ring + start;
		*first_len = (size_t)log_ring_len;
	}
	else
	{
		*first = log_ring + start;
		*first_len = (size_t)(LOG_RING_SIZE - start);
		*second = log_ring;
		*second_len = (size_t)(log_ring_len - (LOG_RING_SIZE - start));
	}
}
#endif
#endif /* PLATFORM_DC */

static int
Com_LogOpenFile(void)
{
	char name[MAX_OSPATH];
	const char *mode;

	if (logfile)
	{
		return 0;
	}
	if (log_closed)
	{
		errno = EIO;
		return -1;
	}

	mode = (logfile_active && logfile_active->value >= 2) ? "a" : "w";
	Com_sprintf(name, sizeof(name), "%s/qconsole.log", FS_Gamedir());
	errno = 0;
#ifdef PLATFORM_DC
	logfile = IO_FOpen(name, mode);
	if (!logfile && strcmp(name, "/sd/quake2/qconsole.log") != 0)
	{
		/* Fallback when FS_Gamedir is unusable but the consolidated
		 * SD layout exists. */
		errno = 0;
		logfile = IO_FOpen("/sd/quake2/qconsole.log", mode);
	}
#else
	logfile = Q_fopen(name, mode);
#endif
	return logfile ? 0 : -1;
}

#ifdef PLATFORM_DC
static int
Com_LogWritePending(void)
{
	int off = 0;

	if (log_pending_len <= 0)
	{
		return 0;
	}
	if (Com_LogOpenFile() != 0)
	{
		return -1;
	}
	while (off < log_pending_len)
	{
		size_t wrote;

		errno = 0;
		wrote = IO_FWrite(log_pending + off, 1,
			(size_t)(log_pending_len - off), logfile);
		if (wrote == 0)
		{
			if (errno == 0)
			{
				errno = EIO;
			}
			if (off > 0)
			{
				memmove(log_pending, log_pending + off,
					(size_t)(log_pending_len - off));
				log_pending_len -= off;
			}
			return -1;
		}
		off += (int)wrote;
	}
	log_pending_len = 0;
	return 0;
}
#endif

int
Com_LogFlush(int do_sync)
{
	int rv = 0;

	errno = 0;
#ifdef PLATFORM_DC
	if (!log_closed && Com_LogWritePending() != 0)
	{
		rv = -1;
	}
	if (rv == 0 && do_sync && logfile && !log_closed)
	{
		errno = 0;
		if (IO_FSync() != 0)
		{
			rv = -1;
		}
	}
#else
	if (!log_closed && logfile)
	{
		errno = 0;
		if (fflush(logfile) != 0)
		{
			rv = -1;
		}
	}
	(void)do_sync;
#endif
	if (rv != 0 && errno == 0)
	{
		errno = EIO;
	}
	log_last_flush_rc = rv;
	log_last_flush_errno = rv ? errno : 0;
	log_last_flush_valid = true;
	return rv;
}

int
Com_LogLastFlush(int *err)
{
	if (!log_last_flush_valid)
	{
		if (err)
		{
			*err = EIO;
		}
		return -1;
	}
	if (err)
	{
		*err = log_last_flush_errno;
	}
	return log_last_flush_rc;
}

void
Com_LogFlushClose(void)
{
	int rv;
	int err;

	if (log_closed)
	{
		return;
	}
	rv = Com_LogFlush(1);
	err = log_last_flush_errno;
#ifdef PLATFORM_DC
	if (logfile)
	{
		errno = 0;
		if (IO_FClose(logfile) != 0 && rv == 0)
		{
			rv = -1;
			err = errno ? errno : EIO;
		}
		logfile = NULL;
		if (rv == 0)
		{
			errno = 0;
			if (IO_FSync() != 0)
			{
				rv = -1;
				err = errno ? errno : EIO;
			}
		}
	}
#else
	if (logfile)
	{
		errno = 0;
		if (fclose(logfile) != 0 && rv == 0)
		{
			rv = -1;
			err = errno ? errno : EIO;
		}
		logfile = NULL;
	}
#endif
	log_last_flush_rc = rv;
	log_last_flush_errno = err;
	log_last_flush_valid = true;
	log_closed = true;
}

qboolean
Com_LogIsClosed(void)
{
	return log_closed;
}

#ifdef PLATFORM_DC
static void
Com_LogBufferAppend(const char *s)
{
	size_t len;
	int drop;

	if (!s || log_closed)
	{
		return;
	}
	len = strlen(s);
	if (len == 0)
	{
		return;
	}
	if (len > LOG_PENDING_SIZE)
	{
		s += len - LOG_PENDING_SIZE;
		len = LOG_PENDING_SIZE;
	}
	if (log_pending_len + (int)len > LOG_PENDING_SIZE)
	{
		(void)Com_LogFlush(0);
	}
	if (log_pending_len + (int)len > LOG_PENDING_SIZE)
	{
		/* Flush failed: keep the most recent text so a crash line
		 * still lands in a later retry. */
		drop = log_pending_len + (int)len - LOG_PENDING_SIZE;
		if (drop > log_pending_len)
		{
			drop = log_pending_len;
		}
		if (drop > 0)
		{
			memmove(log_pending, log_pending + drop,
				(size_t)(log_pending_len - drop));
			log_pending_len -= drop;
		}
	}
	memcpy(log_pending + log_pending_len, s, len);
	log_pending_len += (int)len;
}
#endif

static void
Com_LogFileWrite(const char *msg)
{
	if (!msg || !msg[0])
	{
		return;
	}
	if (!logfile_active || !logfile_active->value)
	{
		return;
	}
#ifdef PLATFORM_DC
	Com_LogBufferAppend(msg);
	if (log_sync && log_sync->value)
	{
		(void)Com_LogFlush(1);
	}
#else
	if (Com_LogOpenFile() != 0 || !logfile)
	{
		return;
	}
	fprintf(logfile, "%s", msg);
	if (log_sync && log_sync->value)
	{
		(void)Com_LogFlush(0);
	}
#endif
}

void
Com_SyncLog(void)
{
	if (!log_closed)
	{
		(void)Com_LogFlush(1);
	}
}

void
Com_LogReady(void)
{
	if (log_ready)
	{
		return;
	}
	log_ready = true;
	if (log_early_len > 0)
	{
		log_early[log_early_len < LOG_EARLY_SIZE ? log_early_len : LOG_EARLY_SIZE - 1] = '\0';
		Com_LogFileWrite(log_early);
#if defined(PLATFORM_DC) && ENABLE_METRICS
		Com_LogRingAppend(log_early);
#endif
		log_early_len = 0;
	}
}

qboolean
Com_LogIsReady(void)
{
	return log_ready;
}

void
Com_LogEarlyPrintf(const char *fmt, ...)
{
	char buf[512];
	va_list argptr;
	int len;

	if (!fmt)
	{
		return;
	}
	va_start(argptr, fmt);
	vsnprintf(buf, sizeof(buf), fmt, argptr);
	va_end(argptr);
	if (log_ready)
	{
		Com_Printf("%s", buf);
		return;
	}
	fputs(buf, stdout);
	fflush(stdout);
	len = (int)strlen(buf);
	if (log_early_len + len < LOG_EARLY_SIZE)
	{
		memcpy(log_early + log_early_len, buf, (size_t)len);
		log_early_len += len;
	}
}

#if defined(PLATFORM_DC) && ENABLE_METRICS
void
Com_FlushLog_f(void)
{
	int rv;
	int err;

	if (!logfile_active || !logfile_active->value)
	{
		Com_Printf("logflush: logfile is off.\n");
		return;
	}
	Com_Printf("logflush: syncing -> %s/qconsole.log\n", FS_Gamedir());
	rv = Com_LogFlush(1);
	err = log_last_flush_errno;
	if (rv != 0)
	{
		Com_Printf("logflush: FAILED rc=%d errno=%d\n", rv, err);
	}
	else
	{
		Com_Printf("logflush: OK\n");
	}
	/* Keep the confirmation in the buffered stream without a second sync. */
	(void)Com_LogFlush(0);
}
#endif

static int rd_target;
static char *rd_buffer;
static int rd_buffersize;
static void (*rd_flush)(int target, char *buffer);

void
Com_BeginRedirect(int target, char *buffer, int buffersize, void (*flush)(int, char *))
{
	if (!target || !buffer || !buffersize || !flush)
	{
		return;
	}

	rd_target = target;
	rd_buffer = buffer;
	rd_buffersize = buffersize;
	rd_flush = flush;

	*rd_buffer = 0;
}

void
Com_EndRedirect(void)
{
	if (!rd_flush || !rd_buffer)
	{
		return;
	}

	rd_flush(rd_target, rd_buffer);

	rd_target = 0;
	rd_buffer = NULL;
	rd_buffersize = 0;
	rd_flush = NULL;
}

/*
 * Both client and server can use this, and it will output
 * to the apropriate place.
 */
void
Com_Printf(const char *fmt, ...)
{
	va_list argptr;
	char msg[MAXPRINTMSG];
	int i;
	int msgLen;

	va_start(argptr, fmt);
	msgLen = vsnprintf(msg, MAXPRINTMSG, fmt, argptr);
	va_end(argptr);
	if (msgLen >= MAXPRINTMSG || msgLen < 0) {
		msgLen = MAXPRINTMSG-1;
		msg[msgLen] = '\0';
	}

	if (rd_target)
	{
		if ((msgLen + (int)strlen(rd_buffer)) > (rd_buffersize - 1))
		{
			rd_flush(rd_target, rd_buffer);
			*rd_buffer = 0;
		}

		if (msgLen >= rd_buffersize)
		{
			msgLen = rd_buffersize - 1;
			msg[msgLen] = '\0';
		}

		strcat(rd_buffer, msg);
		return;
	}

#ifndef DEDICATED_ONLY
	Con_Print(msg);
#endif

	if ((msg[0] == 0x01 || msg[0] == 0x02) &&
	    color_terminal && color_terminal->value)
	{
		// skip color marker
		i = 1;
	}
	else
	{
		i = 0;
	}

	// remove unprintable characters
	for(; i<msgLen; ++i)
	{
		char c = msg[i];

		if(c < ' ' && (c < '\t' || c > '\r'))
		{
			switch(c)
			{
				// no idea if the following two are ever sent here, but in conchars.pcx they look like this
				// so do the replacements.. won't hurt I guess..
				case 0x10:
					msg[i] = '[';
					break;
				case 0x11:
					msg[i] = ']';
					break;
				// horizontal line chars
				case 0x1D:
				case 0x1F:
					msg[i] = '-';
					break;
				case 0x1E:
					msg[i] = '=';
					break;
				default: // just replace all other unprintable chars with space, should be good enough
					msg[i] = ' ';
			}
		}
	}

	/* also echo to debugging console */
	if (!log_serial || log_serial->value)
		Sys_ConsoleOutput(msg);

	if ((msg[0] == 0x01) || (msg[0] == 0x02))
	{
		// remove color marker
		msg[0] = ' ';
	}

	Com_LogFileWrite(msg);
#if defined(PLATFORM_DC) && ENABLE_METRICS
	Com_LogRingAppend(msg);
#endif
}

/*
 * A Com_Printf that only shows up if the "developer" cvar is set
 */
void
Com_DPrintf(const char *fmt, ...)
{
	va_list argptr;
	char msg[MAXPRINTMSG];

	if (!developer || !developer->value)
	{
		return; /* don't confuse non-developers with techie stuff... */
	}

	va_start(argptr, fmt);
	vsnprintf(msg, MAXPRINTMSG, fmt, argptr);
	va_end(argptr);

	Com_Printf("%s", msg);
}

/*
 * A Com_Printf that only shows up when either the "modder" or "developer"
 * cvars is set
 */
void
Com_MDPrintf(const char *fmt, ...)
{
	va_list argptr;
	char msg[MAXPRINTMSG];

	if ((!modder || !modder->value) && (!developer || !developer->value))
	{
		return;
	}

	va_start(argptr, fmt);
	vsnprintf(msg, MAXPRINTMSG, fmt, argptr);
	va_end(argptr);

	Com_Printf("%s", msg);
}

/*
 * Both client and server can use this, and it will
 * do the apropriate things.
 */
void
Com_Error(int code, const char *fmt, ...)
{
	va_list argptr;
	static char msg[MAXPRINTMSG];
	static qboolean recursive;
#ifdef PLATFORM_DC
	int log_rv;
#endif

	if (recursive)
	{
		Sys_Error("recursive error after: %s", msg);
	}

	recursive = true;

	va_start(argptr, fmt);
	vsnprintf(msg, MAXPRINTMSG, fmt, argptr);
	va_end(argptr);

	if (code == ERR_DISCONNECT)
	{
#ifndef DEDICATED_ONLY
		CL_Drop();
#endif
		recursive = false;
		longjmp(abortframe, -1);
	}
	else if (code == ERR_DROP)
	{
		Com_Printf("********************\nERROR: %s\n********************\n",
				msg);
		SV_Shutdown(va("Server crashed: %s\n", msg), false);
#ifndef DEDICATED_ONLY
		CL_Drop();
#endif
#ifdef PLATFORM_DC
		/* Persist the drop text and pending buffer before returning;
		 * keep the log file open. */
		log_rv = Com_LogFlush(1);
		if (log_rv != 0)
			Com_Printf("log: qconsole flush FAILED (errno=%d)\n", errno);
#endif
		recursive = false;
		longjmp(abortframe, -1);
	}
	else
	{
		Com_Printf("********************\nFATAL ERROR: %s\n********************\n",
			msg);
		SV_Shutdown(va("Server fatal crashed: %s\n", msg), false);
#ifndef DEDICATED_ONLY
		CL_Shutdown();
#endif
	}

#ifdef PLATFORM_DC
	/* Flush fatal output first so CRASH can record the qconsole flush
	 * result, then let the crash report append to the console log and
	 * flush/close once more before Sys_Error renders OS_Error. */
	(void)Com_LogFlush(1);
#if ENABLE_METRICS
	if (Frz_CrashReport)
		Frz_CrashReport("com_error", msg);
#endif
	(void)Com_LogFlush(1);
	Com_LogFlushClose();
#else
	Com_LogFlushClose();
#endif

	Sys_Error("%s", msg);
	recursive = false;
}

/*
 * Both client and server can use this, and it will
 * do the apropriate things.
 */
void
Com_Quit(void)
{
	Com_Printf("\n----------- shutting down ----------\n");
	SV_Shutdown("Server quit\n", false);
	Sys_Quit();
}

int
Com_ServerState(void)
{
	return server_state;
}

void
Com_SetServerState(int state)
{
	server_state = state;
}

/* stringlist_t API */

void
StringList_Free(stringlist_t *sl)
{
	char **cs, **end;

	cs = sl->lst;

	if (cs)
	{
		end = &sl->lst[sl->cap];

		for (; cs < end; cs++)
		{
			if (*cs)
			{
				Z_Free(*cs);
			}
		}

		Z_Free(sl->lst);
	}

	sl->lst = NULL;
	sl->n = 0;
	sl->cap = 0;
}

int
StringList_Find(const stringlist_t *sl, const char *s)
{
	char **cs, **end;

	cs = sl->lst;

	if (!cs)
	{
		return sl->cap + 1;
	}

	end = &cs[sl->cap];

	for (; cs < end; cs++)
	{
		if ((!s && !(*cs)) || (s && *cs && !strcmp(*cs, s)))
		{
			return cs - sl->lst;
		}
	}

	return sl->cap + 1;
}

qboolean
StringList_IsInList(const stringlist_t *sl, const char *s)
{
	return (StringList_Find(sl, s) < sl->cap) ? true : false;
}

void
StringList_Add(stringlist_t *sl, const char *s)
{
	char **cs;
	int nf, n;

	nf = StringList_Find(sl, NULL);

	if (nf < sl->cap)
	{
		cs = &sl->lst[nf];
	}
	else
	{
		n = NextPow2gt(sl->cap);
		sl->lst = Z_Realloc(sl->lst, n * sizeof(*sl->lst));

		Mem_Zero(sl->lst + sl->cap, (n - sl->cap) * sizeof(*sl->lst));

		cs = &sl->lst[sl->cap];

		sl->cap = n;
	}

	sl->n++;

	*cs = Z_AllocRaw(strlen(s) + 1);
	strcpy(*cs, s);
}

