/*
 * Makroncast - cpu_pc.c
 *
 * Copyright (C) 2026 Makroncast
 *
 * This file is part of Makroncast, a Dreamcast-focused fork of Yamagi
 * Quake II. It is distributed under the GNU General Public License,
 * version 2 or later; see LICENSE for details.
 */

#include "../../common/header/common.h"
#include "../hal_cpu.h"
#include <string.h>
#include <math.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define DEG2RAD(a) ((a * M_PI) / 180.0F)

/*
 * CPU_SetupFPU
 *
 * PC (x86): Use default x87 extended precision (80-bit / 64-bit mantissa).
 * Forcing lower precision (double/single) changes collision trace results
 * in marginal edge cases where DotProduct operations in CM_RecursiveHullCheck
 * produce different side classification due to reduced mantissa bits.
 * This causes false startsolid positives with moving brush entities (func_train)
 * that barely touch the player's bounding box.
 */
void CPU_SetupFPU(void)
{
	/* x87 defaults (extended precision, 80-bit) are correct for PC.
	   No configuration needed. */
}

/*
 * CPU_Memcpy32 (Standard CPU_Memcpy32 on PC)
 */
void* CPU_Memcpy32(void *dst, const void *src, size_t bytes)
{
	return memcpy(dst, src, bytes);
}

/*
 * CPU_FlushCache
 */
void CPU_FlushCache(void *addr, size_t size)
{
	/* No-op on PC (managed by OS/HW) */
}

/*
 * CPU_ConcatTransforms
 */
void CPU_ConcatTransforms(
					const float in1[3][4],
					const float in2[3][4],
					float out[3][4]
) {
	for (int i = 0; i < 3; i++)
		for (int j = 0; j < 4; j++)
		{
			out[i][j] = in1[i][0] * in2[0][j] +
						in1[i][1] * in2[1][j] +
						in1[i][2] * in2[2][j];
		}
}

/*
 * CPU_LoadAliasTransform / TransformAliasVertex (PC fallback)
 */
static float saved_aliastransform[3][4];

void CPU_LoadAliasTransform(const float aliastransform[3][4])
{
	for (int i = 0; i < 3; i++)
		for (int j = 0; j < 4; j++)
			saved_aliastransform[i][j] = aliastransform[i][j];
}

void CPU_TransformAliasVertex(const float vert[3], float out[3])
{
	out[0] = vert[0]*saved_aliastransform[0][0] +
			 vert[1]*saved_aliastransform[0][1] +
			 vert[2]*saved_aliastransform[0][2] +
			 saved_aliastransform[0][3];
	out[1] = vert[0]*saved_aliastransform[1][0] +
			 vert[1]*saved_aliastransform[1][1] +
			 vert[2]*saved_aliastransform[1][2] +
			 saved_aliastransform[1][3];
	out[2] = vert[0]*saved_aliastransform[2][0] +
			 vert[1]*saved_aliastransform[2][1] +
			 vert[2]*saved_aliastransform[2][2] +
			 saved_aliastransform[2][3];
}

/*
 * CPU_LoadViewBasis / TransformVector (PC fallback)
 */
static float s_vright[3], s_vup[3], s_vpn[3];

void CPU_LoadViewBasis(
					const float vright[3],
					const float vup[3],
					const float vpn[3]
) {
	for (int i = 0; i < 3; i++) {
		s_vright[i] = vright[i];
		s_vup[i]    = vup[i];
		s_vpn[i]    = vpn[i];
	}
}

void CPU_TransformVector(const float in[3], float out[3])
{
	out[0] = in[0]*s_vright[0] + in[1]*s_vright[1] + in[2]*s_vright[2];
	out[1] = in[0]*s_vup[0]    + in[1]*s_vup[1]    + in[2]*s_vup[2];
	out[2] = in[0]*s_vpn[0]    + in[1]*s_vpn[1]    + in[2]*s_vpn[2];
}

/*
 * CPU_RotateBmodel (PC fallback)
 */
void CPU_RotateBmodel(
				const float angles[3],
				float modelorg[3],
				float vpn[3],
				float vright[3],
				float vup[3],
				float entity_rotation[3][3]
) {
	float sy = sinf(angles[1] * (M_PI*2/360));
	float cy = cosf(angles[1] * (M_PI*2/360));
	float sp = sinf(angles[0] * (M_PI*2/360));
	float cp = cosf(angles[0] * (M_PI*2/360));
	float sr = sinf(angles[2] * (M_PI*2/360));
	float cr = cosf(angles[2] * (M_PI*2/360));

	entity_rotation[0][0] = cp*cy;
	entity_rotation[0][1] = cp*sy;
	entity_rotation[0][2] = -sp;

	entity_rotation[1][0] = sr*sp*cy - cr*sy;
	entity_rotation[1][1] = sr*sp*sy + cr*cy;
	entity_rotation[1][2] = sr*cp;

	entity_rotation[2][0] = cr*sp*cy + sr*sy;
	entity_rotation[2][1] = cr*sp*sy - sr*cy;
	entity_rotation[2][2] = cr*cp;

	float t[3];

	t[0]=modelorg[0]; t[1]=modelorg[1]; t[2]=modelorg[2];
	modelorg[0] = entity_rotation[0][0]*t[0] + entity_rotation[0][1]*t[1] + entity_rotation[0][2]*t[2];
	modelorg[1] = entity_rotation[1][0]*t[0] + entity_rotation[1][1]*t[1] + entity_rotation[1][2]*t[2];
	modelorg[2] = entity_rotation[2][0]*t[0] + entity_rotation[2][1]*t[1] + entity_rotation[2][2]*t[2];

	t[0]=vpn[0]; t[1]=vpn[1]; t[2]=vpn[2];
	vpn[0] = entity_rotation[0][0]*t[0] + entity_rotation[0][1]*t[1] + entity_rotation[0][2]*t[2];
	vpn[1] = entity_rotation[1][0]*t[0] + entity_rotation[1][1]*t[1] + entity_rotation[1][2]*t[2];
	vpn[2] = entity_rotation[2][0]*t[0] + entity_rotation[2][1]*t[1] + entity_rotation[2][2]*t[2];

	t[0]=vright[0]; t[1]=vright[1]; t[2]=vright[2];
	vright[0] = entity_rotation[0][0]*t[0] + entity_rotation[0][1]*t[1] + entity_rotation[0][2]*t[2];
	vright[1] = entity_rotation[1][0]*t[0] + entity_rotation[1][1]*t[1] + entity_rotation[1][2]*t[2];
	vright[2] = entity_rotation[2][0]*t[0] + entity_rotation[2][1]*t[1] + entity_rotation[2][2]*t[2];

	t[0]=vup[0]; t[1]=vup[1]; t[2]=vup[2];
	vup[0] = entity_rotation[0][0]*t[0] + entity_rotation[0][1]*t[1] + entity_rotation[0][2]*t[2];
	vup[1] = entity_rotation[1][0]*t[0] + entity_rotation[1][1]*t[1] + entity_rotation[1][2]*t[2];
	vup[2] = entity_rotation[2][0]*t[0] + entity_rotation[2][1]*t[1] + entity_rotation[2][2]*t[2];
}

/*
 * CPU_BuildAliasTransform (PC fallback)
 */
static void pc_AngleVectors(const float angles[3], float forward[3], float right[3], float up[3])
{
	float sy = sinf(angles[1] * (M_PI*2/360));
	float cy = cosf(angles[1] * (M_PI*2/360));
	float sp = sinf(angles[0] * (M_PI*2/360));
	float cp = cosf(angles[0] * (M_PI*2/360));
	float sr = sinf(angles[2] * (M_PI*2/360));
	float cr = cosf(angles[2] * (M_PI*2/360));

	if (forward)
	{
		forward[0] = cp*cy;
		forward[1] = cp*sy;
		forward[2] = -sp;
	}

	if (right)
	{
		right[0] = -sr*sp*cy + cr*sy;
		right[1] = -sr*sp*sy - cr*cy;
		right[2] = -sr*cp;
	}

	if (up)
	{
		up[0] = cr*sp*cy + sr*sy;
		up[1] = cr*sp*sy - sr*cy;
		up[2] = cr*cp;
	}
}

void CPU_BuildAliasTransform(
						const float angles[3],
						const float origin[3],
						const float r_origin[3],
						const float oldorigin[3],
						float aliasworldtransform[3][4],
						float aliasoldworldtransform[3][4]
) {
	float forward[3], right[3], up[3];
	int i;

	pc_AngleVectors(angles, forward, right, up);

	for (i = 0; i < 3; i++) {
		aliasoldworldtransform[i][0] = aliasworldtransform[i][0] =  forward[i];
		aliasoldworldtransform[i][1] = aliasworldtransform[i][1] = -right[i];
		aliasoldworldtransform[i][2] = aliasworldtransform[i][2] =  up[i];
	}

	aliasworldtransform[0][3] = origin[0] - r_origin[0];
	aliasworldtransform[1][3] = origin[1] - r_origin[1];
	aliasworldtransform[2][3] = origin[2] - r_origin[2];

	aliasoldworldtransform[0][3] = oldorigin[0] - r_origin[0];
	aliasoldworldtransform[1][3] = oldorigin[1] - r_origin[1];
	aliasoldworldtransform[2][3] = oldorigin[2] - r_origin[2];
}

/*
 * CPU_AngleVectors (PC fallback)
 */
void CPU_AngleVectors(
				const float angles[3],
				float forward[3],
				float right[3],
				float up[3]
) {
	pc_AngleVectors(angles, forward, right, up);
}

/*
 * CPU_RotatePointAroundVector (PC fallback)
 */
void CPU_RotatePointAroundVector(
				float dst[3],
				const float dir[3],
				const float point[3],
				float degrees
) {
	float m[3][3];
	float im[3][3];
	float zrot[3][3];
	float tmpmat[3][3];
	float rot[3][3];
	int i;
	vec3_t vr, vup, vf;

	vf[0] = dir[0];
	vf[1] = dir[1];
	vf[2] = dir[2];

	PerpendicularVector(vr, dir);
	CrossProduct(vr, vf, vup);

	m[0][0] = vr[0];
	m[1][0] = vr[1];
	m[2][0] = vr[2];

	m[0][1] = vup[0];
	m[1][1] = vup[1];
	m[2][1] = vup[2];

	m[0][2] = vf[0];
	m[1][2] = vf[1];
	m[2][2] = vf[2];

	CPU_Memcpy32(im, m, sizeof(im));

	im[0][1] = m[1][0];
	im[0][2] = m[2][0];
	im[1][0] = m[0][1];
	im[1][2] = m[2][1];
	im[2][0] = m[0][2];
	im[2][1] = m[1][2];

	memset(zrot, 0, sizeof(zrot));
	zrot[2][2] = 1.0F;

	zrot[0][0] = (float)cos(DEG2RAD(degrees));
	zrot[0][1] = (float)sin(DEG2RAD(degrees));
	zrot[1][0] = (float)-sin(DEG2RAD(degrees));
	zrot[1][1] = (float)cos(DEG2RAD(degrees));

	R_ConcatRotations(m, zrot, tmpmat);
	R_ConcatRotations(tmpmat, im, rot);

	for (i = 0; i < 3; i++)
	{
		dst[i] = rot[i][0] * point[0] + rot[i][1] * point[1] + rot[i][2] *
				 point[2];
	}
}

/*
 * CPU_ProjectPointOnPlane (PC fallback)
 */
void CPU_ProjectPointOnPlane(float dst[3], const float p[3], const float normal[3])
{
	float d;
	vec3_t n;
	float inv_denom;

	inv_denom = 1.0F / DotProduct(normal, normal);

	d = DotProduct(normal, p) * inv_denom;

	n[0] = normal[0] * inv_denom;
	n[1] = normal[1] * inv_denom;
	n[2] = normal[2] * inv_denom;

	dst[0] = p[0] - d * n[0];
	dst[1] = p[1] - d * n[1];
	dst[2] = p[2] - d * n[2];
}

void Sys_InitCPU(void)
{
	CPU_SetupFPU();
}
