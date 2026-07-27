/*
 * Makroncast - r_warp.c
 * 
 * [Unified Warp & Turbulence Tables]
 */

#include "r_shared.h"
#include <math.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

float r_turbsin[WARP_CYCLE];

/**
 * R_InitWarpTables: Initializes shared normalized sinusoidal tables 
 * for both OpenGL and Software renderers.
 * 
 * The table contains values from -1.0 to 1.0.
 */
void R_InitWarpTables(void)
{
	int i;
	for (i = 0; i < WARP_CYCLE; i++)
	{
		r_turbsin[i] = (float)sin((float)i * 2.0f * M_PI / (float)WARP_CYCLE);
	}
}

/**
 * R_GetTurbSin: Returns a scaled sine value from the shared table.
 */
float R_GetTurbSin(int index, float amplitude)
{
	return r_turbsin[index & (WARP_CYCLE - 1)] * amplitude;
}
