/*
 * Makroncast - flare editor, internal header (PC-only, FLARE_EDITOR).
 *
 * Rule: src/editor/ only talks to the renderer via r_flare.h / r_shared.h.
 * Nothing here touches client/, gl/ or pvr/ directly.
 */

#ifndef ED_LOCAL_H
#define ED_LOCAL_H

#include "../backends/video/refresh/r_flare.h"

/* --- ed_main.c: selection state + registration --- */
extern int ed_selected;

/* Light value metadata (drives dedupe "keep brightest"; not in the
 * binary format, but round-trips through the JSON). */
extern int ed_values[MAX_FLARES];

/* Property clipboard (flare_copy / flare_paste). */
extern byte ed_clip_color[3];
extern int ed_clip_size;
extern int ed_clip_variant;
extern int ed_clip_value;
extern qboolean ed_clip_valid;

void ED_Register(void);

/* Current map basename ("base1") derived from r_worldmodel->name. */
void ED_MapName(char *out, int outsize);

/* One-line dump of r_flares[idx] to the console. */
void ED_PrintFlare(int idx);

/* --- ed_pick.c: aim -> face / flare resolution --- */

/* Resolve the world face under the crosshair. Hit point, face center,
 * viewer-facing normal, surface and leaf. Returns false when not
 * aiming at a face. */
qboolean ED_AimFace(vec3_t hit, vec3_t center, vec3_t normal,
		msurface_t **surf_out, mleaf_t **leaf_out);

/* Sample a face color: style-0 lightmap samples first (as cook_flares.py),
 * WAL average fallback, warm-white default. */
void ED_SampleFaceColor(msurface_t *surf, byte rgb[3]);

/* Pick the flare under the crosshair (screen-space, size-proportional
 * targets, nearest wins, repeat invocation cycles). maxdist caps the
 * range. Returns the index or -1. */
int ED_PickFlare(float maxdist);

/* --- ed_json.c: curated JSON load/save (tooling-compatible schema) --- */

/* Load maps/<map>.json into r_flares[]. False when missing/corrupt
 * (caller falls back to the binary .flare). */
qboolean ED_LoadFlares(const char *mapname);

/* Write r_flares[] (sorted) as maps/<map>.json into the gamedir. */
void ED_SaveJson(const char *mapname);

#endif /* ED_LOCAL_H */
