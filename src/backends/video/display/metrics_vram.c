/*
 * Makroncast - metrics_vram.c
 *
 * [Native Makroncast Module]
 *
 * Dreamcast PVR2-style VRAM tracking implementation.
 * Manual byte accounting per texture using the pattern:
 *   - DC: 2 bpp (PVR quantizes to RGBA4/RGB565)
 *   - PC: 4 bpp (RGBA8888)
 *   - +33% per mipmap chain (except it_pic and it_sky)
 *   - Scrap: only the sub-region used
 *   - Lightmaps: 128x128x128x4 BPP in the worst case (separate)
 *
 * Event-driven publishing (no per-frame dispatcher). The 5 gauges
 *   - VRAM_Used   (bytes)
 *   - VRAM_Budget (bytes, configurable via cl_metrics_vram_budget)
 *   - VRAM_Free   (bytes, Budget - Used)
 *   - VRAM_Pct    (percentage 0-∞)
 *   - VRAM_Over   (0/1, binary overage flag vs budget)
 * are pushed via Metrics_SetGauge() from the private PushAllGauges()
 * helper, called at the end of each Account/Disaccount/AccountLightmap/ResetLightmaps/Recompute.
 *
 * Warning: PushAllGauges detects the threshold crossing (Used > Budget) and
 * emits a one-shot log to the console with the overage in KB (with MB in
 * parentheses). No spam between events (the flag is logged only when it CHANGES).
 *
 * Compiled in MODE=debug; in release the hooks are no-ops.
 *
 * NOTE on includes: r_shared.h is included here because this is the only
 * callsite that needs the full image_t definition. The header (.h) uses
 * forward-declaration to avoid coupling.
 *
 * NOTE: engine services (Com_Printf, Cmd_AddCommand, ...) arrive via
 * r_shared.h below, not via any forced include (the old Makefile
 * `-include common.h` is gone; relying on transitive renderer-only
 * headers breaks the other targets -- see metrics_pvr.c on GLdc).
 */

#include "../../../backends/metrics/metrics_common.h"           /* Metrics_SetGauge, ENABLE_METRICS */
#include "../../../common/header/memory.h"                              /* MEM_MB */
#include "../refresh/r_shared.h"       /* image_t, r_images, numr_images, it_pic, it_sky */
#include "metrics_vram.h"                        /* Own API */

#if defined(PLATFORM_DC) && defined(RENDERER_PVR)
#include "../pvr/pvr_local.h"   /* PVR_VramTrackedBytes (allocator ground truth) */
#endif

/* === Global state === */
static size_t vram_bytes_used     = 0;
static size_t lightmap_vram_bytes = 0;
static int    prev_over           = 0;  /* Previous warning state (one-shot) */

/* === Cvars === */
static cvar_t *cl_metrics_vram_budget = NULL;

/* === Byte calculation === */

int VRAM_GetBpp(const image_t *img) {
	if (!img) return 0;
	if (img->paletted) return 1;            /* GL_COLOR_INDEX8_EXT */
	switch (img->fmt) {
	case FMT_DDS:
		return img->transparent ? 1 : 0;    /* DXT3/5 = 8bpp, DXT1 = 4bpp (0.5 handled caller-side) */
	case FMT_VQ:
		return 2;                            /* VQ ~16bpp */
	case FMT_PAL:
		return 1;
	default:
#ifdef PLATFORM_DC
		return 2;                            /* PVR quantizes to RGBA4/RGB565 */
#else
		return 4;                            /* PC: RGBA8888 */
#endif
	}
}

size_t VRAM_ComputeImageBytes(const image_t *img) {
	if (!img || !img->upload_width || !img->upload_height) return 0;

	if (img->scrap) {
		int used_w = (int)((img->sh - img->sl) * img->upload_width);
		int used_h = (int)((img->th - img->tl) * img->upload_height);
		int bpp = VRAM_GetBpp(img);
		return (size_t)used_w * used_h * bpp;
	}

	size_t base;
	if (img->fmt == FMT_DDS && !img->transparent) {
		/* DXT1: 4bpp = 0.5 bytes per pixel */
		base = (size_t)img->upload_width * img->upload_height / 2;
	} else if (img->fmt == FMT_VQ) {
		/* VQ blob already contains the codebook + full baked mip chain, so it
		 * is ~0.5 bytes per pixel and needs no extra mip factor below. */
		base = (size_t)img->upload_width * img->upload_height / 2;
	} else {
		int bpp = VRAM_GetBpp(img);
		base = (size_t)img->upload_width * img->upload_height * bpp;
	}

	if (img->fmt != FMT_VQ && img->fmt != FMT_RAW &&
	    img->type != it_pic && img->type != it_sky) {
		base += base / 3;  /* full mipmap chain ≈ +33% */
	}
	return base;
}

/* === Getters (used by PushAllGauges) === */

static size_t ComputeBudget(void) {
	if (!cl_metrics_vram_budget) return MEM_MB(8);
	return MEM_MB((size_t)cl_metrics_vram_budget->value);
}

static int ComputePercent(size_t used, size_t budget) {
	if (!budget) return 0;
	return (int)(used * 100 / budget);
}

/* === Private helper: re-pushes the 5 gauges + one-shot warning when the counter changes === */

static void PushAllGauges(void) {
	if (!ENABLE_METRICS) return;
	size_t used   = vram_bytes_used + lightmap_vram_bytes;
	size_t budget = ComputeBudget();
	int    pct    = ComputePercent(used, budget);
	size_t free_b = (used < budget) ? (budget - used) : 0;
	int    over   = (budget > 0 && used > budget) ? 1 : 0;  /* budget=0 disables the warning */

	Metrics_SetGauge("VRAM_Used",   (double)used);
	Metrics_SetGauge("VRAM_Budget", (double)budget);
	Metrics_SetGauge("VRAM_Free",   (double)free_b);
	Metrics_SetGauge("VRAM_Pct",    (double)pct);
	Metrics_SetGauge("VRAM_Over",   (double)over);

	/* === One-shot warning: logged only when the overage flag CHANGES === */
	if (over != prev_over) {
		if (over) {
			/* Entering over: log with overage in KB (+MB in parentheses) */
			size_t over_bytes = used - budget;
			Com_Printf("VRAM WARNING: %.1f MB / %.1f MB (%.0f%%, +%lu KB (+%.1f MB) over)\n",
					   used / 1048576.0, budget / 1048576.0, (double)pct,
					   (unsigned long)(over_bytes / 1024),
					   over_bytes / 1048576.0);
		} else {
			/* Exiting over: symmetric log with under-budget */
			size_t under_bytes = budget - used;
			Com_Printf("VRAM OK: %.1f MB (%.0f%%, under budget by %lu KB (%.1f MB))\n",
					   used / 1048576.0, (double)pct,
					   (unsigned long)(under_bytes / 1024),
					   under_bytes / 1048576.0);
		}
		prev_over = over;
	}
}

/* === Renderer hooks (called from gl_image.c, gl_lightmap.c) === */

void VRAM_Account(const image_t *img) {
	if (!ENABLE_METRICS) return;
	vram_bytes_used += VRAM_ComputeImageBytes(img);
	PushAllGauges();
}

void VRAM_Disaccount(const image_t *img) {
	if (!ENABLE_METRICS) return;
	size_t before = vram_bytes_used;
	vram_bytes_used -= VRAM_ComputeImageBytes(img);
	/* Portable underflow detection: if we subtracted and the result is
	 * greater than before, there was wrap-around. Saturate to 0. */
	if (vram_bytes_used > before) vram_bytes_used = 0;
	PushAllGauges();
}

void VRAM_AccountLightmap(size_t bytes) {
	if (!ENABLE_METRICS) return;
	lightmap_vram_bytes += bytes;
	PushAllGauges();
}

void VRAM_ResetLightmaps(void) {
	if (!ENABLE_METRICS) return;
	lightmap_vram_bytes = 0;
	PushAllGauges();
}

/* === Cvars and console command === */

void VRAM_CvarsInit(void) {
	if (!ENABLE_METRICS) return;
	cl_metrics_vram_budget = Cvar_Get("cl_metrics_vram_budget", "8", CVAR_ARCHIVE);
	Cmd_AddCommand("vram_recompute", VRAM_Recompute);
}

/* === Audit (hook in r_model.c::RE_EndRegistration + console vram_recompute) === */

size_t VRAM_GetUsed(void) {
	return vram_bytes_used + lightmap_vram_bytes;
}

/* r_images and numr_images are declared in r_shared.h */
void VRAM_Recompute(void) {
	if (!ENABLE_METRICS) return;
	vram_bytes_used     = 0;
	lightmap_vram_bytes = 0;

	/* Count each unique VRAM allocation once: the UI atlas sub-images share
	 * pvr_vram (one texture), so a naive per-image sum multiplies the atlas
	 * ~117x. Dedupe by the storage identity (PVR pointer / GL texnum). */
	const void *seen[512];
	int nseen = 0;

	for (int i = 0; i < numr_images; i++) {
		const image_t *img = &r_images[i];
		if (img->registration_sequence <= 0)
			continue;
#ifdef PLATFORM_DC
		const void *key = img->pvr_vram;
#else
		const void *key = img->texnum
			? (const void *)(uintptr_t)img->texnum : NULL;
#endif
		if (key) {
			int k, dup = 0;
			for (k = 0; k < nseen; k++) {
				if (seen[k] == key) { dup = 1; break; }
			}
			if (dup)
				continue;
			if (nseen < (int)(sizeof(seen) / sizeof(seen[0])))
				seen[nseen++] = key;
		}
		vram_bytes_used += VRAM_ComputeImageBytes(img);
	}
	PushAllGauges();

	size_t used   = vram_bytes_used + lightmap_vram_bytes;
	size_t budget = ComputeBudget();
#ifdef RENDERER_PVR
	Com_Printf("VRAM recomputed: %.2f MB used (budget: %u MB, %.0f%%; allocator tracked: %.2f MB)\n",
		used / 1048576.0,
		(unsigned)(budget / 1048576),
		budget ? (double)used * 100.0 / budget : 0.0,
		PVR_VramTrackedBytes() / 1048576.0);
#else
	Com_Printf("VRAM recomputed: %.2f MB used (budget: %u MB, %.0f%%)\n",
		used / 1048576.0,
		(unsigned)(budget / 1048576),
		budget ? (double)used * 100.0 / budget : 0.0);
#endif
}
