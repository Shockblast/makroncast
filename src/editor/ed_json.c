/*
 * Makroncast - flare editor: curated JSON load/save.
 *
 * PC-only (FLARE_EDITOR). Schema matches stuff/tools/python/cook/
 * bsp_flares.py (sorted keys, indent 2, origin %.2f, normal %.4f).
 * The parser is strict but order-independent; anything unexpected
 * returns false and the caller falls back to the binary .flare.
 */

#include "ed_local.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- minimal JSON writer ---- */

static void ED_WriteFloatVec(FILE *f, const char *key, const float *v, int n);
static void ED_WriteIntVec(FILE *f, const char *key, const byte *v, int n);
static int ED_CmpOrigin(const void *a, const void *b);
void ED_SaveJson(const char *mapname);

/* %.4f then strip trailing zeros: matches Python repr for our range. */
static void
ED_WriteFloatVec(FILE *f, const char *key, const float *v, int n)
{
	char buf[4][32];
	char *p;
	int i, len;

	Q_FWritef(f, "      \"%s\": [\n", key);

	for (i = 0; i < n; i++)
	{
		Com_sprintf(buf[i], sizeof(buf[i]), "%.4f", v[i]);
		p = buf[i];
		len = (int)strlen(p);

		while (len > 1 && p[len - 1] == '0' && p[len - 2] != '.')
		{
			p[len - 1] = '\0';
			len--;
		}

		Q_FWritef(f, "        %s%s\n", p, i < n - 1 ? "," : "");
	}

	Q_FWritef(f, "      ]");
}

static void
ED_WriteIntVec(FILE *f, const char *key, const byte *v, int n)
{
	int i;

	Q_FWritef(f, "      \"%s\": [\n", key);

	for (i = 0; i < n; i++)
		Q_FWritef(f, "        %d%s\n", v[i], i < n - 1 ? "," : "");

	Q_FWritef(f, "      ]");
}

/* qsort by rounded origin (same order as the tooling). */
static int
ED_CmpOrigin(const void *a, const void *b)
{
	const mk_flare_entry_t *fa;
	const mk_flare_entry_t *fb;
	float ax, ay, az, bx, by, bz;

	fa = (const mk_flare_entry_t *)a;
	fb = (const mk_flare_entry_t *)b;

	ax = floorf(fa->origin[0] * 100.0f + 0.5f) / 100.0f;
	ay = floorf(fa->origin[1] * 100.0f + 0.5f) / 100.0f;
	az = floorf(fa->origin[2] * 100.0f + 0.5f) / 100.0f;
	bx = floorf(fb->origin[0] * 100.0f + 0.5f) / 100.0f;
	by = floorf(fb->origin[1] * 100.0f + 0.5f) / 100.0f;
	bz = floorf(fb->origin[2] * 100.0f + 0.5f) / 100.0f;

	if (ax != bx)
		return ax < bx ? -1 : 1;
	if (ay != by)
		return ay < by ? -1 : 1;
	if (az != bz)
		return az < bz ? -1 : 1;

	return 0;
}

void
ED_SaveJson(const char *mapname)
{
	/* MAX_OSPATH: absolute gamedir paths exceed MAX_QPATH (a 64-byte
	 * buffer truncated ".../quake2/baseq2/maps/x.json" into a stray
	 * file next to the binary). */
	char path[MAX_OSPATH];
	FILE *f;
	int i, n;
	mk_flare_entry_t *sorted;
	int *sorted_values;

	if (!mapname || !mapname[0])
	{
		Com_Printf("[FLARE-ED] No map loaded.\n");
		return;
	}

	if (!r_flares || r_numflares <= 0)
	{
		Com_Printf("[FLARE-ED] No flares to save.\n");
		return;
	}

	n = r_numflares;
	if (n > MAX_FLARES)
		n = MAX_FLARES;

	sorted = malloc(n * sizeof(*sorted));
	sorted_values = malloc(n * sizeof(*sorted_values));

	if (!sorted || !sorted_values)
	{
		Com_Printf("[FLARE-ED] Out of memory.\n");
		free(sorted);
		free(sorted_values);
		return;
	}

	Mem_Copy(sorted, r_flares, n * sizeof(*sorted));
	Mem_Copy(sorted_values, ed_values, n * sizeof(*sorted_values));

	/* Insertion sort keeps values attached (parallel swap). */
	for (i = 1; i < n; i++)
	{
		mk_flare_entry_t tmp;
		int tmpv, j;

		tmp = sorted[i];
		tmpv = sorted_values[i];
		j = i - 1;

		while (j >= 0 && ED_CmpOrigin(&tmp, &sorted[j]) < 0)
		{
			sorted[j + 1] = sorted[j];
			sorted_values[j + 1] = sorted_values[j];
			j--;
		}

		sorted[j + 1] = tmp;
		sorted_values[j + 1] = tmpv;
	}

	Com_sprintf(path, sizeof(path), "%s/maps/%s.json",
			FS_Gamedir(), mapname);
	FS_CreatePath(path);

	f = IO_FOpen(path, "w");

	if (!f)
	{
		Com_Printf("[FLARE-ED] Cannot write %s.\n", path);
		free(sorted);
		free(sorted_values);
		return;
	}

	Q_FWritef(f, "{\n");
	Q_FWritef(f, "  \"count\": %d,\n", n);
	Q_FWritef(f, "  \"flares\": [\n");

	for (i = 0; i < n; i++)
	{
		Q_FWritef(f, "    {\n");
		Q_FWritef(f, "      \"cluster\": %d,\n", sorted[i].cluster);
		ED_WriteIntVec(f, "color", sorted[i].color, 3);
		Q_FWritef(f, ",\n");
		ED_WriteFloatVec(f, "normal", sorted[i].normal, 3);
		Q_FWritef(f, ",\n");
		ED_WriteFloatVec(f, "origin", sorted[i].origin, 3);
		Q_FWritef(f, ",\n");
		Q_FWritef(f, "      \"size\": %d,\n", sorted[i].size);
		Q_FWritef(f, "      \"value\": %d,\n", sorted_values[i]);
		Q_FWritef(f, "      \"variant\": %d\n", sorted[i].flags);
		Q_FWritef(f, "    }%s\n", i < n - 1 ? "," : "");
	}

	Q_FWritef(f, "  ],\n");
	Q_FWritef(f, "  \"map\": \"%s\",\n", mapname);
	Q_FWritef(f, "  \"version\": 1\n");
	Q_FWritef(f, "}\n");
	IO_FClose(f);

	free(sorted);
	free(sorted_values);

	Com_Printf("[FLARE-ED] Saved %d flares to %s.\n", n, path);
}

/* ---- minimal JSON reader (fixed schema, any key order) ---- */

typedef struct
{
	const char *p;
	const char *end;
} ed_json_t;

static void ED_JSkip(ed_json_t *j);
static qboolean ED_JExpect(ed_json_t *j, char c);
static qboolean ED_JString(ed_json_t *j, char *out, int outsize);
static qboolean ED_JFloat(ed_json_t *j, float *out);
static qboolean ED_JInt(ed_json_t *j, int *out);
static qboolean ED_JFloatVec(ed_json_t *j, float *v, int n);
static qboolean ED_JIntVec(ed_json_t *j, byte *v, int n);
static qboolean ED_JEntry(ed_json_t *j, mk_flare_entry_t *fl, int *value);
qboolean ED_LoadFlares(const char *mapname);

static void
ED_JSkip(ed_json_t *j)
{
	while (j->p < j->end && (*j->p == ' ' || *j->p == '\t' ||
			*j->p == '\n' || *j->p == '\r' || *j->p == ','))
		j->p++;
}

static qboolean
ED_JExpect(ed_json_t *j, char c)
{
	ED_JSkip(j);

	if (j->p >= j->end || *j->p != c)
		return false;

	j->p++;
	return true;
}

static qboolean
ED_JString(ed_json_t *j, char *out, int outsize)
{
	int len;

	ED_JSkip(j);

	if (j->p >= j->end || *j->p != '"')
		return false;

	j->p++;
	len = 0;

	while (j->p < j->end && *j->p != '"')
	{
		if (len < outsize - 1)
			out[len++] = *j->p;

		j->p++;
	}

	if (j->p >= j->end)
		return false;

	j->p++;
	out[len] = '\0';
	return true;
}

static qboolean
ED_JFloat(ed_json_t *j, float *out)
{
	char *stop;
	float v;

	ED_JSkip(j);
	v = strtof(j->p, &stop);

	if (stop == j->p)
		return false;

	j->p = stop;
	*out = v;
	return true;
}

static qboolean
ED_JInt(ed_json_t *j, int *out)
{
	char *stop;
	long v;

	ED_JSkip(j);
	v = strtol(j->p, &stop, 10);

	if (stop == j->p)
		return false;

	j->p = stop;
	*out = (int)v;
	return true;
}

static qboolean
ED_JFloatVec(ed_json_t *j, float *v, int n)
{
	int i;

	if (!ED_JExpect(j, '['))
		return false;

	for (i = 0; i < n; i++)
	{
		if (!ED_JFloat(j, &v[i]))
			return false;
	}

	if (!ED_JExpect(j, ']'))
		return false;

	return true;
}

static qboolean
ED_JIntVec(ed_json_t *j, byte *v, int n)
{
	int i, val;

	if (!ED_JExpect(j, '['))
		return false;

	for (i = 0; i < n; i++)
	{
		if (!ED_JInt(j, &val))
			return false;

		if (val < 0)
			val = 0;
		if (val > 255)
			val = 255;

		v[i] = (byte)val;
	}

	if (!ED_JExpect(j, ']'))
		return false;

	return true;
}

static qboolean
ED_JEntry(ed_json_t *j, mk_flare_entry_t *fl, int *value)
{
	char key[32];
	int cluster, size, variant;
	float origin[3], normal[3];
	byte color[3];
	int has_cluster, has_color, has_normal, has_origin, has_size;
	int v;

	cluster = 0;
	size = 20;
	variant = 0;
	v = 200;
	has_cluster = 0;
	has_color = 0;
	has_normal = 0;
	has_origin = 0;
	has_size = 0;

	if (!ED_JExpect(j, '{'))
		return false;

	for (;;)
	{
		ED_JSkip(j);

		if (j->p < j->end && *j->p == '}')
		{
			j->p++;
			break;
		}

		if (!ED_JString(j, key, sizeof(key)))
			return false;

		if (!ED_JExpect(j, ':'))
			return false;

		if (!strcmp(key, "cluster"))
		{
			if (!ED_JInt(j, &cluster))
				return false;

			has_cluster = 1;
		}
		else if (!strcmp(key, "color"))
		{
			if (!ED_JIntVec(j, color, 3))
				return false;

			has_color = 1;
		}
		else if (!strcmp(key, "normal"))
		{
			if (!ED_JFloatVec(j, normal, 3))
				return false;

			has_normal = 1;
		}
		else if (!strcmp(key, "origin"))
		{
			if (!ED_JFloatVec(j, origin, 3))
				return false;

			has_origin = 1;
		}
		else if (!strcmp(key, "size"))
		{
			if (!ED_JInt(j, &size))
				return false;

			has_size = 1;
		}
		else if (!strcmp(key, "value"))
		{
			if (!ED_JInt(j, &v))
				return false;
		}
		else if (!strcmp(key, "variant"))
		{
			if (!ED_JInt(j, &variant))
				return false;
		}
		else
		{
			/* Unknown key: skip one scalar or array. */
			ED_JSkip(j);

			if (j->p < j->end && *j->p == '[')
			{
				while (j->p < j->end && *j->p != ']')
					j->p++;

				if (j->p < j->end)
					j->p++;
			}
			else
			{
				while (j->p < j->end && *j->p != ',' && *j->p != '}')
					j->p++;
			}
		}
	}

	if (!has_cluster || !has_color || !has_normal || !has_origin || !has_size)
		return false;

	VectorCopy(origin, fl->origin);
	fl->color[0] = color[0];
	fl->color[1] = color[1];
	fl->color[2] = color[2];
	VectorCopy(normal, fl->normal);
	fl->size = (uint8_t)(size < 0 ? 0 : size > 255 ? 255 : size);
	fl->cluster = (uint16_t)(cluster < 0 ? 0 : cluster);
	fl->flags = (uint16_t)(variant < 0 ? 0 : variant);
	*value = v;

	return true;
}

qboolean
ED_LoadFlares(const char *mapname)
{
	char path[MAX_QPATH];
	byte *buffer;
	int len;
	ed_json_t j;
	char key[32];
	int count, i;

	count = 0;
	i = 0;

	if (!mapname || !mapname[0])
		return false;

	Com_sprintf(path, sizeof(path), "maps/%s.json", mapname);
	len = FS_LoadFile(path, (void **)&buffer);

	if (len <= 0 || !buffer)
	{
		if (buffer)
			FS_FreeFile(buffer);
		return false;
	}

	if (!R_FlareReserve(MAX_FLARES))
	{
		FS_FreeFile(buffer);
		Com_Printf("[FLARE] Out of memory for flare list.\n");
		return false;
	}

	j.p = (const char *)buffer;
	j.end = j.p + len;

	if (!ED_JExpect(&j, '{'))
		goto fail;

	for (;;)
	{
		ED_JSkip(&j);

		if (j.p < j.end && *j.p == '}')
		{
			j.p++;
			break;
		}

		if (!ED_JString(&j, key, sizeof(key)))
			goto fail;

		if (!ED_JExpect(&j, ':'))
			goto fail;

		if (!strcmp(key, "flares"))
		{
			if (!ED_JExpect(&j, '['))
				goto fail;

			for (;;)
			{
				ED_JSkip(&j);

				if (j.p < j.end && *j.p == ']')
				{
					j.p++;
					break;
				}

				if (i >= MAX_FLARES)
					goto fail;

				if (!ED_JEntry(&j, &r_flares[i], &ed_values[i]))
					goto fail;

				i++;
			}
		}
		else if (!strcmp(key, "count"))
		{
			if (!ED_JInt(&j, &count))
				goto fail;
		}
		else
		{
			int dummy_int;
			float dummy_float;

			/* Skip map/version scalars or strings. */
			ED_JSkip(&j);

			if (j.p < j.end && *j.p == '"')
			{
				if (!ED_JString(&j, key, sizeof(key)))
					goto fail;
			}
			else if (!ED_JInt(&j, &dummy_int))
			{
				if (!ED_JFloat(&j, &dummy_float))
					goto fail;
			}
		}
	}

	r_numflares = i;
	ed_selected = -1;
	R_FlareResetState();

	FS_FreeFile(buffer);
	Com_DPrintf("[FLARE] Loaded %d light flares from %s\n", r_numflares, path);
	return true;

fail:
	FS_FreeFile(buffer);
	return false;
}
