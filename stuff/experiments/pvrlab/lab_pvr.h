#ifndef PVR_LAB_PVR_H
#define PVR_LAB_PVR_H

#include "lab.h"
#include <stdint.h>

#define LAB_HUD_LINES 24
#define LAB_HUD_COLS  30

typedef struct {
	int n;
	char line[LAB_HUD_LINES][LAB_HUD_COLS + 1];
} lab_hud_t;

typedef struct {
	int model;
	int skin;
	float pos[3];
	float scale;
	const float *verts;	/* nxyz * 3, centered model space */
} lab_draw_inst_t;

typedef struct {
	lab_draw_inst_t inst[LAB_SUBMIT_MAX_INST];
	int ninst;
	int method;
	int flags;		/* LAB_F_* */
	int hud_mode;		/* LAB_HUD_* */
	float light;		/* 0..1 vertex light scalar */
	float cam_yaw, cam_pitch, cam_dist;
} lab_draw_frame_t;

/* HUD glyph primitive mode (all emit the same 8x8 nearest-sampled glyphs). */
typedef enum {
	LAB_HUD_TRIS6 = 0,	/* baseline: 2 explicit triangles = 6 TA blocks */
	LAB_HUD_STRIP4 = 1,	/* 1 zig-zag TL,TR,BL,BR strip = 4 blocks */
	LAB_HUD_SPRITE = 2,	/* 1 TA sprite packet (64 B) = 2 blocks */
	LAB_HUD_MODE_COUNT = 3
} lab_hud_mode_t;

/* LAB_F_* feature flags */
#define LAB_F_BASE      (1U << 0)
#define LAB_F_TEXTURES  (1U << 1)
#define LAB_F_LIGHT     (1U << 2)
#define LAB_F_GLOW      (1U << 3)
#define LAB_F_MASK      (1U << 4)
#define LAB_F_ANIM      (1U << 5)
#define LAB_F_SUBMIT    (1U << 6)
#define LAB_F_DMA       (1U << 7)

/* glow methods */
enum {
	LAB_GLOW_SEPARATE_MASK = 0,
	LAB_GLOW_SEPARATE_FULL = 1,
	LAB_GLOW_COMBINED_MASK = 2,
	LAB_GLOW_VERTEX_WEIGHT = 3,
	LAB_GLOW_METHOD_COUNT = 4
};

int lab_pvr_init(void);
void lab_pvr_shutdown(void);
void lab_pvr_render(const lab_draw_frame_t *fr, const lab_hud_t *hud);
size_t lab_pvr_vram_used(void);
size_t lab_pvr_vram_peak(void);

/* CPU-side vertex-buffer accounting for the last rendered frame. */
int lab_pvr_last_inst_req(void);
int lab_pvr_last_inst_drawn(void);
int lab_pvr_last_geo_verts(void);
int lab_pvr_last_hud_verts(void);
int lab_pvr_vbuf_verts(void);
int lab_pvr_dma_overflow(void);
void lab_pvr_dma_buf_kb(unsigned *op, unsigned *tr, unsigned *pt);

#endif
