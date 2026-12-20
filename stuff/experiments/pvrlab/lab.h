/*
 * pvrlab - standalone PVR model / MCMD2 / glow lab for Dreamcast (KOS).
 *
 * No Quake 2 dependencies. All assets are packed into the ELF by
 * pack_assets.py (see README.md).
 */
#ifndef PVR_LAB_H
#define PVR_LAB_H

#include <stdint.h>
#include <stddef.h>

#define LAB_MAX_MODELS       6
#define LAB_MAX_SKINS        6
#define LAB_MAX_VERTS        1024
#define LAB_MAX_GROUPS       64
#define LAB_MAX_FRAMES       1024
#define LAB_MAX_GRID         64
#define LAB_SUBMIT_MAX_INST  32
#define LAB_CACHE_SLOTS_MAX  32
#define LAB_CACHE_SLOTS_DEF  12

/* PVR fmt bytes, matching existing cooked .pvr files (PVRT_FMT_*). */
enum {
	LAB_FMT_ARGB1555 = 0,
	LAB_FMT_RGB565 = 1,
	LAB_FMT_ARGB4444 = 2
};

typedef struct {
	const uint8_t *data;
	uint32_t size;
	uint16_t w, h;
	uint8_t fmt;
	uint8_t code;
} lab_tex_t;

typedef struct {
	const char *name;
	lab_tex_t base;
	lab_tex_t glow;
	lab_tex_t comb;
	const uint8_t *weights;	/* per-vertex u8, num_xyz bytes per skin */
	uint32_t weights_size;
} lab_skin_asset_t;

typedef struct {
	const char *name;
	const uint8_t *md2;
	uint32_t md2_size;
	const uint8_t *mcmd2;
	uint32_t mcmd2_size;
	const uint8_t *glowmask;	/* GLMS v1 sidecar */
	uint32_t glowmask_size;
	float bbox_min[3];
	float bbox_max[3];
	int nskins;
	lab_skin_asset_t skins[LAB_MAX_SKINS];
} lab_model_asset_t;

extern const lab_model_asset_t lab_models[LAB_MAX_MODELS];
extern const int lab_num_models;
extern const lab_tex_t lab_font_tex;
extern const uint8_t lab_assets_blob[];

/* ------------------------------------------------------------------ */
/* lab_model.c                                                         */
/* ------------------------------------------------------------------ */
typedef enum {
	LAB_SRC_MD2 = 0,
	LAB_SRC_MCMD2 = 1
} lab_source_t;

typedef enum {
	LAB_DEC_FULL = 0,	/* MCMD2: integrate from group head every call */
	LAB_DEC_RESUME = 1,	/* MCMD2: per-model LRU/resume cache */
	LAB_DEC_OFF = 2		/* frozen pose: decode once, reuse */
} lab_decode_mode_t;

typedef struct {
	uint32_t calls;
	uint32_t records;	/* VLC SEQ/ABS records decoded */
	uint32_t steps;		/* delta steps integrated (records-1 per resume) */
	uint32_t hits;
	uint32_t misses;
	uint32_t evictions;
	uint32_t cold;		/* integrated from group head */
	uint64_t decode_us;
} lab_decode_stats_t;

typedef struct {
	uint32_t first, count;
	char name[16];
} lab_group_t;

typedef struct {
	const lab_model_asset_t *asset;
	int nxyz, nst, ntris, nglcmds, nframes, nskins, skinw, skinh;

	/* geometry tables (identical in MD2/MCMD2; keep MD2 pointers) */
	const int32_t *glcmds;
	const int16_t *st;

	/* MD2 header */
	uint32_t md2_ofs_frames, md2_framesize;

	/* MCMD2 parsed header */
	uint32_t mc_version, mc_ofs_groups, mc_ofs_framedir;
	uint32_t mc_ngroups, mc_nframes;
	uint32_t mc_group_size;
	const uint8_t *mc_data;

	/* group tables for both sources */
	lab_group_t groups[2][LAB_MAX_GROUPS];
	int ngroups[2];

	/* per-model MCMD2 frame cache */
	uint8_t cache_data[LAB_CACHE_SLOTS_MAX][LAB_MAX_VERTS * 4];
	uint32_t cache_frame[LAB_CACHE_SLOTS_MAX];
	uint32_t cache_lru[LAB_CACHE_SLOTS_MAX];
	int cache_slots;
	uint32_t lru_clock;

	/* frozen frame pair (DECODE off) */
	uint8_t frozen[2][LAB_MAX_VERTS * 4];
	float frozen_scale[2][3], frozen_trans[2][3];
	uint32_t frozen_frame[2];
	int frozen_ready;

	/* decode scratch */
	uint8_t scratch[LAB_MAX_VERTS * 4];
} lab_model_t;

extern lab_model_t lab_model_state[LAB_MAX_MODELS];
extern int lab_models_ready;

void lab_model_init_all(void);
void lab_model_set_cache_slots(int slots);
int lab_model_groups(const lab_model_t *m, lab_source_t src);
const char *lab_model_group_name(const lab_model_t *m, lab_source_t src,
				 int group);

void lab_model_decode_stats_reset(lab_decode_stats_t *st);
const uint8_t *lab_model_get_frame(lab_model_t *m, lab_source_t src,
	lab_decode_mode_t dmode, int frame, uint8_t *tmpbuf,
	float scale[3], float trans[3], lab_decode_stats_t *stats);

/* Evaluate an alias frame pair into model-space positions (float xyz) for
 * nxyz vertices. fa is the old/source frame, fb the new/target frame,
 * frac 0..1 (0 = fa, 1 = fb). */
void lab_model_lerp(const lab_model_t *m, const uint8_t *va,
	const uint8_t *vb, float frac, const float ta[3],
	const float sa[3], const float tb[3], const float sb[3],
	float *out_xyz);

/* Group/frame helpers. Returns first/count for the active source group;
 * clamps group index. */
void lab_model_group_range(const lab_model_t *m, lab_source_t src, int group,
	uint32_t *first, uint32_t *count);

/* Masked glow soup (GLMS v1) helpers. */
typedef struct {
	const uint8_t *soup;
	int ntris;
} lab_mask_skin_t;

int lab_mask_for_skin(const lab_model_asset_t *a, int skin,
	const uint8_t **soup);
void lab_mask_tri(const uint8_t *p, float u[3], float v[3], uint16_t xyz[3]);

#endif /* PVR_LAB_H */
