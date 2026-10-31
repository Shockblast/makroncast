#include "../../common/header/common.h"
#include "../hal_cpu.h"
#include <kos.h>

/*
 * FPSCR bit definitions for SH4
 */
#define SH4_FPSCR_DN (1 << 18)  /* Denormalized-as-zero (Flush-to-zero) */
#define SH4_FPSCR_PR (1 << 19)  /* Precision mode (0 = single, 1 = double) */
#define SH4_FPSCR_SZ (1 << 20)  /* Transfer size mode */

/* Float-only degrees→radians (pi/180 as a float literal). M_PI, cos()
 * and sin() are double: using them in a function that also runs FTRV /
 * XMTRX inline asm lets the compiler schedule the FTRV into the PR=1
 * window (it doesn't know the asm requires PR=0) -- undefined on SH-4:
 * corrupt vertices, TA hang on real HW, Flycast "FTRV with PR=1". */
#define DC_DEG2RAD (0.017453292519943295f)

/*
 * CPU_SetupFPU (SH4 Optimized using GCC intrinsics)
 */
void CPU_SetupFPU(void)
{
	unsigned int fpscr = __builtin_sh_get_fpscr();
	
	/* Enable Flush-to-zero */
	fpscr |= SH4_FPSCR_DN;
	
	/* Force Single Precision (PR=0) and 32-bit transfer (SZ=0) */
	fpscr &= ~SH4_FPSCR_PR;
	fpscr &= ~SH4_FPSCR_SZ;
	
	/* Clear Exception and Cause bits */
	fpscr &= ~0x0001FC7C; 

	__builtin_sh_set_fpscr(fpscr);
}

/*
 * CPU_Memcpy32 (Using SH4 Store Queues via SH4ZAM)
 */
void* CPU_Memcpy32(void *dst, const void *src, size_t bytes)
{
	if (bytes < 64)
		return memcpy(dst, src, bytes);
	Mem_CopySQ(dst, src, bytes);
	return dst;
}

/*
 * CPU_FlushCache
 */
void CPU_FlushCache(void *addr, size_t size)
{
	dcache_wback_range((uintptr_t)addr, size);
}

/*
 * CPU_ConcatTransforms (SH4 XMTRX-accelerated)
 */
void CPU_ConcatTransforms(
					const float in1[3][4],
					const float in2[3][4],
					float out[3][4]
) {
	int r, c;
	shz_mat3x4_t m1, m2, m3;

	for (c = 0; c < 4; c++)
		for (r = 0; r < 3; r++) {
			m1.elem2D[c][r] = in1[r][c];
			m2.elem2D[c][r] = in2[r][c];
		}

	shz_xmtrx_load_apply_store_3x4(&m3, &m1, &m2);

	for (r = 0; r < 3; r++)
		for (c = 0; c < 4; c++)
			out[r][c] = m3.elem2D[c][r];
}

/*
 * CPU_LoadAliasTransform (SH4 XMTRX)
 */
void CPU_LoadAliasTransform(const float aliastransform[3][4])
{
	shz_xmtrx_load_rows_3x4(
		(shz_vec4_t*)aliastransform[0],
		(shz_vec4_t*)aliastransform[1],
		(shz_vec4_t*)aliastransform[2]
	);
}

/*
 * CPU_TransformAliasVertex (SH4 XMTRX FTRV instruction)
 */
void CPU_TransformAliasVertex(const float vert[3], float out[3])
{
	shz_vec3_deref(out) = shz_xmtrx_transform_point3(shz_vec3_deref(vert));
}

/*
 * CPU_LoadViewBasis (SH4 XMTRX)
 */
void CPU_LoadViewBasis(
				const float vright[3],
				const float vup[3],
				const float vpn[3]
) {
	shz_vec4_t rows[3] = {
		{{{vright[0], vright[1], vright[2], 0.0f}}},
		{{{vup[0],    vup[1],    vup[2],    0.0f}}},
		{{{vpn[0],    vpn[1],    vpn[2],    0.0f}}}
	};
	shz_xmtrx_load_rows_3x4(&rows[0], &rows[1], &rows[2]);
}

/*
 * CPU_TransformVector (SH4 XMTRX FTRV instruction)
 */
void CPU_TransformVector(const float in[3], float out[3])
{
	shz_vec3_deref(out) = shz_xmtrx_transform_point3(shz_vec3_deref(in));
}

/*
 * CPU_RotateBmodel (SH4 XMTRX-accelerated)
 */
void CPU_RotateBmodel(
				const float angles[3],
				float modelorg[3],
				float vpn[3],
				float vright[3],
				float vup[3],
				float entity_rotation[3][3]
) {
	float yaw_rad = angles[1] * DC_DEG2RAD;
	float pitch_rad = angles[0] * DC_DEG2RAD;
	float roll_rad = angles[2] * DC_DEG2RAD;

	shz_xmtrx_init_rotation_xyz(-roll_rad, -pitch_rad, -yaw_rad);

	shz_mat3x4_t tmp;
	shz_xmtrx_store_3x4(&tmp);

	entity_rotation[0][0] = tmp.elem2D[0][0];
	entity_rotation[0][1] = tmp.elem2D[1][0];
	entity_rotation[0][2] = tmp.elem2D[2][0];
	entity_rotation[1][0] = tmp.elem2D[0][1];
	entity_rotation[1][1] = tmp.elem2D[1][1];
	entity_rotation[1][2] = tmp.elem2D[2][1];
	entity_rotation[2][0] = tmp.elem2D[0][2];
	entity_rotation[2][1] = tmp.elem2D[1][2];
	entity_rotation[2][2] = tmp.elem2D[2][2];

	shz_vec3_deref(modelorg) = shz_xmtrx_transform_point3(shz_vec3_deref(modelorg));
	shz_vec3_deref(vpn)      = shz_xmtrx_transform_point3(shz_vec3_deref(vpn));
	shz_vec3_deref(vright)   = shz_xmtrx_transform_point3(shz_vec3_deref(vright));
	shz_vec3_deref(vup)      = shz_xmtrx_transform_point3(shz_vec3_deref(vup));
}

/*
 * CPU_BuildAliasTransform (SH4 XMTRX-accelerated)
 */
void CPU_BuildAliasTransform(
						const float angles[3],
						const float origin[3],
						const float r_origin[3],
						const float oldorigin[3],
						float aliasworldtransform[3][4],
						float aliasoldworldtransform[3][4]
) {
	float yaw_rad = angles[1] * DC_DEG2RAD;
	float pitch_rad = angles[0] * DC_DEG2RAD;
	float roll_rad = angles[2] * DC_DEG2RAD;

	shz_xmtrx_init_rotation_xyz(-roll_rad, -pitch_rad, -yaw_rad);

	shz_mat3x4_t tmp;
	shz_xmtrx_store_3x4(&tmp);

	for (int i = 0; i < 3; i++) {
		/* elem2D is column-major (elem2D[c][r] = M[r][c]): transpose
		   on read so the stored rows match the PC fallback
		   (forward/-right/up) consumed by FTRV. Storing elem2D[i][j]
		   directly would apply the INVERSE rotation to alias verts. */
		aliasoldworldtransform[i][0] = aliasworldtransform[i][0] = tmp.elem2D[0][i];
		aliasoldworldtransform[i][1] = aliasworldtransform[i][1] = tmp.elem2D[1][i];
		aliasoldworldtransform[i][2] = aliasworldtransform[i][2] = tmp.elem2D[2][i];
	}

	aliasworldtransform[0][3] = origin[0] - r_origin[0];
	aliasworldtransform[1][3] = origin[1] - r_origin[1];
	aliasworldtransform[2][3] = origin[2] - r_origin[2];

	aliasoldworldtransform[0][3] = oldorigin[0] - r_origin[0];
	aliasoldworldtransform[1][3] = oldorigin[1] - r_origin[1];
	aliasoldworldtransform[2][3] = oldorigin[2] - r_origin[2];
}

/*
 * CPU_AngleVectors (SH4: 3x FSCA via SH4ZAM sincos pairs)
 *
 * Replaces 6 libm sin/cos calls with 3 FSCA instructions (~57 cycles each).
 * shz_sincosf_deg handles negative and >360 degree inputs natively
 * (modular fixed-point reduction in FSCA).
 */
void CPU_AngleVectors(
				const float angles[3],
				float forward[3],
				float right[3],
				float up[3]
) {
	shz_sincos_t sy = shz_sincosf_deg(angles[YAW]);
	shz_sincos_t sp = shz_sincosf_deg(angles[PITCH]);
	shz_sincos_t sr = shz_sincosf_deg(angles[ROLL]);

	if (forward) {
		forward[0] = sp.cos * sy.cos;
		forward[1] = sp.cos * sy.sin;
		forward[2] = -sp.sin;
	}

	if (right) {
		right[0] = -sr.sin * sp.sin * sy.cos + sr.cos * sy.sin;
		right[1] = -sr.sin * sp.sin * sy.sin - sr.cos * sy.cos;
		right[2] = -sr.sin * sp.cos;
	}

	if (up) {
		up[0] = sr.cos * sp.sin * sy.cos + sr.sin * sy.sin;
		up[1] = sr.cos * sp.sin * sy.sin - sr.sin * sy.cos;
		up[2] = sr.cos * sp.cos;
	}
}

/*
 * CPU_RotatePointAroundVector (SH4 XMTRX-accelerated)
 *
 * rot = m * zrot * im  ->  dst = rot * point
 *
 * Column-major mapping (proven pattern from CPU_ConcatTransforms):
 * load_rows_3x4(m rows) sets XMTRX = m; apply() post-multiplies in the
 * column-major domain which composes row-major products left-to-right
 * once inputs are stored transposed (elem2D[c][r] = src[r][c]).
 */
void CPU_RotatePointAroundVector(
				float dst[3],
				const float dir[3],
				const float point[3],
				float degrees
) {
	vec3_t vr, vup, vf;
	shz_vec4_t mrows[3];
	shz_mat3x4_t zrot_c, im_c;
	shz_sincos_t sc;
	float m[3][3];
	float c, s;
	int i;

	vf[0] = dir[0];
	vf[1] = dir[1];
	vf[2] = dir[2];

	PerpendicularVector(vr, dir);
	CrossProduct(vr, vf, vup);

	for (i = 0; i < 3; i++) {
		m[i][0] = vr[i];
		m[i][1] = vup[i];
		m[i][2] = vf[i];
	}

	/* Single FSCA pair instead of 2 libm calls (same pattern as
	 * CPU_AngleVectors): faster and no double-math inside libm that
	 * could schedule an FPU op into the XMTRX PR=0 window below. */
	sc = shz_sincosf(DC_DEG2RAD * degrees);
	c = sc.cos;
	s = sc.sin;

	/* zrot stored transposed: elem2D[c][r] = zrot[r][c] */
	zrot_c.elem2D[0][0] = c;
	zrot_c.elem2D[0][1] = -s;
	zrot_c.elem2D[0][2] = 0.0f;
	zrot_c.elem2D[1][0] = s;
	zrot_c.elem2D[1][1] = c;
	zrot_c.elem2D[1][2] = 0.0f;
	zrot_c.elem2D[2][0] = 0.0f;
	zrot_c.elem2D[2][1] = 0.0f;
	zrot_c.elem2D[2][2] = 1.0f;

	/* im = m^T, stored transposed back => elem2D[c][r] = m[c][r]
	 * (bank column c holds m's ROW c, mirroring how mrows[] loads
	 * math rows above; storing m's columns here computes m*z*m
	 * instead of m*z*m^T and skews every frustum plane). */
	im_c.elem2D[0][0] = vr[0];
	im_c.elem2D[0][1] = vup[0];
	im_c.elem2D[0][2] = vf[0];
	im_c.elem2D[1][0] = vr[1];
	im_c.elem2D[1][1] = vup[1];
	im_c.elem2D[1][2] = vf[1];
	im_c.elem2D[2][0] = vr[2];
	im_c.elem2D[2][1] = vup[2];
	im_c.elem2D[2][2] = vf[2];

	/* translation column zero */
	for (i = 0; i < 3; i++) {
		zrot_c.elem2D[3][i] = 0.0f;
		im_c.elem2D[3][i] = 0.0f;
	}

	for (i = 0; i < 3; i++) {
		mrows[i].x = m[i][0];
		mrows[i].y = m[i][1];
		mrows[i].z = m[i][2];
		mrows[i].w = 0.0f;
	}

	shz_xmtrx_load_rows_3x4(&mrows[0], &mrows[1], &mrows[2]);
	shz_xmtrx_apply_3x4(&zrot_c);
	shz_xmtrx_apply_3x4(&im_c);

	shz_vec3_deref(dst) = shz_xmtrx_transform_point3(shz_vec3_deref(point));
}

/*
 * CPU_ProjectPointOnPlane (SH4: batched dots via SH4ZAM dot2)
 */
void CPU_ProjectPointOnPlane(
				float dst[3],
				const float p[3],
				const float normal[3]
) {
	shz_vec2_t d = shz_vec3_dot2(shz_vec3_deref(normal),
				     shz_vec3_deref(normal),
				     shz_vec3_deref(p));

	float inv_denom = 1.0f / d.x;

	dst[0] = p[0] - d.y * inv_denom * (normal[0] * inv_denom);
	dst[1] = p[1] - d.y * inv_denom * (normal[1] * inv_denom);
	dst[2] = p[2] - d.y * inv_denom * (normal[2] * inv_denom);
}

void Sys_InitCPU(void)
{
	CPU_SetupFPU();
}
