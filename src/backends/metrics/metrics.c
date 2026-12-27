/*
 * Makroncast - metrics.c
 *
 * Metrics registry with declarative metadata (kind/unit/category/persistent),
 * resolved-ID fast paths, fixed Begin/End sentinel, per-frame display cleanup
 * and unit-aware formatting. Debug-only TU (METRICS_OBJS_, MODE=debug).
 */

#include "../../common/header/common.h"

#ifdef PLATFORM_DC
#include <kos.h>
#endif

#include "metrics_common.h"
#include "../diag/diag.h"
#include "../diag/diag_report.h"

#define MAX_METRICS 160
#define METRIC_EXTRA_NAMES 16
#define METRIC_CACHE_SIZE 128

typedef struct {
	const char *name;
	metric_kind_t kind;
	metric_unit_t unit;
	metric_category_t category;
	qboolean persistent;
} metric_meta_t;

/* Declarative catalog: adding a metric should require adding it here (the
 * callsites only pass the name). Unknown names still register with defaults
 * plus a debug warning, never silent truncation. */
static const metric_meta_t metric_catalog[] = {
	{ "CL_Frame", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_GAME, false },
	{ "FS Open Time", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_FS, true },
	{ "FS Read Bytes", METRIC_KIND_COUNTER, METRIC_UNIT_BYTES, METRIC_CAT_FS, true },
	{ "FS Read Time", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_FS, true },
	{ "FS Seek Time", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_FS, true },
	{ "FS_Stat", METRIC_KIND_COUNTER, METRIC_UNIT_COUNT, METRIC_CAT_FS, true },
	{ "HW_BrTaken", METRIC_KIND_COUNTER, METRIC_UNIT_COUNT, METRIC_CAT_HW, true },
	{ "HW_DCMiss", METRIC_KIND_COUNTER, METRIC_UNIT_COUNT, METRIC_CAT_HW, true },
	{ "HW_FPU", METRIC_KIND_COUNTER, METRIC_UNIT_COUNT, METRIC_CAT_HW, true },
	{ "HW_FrzDC", METRIC_KIND_COUNTER, METRIC_UNIT_COUNT, METRIC_CAT_HW, true },
	{ "HW_FrzIC", METRIC_KIND_COUNTER, METRIC_UNIT_COUNT, METRIC_CAT_HW, true },
	{ "HW_ICMiss", METRIC_KIND_COUNTER, METRIC_UNIT_COUNT, METRIC_CAT_HW, true },
#ifdef WITH_MCMD2
	{ "MCMD_Anchor", METRIC_KIND_COUNTER, METRIC_UNIT_COUNT, METRIC_CAT_RENDER, true },
	{ "MCMD_Cold", METRIC_KIND_COUNTER, METRIC_UNIT_COUNT, METRIC_CAT_RENDER, true },
	{ "MCMD_Evict", METRIC_KIND_COUNTER, METRIC_UNIT_COUNT, METRIC_CAT_RENDER, true },
	{ "MCMD_Hit", METRIC_KIND_COUNTER, METRIC_UNIT_COUNT, METRIC_CAT_RENDER, true },
	{ "MCMD_PoolHit", METRIC_KIND_COUNTER, METRIC_UNIT_COUNT, METRIC_CAT_RENDER, true },
	{ "MCMD_Resume", METRIC_KIND_COUNTER, METRIC_UNIT_COUNT, METRIC_CAT_RENDER, true },
	{ "MCMD_Steps", METRIC_KIND_COUNTER, METRIC_UNIT_COUNT, METRIC_CAT_RENDER, true },
#endif
	{ "M_Draw", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_UI, false },
	{ "PVR_ErrISP", METRIC_KIND_GAUGE, METRIC_UNIT_COUNT, METRIC_CAT_RENDER, true },
	{ "PVR_ErrTotal", METRIC_KIND_GAUGE, METRIC_UNIT_COUNT, METRIC_CAT_RENDER, true },
	{ "PVR_Fps", METRIC_KIND_GAUGE, METRIC_UNIT_FPS, METRIC_CAT_RENDER, true },
	{ "PVR_FpsMin", METRIC_KIND_GAUGE, METRIC_UNIT_FPS, METRIC_CAT_RENDER, true },
	{ "PVR_FrameMs", METRIC_KIND_GAUGE, METRIC_UNIT_MS, METRIC_CAT_RENDER, true },
	{ "PVR_FrameMsMax", METRIC_KIND_GAUGE, METRIC_UNIT_MS, METRIC_CAT_RENDER, true },
	{ "PVR_RegMs", METRIC_KIND_GAUGE, METRIC_UNIT_MS, METRIC_CAT_RENDER, true },
	{ "PVR_RndMs", METRIC_KIND_GAUGE, METRIC_UNIT_MS, METRIC_CAT_RENDER, true },
	{ "PVR_VtxBuf", METRIC_KIND_GAUGE, METRIC_UNIT_BYTES, METRIC_CAT_RENDER, true },
	{ "PVR_VtxBufMax", METRIC_KIND_GAUGE, METRIC_UNIT_BYTES, METRIC_CAT_RENDER, true },
	{ "PVR_WaitReady", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_RENDER, false },
	{ "RAM_Global_Buf", METRIC_KIND_GAUGE, METRIC_UNIT_BYTES, METRIC_CAT_MEM_POOL, true },
	{ "RAM_Global_Cap", METRIC_KIND_GAUGE, METRIC_UNIT_BYTES, METRIC_CAT_MEM_POOL, true },
	{ "RAM_Global_Free", METRIC_KIND_GAUGE, METRIC_UNIT_BYTES, METRIC_CAT_MEM_POOL, true },
	{ "RAM_Global_Used", METRIC_KIND_GAUGE, METRIC_UNIT_BYTES, METRIC_CAT_MEM_POOL, true },
	{ "RAM_Hunk_Cap", METRIC_KIND_GAUGE, METRIC_UNIT_BYTES, METRIC_CAT_MEM_POOL, true },
	{ "RAM_Hunk_Free", METRIC_KIND_GAUGE, METRIC_UNIT_BYTES, METRIC_CAT_MEM_POOL, true },
	{ "RAM_Hunk_Used", METRIC_KIND_GAUGE, METRIC_UNIT_BYTES, METRIC_CAT_MEM_POOL, true },
	{ "RAM_KOS_Headroom", METRIC_KIND_GAUGE, METRIC_UNIT_BYTES, METRIC_CAT_MEM_KOS, true },
	{ "RAM_KOS_Sbrk", METRIC_KIND_GAUGE, METRIC_UNIT_BYTES, METRIC_CAT_MEM_KOS, true },
	{ "RAM_KOS_Static", METRIC_KIND_GAUGE, METRIC_UNIT_BYTES, METRIC_CAT_MEM_KOS, true },
	{ "RAM_KOS_Used", METRIC_KIND_GAUGE, METRIC_UNIT_BYTES, METRIC_CAT_MEM_KOS, true },
	{ "RAM_Pool_Total", METRIC_KIND_GAUGE, METRIC_UNIT_BYTES, METRIC_CAT_MEM_POOL, true },
	{ "RAM_Zone_Cap", METRIC_KIND_GAUGE, METRIC_UNIT_BYTES, METRIC_CAT_MEM_POOL, true },
	{ "RAM_Zone_Free", METRIC_KIND_GAUGE, METRIC_UNIT_BYTES, METRIC_CAT_MEM_POOL, true },
	{ "RAM_Zone_Used", METRIC_KIND_GAUGE, METRIC_UNIT_BYTES, METRIC_CAT_MEM_POOL, true },
	{ "R_AliasCull", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_RENDER, false },
	{ "R_AliasEmit", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_RENDER, false },
	{ "R_AliasEmit1", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_RENDER, false },
	{ "R_AliasEmit2", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_RENDER, false },
	{ "R_AliasLerp", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_RENDER, false },
	{ "R_AliasSetup", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_RENDER, false },
	{ "R_AliasXform", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_RENDER, false },
	{ "R_AlphaSurf", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_RENDER, false },
	{ "R_BeamDraw", METRIC_KIND_COUNTER, METRIC_UNIT_COUNT, METRIC_CAT_RENDER, true },
	{ "R_BeginFrame", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_RENDER, false },
	{ "R_BlendLightmaps", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_RENDER, false },
	{ "R_BrushEmit", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_RENDER, false },
	{ "R_BrushSetup", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_RENDER, false },
	{ "R_Dlights", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_RENDER, false },
	{ "R_DrawAlphaSurfaces", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_RENDER, false },
	{ "R_DrawEntities", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_RENDER, false },
	{ "R_DrawEntitiesOnList(O)", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_RENDER, false },
	{ "R_DrawEntitiesOnList(T)", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_RENDER, false },
	{ "R_DrawParticles", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_RENDER, false },
	{ "R_DrawSky", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_RENDER, false },
	{ "R_DrawTextureChains", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_RENDER, false },
	{ "R_DrawViewModel", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_RENDER, false },
	{ "R_DrawWorld", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_RENDER, false },
	{ "R_EndFrame", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_RENDER, false },
	{ "R_EndWorld", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_RENDER, false },
	{ "R_EntLMUp", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_RENDER, false },
	{ "R_EntLightmap", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_RENDER, false },
	{ "R_FlareCull", METRIC_KIND_COUNTER, METRIC_UNIT_COUNT, METRIC_CAT_RENDER, true },
	{ "R_FlareQuads", METRIC_KIND_COUNTER, METRIC_UNIT_COUNT, METRIC_CAT_RENDER, true },
	{ "R_Flares", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_RENDER, false },
	{ "R_Flash", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_RENDER, false },
	{ "R_FrameSetup", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_RENDER, false },
	{ "R_GlowDraw", METRIC_KIND_COUNTER, METRIC_UNIT_COUNT, METRIC_CAT_RENDER, true },
	{ "R_GlowEmit", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_RENDER, false },
	{ "R_GlowImgs", METRIC_KIND_COUNTER, METRIC_UNIT_COUNT, METRIC_CAT_RENDER, true },
	{ "R_GlowVertsW", METRIC_KIND_COUNTER, METRIC_UNIT_COUNT, METRIC_CAT_RENDER, true },
	{ "R_ImgLoad", METRIC_KIND_COUNTER, METRIC_UNIT_COUNT, METRIC_CAT_RENDER, true },
	{ "R_ImgScan", METRIC_KIND_COUNTER, METRIC_UNIT_COUNT, METRIC_CAT_RENDER, true },
#ifdef WITH_MCMD2
	{ "R_MCMDDecode", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_RENDER, false },
#endif
	{ "R_PolyBlend", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_RENDER, false },
	{ "R_RegenAllLightmaps", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_RENDER, false },
	{ "R_RenderFrame", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_RENDER, false },
	{ "R_RenderView", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_RENDER, false },
	{ "R_Shadows", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_RENDER, false },
	{ "R_SpriteDraw", METRIC_KIND_COUNTER, METRIC_UNIT_COUNT, METRIC_CAT_RENDER, true },
	{ "R_StripFan", METRIC_KIND_COUNTER, METRIC_UNIT_COUNT, METRIC_CAT_RENDER, true },
	{ "R_StripFast", METRIC_KIND_COUNTER, METRIC_UNIT_COUNT, METRIC_CAT_RENDER, true },
	{ "R_WorldGlow", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_RENDER, false },
	{ "R_WorldGlowEmit", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_RENDER, true },
	{ "R_WorldGlowGather", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_RENDER, true },
	{ "R_WorldGlowXform", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_RENDER, true },
	{ "R_WorldLightmap", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_RENDER, false },
	{ "R_WorldVerts", METRIC_KIND_COUNTER, METRIC_UNIT_COUNT, METRIC_CAT_RENDER, true },
	{ "SCR_2D", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_UI, false },
	{ "SCR_Console", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_UI, false },
	{ "SCR_Crosshair", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_UI, false },
	{ "SCR_HUDLayout", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_UI, false },
	{ "SCR_Inv", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_UI, false },
	{ "SCR_Layout", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_UI, false },
	{ "SCR_Menu", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_UI, false },
	{ "SCR_Overlay", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_UI, false },
	{ "SCR_Speed", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_UI, false },
	{ "SCR_Stats", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_UI, false },
	{ "SCR_Tile", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_UI, false },
	{ "SCR_UpdateScreen", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_UI, false },
	{ "SRAM_Cap", METRIC_KIND_GAUGE, METRIC_UNIT_BYTES, METRIC_CAT_MEM_SRAM, true },
	{ "SRAM_Free", METRIC_KIND_GAUGE, METRIC_UNIT_BYTES, METRIC_CAT_MEM_SRAM, true },
	{ "SRAM_Used", METRIC_KIND_GAUGE, METRIC_UNIT_BYTES, METRIC_CAT_MEM_SRAM, true },
	{ "SV_Frame", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_GAME, false },
	{ "S_Issue", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_SOUND, false },
	{ "S_Loops", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_SOUND, false },
	{ "S_Music", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_SOUND, false },
	{ "S_SfxStream", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_SOUND, false },
	{ "S_Update", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_SOUND, false },
	{ "S_Voices", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_SOUND, false },
	{ "VRAM_Budget", METRIC_KIND_GAUGE, METRIC_UNIT_BYTES, METRIC_CAT_MEM_VRAM, true },
	{ "VRAM_Free", METRIC_KIND_GAUGE, METRIC_UNIT_BYTES, METRIC_CAT_MEM_VRAM, true },
	{ "VRAM_Over", METRIC_KIND_GAUGE, METRIC_UNIT_COUNT, METRIC_CAT_MEM_VRAM, true },
	{ "VRAM_Pct", METRIC_KIND_GAUGE, METRIC_UNIT_PERCENT, METRIC_CAT_MEM_VRAM, true },
	{ "VRAM_Used", METRIC_KIND_GAUGE, METRIC_UNIT_BYTES, METRIC_CAT_MEM_VRAM, true },
	{ "V_View", METRIC_KIND_TIMER, METRIC_UNIT_MS, METRIC_CAT_RENDER, false },
};

typedef struct {
	const char *name;
	metric_kind_t kind;
	metric_unit_t unit;
	metric_category_t category;
	qboolean persistent;
	uint64_t start_time;
	uint64_t frame_total;
	uint32_t frame_count;
	uint64_t total_time;
	uint32_t total_count;
	uint64_t min_sample;
	uint64_t peak_sample;
	double gauge_value;
	double gauge_peak;
	qboolean has_value;
	qboolean updated_frame;
} metric_t;

typedef struct {
	const char *name;
	int id;
	qboolean valid;
} metric_cache_t;

static metric_t metrics[MAX_METRICS];
static int num_metrics;

static metric_display_t metrics_display[MAX_METRICS];

static char metric_extra_names[METRIC_EXTRA_NAMES][METRIC_NAME_MAX];
static int metric_extra_count;
static qboolean metric_overflow_warned;

static metric_cache_t metric_cache[METRIC_CACHE_SIZE];
static int current_metric_stack[MAX_METRICS];
static int stack_ptr;

static unsigned
MetricHash(const char *s)
{
	unsigned h = 2166136261u;

	if (!s)
	{
		return 0;
	}
	while (*s)
	{
		h ^= (unsigned char)*s++;
		h *= 16777619u;
	}
	return h;
}

static int
MetricCacheGet(const char *name)
{
	unsigned idx = MetricHash(name) & (METRIC_CACHE_SIZE - 1);
	metric_cache_t *e = &metric_cache[idx];

	if (e->valid && e->name && !strcmp(e->name, name))
	{
		return e->id;
	}
	return -1;
}

static void
MetricCachePut(const char *name, int id)
{
	unsigned idx = MetricHash(name) & (METRIC_CACHE_SIZE - 1);
	metric_cache_t *e = &metric_cache[idx];

	e->name = name;
	e->id = id;
	e->valid = true;
}

static void
MetricDisplayReset(int i)
{
	metric_display_t *d = &metrics_display[i];
	const metric_t *m = &metrics[i];

	memset(d, 0, sizeof(*d));
	d->name = m->name;
	d->kind = m->kind;
	d->unit = m->unit;
	d->category = m->category;
	d->persistent = m->persistent;
}

static int
MetricRegister(const char *name, metric_kind_t kind, metric_unit_t unit,
	metric_category_t category, qboolean persistent)
{
	metric_t *m;
	int id;

	if (!name || !name[0])
	{
		return -1;
	}
	if (num_metrics >= MAX_METRICS)
	{
		if (!metric_overflow_warned)
		{
			metric_overflow_warned = true;
			Diag_Printf("metrics: registry full (%d), dropping '%s'\n",
				MAX_METRICS, name);
		}
		return -1;
	}

	id = num_metrics++;
	m = &metrics[id];
	memset(m, 0, sizeof(*m));
	m->name = name;
	m->kind = kind;
	m->unit = unit;
	m->category = category;
	m->persistent = persistent;
	m->min_sample = (uint64_t)-1;
	MetricDisplayReset(id);
	return id;
}

static int
FindMetric(const char *name, metric_kind_t kind, qboolean persistent)
{
	int i;
	int id;
	size_t len;
	const metric_meta_t *meta;
	metric_unit_t unit;
	metric_category_t category;
	char *copy;

	if (!name || !name[0])
	{
		return -1;
	}
	id = MetricCacheGet(name);
	if (id >= 0)
	{
		return id;
	}

	for (i = 0; i < num_metrics; i++)
	{
		if (metrics[i].name && !strcmp(metrics[i].name, name))
		{
			MetricCachePut(metrics[i].name, i);
			return i;
		}
	}

	/* Unknown metric: warn and register with metadata defaults (explicit,
	 * never a silent loss). */
	len = strlen(name);
	if (len >= METRIC_NAME_MAX || metric_extra_count >= METRIC_EXTRA_NAMES)
	{
		if (!metric_overflow_warned)
		{
			metric_overflow_warned = true;
			Diag_Printf("metrics: cannot register '%s' (name/extra table full)\n",
				name);
		}
		return -1;
	}

	meta = NULL;
	for (i = 0; i < (int)(sizeof(metric_catalog) / sizeof(metric_catalog[0])); i++)
	{
		if (!strcmp(metric_catalog[i].name, name))
		{
			meta = &metric_catalog[i];
			break;
		}
	}
	if (meta)
	{
		kind = meta->kind;
		unit = meta->unit;
		category = meta->category;
		persistent = meta->persistent;
	}
	else
	{
		unit = (kind == METRIC_KIND_TIMER) ? METRIC_UNIT_MS : METRIC_UNIT_COUNT;
		category = METRIC_CAT_MISC;
		Diag_Printf("metrics: unregistered metric '%s' (using defaults)\n", name);
	}

	copy = metric_extra_names[metric_extra_count++];
	memcpy(copy, name, len);
	copy[len] = '\0';
	id = MetricRegister(copy, kind, unit, category, persistent);
	if (id >= 0)
	{
		MetricCachePut(metrics[id].name, id);
	}
	return id;
}

void
Metrics_Init(void)
{
	size_t i;

	Mem_Zero(metrics, sizeof(metrics));
	Mem_Zero(metrics_display, sizeof(metrics_display));
	memset(metric_cache, 0, sizeof(metric_cache));
	num_metrics = 0;
	metric_extra_count = 0;
	metric_overflow_warned = false;
	stack_ptr = 0;

	for (i = 0; i < sizeof(metric_catalog) / sizeof(metric_catalog[0]); i++)
	{
		MetricRegister(metric_catalog[i].name, metric_catalog[i].kind,
			metric_catalog[i].unit, metric_catalog[i].category,
			metric_catalog[i].persistent);
	}

	Metrics_CvarsInit();
}

void
Metrics_StartFrame(void)
{
	/* Per-frame accumulators are cleared at EndFrame; nothing needed here. */
}

void
Metrics_EndFrame(void)
{
	int i;

	Metrics_DispatchAll();

	for (i = 0; i < num_metrics; i++)
	{
		metric_t *m = &metrics[i];
		metric_display_t *d = &metrics_display[i];
		int show;
		int filtered = 0;

		show = m->updated_frame;
		if (m->kind == METRIC_KIND_TIMER && cl_metrics_threshold &&
		    cl_metrics_threshold->value > 0 &&
		    m->frame_total < (uint64_t)cl_metrics_threshold->value)
		{
			show = 0;
			filtered = 1;
		}

		if (m->kind == METRIC_KIND_GAUGE)
		{
			d->updated = m->updated_frame ? true : false;
			if (d->updated)
			{
				d->frame_value = m->gauge_value;
				d->frame_count = 1;
				d->total_value = m->gauge_value;
				d->total_count = 1;
				d->max_value = m->gauge_peak;
				d->has_value = true;
			}
			m->updated_frame = false;
			continue;
		}

		d->updated = show ? true : false;
		if (show)
		{
			if (m->kind == METRIC_KIND_TIMER)
			{
				d->frame_value = (double)m->frame_total / 1000.0;
				d->min_value = (m->min_sample == (uint64_t)-1) ? 0 :
					(double)m->min_sample / 1000.0;
				d->max_value = (double)m->peak_sample / 1000.0;
			}
			else
			{
				d->frame_value = (double)m->frame_total;
				d->min_value = 0;
				d->max_value = 0;
			}
			d->frame_count = m->frame_count;
			d->has_value = true;
		}
		else if (filtered)
		{
			/* Threshold hides small timers; do not keep a stale prior value. */
			d->frame_value = 0;
			d->frame_count = 0;
			d->min_value = 0;
			d->has_value = false;
		}

		if (m->persistent)
		{
			if (m->kind == METRIC_KIND_TIMER)
			{
				d->total_value = (double)m->total_time / 1000.0;
			}
			else
			{
				d->total_value = (double)m->total_time;
			}
			d->total_count = m->total_count;
		}
		else if (show)
		{
			d->total_value = d->frame_value;
			d->total_count = d->frame_count;
		}

		m->frame_total = 0;
		m->frame_count = 0;
		m->min_sample = (uint64_t)-1;
		m->updated_frame = false;
	}
	stack_ptr = 0;
}

int
Metrics_GetCount(void)
{
	return num_metrics;
}

const metric_display_t *
Metrics_GetDisplay(int index)
{
	if (index >= 0 && index < num_metrics)
	{
		return &metrics_display[index];
	}
	return NULL;
}

const metric_display_t *
Metrics_GetDisplayById(int id)
{
	if (id >= 0 && id < num_metrics)
	{
		return &metrics_display[id];
	}
	return NULL;
}

void
Metrics_Reset_f(void)
{
	int i;

	for (i = 0; i < num_metrics; i++)
	{
		metric_t *m = &metrics[i];
		m->start_time = 0;
		m->frame_total = 0;
		m->frame_count = 0;
		m->total_time = 0;
		m->total_count = 0;
		m->min_sample = (uint64_t)-1;
		m->peak_sample = 0;
		m->gauge_value = 0;
		m->gauge_peak = 0;
		m->has_value = false;
		m->updated_frame = false;
		MetricDisplayReset(i);
	}
	Diag_Emit("Metrics reset.\n");
}

static void
MetricTimerSample(int id, uint64_t elapsed)
{
	metric_t *m = &metrics[id];

	m->frame_total += elapsed;
	m->frame_count++;
	m->updated_frame = true;
	if (elapsed < m->min_sample)
	{
		m->min_sample = elapsed;
	}
	if (elapsed > m->peak_sample)
	{
		m->peak_sample = elapsed;
	}
}

static void
MetricAddTime(int id, uint64_t us)
{
	metric_t *m = &metrics[id];

	m->frame_total += us;
	m->frame_count++;
	m->total_time += us;
	m->total_count++;
	m->updated_frame = true;
	if (us < m->min_sample)
	{
		m->min_sample = us;
	}
	if (us > m->peak_sample)
	{
		m->peak_sample = us;
	}
}

static void
MetricAddCount(int id, uint64_t count)
{
	metric_t *m = &metrics[id];

	m->frame_total += count;
	m->frame_count++;
	m->total_time += count;
	m->total_count++;
	m->updated_frame = true;
}

static void
MetricGaugeSet(int id, double value)
{
	metric_t *m = &metrics[id];

	m->gauge_value = value;
	if (!m->has_value || value > m->gauge_peak)
	{
		m->gauge_peak = value;
	}
	m->has_value = true;
	m->updated_frame = true;
}

int
Metrics_TimerId(const char *name)
{
	return FindMetric(name, METRIC_KIND_TIMER, false);
}

int
Metrics_CounterId(const char *name)
{
	return FindMetric(name, METRIC_KIND_COUNTER, true);
}

int
Metrics_GaugeId(const char *name)
{
	return FindMetric(name, METRIC_KIND_GAUGE, true);
}

void
Metrics_BeginId(int id)
{
	if (!Metrics_Enabled() || id < 0 || id >= num_metrics ||
	    stack_ptr >= MAX_METRICS)
	{
		if (stack_ptr < MAX_METRICS)
		{
			current_metric_stack[stack_ptr++] = -1;
		}
		return;
	}
	current_metric_stack[stack_ptr++] = id;
	metrics[id].start_time = Sys_Microseconds();
}

void
_Metrics_Begin(const char *name)
{
	int id;

	if (!Metrics_Enabled())
	{
		if (stack_ptr < MAX_METRICS)
		{
			current_metric_stack[stack_ptr++] = -1;
		}
		return;
	}

	id = FindMetric(name, METRIC_KIND_TIMER, false);
	if (id < 0 || stack_ptr >= MAX_METRICS)
	{
		/* Keep End paired even when registration/stack fails. */
		if (stack_ptr < MAX_METRICS)
		{
			current_metric_stack[stack_ptr++] = -1;
		}
		return;
	}
	current_metric_stack[stack_ptr++] = id;
	metrics[id].start_time = Sys_Microseconds();
}

void
_Metrics_End(void)
{
	int id;
	uint64_t end_time;
	uint64_t elapsed;

	if (stack_ptr <= 0)
	{
		return;
	}
	id = current_metric_stack[--stack_ptr];
	if (id < 0 || id >= num_metrics)
	{
		return;
	}
	end_time = Sys_Microseconds();
	elapsed = (end_time >= metrics[id].start_time) ?
		(end_time - metrics[id].start_time) : 0;
	MetricTimerSample(id, elapsed);
}

void
Metrics_AccumulateTimeId(int id, uint64_t us)
{
	if (!Metrics_Enabled() || id < 0 || id >= num_metrics)
	{
		return;
	}
	MetricAddTime(id, us);
}

void
Metrics_AccumulateTime(const char *name, uint64_t us)
{
	int id;

	if (!Metrics_Enabled())
	{
		return;
	}
	id = FindMetric(name, METRIC_KIND_TIMER, true);
	if (id < 0)
	{
		return;
	}
	MetricAddTime(id, us);
}

void
Metrics_AccumulateCountId(int id, uint64_t count)
{
	if (!Metrics_Enabled() || id < 0 || id >= num_metrics)
	{
		return;
	}
	MetricAddCount(id, count);
}

void
Metrics_CountById(int id, uint64_t count)
{
	Metrics_AccumulateCountId(id, count);
}

void
Metrics_AccumulateCount(const char *name, uint64_t count)
{
	int id;

	if (!Metrics_Enabled())
	{
		return;
	}
	id = FindMetric(name, METRIC_KIND_COUNTER, true);
	if (id < 0)
	{
		return;
	}
	MetricAddCount(id, count);
}

void
Metrics_SetGaugeId(int id, double value)
{
	if (id < 0 || id >= num_metrics)
	{
		return;
	}
	MetricGaugeSet(id, value);
}

void
Metrics_SetGauge(const char *name, double value)
{
	int id = FindMetric(name, METRIC_KIND_GAUGE, true);

	if (id < 0)
	{
		return;
	}
	MetricGaugeSet(id, value);
}

const char *
Metrics_CategoryName(metric_category_t category)
{
	switch (category)
	{
		case METRIC_CAT_GAME: return "game";
		case METRIC_CAT_SYSTEM: return "sys";
		case METRIC_CAT_FS: return "fs";
		case METRIC_CAT_RENDER: return "render";
		case METRIC_CAT_UI: return "ui";
		case METRIC_CAT_SOUND: return "sound";
		case METRIC_CAT_MEM_POOL: return "mem-pool";
		case METRIC_CAT_MEM_KOS: return "mem-kos";
		case METRIC_CAT_MEM_VRAM: return "vram";
		case METRIC_CAT_MEM_SRAM: return "sram";
		case METRIC_CAT_HW: return "hw";
		default: return "misc";
	}
}

const char *
Metrics_UnitName(metric_unit_t unit)
{
	switch (unit)
	{
		case METRIC_UNIT_MS: return "ms";
		case METRIC_UNIT_US: return "us";
		case METRIC_UNIT_BYTES: return "bytes";
		case METRIC_UNIT_FPS: return "fps";
		case METRIC_UNIT_PERCENT: return "%";
		case METRIC_UNIT_COUNT: return "count";
		default: return "";
	}
}

void
Metrics_FormatValue(double value, metric_unit_t unit, char *buf, size_t size)
{
	if (!buf || size == 0)
	{
		return;
	}
	switch (unit)
	{
		case METRIC_UNIT_BYTES:
			if (value >= 1024.0 * 1024.0)
				snprintf(buf, size, "%.2f MB", value / (1024.0 * 1024.0));
			else
				snprintf(buf, size, "%.0f KB", value / 1024.0);
			break;
		case METRIC_UNIT_MS:
			snprintf(buf, size, "%.3f ms", value);
			break;
		case METRIC_UNIT_US:
			snprintf(buf, size, "%.0f us", value);
			break;
		case METRIC_UNIT_FPS:
			snprintf(buf, size, "%.1f fps", value);
			break;
		case METRIC_UNIT_PERCENT:
			snprintf(buf, size, "%.0f %%", value);
			break;
		case METRIC_UNIT_COUNT:
		default:
			snprintf(buf, size, "%.0f", value);
			break;
	}
}

/* Compatibility weak helpers for dedicated builds / old fallback dump. */
__attribute__((weak)) void Metrics_DumpUnifiedEmit(void (*emit)(const char *));

__attribute__((weak)) void
Metrics_ViewContext(char *map, size_t mapsize, vec3_t org, vec3_t ang)
{
	diag_context_t ctx;

	Diag_GetContext(&ctx);
	if (map && mapsize)
		Q_strlcpy(map, ctx.map, mapsize);
	if (org) {
		org[0] = ctx.view[0];
		org[1] = ctx.view[1];
		org[2] = ctx.view[2];
	}
	if (ang) {
		ang[0] = ctx.ang[0];
		ang[1] = ctx.ang[1];
		ang[2] = ctx.ang[2];
	}
}

static void
Metrics_DumpEmit(void (*emit)(const char *))
{
	char line[160];
	char mapname[MAX_QPATH];
	vec3_t vieworg;
	vec3_t viewang;
	int i;
	int shown;

	if (Metrics_DumpUnifiedEmit)
	{
		Metrics_DumpUnifiedEmit(emit);
		return;
	}

	Metrics_ViewContext(mapname, sizeof(mapname), vieworg, viewang);
	Com_sprintf(line, sizeof(line),
		"METRICS-BEGIN map=%s view=(%.0f %.0f %.0f) ang=(%.0f %.0f %.0f)\n",
		mapname, vieworg[0], vieworg[1], vieworg[2],
		viewang[0], viewang[1], viewang[2]);
	emit(line);

	Com_sprintf(line, sizeof(line), "metrics last frame timers (ms):\n");
	emit(line);
	shown = 0;
	for (i = 0; i < num_metrics; i++)
	{
		const metric_display_t *m = &metrics_display[i];
		if (m->kind != METRIC_KIND_TIMER || !m->updated)
			continue;
		Com_sprintf(line, sizeof(line), "  %-16s %7.3f (%u) max=%7.3f\n",
			m->name, m->frame_value, (unsigned)m->frame_count,
			m->max_value);
		emit(line);
		shown++;
	}
	if (!shown) {
		Com_sprintf(line, sizeof(line),
			"  (none -- enable cl_metrics_profiling)\n");
		emit(line);
	}

	Com_sprintf(line, sizeof(line), "metrics last frame counters:\n");
	emit(line);
	shown = 0;
	for (i = 0; i < num_metrics; i++)
	{
		const metric_display_t *m = &metrics_display[i];
		if (m->kind != METRIC_KIND_COUNTER || !m->updated)
			continue;
		Com_sprintf(line, sizeof(line), "  %-16s %7.0f (%u)\n", m->name,
			m->frame_value, (unsigned)m->frame_count);
		emit(line);
		shown++;
	}
	if (!shown) {
		Com_sprintf(line, sizeof(line), "  (none)\n");
		emit(line);
	}

	Com_sprintf(line, sizeof(line), "metrics lifetime counters:\n");
	emit(line);
	shown = 0;
	for (i = 0; i < num_metrics; i++)
	{
		const metric_display_t *m = &metrics_display[i];
		if (m->kind == METRIC_KIND_GAUGE || !m->persistent)
			continue;
		if (m->total_count == 0)
			continue;
		if (m->kind == METRIC_KIND_TIMER)
			Com_sprintf(line, sizeof(line), "  %-16s %7.3f (%u)\n",
				m->name, m->total_value, (unsigned)m->total_count);
		else
			Com_sprintf(line, sizeof(line), "  %-16s %7.0f (%u)\n",
				m->name, m->total_value, (unsigned)m->total_count);
		emit(line);
		shown++;
	}
	if (!shown) {
		Com_sprintf(line, sizeof(line), "  (none)\n");
		emit(line);
	}

	Com_sprintf(line, sizeof(line), "metrics counters:\n");
	emit(line);
	shown = 0;
	for (i = 0; i < num_metrics; i++)
	{
		const metric_display_t *m = &metrics_display[i];
		if (m->kind != METRIC_KIND_GAUGE || !m->updated)
			continue;
		if (strncmp(m->name, "PVR_", 4) != 0)
			continue;
		Com_sprintf(line, sizeof(line), "  %-16s %.0f\n", m->name,
			m->frame_value);
		emit(line);
		shown++;
	}
	if (!shown) {
		Com_sprintf(line, sizeof(line), "  (none)\n");
		emit(line);
	}

	Com_sprintf(line, sizeof(line), "METRICS-END map=%s\n", mapname);
	emit(line);
}

void
Metrics_Dump_f(void)
{
	Metrics_DumpEmit(Diag_Emit);
}

static diag_report_file_t metrics_report_file;

static void
Metrics_EmitReportLine(const char *line)
{
	Diag_Emit(line);
	DiagReport_Write(&metrics_report_file, line);
}

void
Metrics_Dump_Save_f(void)
{
	DiagReport_OpenSlot("MKMETR", &metrics_report_file);
	Metrics_DumpEmit(Metrics_EmitReportLine);
	DiagReport_Close(&metrics_report_file);
	DiagReport_PrintResult("metrics_dump_save", &metrics_report_file);
}
