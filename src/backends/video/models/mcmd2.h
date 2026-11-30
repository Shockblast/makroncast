/*
 * Makroncast - mcmd2.h
 *
 * MCMD (.mcmd2) decoder. No engine dependencies besides libc; small
 * tables use malloc/free (routed to ramcast by --wrap, like everywhere).
 * Logic mirrors the mcmd2lab reference decoder (mcmd2.c), which is the
 * file that gets validated there (verify: 198/198 bit-exact).
 *
 * Phase 1: frames are expanded to a classic MD2 image by Mod_LoadMCMD2;
 * only group heads + one chain step are decoded per call. Not
 * thread-safe (internal scratch); documented, not accidental.
 */

#ifndef SRC_BACKENDS_VIDEO_MODELS_MCMD2_H_
#define SRC_BACKENDS_VIDEO_MODELS_MCMD2_H_

#include "../../../common/header/mcmd.h"

/* Draw-pair + LRU frame cache: slots 0/1 are the draw pair (the draw
 * path indexes ofs_frames + {0,1}*framesize, so their layout is fixed),
 * 2.. are pure cache for entities sharing a model at different animation
 * phases. Was 2 (pair only): every shared-model draw re-integrated from
 * the run head (~10 bit-serial VLC steps ~= ms on SH-4). 8 covers ~6
 * cached phases; 12 (Fase 5, optimization_20261101) covers ~10 for enemy
 * tris with N instances at N phases; per-model hunk cost grows by
 * (POOL-2) slots (~4KB/slot at 1000 verts). Verdict (base2/demo1
 * timedemo, 689 frames): 8 thrashes (Evict 3978, Cold 161->389, Steps
 * 15k->40.6k, 42.6->34.2fps), so 12 stays. */
#define MCMD_POOL_SLOTS 12

typedef struct
{
	char name[16];
	uint32_t first;	/* first frame index (original order) */
	uint32_t count;
} mcmd_group_t;

typedef struct
{
	const uint8_t *file;
	long size;
	uint32_t version;	/* 1 or 2 */

	uint32_t num_xyz, num_st, num_tris, num_glcmds;
	uint32_t num_frames, num_groups;
	uint32_t num_skins, skinwidth, skinheight;
	uint32_t ofs_skins, ofs_groups, ofs_framedir;
	uint32_t ofs_st, ofs_tris, ofs_glcmds, ofs_end;

	mcmd_group_t *groups;	/* num_groups */
	uint32_t *framedir;	/* num_frames (absolute offsets) */
	/* v2: unified grid per group (num_groups*3 floats each). */
	float *gscale, *gtrans;

	/* Integration scratch (num_xyz * 4). */
	uint8_t *scratch;

	const char *error;	/* last error, NULL when ok */

	/* Diagnostic: VLC integration records decoded since open. models.c
	 * samples per-draw deltas into the MCMD_Steps counter. The bit
	 * reader is word-fed (not the lab's bit loop) but bit-exact:
	 * differential harness over the shipped corpus (240 files, 37k full
	 * + 195k resume decodes) is byte-identical. */
	uint32_t steps_decoded;
} mcmd_t;

/* Parse headers/tables over an already-loaded buffer (no copy). */
int MCMD_OpenBuffer(mcmd_t *m, const uint8_t *buffer, long size);

/*
 * Decode frame `frame` (0..num_frames-1). scale/trans: float[3] out.
 * verts: num_xyz*4 bytes out (v0,v1,v2,lni per vertex, like MD2).
 */
int MCMD_Decode(mcmd_t *m, int frame, float scale[3], float trans[3],
		uint8_t *verts);

/*
 * Decode target resuming from a cached frame (phase-2 draw cache).
 * When startverts holds decoded startframe of the same run with
 * base <= startframe <= target, only that span is integrated (usually
 * one step); otherwise integrates from the run head. startverts and
 * out must not alias.
 */
int MCMD_DecodeFrom(mcmd_t *m, int target, int startframe,
		const uint8_t *startverts, float scale[3], float trans[3],
		uint8_t *out);

void MCMD_Close(mcmd_t *m);

#endif
