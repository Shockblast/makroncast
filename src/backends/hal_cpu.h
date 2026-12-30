/*
 * Makroncast - hal_cpu.h
 *
 * Copyright (C) 2026 Makroncast
 *
 * This file is part of Makroncast, a Dreamcast-focused fork of Yamagi
 * Quake II. It is distributed under the GNU General Public License,
 * version 2 or later; see LICENSE for details.
 */

#ifndef BRIDGE_CPU_H
#define BRIDGE_CPU_H

#include <stddef.h>

/*
 * CPU/Architecture Backend Interface (Bridge)
 * Implemented by cpu_dc.c, cpu_pc.c
 */

#include <stdint.h>

/* FPU Setup */
void CPU_SetupFPU(void);

/* Fast Memory Operations (Store Queues / SIMD) */
void* CPU_Memcpy32(void *dst, const void *src, size_t bytes);

/* Cache Control */
void CPU_FlushCache(void *addr, size_t size);

static inline void CPU_Prefetch(const void *addr)
{
#if defined(__GNUC__) || defined(__clang__)
	__builtin_prefetch(addr, 0, 3);
#endif
}

/* Matrix operations (XMTRX on SH4, software on others) */
void CPU_ConcatTransforms(const float in1[3][4],
                                  const float in2[3][4],
                                  float out[3][4]);

void CPU_LoadAliasTransform(const float aliastransform[3][4]);
void CPU_TransformAliasVertex(const float vert[3], float out[3]);

/* View-basis transform (world-to-view rotation via vright/vup/vpn) */
void CPU_LoadViewBasis(const float vright[3],
                       const float vup[3],
                       const float vpn[3]);
void CPU_TransformVector(const float in[3], float out[3]);

/* Euler rotation: build rotation from angles, transform vectors, store entity_rotation */
void CPU_RotateBmodel(const float angles[3],
                      float modelorg[3],
                      float vpn[3],
                      float vright[3],
                      float vup[3],
                      float entity_rotation[3][3]);

/* Build alias transform from entity angles + origin */
void CPU_BuildAliasTransform(const float angles[3],
                             const float origin[3],
                             const float r_origin[3],
                             const float oldorigin[3],
                             float aliasworldtransform[3][4],
                             float aliasoldworldtransform[3][4]);

/* Euler angles (degrees) -> basis vectors [SH4: FSCA sincos pairs] */
void CPU_AngleVectors(const float angles[3],
                      float forward[3],
                      float right[3],
                      float up[3]);

/* Rotate point around arbitrary axis by degrees */
void CPU_RotatePointAroundVector(float dst[3],
                                 const float dir[3],
                                 const float point[3],
                                 float degrees);

/* Project point onto plane defined by normal */
void CPU_ProjectPointOnPlane(float dst[3],
                             const float p[3],
                             const float normal[3]);

#endif /* BRIDGE_CPU_H */
