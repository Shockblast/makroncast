/*
 * Makroncast - metrics_load.c
 *
 * TEMPORAL Fase 0b (see IA/PLAN-sh4der-pvr.md): per-asset load timing.
 * Debug-only TU (METRICS_OBJS_ in objs_common.mk): never linked in
 * release. Deactivation = build MODE, not deletion.
 *
 * What it records: one row per first-seen (kind, name) with file/texel
 * bytes and elapsed ms. Dedup keeps the FIRST occurrence, so re-resolves
 * (skins reloaded per model, cache probes) don't inflate the table, and
 * the 2048-row cap stops recording instead of wrapping.
 *
 * What it does NOT record: MCMD frame decodes. Those happen on first
 * draw, outside registration, through MCMD_EnsureFrames (multi-return
 * hot path -- deliberately untouched). The existing MCMD_Cold /
 * MCMD_Resume / MCMD_Steps counters already quantify that work; the
 * report reads them back via Metrics_GetDisplay.
 *
 * Sound (MLOAD_SND) records one row per freshly loaded sfx in
 * S_EndRegistration; already-cached and failed loads are skipped, so
 * snd_restart mid-session only appends genuinely new sounds. Bytes are
 * the backend buffer size (USE_OPENAL); SDL builds record ms only.
 *
 * Real-hardware reporting: no console, no .log export, no dcload on a
 * stock console. The full table + summary are aggregated on-device and
 * written as plain text to VMU file MKLOADnn (first free 00..99, up to
 * 96 KB payload, icon-less VMS, VMUFS_OVERWRITE), then copied to SD
 * with DreamShell. Same text is always printed to the console too
 * (serial + toggleconsole screenshot fallback).
 */

#include "../../common/header/common.h"
#include "../../common/header/metrics.h"
#include "metrics_load.h"

/* Strong impl in cl_metrics.c (always linked); SD mirror of VMU dumps. */
extern qboolean Metrics_WriteTextToSD(const char *name, const char *text, size_t len);

#ifdef PLATFORM_DC
#include <dc/maple.h>
#include <dc/vmufs.h>
#endif

/* The no-op macros in metrics_load.h collide with the definitions below
 * when (ab)used with ENABLE_METRICS=0. This TU only links in debug, but
 * stay compilable in both modes anyway. */
#if ENABLE_METRICS

#define MLOAD_MAX 2048
#define MLOAD_NAMELEN 64
#define MLOAD_WORST 15
#define MLOAD_VMU_NAME "MKLOAD"
#define MLOAD_VMU_BUFSIZE (90 * 1024)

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
	"MCMD_Cold", "MCMD_Resume", "MCMD_PoolHit", "MCMD_Hit", "MCMD_Steps",
	"FS_Stat", "DL_Start",
	"FS Open Time", "FS Seek Time", "FS Read Time",
	"TEXCHECK_ONE", "TEXCHECK_N", "DLCALL_N",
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
	now = (unsigned)Sys_Milliseconds() - (unsigned)mload_map_t0;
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
	mload_map_t0 = Sys_Milliseconds();
}

void
MLOAD_FinishMap(void)
{
	mload_map_ms = Sys_Milliseconds() - mload_map_t0;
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

	return (bytes * 1000u) / (ms * 1024u);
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

	if (kind == MLOAD_SND)
	{
		return "SND";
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

/* One summary line per kind. Shared by console and VMU emitters. */
static void
MLOAD_SummaryLine(int kind, void (*emit)(const char *))
{
	char line[160];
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
MLOAD_EmitConsole(const char *line)
{
	Com_Printf("%s", line);
}

void
MLOAD_Report(void)
{
	char line[192];
	int i;
	int kind;

	Com_Printf("MLOAD-BEGIN map=%s rows=%d note=%s%s\n",
		mload_map, mload_count, mload_note,
		mload_overflow ? " OVERFLOW" : "");

	/* Full per-entry table (t0 = start offset for the PC waterfall). */
	for (i = 0; i < mload_count; i++)
	{
		Com_sprintf(line, sizeof(line), "MLOAD %s %u %u %u %s\n",
			MLOAD_KindName(mload_table[i].kind),
			mload_table[i].t0,
			mload_table[i].ms, mload_table[i].bytes,
			mload_table[i].name);
		Com_Printf("%s", line);
	}

	for (kind = 0; kind < MLOAD_KINDS; kind++)
	{
		MLOAD_SummaryLine(kind, MLOAD_EmitConsole);
	}

	MLOAD_WorstLines(MLOAD_EmitConsole, MLOAD_WORST);
	MLOAD_CounterLines(MLOAD_EmitConsole);
	Com_Printf("MLOAD-END map=%s\n", mload_map);
}

#ifdef PLATFORM_DC
/* VMU export: full table + summary, same text as the console report.
 * Minimal VMS package, icon-less, same layout as VMU_WriteFile
 * (sv_savevmu.c): 128 B header + payload, CRC over the whole need.
 * Auto slot: first free MKLOAD00..99, so repeated saves don't overwrite.
 * If the directory can't be read, falls back to the fixed base name. */
static qboolean
MLOAD_VMUWrite(const char *text, size_t len)
{
	maple_device_t *dev;
	cvar_t *port;
	int p;
	int u;
	char name[16];
	uint8_t *packed;
	size_t need;
	size_t padded;
	uint16_t crc;
	int wr;
	vmu_dir_t *dirs;
	int ndirs;
	int i;
	int slot;
	int taken;
	int existing;
	char fn[VMU_FILENAME_SIZE + 1];

	if (!text || (len == 0))
	{
		return false;
	}

	port = Cvar_Get("vmu_port", "a1", CVAR_ARCHIVE);

	if (!port || (strlen(port->string) < 2))
	{
		Com_Printf("loadreport_save: no VMU port configured.\n");
		return false;
	}

	p = (port->string[0] | 32) - 'a';
	u = port->string[1] - '0';

	if ((p < 0) || (p > 3) || (u < 0) || (u > 5))
	{
		Com_Printf("loadreport_save: bad vmu_port '%s'.\n", port->string);
		return false;
	}

	dev = maple_enum_dev(p, u);

	if (!dev)
	{
		Com_Printf("loadreport_save: no memory card.\n");
		return false;
	}

	Q_strlcpy(name, MLOAD_VMU_NAME, sizeof(name));
	need = 128 + len;
	packed = Z_TagMalloc(need, TAG_SAVEGAME);

	if (!packed)
	{
		return false;
	}

	Mem_Zero(packed, need);
	memset(packed, ' ', 5);
	memcpy(packed, "Q2 LOAD", 7);
	memset(packed + 16, ' ', 32);
	memcpy(packed + 16, "Quake2 load report", 18);
	memset(packed + 48, 0, 16);
	memcpy(packed + 48, "MAKRONCAST_Q2", 13);
	packed[64] = 0;   /* icon_cnt */
	packed[65] = 0;
	packed[66] = 1;   /* anim speed */
	packed[67] = 0;   /* EC_NONE */
	packed[68] = 0;
	packed[69] = 0;
	/* crc at 70..71 computed below, field zeroed */
	packed[72] = (uint8_t)(len & 0xFF);
	packed[73] = (uint8_t)((len >> 8) & 0xFF);
	packed[74] = (uint8_t)((len >> 16) & 0xFF);
	packed[75] = (uint8_t)((len >> 24) & 0xFF);
	memcpy(packed + 128, text, len);

	crc = mkvl_crc16(packed, need);
	packed[70] = (uint8_t)(crc & 0xFF);
	packed[71] = (uint8_t)((crc >> 8) & 0xFF);

	padded = (need + 511) / 512;

	/* Numbered slots are always new files; the own-blocks reuse only
	 * applies to the readdir-failure fallback (fixed base name). */
	existing = 0;

	if (vmufs_readdir(dev, &dirs, &ndirs) >= 0)
	{
		for (slot = 0; slot <= 99; slot++)
		{
			Com_sprintf(name, sizeof(name), "%s%02d",
				MLOAD_VMU_NAME, slot);
			taken = 0;

			for (i = 0; i < ndirs; i++)
			{
				if (dirs[i].filetype == 0x00)
				{
					continue;
				}

				memcpy(fn, dirs[i].filename, VMU_FILENAME_SIZE);
				fn[VMU_FILENAME_SIZE] = '\0';

				if (!strcmp(fn, name))
				{
					taken = 1;
					break;
				}
			}

			if (!taken)
			{
				break;
			}
		}

		free(dirs);

		if (slot > 99)
		{
			Com_Printf("loadreport_save: no free slot "
				"(MKLOAD00..99 used).\n");
			Z_Free(packed);
			return false;
		}
	}

	if (vmufs_free_blocks(dev) + existing < (int)padded)
	{
		Com_Printf("loadreport_save: need %d blocks, not enough free.\n",
			(int)padded);
		Z_Free(packed);
		return false;
	}

	wr = vmufs_write(dev, name, packed, need, VMUFS_OVERWRITE);
	Z_Free(packed);

	if (wr < 0)
	{
		Com_Printf("loadreport_save: write failed.\n");
		return false;
	}

	Com_Printf("VMU: wrote %s (%d blocks). Copy to SD with DreamShell.\n",
		name, (int)padded);
	return true;
}
#endif /* PLATFORM_DC */

/* VMU-bound emitter: bounded static buffer, summary only. */
static char mload_vmubuf[MLOAD_VMU_BUFSIZE];
static int mload_vmupos;

static void
MLOAD_EmitVMU(const char *line)
{
	int room;
	int n;

	room = MLOAD_VMU_BUFSIZE - mload_vmupos - 1;

	if (room <= 1)
	{
		return;
	}

	n = (int)strlen(line);

	if (n > room)
	{
		n = room;
	}

	memcpy(mload_vmubuf + mload_vmupos, line, (size_t)n);
	mload_vmupos += n;
	mload_vmubuf[mload_vmupos] = '\0';
}

void
MLOAD_SaveVMU(void)
{
	char line[192];
	int kind;
	int i;

	/* Console mirror first: serial + toggleconsole screenshot fallback. */
	MLOAD_Report();

	mload_vmupos = 0;
	mload_vmubuf[0] = '\0';

	Com_sprintf(line, sizeof(line), "MLOAD-BEGIN map=%s rows=%d note=%s%s\n",
		mload_map, mload_count, mload_note,
		mload_overflow ? " OVERFLOW" : "");
	MLOAD_EmitVMU(line);

	/* Full per-entry table (fits: ~70 B/row; base1 ~450 rows ~= 32 KB).
	 * Truncates gracefully at MLOAD_VMU_BUFSIZE via MLOAD_EmitVMU. */
	for (i = 0; i < mload_count; i++)
	{
		Com_sprintf(line, sizeof(line), "MLOAD %s %u %u %u %s\n",
			MLOAD_KindName(mload_table[i].kind),
			mload_table[i].t0,
			mload_table[i].ms, mload_table[i].bytes,
			mload_table[i].name);
		MLOAD_EmitVMU(line);
	}

	for (kind = 0; kind < MLOAD_KINDS; kind++)
	{
		MLOAD_SummaryLine(kind, MLOAD_EmitVMU);
	}

	MLOAD_WorstLines(MLOAD_EmitVMU, MLOAD_WORST);
	MLOAD_CounterLines(MLOAD_EmitVMU);

	Com_sprintf(line, sizeof(line), "MLOAD-END map=%s\n", mload_map);
	MLOAD_EmitVMU(line);

	Metrics_WriteTextToSD("MKLOAD", mload_vmubuf, strlen(mload_vmubuf));

#ifdef PLATFORM_DC
	if (!MLOAD_VMUWrite(mload_vmubuf, strlen(mload_vmubuf)))
	{
		Com_Printf("loadreport_save: VMU export failed; console text above.\n");
	}
#else
	Com_Printf("loadreport_save: VMU export is Dreamcast-only; "
		"full report above (qconsole.log).\n");
#endif
}

static void
MLOAD_Report_f(void)
{
	MLOAD_Report();
}

static void
MLOAD_SaveVMU_f(void)
{
	MLOAD_SaveVMU();
}

void
MLOAD_CvarsInit(void)
{
	Cmd_AddCommand("loadreport", MLOAD_Report_f);
	Cmd_AddCommand("loadreport_save", MLOAD_SaveVMU_f);
	mload_note_cvar = Cvar_Get("mload_note", "", CVAR_ARCHIVE);
}

#endif /* ENABLE_METRICS */
