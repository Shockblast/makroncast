/*
 * Copyright (C) 1997-2001 Id Software, Inc.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA
 * 02111-1307, USA.
 *
 * =======================================================================
 *
 * Lightmaps and dynamic lighting
 *
 * =======================================================================
 */

#include "header/local.h"

int r_dlightframecount;
/* globals pointcolor, lightplane, lightspot moved to r_light.c */
/* minlight table + lightmap builder core (s_blocklights, R_AddDynamicLights,
 * R_SetCacheState, R_BuildLightMap) moved to r_light.c, shared with PVR. */

static void
R_RenderDlight(dlight_t *light, const float *trig)
{
	const float rad = light->intensity * R_DLIGHT_RADIUS_SCALE;
	float ox, oy, oz;
	float rx, ry, rz, ux, uy, uz;
	float ca, sa, a;
	float vx, vy, vz;
	GLfloat *vout;
	GLubyte *cout;
	GLubyte rimc;
	int i, j, clr[3];

	R_SetBufferIndices(GL_TRIANGLE_FAN, R_DLIGHT_FAN_SEGS + 2);

	vout = gl_buf.vtx + gl_buf.vt;
	cout = gl_buf.clr + gl_buf.cl;

	ox = light->origin[0];
	oy = light->origin[1];
	oz = light->origin[2];

	/* center = origin - vpn * rad, color = color * 51 through gamma LUT */
	vx = ox - vpn[0] * rad;
	vy = oy - vpn[1] * rad;
	vz = oz - vpn[2] * rad;
	for (j = 0; j < 3; j++)
	{
		clr[j] = (int)(light->color[j] * R_DLIGHT_CENTER_SCALE);
		cout[j] = pal_gammatable[clr[j]];
	}
	cout[3] = 255;
	vout[0] = vx;
	vout[1] = vy;
	vout[2] = vz;
	vout += 3;
	cout += 4;

	/* rim: origin + right*cos*rad + up*sin*rad, color = black through LUT.
	 * Pre-scale the basis by rad once per light (4 mults saved per axis
	 * per rim vertex) and use the shared trig table (no per-vertex
	 * cosf/sinf calls on SH-4). */
	rx = vright[0] * rad;
	ry = vright[1] * rad;
	rz = vright[2] * rad;
	ux = vup[0] * rad;
	uy = vup[1] * rad;
	uz = vup[2] * rad;
	rimc = pal_gammatable[0];

	for (i = R_DLIGHT_FAN_SEGS; i >= 0; i--)
	{
		if (trig)
		{
			ca = trig[i * 2 + 0];
			sa = trig[i * 2 + 1];
		}
		else
		{
			a = (float)i / (float)R_DLIGHT_FAN_SEGS * 6.2831853f;
#ifdef PLATFORM_DC
			ca = shz_cosf(a);
			sa = shz_sinf(a);
#else
			ca = cosf(a);
			sa = sinf(a);
#endif
		}

		vout[0] = ox + rx * ca + ux * sa;
		vout[1] = oy + ry * ca + uy * sa;
		vout[2] = oz + rz * ca + uz * sa;
		cout[0] = rimc;
		cout[1] = rimc;
		cout[2] = rimc;
		cout[3] = 255;
		vout += 3;
		cout += 4;
	}

	gl_buf.vt += (R_DLIGHT_FAN_SEGS + 2) * 3;
	gl_buf.cl += (R_DLIGHT_FAN_SEGS + 2) * 4;
}

void
R_RenderDlights(void)
{
	int i;
	dlight_t *l;
	const float *trig;
	qboolean started;

	if (!r_flashblend || !r_flashblend->value)
	{
		return;
	}
	R_UpdateGLBuffer(buf_flash, 0, 0, 0, 1);

	/* because the count hasn't advanced yet for this frame */
	r_dlightframecount = r_framecount + 1;

	trig = R_DlightFanTrig();
	started = false;
	l = r_newrefdef.dlights;

	for (i = 0; i < r_newrefdef.num_dlights; i++, l++)
	{
		vec3_t mins, maxs;
		float rad;

		if (l->intensity <= 0.0f)
			continue;

		/* The disc's vertices all lie within rad of the origin, not
		 * intensity (rad = intensity * 0.35): a tighter box keeps
		 * off-screen lights from passing frustum culling. */
		rad = l->intensity * R_DLIGHT_RADIUS_SCALE;
		VectorSet(mins, l->origin[0] - rad, l->origin[1] - rad, l->origin[2] - rad);
		VectorSet(maxs, l->origin[0] + rad, l->origin[1] + rad, l->origin[2] + rad);

		if (R_CullBox(mins, maxs, frustum))
			continue;

		if (!started)
		{
			glDepthMask(GL_FALSE);
			glDisable(GL_TEXTURE_2D);
			glShadeModel(GL_SMOOTH);
			glEnable(GL_BLEND);
			glBlendFunc(GL_ONE, GL_ONE);
			started = true;
		}

		R_RenderDlight(l, trig);
	}

	if (!started)
	{
		return;
	}

	R_ApplyGLBuffer();

	glColor4f(1, 1, 1, 1);
	glDisable(GL_BLEND);
	glEnable(GL_TEXTURE_2D);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	glDepthMask(GL_TRUE);
}

/* R_RecursiveLightPoint and R_LightPoint moved to r_light.c */

/* R_AddDynamicLights, R_SetCacheState and R_BuildLightMap moved to r_light.c
 * (shared with the PVR renderer); R_RenderDlights (flashblend discs) stays
 * GL-only. */
