#ifndef LAB_PVR_H
#define LAB_PVR_H

#include "bsplab.h"
#include "lab_bsp.h"
#include "lab_bundle.h"

int  lab_pvr_init(void);
void lab_pvr_shutdown(void);
int  lab_pvr_load_font(lab_pak_t *pak);
void lab_pvr_render_map(lab_map_t *m, const float view[5],
			unsigned flags, int lm_mode, int glow_mode,
			float time, const char *hud_lines[], int nhud,
			bs_frame_stats_t *stats);
size_t lab_pvr_vram_used(void);
size_t lab_pvr_vram_peak(void);
void lab_pvr_get_stats(uint64_t *reg_ns, uint64_t *rnd_ns,
		       uint64_t *frame_ns, uint64_t *vtx_bytes);
void lab_pvr_get_errors(unsigned out[5]);
int  lab_pvr_dma_overflow(void);
void lab_pvr_dma_buf_kb(unsigned *op, unsigned *tr, unsigned *pt);

#endif /* LAB_PVR_H */
