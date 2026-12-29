/*
 * Makroncast - metrics_load.c
 *
 * Per-asset load timing.
 * Debug-only TU (METRICS_OBJS_ in objs_common.mk): never linked in
 * release.
 *
 * What it records: one row per first-seen (kind, name) with file/texel
 * bytes and elapsed ms. Dedup keeps the FIRST occurrence, so re-resolves
 * (skins reloaded per model, cache probes) don't inflate the table, and
 * the 512-row compact cap stops recording (report marks OVERFLOW) instead
 * of wrapping. This table is independent of cl_metrics_profiling: load
 * timings should always be captured in debug; the MLOAD-COUNTER section
 * that reads the metrics registry still needs cl_metrics_profiling=1.
 *
 * Frame decode work is recorded separately as MLOAD-MCMD per-model rows
 * (debug-only counters in models.c); the global MCMD_Cold / MCMD_Resume /
 * MCMD_Steps counters stay cumulative and are quoted via Metrics_GetDisplay.
 *
 * Sound records one row per freshly loaded sfx, split by kind:
 * SND-LOAD = S_EndRegistration map preload loop (map sounds);
 * SND-LAZY = fresh S_LoadSound outside registration (sexed `*` sounds,
 * late CS_SOUNDS/configstring additions, cl_effects/cl_tempentities
 * runtime S_RegisterSound, AICA/SFXStream reloads). A map-loaded sound
 * that is evicted and reloaded later now gets its own SND-LAZY row
 * instead of being suppressed by the SND-LOAD row's (kind,name) dedup.
 * Already-cached and failed loads are skipped, so snd_restart mid-session
 * only appends genuinely new sounds. Bytes are the backend buffer size
 * (USE_OPENAL); SDL builds record ms only.
 *
 * MCMD decode endpoints: the global MCMD_* counters stay cumulative;
 * MLOAD-MCMD lines add debug-only per-model cold/resume/poolhit/hit/
 * evict/steps/events for the current map window (counters reset by
 * MLOAD_Reset; registry names persist so persistent-model debug pointers
 * stay valid across maps). The MCMD_EnsureFrames hot path only takes
 * extra increments under ENABLE_METRICS.
 *
 * Real-hardware reporting: no console, no .log export, no dcload on a
 * stock console. The full table + summary are streamed as plain text to
 * /sd/quake2/MKLOADnn.txt (first free 00..99) through fs_sd. Same text
 * is always printed to the console too (serial + qconsole fallback).
 */

#include "../../common/header/common.h"
#include "../../common/header/metrics.h"
#include "metrics_load.h"
#include "../diag/diag.h"
#include "../diag/diag_report.h"

#ifdef WITH_MCMD2
/* Implemented in models.c (debug-only per-model MCMD decode accounting). */
void MCMD_DebugReset(void);
void MCMD_DebugEmit(void (*emit)(const char *));
#endif

/* The no-op macros in metrics_load.h collide with the definitions below
 * when (ab)used with ENABLE_METRICS=0. This TU only links in debug, but
 * stay compilable in both modes anyway. */
#if ENABLE_METRICS

#define MLOAD_MAX 512
#define MLOAD_NAMELEN 64
#define MLOAD_WORST 15
#define MLOAD_SD_NAME "MKLOAD"

typedef struct {
	char name[MLOAD_NAMELEN];
	unsigned bytes;
	unsigned ms;
	unsigned t0;   /* start offset (ms) from MLOAD_Reset; waterfall/exclusive */
	int kind;
} mload_entry_t;

static mload_entry_t mload_table[MLOAD_MAX];
static int mload_count;
static qboolean mload_overflow;
static char mload_map[MLOAD_NAMELEN];
static int mload_map_t0;
static int mload_map_ms;
static qboolean mload_map_done;
/* Run context (medium/setup), set by hand per run: menu field or
 * `set mload_note sdserial` (archived). Single token (spaces -> '_'). */
static char mload_note[MLOAD_NAMELEN];
static cvar_t *mload_note_cvar;

/* Counter names (existing timers) quoted in the report. */
static const char *mload_watched[] = {
	"R_ImgLoad", "R_ImgScan",
#ifdef WITH_MCMD2
	"MCMD_Anchor", "MCMD_Cold", "MCMD_Resume", "MCMD_PoolHit", "MCMD_Hit",
	"MCMD_Evict", "MCMD_Steps",
#endif
	"FS_Stat",
	"FS Open Time", "FS Seek Time", "FS Read Time",
	NULL
};

void
MLOAD_Record(int kind, const char *name, unsigned bytes, unsigned ms)
{
	int i;
	unsigned now;
	unsigned t0;

	if (!name || !name[0])
	{
		return;
	}

	/* Dedup: keep the FIRST occurrence (load cost, not re-resolve). */
	for (i = 0; i < mload_count; i++)
	{
		if ((mload_table[i].kind == kind) &&
		    !strcmp(mload_table[i].name, name))
		{
			return;
		}
	}

	if (mload_count >= MLOAD_MAX)
	{
		mload_overflow = true;
		return;
	}

	Q_strlcpy(mload_table[mload_count].name, name, MLOAD_NAMELEN);
	mload_table[mload_count].bytes = bytes;
	mload_table[mload_count].ms = ms;
	/* Start offset, derived so callsites stay untouched (no extra
	 * Sys_Milliseconds per hook): the interval ended now. */
	now = Diag_NowMs() - (unsigned)mload_map_t0;
	t0 = (now >= ms) ? (now - ms) : 0;
	mload_table[mload_count].t0 = t0;
	mload_table[mload_count].kind = kind;
	mload_count++;
}

void
MLOAD_Reset(const char *map)
{
	const char *base;
	const char *dot;
	const char *note;
	char *k;

	mload_count = 0;
	mload_overflow = false;
	mload_map_ms = 0;
	mload_map_done = false;
#ifdef WITH_MCMD2
	MCMD_DebugReset();
#endif
	base = (map && map[0]) ? map : "?";
	if (!strncmp(base, "maps/", 5))
	{
		base += 5;
	}
	Q_strlcpy(mload_map, base, MLOAD_NAMELEN);
	dot = strchr(mload_map, '.');
	if (dot)
	{
		*(char *)dot = '\0';
	}
	note = (mload_note_cvar && mload_note_cvar->string) ?
		mload_note_cvar->string : "";
	Q_strlcpy(mload_note, note, sizeof(mload_note));
	for (k = mload_note; *k; k++)
	{
		if (*k <= ' ')
		{
			*k = '_';
		}
	}
	mload_map_t0 = (int)Diag_NowMs();
}

void
MLOAD_FinishMap(void)
{
	mload_map_ms = (int)Diag_NowMs() - mload_map_t0;
	mload_map_done = true;
	MLOAD_Record(MLOAD_MAP, mload_map, 0, (unsigned)mload_map_ms);
}

/* KB/s, integer math. No rate for zero-byte rows (MAP) or instant rows. */
static unsigned
MLOAD_RateKBs(unsigned bytes, unsigned ms)
{
	if ((bytes == 0) || (ms == 0))
	{
		return 0;
	}

	return (unsigned)(((uint64_t)bytes * 1000u) / ((uint64_t)ms * 1024u));
}

static const char *
MLOAD_KindName(int kind)
{
	if (kind == MLOAD_TEX)
	{
		return "TEX";
	}

	if (kind == MLOAD_MODEL)
	{
		return "MODEL";
	}

	if (kind == MLOAD_SND_LOAD)
	{
		return "SND-LOAD";
	}

	if (kind == MLOAD_SND_LAZY)
	{
		return "SND-LAZY";
	}

	if (kind == MLOAD_MCB)
	{
		return "MCB";
	}

	if (kind == MLOAD_LM)
	{
		return "LM";
	}

	if (kind == MLOAD_PHASE)
	{
		return "PHASE";
	}

	return "MAP";
}

/* One summary line per kind. Shared by console and SD emitters. */
static void
MLOAD_SummaryLine(int kind, void (*emit)(const char *))
{
	char line[256];
	int i;
	int count;
	unsigned total;
	unsigned min_ms;
	unsigned max_ms;
	const char *min_name;
	const char *max_name;

	count = 0;
	total = 0;
	min_ms = 0xFFFFFFFFu;
	max_ms = 0;
	min_name = "?";
	max_name = "?";

	for (i = 0; i < mload_count; i++)
	{
		if (mload_table[i].kind != kind)
		{
			continue;
		}

		count++;
		total += mload_table[i].ms;

		if (mload_table[i].ms < min_ms)
		{
			min_ms = mload_table[i].ms;
			min_name = mload_table[i].name;
		}

		if (mload_table[i].ms >= max_ms)
		{
			max_ms = mload_table[i].ms;
			max_name = mload_table[i].name;
		}
	}

	if (count == 0)
	{
		Com_sprintf(line, sizeof(line),
			"MLOAD-SUMMARY KIND=%s count=0\n", MLOAD_KindName(kind));
		emit(line);
		return;
	}

	Com_sprintf(line, sizeof(line),
		"MLOAD-SUMMARY KIND=%s count=%d total_ms=%u avg_ms=%u "
		"min_ms=%u min_name=%s max_ms=%u max_name=%s\n",
		MLOAD_KindName(kind), count, total, total / (unsigned)count,
		min_ms, min_name, max_ms, max_name);
	emit(line);
}

/* Top-N worst throughput rows (TEX + MODEL only; MAP has no bytes). */
static void
MLOAD_WorstLines(void (*emit)(const char *), int topn)
{
	char line[192];
	int shown[MLOAD_MAX];
	int i;
	int n;
	int bi;
	unsigned bkbs;

	for (i = 0; i < mload_count; i++)
	{
		shown[i] = 0;
	}

	for (n = 0; n < topn; n++)
	{
		bi = -1;
		bkbs = 0xFFFFFFFFu;

		for (i = 0; i < mload_count; i++)
		{
			unsigned kbs;

			if (shown[i])
			{
				continue;
			}

			if (mload_table[i].kind == MLOAD_MAP)
			{
				continue;
			}

			kbs = MLOAD_RateKBs(mload_table[i].bytes, mload_table[i].ms);

			if (kbs == 0)
			{
				continue;
			}

			if ((bi < 0) || (kbs < bkbs))
			{
				bi = i;
				bkbs = kbs;
			}
		}

		if (bi < 0)
		{
			break;
		}

		shown[bi] = 1;
		Com_sprintf(line, sizeof(line),
			"MLOAD-WORST kbs=%u ms=%u bytes=%u kind=%s name=%s\n",
			bkbs, mload_table[bi].ms, mload_table[bi].bytes,
			MLOAD_KindName(mload_table[bi].kind),
			mload_table[bi].name);
		emit(line);
	}
}

/* Existing persistent counters, read back (MCMD decode work etc.). */
static void
MLOAD_CounterLines(void (*emit)(const char *))
{
	char line[160];
	const metric_display_t *md;
	int i;
	int n;
	int w;

	n = Metrics_GetCount();

	for (w = 0; mload_watched[w]; w++)
	{
		for (i = 0; i < n; i++)
		{
			md = Metrics_GetDisplay(i);

			if (!md)
			{
				continue;
			}

			if (strcmp(md->name, mload_watched[w]))
			{
				continue;
			}

			Com_sprintf(line, sizeof(line),
				"MLOAD-COUNTER name=%s count=%u total=%g\n",
				md->name, md->total_count, md->total_value);
			emit(line);
			break;
		}
	}
}

static void
MLOAD_EmitReport(void (*emit)(const char *))
{
	char line[192];
	int i;
	int kind;

	Com_sprintf(line, sizeof(line), "MLOAD-BEGIN map=%s rows=%d note=%s%s\n",
		mload_map, mload_count, mload_note,
		mload_overflow ? " OVERFLOW" : "");
	emit(line);

	/* Full per-entry table (t0 = start offset for the PC waterfall). */
	for (i = 0; i < mload_count; i++)
	{
		Com_sprintf(line, sizeof(line), "MLOAD %s %u %u %u %s\n",
			MLOAD_KindName(mload_table[i].kind),
			mload_table[i].t0,
			mload_table[i].ms, mload_table[i].bytes,
			mload_table[i].name);
		emit(line);
	}

	for (kind = 0; kind < MLOAD_KINDS; kind++)
	{
		MLOAD_SummaryLine(kind, emit);
	}

	MLOAD_WorstLines(emit, MLOAD_WORST);
	MLOAD_CounterLines(emit);
#ifdef WITH_MCMD2
	MCMD_DebugEmit(emit);
#endif
	Com_sprintf(line, sizeof(line), "MLOAD-END map=%s\n", mload_map);
	emit(line);
}

void
MLOAD_Report(void)
{
	MLOAD_EmitReport(Diag_Emit);
}

static diag_report_file_t mload_report_file;

static void
MLOAD_EmitReportLine(const char *line)
{
	Diag_Emit(line);
	DiagReport_Write(&mload_report_file, line);
}

void
MLOAD_SaveSD(void)
{
	DiagReport_OpenSlot(MLOAD_SD_NAME, &mload_report_file);
	MLOAD_EmitReport(MLOAD_EmitReportLine);
	DiagReport_Close(&mload_report_file);
	DiagReport_PrintResult("loadreport_save", &mload_report_file);
}

static void
MLOAD_Report_f(void)
{
	MLOAD_Report();
}

static void
MLOAD_SaveSD_f(void)
{
	MLOAD_SaveSD();
}

void
MLOAD_CvarsInit(void)
{
	Cmd_AddCommand("loadreport", MLOAD_Report_f);
	Cmd_AddCommand("loadreport_save", MLOAD_SaveSD_f);
	mload_note_cvar = Cvar_Get("mload_note", "", CVAR_ARCHIVE);
}

#endif /* ENABLE_METRICS */
