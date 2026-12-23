#ifndef LAB_BSP_H
#define LAB_BSP_H

#include "bsplab.h"
#include "lab_bundle.h"
#include <dc/pvr.h>

#define LAB_MAX_IMAGES 512
#define LAB_MAX_TEXINFO 4096
#define LAB_LM_BLOCK 128
#define LAB_LM_MAX_ATLAS 64

typedef struct {
	pvr_ptr_t vram;
	pvr_ptr_t vram_base;	/* raw pvr_mem_malloc pointer for aligned free */
	uint32_t fmt;		/* PVR_TXRFMT_* */
	uint16_t upload_w, upload_h;	/* header / VRAM dims */
	uint16_t width, height;	/* logical dims for UV math (MKOO) */
	uint32_t bytes;		/* VRAM allocation bytes (incl. 2KB alignment) */
	int ok;
	int kind;		/* 0=raw, 1=VQ full codebook, 2=VQ small codebook */
	/* Optional CPU copy (decoded RGB565) for glow vertex colors. */
	uint16_t *cpu_pixels;
	uint16_t cpu_w, cpu_h;
} lab_tex_t;

typedef struct {
	char name[80];		/* bundle entry path */
	lab_tex_t tex;
	int used;
} lab_image_t;

typedef struct {
	float normal[3];
	float dist;
	uint8_t type;
	uint8_t signbits;
	uint8_t pad[2];
} lab_plane_t;

typedef struct {
	float vecs[2][4];
	int32_t flags;
	int32_t numframes;
	int32_t next_idx;
	int32_t image;		/* index into map images, -1 missing */
	int32_t glow;		/* glow image index, -1 missing */
	char name[32];
} lab_texinfo_t;

typedef struct {
	int32_t firstedge;
	uint16_t numedges;
	int16_t flags;
	uint32_t plane_idx;
	int32_t texinfo_idx;
	int16_t texturemins[2];
	int16_t extents[2];
	uint8_t styles[4];
	int32_t lightofs;
	const uint8_t *samples;
	int32_t poly_ofs;	/* index into polyverts (7 floats/vert) */
	int32_t clean_ofs;	/* index into cleanverts */
	uint16_t clean_edges;	/* cleaned ring vertex count */
	int32_t image;		/* first/base image index resolved */
	int32_t glow;		/* first/base glow image index resolved */
	int32_t visframe;
	int32_t chain_next;	/* renderer per-frame chain */
	int32_t glow_next;
	int32_t lm_next;
	int32_t convex;		/* -1 unknown, 0 concave, 1 convex */
	int32_t clean_convex;	/* convexity of the cleaned ring */
	int has_glow;		/* glow chain member this frame */
	int16_t light_s, light_t;	/* atlas block origin (luxels) */
	int16_t lm_atlas;	/* atlas index, -1 = no lightmap */
	int32_t cache_ofs;	/* per-frame clipped-vertex cache range */
	int32_t cache_cnt;
	int32_t cache_frame;
} lab_surface_t;

typedef struct {
	float minmaxs[6];
	int32_t contents;
	int32_t cluster;
	int32_t area;
	uint32_t firstmarksurface_idx;
	uint32_t nummarksurfaces;
	int32_t visframe;
	int32_t parent_node;
} lab_leaf_t;

typedef struct {
	float minmaxs[6];
	int32_t contents;
	uint32_t plane_idx;
	int32_t children[2];
	uint16_t firstsurface;
	uint16_t numsurfaces;
	int32_t visframe;
	int32_t parent_node;
} lab_node_t;

typedef struct {
	uint8_t *raw;
	uint32_t raw_size;

	const float *verts;		/* 3 floats each */
	int nverts;
	const uint8_t *edges;		/* raw 8B: u16 v[2], u32 cached */
	int nedges;
	const int32_t *surfedges;
	int nsurfedges;
	const lab_plane_t *planes;
	int nplanes;

	lab_texinfo_t *texinfo;
	int ntexinfo;
	lab_surface_t *surfaces;
	int nsurfaces;
	const uint32_t *marksurfaces;
	int nmarks;
	lab_leaf_t *leaves;
	int nleaves;
	lab_node_t *nodes;
	int nnodes;

	const uint8_t *vis;
	int vis_len;
	int vis_clusters;
	const int32_t *vis_bitofs;

	const uint8_t *lightdata;
	int lightdata_len;

	float *polyverts;		/* x,y,z,u,v,lm_u,lm_v per vertex */
	int npolyverts;
	int polyverts_cap;
	uint32_t *polycolors;	/* per-poly-vertex ARGB for LM_VERTEX */
	uint32_t *chromacolors;	/* per-poly-vertex lightmap chroma for split LM */
	uint32_t *glowcolors;	/* per-poly-vertex offset ARGB for GLOW_VERTEX */

	/* Cleaned copy of polyverts (same 7 floats/vertex layout). */
	float *cleanverts;
	int ncleanverts;
	uint32_t *cleanpolycolors;
	uint32_t *cleanchromacolors;
	uint32_t *cleanglowcolors;
	int use_clean;		/* renderer selects clean arrays this frame */

	lab_tex_t *lm_atlas;	/* static lightmap atlases (twiddled RGB565) */
	int n_lm_atlas;
	lab_tex_t *lm_i_atlas;	/* 8-bit paletted intensity atlases (bank 1) */
	int n_lm_i_atlas;
	int lm_lit_surfaces;
	uint32_t lm_ms;
	uint32_t lm_vram_rgb;
	uint32_t lm_vram_int;

	lab_image_t *images;
	int nimages;
	int images_cap;

	lab_tex_t sky[6];
	int sky_ok;

	uint8_t *pvs_buf;
	int pvs_rowbytes;

	char name[32];
	char sky_prefix[32];
	float default_view[5];

	/* load counters */
	int ntex_loaded;
	int ntex_missing;
	int nglow_loaded;
	int nglow_missing;
	int nsky_loaded;
	int nimg_raw;
	int nimg_vq;
	int nimg_smallvq;
	uint32_t load_ms;
} lab_map_t;

int  lab_tex_load_pvr(const uint8_t *data, uint32_t size, lab_tex_t *out);
void lab_tex_free(lab_tex_t *t);
int  lab_tex_load_entry(lab_pak_t *pak, const char *entry, lab_tex_t *out,
			int keep_pixels);
pvr_ptr_t lab_vram_alloc(uint32_t bytes, pvr_ptr_t *base_out,
			 uint32_t *alloc_out);
int  lab_lightmaps_build(lab_map_t *m);

int  lab_map_load(lab_map_t *m, lab_pak_t *pak, const bs_map_desc_t *desc,
		  char *err, int errlen);
void lab_map_free(lab_map_t *m);
const uint8_t *lab_map_cluster_pvs(lab_map_t *m, int cluster);
int  lab_map_point_leaf(const lab_map_t *m, const float pos[3]);
int  lab_map_texinfo_frame(const lab_map_t *m, int ti, int frame);
int  lab_map_texinfo_glow_frame(const lab_map_t *m, int ti, int frame);

#endif /* LAB_BSP_H */
