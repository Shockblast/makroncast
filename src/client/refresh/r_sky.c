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

/* Software-specific face remapping */
static const int r_skysideimage[6] = {5, 2, 4, 1, 0, 3};

/*
====================================================================
RE_SetSky

Unified sky loading logic.
====================================================================
*/
void RE_SetSky(const char *name, float rotate, vec3_t axis)
{
	char	basename[MAX_QPATH];
	int		i;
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

	for (i = 0; i < 6; i++)
	{
		image_t	*image = NULL;
		char	fullname[MAX_QPATH];
		const char *side = suf[i];

		/* Try env/name_rt.tga */
		Com_sprintf(fullname, sizeof(fullname), "env/%s_%s.tga", basename, side);
		image = R_FindImage(fullname, it_sky);

		/* Try env/name_rt.pcx */
		if (!image)
		{
			Com_sprintf(fullname, sizeof(fullname), "env/%s_%s.pcx", basename, side);
			image = R_FindImage(fullname, it_sky);
		}

		/* Try env/namert.tga */
		if (!image)
		{
			Com_sprintf(fullname, sizeof(fullname), "env/%s%s.tga", basename, side);
			image = R_FindImage(fullname, it_sky);
		}

		/* Try env/namert.pcx (Standard Quake 2) */
		if (!image)
		{
			Com_sprintf(fullname, sizeof(fullname), "env/%s%s.pcx", basename, side);
			image = R_FindImage(fullname, it_sky);
		}

		/* Try pics/Skies/namert.pcx (Heretic 2 style fallback) */
		if (!image)
		{
			Com_sprintf(fullname, sizeof(fullname), "pics/Skies/%s%s.pcx", basename, side);
			image = R_FindImage(fullname, it_sky);
		}

		if (!image)
		{
			R_Printf(PRINT_ALL, "RE_SetSky: can't load %s side for %s\n", side, basename);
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
