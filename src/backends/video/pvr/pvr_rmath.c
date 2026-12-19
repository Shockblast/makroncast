/*
 * Makroncast - pvr_rmath.c
 *
 * Matrices and vertex transform for the PVR renderer.
 *
 * The world->screen transform is built straight into the SH-4 hardware matrix
 * bank (XMTRX) with sh4zam, mirroring the gl/ renderer's R_SetupGL + R_SetPerspective:
 * screen * perspective * (Z-up rotations, view angles, camera translation). With
 * the MVP resident in XMTRX each emitter's per-vertex transform is a single
 * FTRV -- no main-memory matrix math.
 *
 * The perspective is derived from r_newrefdef.fov_y and the vrect aspect (same
 * data as R_SetPerspective), so the render frustum matches the cull frustum
 * (R_SetFrustum from r_newrefdef.fov_x/fov_y) -- avoids edge pop.
 */

#include "pvr_local.h"

#ifdef PLATFORM_DC
#ifdef RENDERER_PVR

/* Degrees to FSCA binary angle (65536 units/turn). The shz_xmtrx_rotate_*_u16
 * variants take this straight to FSCA, skipping the float DEG2RAD multiply
 * plus the radians->FSCA rescale inside the float path (which truncates via
 * FTRC and can land 1 LSB short). Negative angles wrap mod 65536, matching
 * FSCA's own wraparound. Requires SH4ZAM >= 0.10.0 (see arch_sh4.h gate). */
#define PVR_DEG2U16(d) ((uint16_t)(int32_t)((d) * SHZ_FSCA_DEG_FACTOR))

#define PVR_NEARCLIP 4.0f

/* 32-byte aligned: shz_xmtrx_store_aligned32_4x4 uses MOVCA.L, which
 * allocates both cache lines WITHOUT fetching -- any sibling data
 * sharing those lines is lost. At 64 bytes + 32B alignment each matrix
 * spans exactly 2 full lines, so nothing is shared. Never drop the
 * attribute without reverting the stores below to shz_xmtrx_store_4x4. */
static shz_mat4x4_t pvr_world_mvp YQ2_ALIGNAS_SIZE(32);   /* saved world MVP for entity matrices */
static shz_mat4x4_t pvr_gun_mvp YQ2_ALIGNAS_SIZE(32);     /* saved gun MVP for the weapon (own slot:
				      * the world base must never be clobbered) */

void PVR_StoreWorldMatrix(void)
{
	shz_xmtrx_store_aligned32_4x4(&pvr_world_mvp);
}

void PVR_RestoreWorldMatrix(void)
{
	shz_xmtrx_load_4x4(&pvr_world_mvp);
}

/*
 * Entity MVP = base MVP * (translate origin, rotate yaw/-pitch/-roll,
 * scale). Mirrors R_RotateForEntity + the alias scale. Alias callers
 * (PVR_DrawAliasModel, alias glow, gun) pre-negate PITCH around the
 * call, exactly like GL's R_DrawAliasModel -- netting +pitch/-roll.
 * Brush entities must NOT use this directly: GL's R_DrawBrushModel
 * pre-negates pitch AND roll (netting +pitch/+roll, the rotation
 * collision uses in CM_TransformedBoxTrace). Without it a rotating
 * brush (lever/bridge) mirrors around its hinge. Use
 * PVR_SetupBrushMatrices for those (same mutate-restore pattern).
 * The transform half is shared: world entities load the world base,
 * the first-person weapon loads the gun base (own slot, see below).
 */
static void PVR_ApplyEntityTransform(entity_t *e)
{
	float sf = e->scale;
	shz_vec3_t pos = shz_vec3_init(e->origin[0], e->origin[1], e->origin[2]);
	shz_vec3_t scale;

	/* Fused T*Rz*Ry*Rx*S (same composition order as the old
	 * translate + rotate_z/y/x_u16 + scale sequence). Keep the
	 * legacy zero/identity-scale skip semantics. */
	if (sf == PVR_ZERO_SCALE || sf == PVR_IDENTITY_SCALE)
		sf = PVR_IDENTITY_SCALE;
	scale = shz_vec3_init(sf, sf, sf);

	shz_xmtrx_trs_zyx_u16(&pos,
		PVR_DEG2U16( e->angles[1]),
		PVR_DEG2U16(-e->angles[0]),
		PVR_DEG2U16(-e->angles[2]),
		&scale);
}

void PVR_SetupEntityMatrices(entity_t *e)
{
	shz_xmtrx_load_4x4(&pvr_world_mvp);
	PVR_ApplyEntityTransform(e);
}

/* Brush-model convention (GL R_DrawBrushModel parity). The entity
 * angles are negated around the setup and restored right after, so
 * the deferred passes (lightmaps/glow, which re-setup from the same
 * entity) each apply it independently. It also preserves the
 * backface-cull contract: modelorg above is computed with the
 * ORIGINAL angles, like GL and CM_TransformedBoxTrace. */
void PVR_SetupBrushMatrices(entity_t *e)
{
	e->angles[0] = -e->angles[0];
	e->angles[2] = -e->angles[2];
	PVR_SetupEntityMatrices(e);
	e->angles[0] = -e->angles[0];
	e->angles[2] = -e->angles[2];
}

void     PVR_SetupWeaponMatrices(entity_t *e)
{
	shz_xmtrx_load_4x4(&pvr_gun_mvp);
	PVR_ApplyEntityTransform(e);
}

/*
 * First-person weapon base: same view as the world but with the gun FOV
 * (r_gunfov, wider by default). Mirrors the GL weapon projection hack
 * (R_SetPerspective(r_gunfov) in gl_buffer.c/gl_mesh.c). Stored in its OWN
 * slot: clobbering the world base here used to make every later pass
 * depend on frame order (a stale gun projection in world passes). The
 * weapon entity is post-multiplied via PVR_SetupWeaponMatrices.
 */
void PVR_SetupGunMatrices(void)
{
	float fov = (r_gunfov->value < 0) ? r_newrefdef.fov_y : r_gunfov->value;
	float vw = (float)r_newrefdef.width;
	float vh = (float)r_newrefdef.height;

	shz_xmtrx_init_identity();
	/* Viewport offset (viewsize < 100): GL anchors via glViewport(x,y);
	 * here the offset is leftmost in the product (applied after the
	 * screen fold, in pixels). */
	if (r_newrefdef.x || r_newrefdef.y)
		shz_xmtrx_translate((float)r_newrefdef.x, (float)r_newrefdef.y, 0.0f);
	shz_xmtrx_screen(vw, vh);

	/* lefthand mirrors the gun in CLIP space (GL does glScalef(-1,1,1)
	 * on the projection matrix): horizontal flip, placement and forward
	 * direction untouched. Must precede perspective (post-multiplied). */
	if (r_lefthand && r_lefthand->value == PVR_LEFTHAND_VALUE)
		shz_xmtrx_scale(PVR_MIRROR_X, 1.0f, 1.0f);

	shz_xmtrx_perspective(SHZ_DEG_TO_RAD(fov), vw / vh, PVR_NEARCLIP);

	/* put Z going up */
	shz_xmtrx_rotate_x_u16(PVR_DEG2U16(-PVR_ZUP_ANGLE));
	shz_xmtrx_rotate_z_u16(PVR_DEG2U16( PVR_ZUP_ANGLE));

	/* view angles (same as the world pass) */
	shz_xmtrx_rotate_x_u16(PVR_DEG2U16(-r_newrefdef.viewangles[2]));
	shz_xmtrx_rotate_y_u16(PVR_DEG2U16(-r_newrefdef.viewangles[0]));
	shz_xmtrx_rotate_z_u16(PVR_DEG2U16(-r_newrefdef.viewangles[1]));

	shz_xmtrx_translate(-r_newrefdef.vieworg[0], -r_newrefdef.vieworg[1],
			    -r_newrefdef.vieworg[2]);

	shz_xmtrx_store_aligned32_4x4(&pvr_gun_mvp);   /* gun slot: world base stays intact */
}

/*
 * Build the world MVP into the XMTRX bank. Mirrors R_SetupGL/R_SetPerspective:
 *   - screen(vw, vh): NDC -> screen px (viewport scale/bias, Y flip).
 *   - perspective(fov_y, aspect, near): clip.w = -z_eye, clip.z = near,
 *     so the near-plane test is w >= z (see pvr_clip.c) and depth is 1/w.
 *   - put Z going up (glRotatef(-90,1,0,0); glRotatef(90,0,0,1)).
 *   - view angles (roll/pitch/yaw), then -vieworg translation.
 * sh4zam post-multiplies (M = M * X) like glRotatef/glTranslatef.
 * Because screen is folded in, emitted clip.x*invw is already screen px.
 */
void PVR_SetupGLMatrices(int scale)
{
	float vw = (float)r_newrefdef.width;
	float vh = (float)r_newrefdef.height;
	float fovy_rad = SHZ_DEG_TO_RAD(r_newrefdef.fov_y);
	float aspect = vw / vh;

	(void)scale;   /* r_scale downsampling not applied on the PVR path */

	shz_xmtrx_init_identity();
	/* Viewport offset first (leftmost, applied last in pixel space):
	 * glViewport parity for viewsize < 100 (see PVR_SetupGunMatrices). */
	if (r_newrefdef.x || r_newrefdef.y)
		shz_xmtrx_translate((float)r_newrefdef.x, (float)r_newrefdef.y, 0.0f);
	shz_xmtrx_screen(vw, vh);
	shz_xmtrx_perspective(fovy_rad, aspect, PVR_NEARCLIP);

	/* put Z going up */
	shz_xmtrx_rotate_x_u16(PVR_DEG2U16(-PVR_ZUP_ANGLE));
	shz_xmtrx_rotate_z_u16(PVR_DEG2U16( PVR_ZUP_ANGLE));

	/* view angles: roll (X), pitch (Y), yaw (Z) -- negated, like R_SetupGL */
	shz_xmtrx_rotate_x_u16(PVR_DEG2U16(-r_newrefdef.viewangles[2]));
	shz_xmtrx_rotate_y_u16(PVR_DEG2U16(-r_newrefdef.viewangles[0]));
	shz_xmtrx_rotate_z_u16(PVR_DEG2U16(-r_newrefdef.viewangles[1]));

	/* move the world so the camera sits at the origin */
	shz_xmtrx_translate(-r_newrefdef.vieworg[0], -r_newrefdef.vieworg[1],
			    -r_newrefdef.vieworg[2]);

	PVR_StoreWorldMatrix();
}

#endif /* RENDERER_PVR */
#endif /* PLATFORM_DC */