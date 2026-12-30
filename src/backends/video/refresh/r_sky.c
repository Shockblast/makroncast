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
 * Warps. Used on water surfaces and for skybox rotation.
 *
 * =======================================================================
 */

/*
 * Makroncast - r_sky.c
 * 
 * [Unified Sky Management]
 */

#include "r_shared.h"

float skyrotate;
vec3_t skyaxis;
image_t *sky_images[6];
mtexinfo_t r_skytexinfo[6];
char *suf[6] = {"rt", "bk", "lf", "ft", "up", "dn"};
float sky_min, sky_max;
int sky_solid;
vec3_t sky_solid_color;

/* Diagnostic solid sky colors (console: "sky <name>"). */
static const struct {
	const char *name;
	vec3_t rgb;
} r_solid_colors[] = {
	{ "black",   { 0.0f, 0.0f, 0.0f } },
	{ "white",   { 1.0f, 1.0f, 1.0f } },
	{ "red",     { 1.0f, 0.0f, 0.0f } },
	{ "green",   { 0.0f, 1.0f, 0.0f } },
	{ "blue",    { 0.0f, 0.0f, 1.0f } },
	{ "yellow",  { 1.0f, 1.0f, 0.0f } },
	{ "cyan",    { 0.0f, 1.0f, 1.0f } },
	{ "magenta", { 1.0f, 0.0f, 1.0f } },
	{ "orange",  { 1.0f, 0.5f, 0.0f } },
	{ "purple",  { 0.5f, 0.0f, 0.5f } },
	{ "gray",    { 0.5f, 0.5f, 0.5f } },
	{ "grey",    { 0.5f, 0.5f, 0.5f } },
};

/* Software-specific face remapping */
static const int r_skysideimage[6] = {5, 2, 4, 1, 0, 3};

/*
 * Check whether a sky face exists before calling R_FindImage. Both naming
 * schemes are in the wild (Quake 2 env/namert and env/name_rt). Probing the
 * filesystem first avoids a noisy failed load of the other convention on
 * Dreamcast, where the cooked loader has no PCX fallback and logs every
 * miss (e.g. space1 uses space1rt, unit1 uses unit1_rt).
 */
static qboolean
R_SkyFaceExists(const char *namewe)
{
	char	probe[MAX_QPATH];

#ifdef PLATFORM_DC
	if (r_retexturing && r_retexturing->value)
	{
		Com_sprintf(probe, sizeof(probe), "%s.pvr", namewe);
		if (FS_FileExists(probe))
		{
			return true;
		}
	}
#else
	if (r_retexturing && r_retexturing->value)
	{
		Com_sprintf(probe, sizeof(probe), "%s.dds", namewe);
		if (FS_FileExists(probe))
		{
			return true;
		}
	}
#endif

	Com_sprintf(probe, sizeof(probe), "%s.pcx", namewe);
	return FS_FileExists(probe);
}

static image_t *
R_LoadSkyFace(const char *basename, const char *side)
{
	static const char *formats[3] = {
		"env/%s%s", "env/%s_%s", "pics/Skies/%s%s"
	};
	char	namewe[MAX_QPATH];
	char	fullname[MAX_QPATH];
	int		i;
	image_t	*image;

	for (i = 0; i < 3; i++)
	{
		Com_sprintf(namewe, sizeof(namewe), formats[i], basename, side);
		if (!R_SkyFaceExists(namewe))
		{
			continue;
		}

#ifdef PLATFORM_DC
		/* Cooked DC files are .pvr; R_FindImage's .pcx path maps there. */
		Com_sprintf(fullname, sizeof(fullname), "%s.pcx", namewe);
#else
		if (r_retexturing && r_retexturing->value)
		{
			char	dds[MAX_QPATH];

			Com_sprintf(dds, sizeof(dds), "%s.dds", namewe);
			if (FS_FileExists(dds))
			{
				Com_sprintf(fullname, sizeof(fullname), "%s.dds", namewe);
			}
			else
			{
				Com_sprintf(fullname, sizeof(fullname), "%s.pcx", namewe);
			}
		}
		else
		{
			Com_sprintf(fullname, sizeof(fullname), "%s.pcx", namewe);
		}
#endif

		image = R_FindImage(fullname, it_sky);
		if (image)
		{
			return image;
		}
	}

	return NULL;
}

/*
====================================================================
R_SetSky

Unified sky loading logic.
====================================================================
*/
void R_SetSky(const char *name, float rotate, vec3_t axis)
{
	char	basename[MAX_QPATH];
	int		i;
	int		c;
	size_t	len;

	Q_strlcpy(basename, name, sizeof(basename));
	len = strlen(basename);

	/* Clean trailing underscore if present */
	if (len > 0 && basename[len - 1] == '_')
	{
		basename[len - 1] = '\0';
	}

	skyrotate = rotate;
	VectorCopy(axis, skyaxis);
	sky_solid = 0;
	VectorClear(sky_solid_color);

	/* Diagnostic solid skies: "sky black", "sky red", "sky cyan", ... */
	for (c = 0; c < (int)(sizeof(r_solid_colors) /
			sizeof(r_solid_colors[0])); c++)
	{
		if (!Q_stricmp(basename, r_solid_colors[c].name))
		{
			sky_solid = 1;
			VectorCopy(r_solid_colors[c].rgb, sky_solid_color);
			for (i = 0; i < 6; i++)
			{
				sky_images[i] = NULL;
				r_skytexinfo[i].image = r_notexture;
			}
			sky_min = 1.0 / 512;
			sky_max = 511.0 / 512;
			return;
		}
	}

	for (i = 0; i < 6; i++)
	{
		image_t	*image;
		const char *side = suf[i];

		image = R_LoadSkyFace(basename, side);
		if (!image)
		{
			R_Printf(PRINT_ALL, "R_SetSky: can't load %s side for %s\n", side, basename);
			image = r_notexture;
		}

		sky_images[i] = image;
	}

	/* Populate r_skytexinfo for the software renderer */
	for (i = 0; i < 6; i++)
	{
		r_skytexinfo[i].image = sky_images[r_skysideimage[i]];
	}

	sky_min = 1.0 / 512;
	sky_max = 511.0 / 512;
}
