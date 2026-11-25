/*
 * Makroncast - fanstrip.c
 *
 * Load-time fan -> strip rewrite of alias glcmd streams (r_fanstrip).
 * Pure integer code (load time only): endian-agnostic, renderer-agnostic.
 * See the header comment on Mod_ConvertFanStrips below for the full story.
 */

#include "../refresh/r_shared.h"
#include "../../../common/header/memory.h"

#include <stdlib.h>
#include <string.h>

/*
=================
Fan -> strip rewrite (r_fanstrip)

Load-time rewrite of alias glcmd fans as strips with degenerate
stitching. The PVR TA has no fan primitive: each MD2 fan of n verts
costs 3*(n-2) TA verts (one EOL-terminated triangle per fan tri), while
a strip of n verts costs n. The rewrite holds the IDENTICAL triangle
set -- same (s,t,idx) triples, same order, same winding under the GL
strip convention (odd triangles swap first two; both emitters apply it)
-- reconnected with degenerate stitches (repeated verts, zero area,
discarded by the TA) wherever consecutive fan triangles don't share an
edge in strip order.

Zero visual difference by construction. FS_Validate expands the
rewritten stream and requires the exact original triangle sequence
(order + winding + UVs), falling back to the original stream on ANY
mismatch or malformed input.

Output prims are capped at 62 triangles (64 verts, even tri count so
the chunk parity matches the uncut strip); longer fans split into
EOL-terminated chunks with a 2-vert overlap. This also fixes the old
>PVR_ALIAS_MAX_PRIM skip (prims longer than 64 verts used to warn and
drop geometry).
=================
*/

/* Output chunk cap: 64 verts = 62 tris (matches PVR_ALIAS_MAX_PRIM).
 * Cuts always land on an even tri count (verts-2 is even at 64) so chunk
 * parity matches the uncut strip (even local k == even original k). */
#define FANSTRIP_CHUNK_VERTS 64

/* Chunker state: turns a logical vert sequence into <=64-vert strip
 * prims with 2-vert overlap. out == NULL counts ints without writing. */
typedef struct
{
	int *out;
	int pos;
	int hdr;             /* open chunk header slot, -1 when none */
	int cverts;          /* verts in the open chunk */
	int lap[2][3];       /* last two emitted triples (chunk overlap) */
	qboolean have_lap;   /* lap valid (false at prim start) */
} fstrip_t;

static void
FS_PutInt(fstrip_t *st, int v)
{
	if (st->out)
		st->out[st->pos] = v;
	st->pos++;
}

static void
FS_PutVert(fstrip_t *st, const int v[3])
{
	int k;

	if (st->hdr < 0)
	{
		st->hdr = st->pos;
		FS_PutInt(st, 0);
		st->cverts = 0;
		if (st->have_lap)
		{
			for (k = 0; k < 3; k++)
				FS_PutInt(st, st->lap[0][k]);
			for (k = 0; k < 3; k++)
				FS_PutInt(st, st->lap[1][k]);
			st->cverts = 2;
		}
	}
	else if (st->cverts == FANSTRIP_CHUNK_VERTS)
	{
		if (st->out)
			st->out[st->hdr] = st->cverts;
		st->hdr = st->pos;
		FS_PutInt(st, 0);
		for (k = 0; k < 3; k++)
			FS_PutInt(st, st->lap[0][k]);
		for (k = 0; k < 3; k++)
			FS_PutInt(st, st->lap[1][k]);
		st->cverts = 2;
		st->have_lap = true;
	}

	for (k = 0; k < 3; k++)
		FS_PutInt(st, v[k]);
	st->cverts++;
	for (k = 0; k < 3; k++)
		st->lap[0][k] = st->lap[1][k];
	for (k = 0; k < 3; k++)
		st->lap[1][k] = v[k];
}

static void
FS_EndPrim(fstrip_t *st)
{
	if (st->hdr >= 0)
	{
		if (st->out)
			st->out[st->hdr] = st->cverts;
		st->hdr = -1;
	}
}

static qboolean
FS_TripleEq(const int a[3], const int b[3])
{
	return a[0] == b[0] && a[1] == b[1] && a[2] == b[2];
}

/* Greedy fan expansion into the chunker. Fan vert j completes
 * F_{j-1} = (c, f[j-1], f[j]); appended directly when the logical
 * suffix already matches, else reconnected with a 2-degenerate
 * stitch [last-ring, hub, f[j]]. Triple-exact matching (idx AND uv),
 * so a UV seam can only cause an extra stitch, never a wrong tri. */
static void
FS_EmitFan(fstrip_t *st, const int *f, int n)
{
	int lg0[3], lg1[3];   /* last two LOGICAL triples */
	int lring[3];         /* last logical ring triple */
	int center[3];
	int g;                /* logical verts emitted */
	int i, j, k;
	qboolean match;

	/* hub first: S = [r1, r2, c] renders F_1 = (c,r1,r2) by cyclic order */
	for (k = 0; k < 3; k++)
		lg0[k] = f[3 + k];
	FS_PutVert(st, lg0);
	for (k = 0; k < 3; k++)
		lg1[k] = f[6 + k];
	FS_PutVert(st, lg1);
	for (k = 0; k < 3; k++)
	{
		lring[k] = lg1[k];
		center[k] = f[k];
	}
	FS_PutVert(st, center);
	for (k = 0; k < 3; k++)
	{
		lg0[k] = lg1[k];
		lg1[k] = center[k];
	}
	g = 3;

	for (j = 3; j < n; j++)
	{
		k = g - 2;   /* logical tri index completing */
		if (k & 1)
			match = FS_TripleEq(lg1, center) && FS_TripleEq(lg0, &f[3 * (j - 1)]);
		else
			match = FS_TripleEq(lg0, center) && FS_TripleEq(lg1, &f[3 * (j - 1)]);
		if (match)
		{
			for (i = 0; i < 3; i++)
			{
				lg0[i] = lg1[i];
				lg1[i] = f[3 * j + i];
				lring[i] = lg1[i];
			}
			FS_PutVert(st, lg1);
			g++;
		}
		else
		{
			for (i = 0; i < 3; i++)
			{
				lg0[i] = lg1[i];
				lg1[i] = lring[i];
			}
			FS_PutVert(st, lg1);
			g++;
			for (i = 0; i < 3; i++)
			{
				lg0[i] = lg1[i];
				lg1[i] = center[i];
			}
			FS_PutVert(st, lg1);
			g++;
			for (i = 0; i < 3; i++)
			{
				lg0[i] = lg1[i];
				lg1[i] = f[3 * j + i];
				lring[i] = lg1[i];
			}
			FS_PutVert(st, lg1);
			g++;
		}
	}
}

/* Walk one glcmd stream, converting fans (chunked strips pass through).
 * Sets *converted when the output differs (any fan, or any >64 split).
 * Returns false on malformed input (caller keeps the original). */
static qboolean
FS_Walk(fstrip_t *st, const int *in, const int *end, qboolean *converted)
{
	const int *p = in;
	int v[3];
	int count, n, j, k;

	st->hdr = -1;
	st->have_lap = false;

	while (1)
	{
		if (p >= end)
			return false;
		count = *p++;
		if (count == 0)
			return true;
		n = count < 0 ? -count : count;
		if (n < 1 || n > 4096 || p + 3 * n > end)
			return false;
		if (n < 3)
		{
			/* degenerate prim: verbatim passthrough */
			FS_PutInt(st, count);
			for (j = 0; j < 3 * n; j++)
				FS_PutInt(st, *p++);
			continue;
		}
		st->hdr = -1;
		st->have_lap = false;
		if (count < 0)
		{
			*converted = true;
			FS_EmitFan(st, p, n);
			p += 3 * n;
		}
		else
		{
			if (n > FANSTRIP_CHUNK_VERTS)
				*converted = true;
			for (j = 0; j < n; j++)
			{
				for (k = 0; k < 3; k++)
					v[k] = p[3 * j + k];
				FS_PutVert(st, v);
			}
			p += 3 * n;
		}
		FS_EndPrim(st);
	}

	return true;
}

/* Triangle-stream iterator over a glcmd stream (fans and strips).
 * Strip tris apply the GL swap-first-two on odd prim-local k; fans
 * expand as listed. Triples are copied opaquely (endian-agnostic). */
typedef struct
{
	const int *p;
	const int *end;
	int count;
	int n;
	int t;            /* next tri index within prim */
	int a[3];         /* window: previous two triples */
	int b[3];
	qboolean prim_open;
} tri_iter_t;

static qboolean
TI_Next(tri_iter_t *it, int tri[9])
{
	int c[3];
	int n;
	int k;

	for (;;)
	{
		if (!it->prim_open)
		{
			if (it->p >= it->end)
				return false;
			it->count = *it->p++;
			if (it->count == 0)
				return false;
			n = it->count < 0 ? -it->count : it->count;
			if (n < 1 || it->p + 3 * n > it->end)
				return false;
			if (n < 3)
			{
				it->p += 3 * n;
				continue;
			}
			it->n = n;
			it->t = (it->count < 0) ? 1 : 0;
			for (k = 0; k < 3; k++)
				it->a[k] = *it->p++;
			for (k = 0; k < 3; k++)
				it->b[k] = *it->p++;
			it->prim_open = true;
		}

		if (it->count < 0)
		{
			if (it->t > it->n - 2)
			{
				it->prim_open = false;
				continue;
			}
			if (it->p + 3 > it->end)
				return false;
			for (k = 0; k < 3; k++)
				tri[k] = it->a[k];
			for (k = 0; k < 3; k++)
				tri[3 + k] = it->b[k];
			for (k = 0; k < 3; k++)
			{
				tri[6 + k] = *it->p++;
				it->b[k] = tri[6 + k];
			}
			it->t++;
			return true;
		}

		if (it->t > it->n - 3)
		{
			it->prim_open = false;
			continue;
		}
		if (it->p + 3 > it->end)
			return false;
		for (k = 0; k < 3; k++)
			c[k] = *it->p++;
		if (it->t & 1)
		{
			for (k = 0; k < 3; k++)
				tri[k] = it->b[k];
			for (k = 0; k < 3; k++)
				tri[3 + k] = it->a[k];
		}
		else
		{
			for (k = 0; k < 3; k++)
				tri[k] = it->a[k];
			for (k = 0; k < 3; k++)
				tri[3 + k] = it->b[k];
		}
		for (k = 0; k < 3; k++)
			tri[6 + k] = c[k];
		for (k = 0; k < 3; k++)
		{
			it->a[k] = it->b[k];
			it->b[k] = c[k];
		}
		it->t++;
		return true;
	}
}

static qboolean
FS_IsDegen(const int tri[9])
{
	return tri[2] == tri[5] || tri[5] == tri[8] || tri[2] == tri[8];
}

/* Same triangle up to cyclic rotation (same winding, same attributes).
 * A strip tri (r1,r2,c) and its fan source (c,r1,r2) differ only by
 * rotation; a winding flip (odd permutation) never matches a rotation
 * of distinct indices, so this stays a sound proof. */
static qboolean
FS_TriEqRot(const int a[9], const int b[9])
{
	int r, k, q;
	qboolean ok;

	for (r = 0; r < 3; r++)
	{
		ok = true;
		for (k = 0; k < 3; k++)
		{
			int ai = 3 * k;
			int bi = 3 * ((k + r) % 3);

			for (q = 0; q < 3; q++)
			{
				if (a[ai + q] != b[bi + q])
				{
					ok = false;
					break;
				}
			}
			if (!ok)
				break;
		}
		if (ok)
			return true;
	}
	return false;
}

/* Lockstep proof: expand both streams, skip zero-area tris (idx
 * repetition), and require the exact same triple sequence. Also
 * rejects any fan left in the output and any prim over the chunk
 * cap, and requires both terminators exactly at their ends. */
static qboolean
FS_Validate(const int *in, const int *in_end, const int *out, const int *out_end)
{
	tri_iter_t ei, eo;
	const int *sp;
	int te[9], to[9];
	int oc, on, ntri, di;
	qboolean ie, oe;
	qboolean verbose;

	verbose = getenv("FANSTRIP_VERBOSE") != NULL;
	if (verbose)
	{
		Com_Printf("fanstrip: in (%ld ints):", (long)(in_end - in));
		for (di = 0; di < in_end - in; di++)
			Com_Printf(" %d", in[di]);
		Com_Printf("\nfanstrip: out (%ld ints):", (long)(out_end - out));
		for (di = 0; di < out_end - out; di++)
			Com_Printf(" %d", out[di]);
		Com_Printf("\n");
	}

	sp = out;
	while (sp < out_end)
	{
		oc = *sp++;

		if (oc == 0)
			break;
		if (oc < 0 || oc > FANSTRIP_CHUNK_VERTS)
		{
#ifdef FANSTRIP_DEBUG
			Com_Printf("fanstrip: bad out prim %d\n", oc);
#endif
			return false;
		}
		on = oc;
		if (sp + 3 * on > out_end)
		{
#ifdef FANSTRIP_DEBUG
			Com_Printf("fanstrip: out prim overrun\n");
#endif
			return false;
		}
		sp += 3 * on;
	}

	ei.p = in;
	ei.end = in_end;
	ei.prim_open = false;
	eo.p = out;
	eo.end = out_end;
	eo.prim_open = false;
	ntri = 0;

	for (;;)
	{
		do
		{
			ie = TI_Next(&ei, te);
			if (!ie)
				break;
		} while (FS_IsDegen(te));
		do
		{
			oe = TI_Next(&eo, to);
			if (!oe)
				break;
		} while (FS_IsDegen(to));
		if (!ie && !oe)
		{
			/* output must end exactly; input may carry trailing
			 * garbage past its terminator (legacy renderers stop
			 * at the first 0, so it never draws) */
			qboolean ok = eo.p == eo.end && eo.p > out && eo.p[-1] == 0 &&
				ei.p <= ei.end && ei.p > in && ei.p[-1] == 0;
#ifdef FANSTRIP_DEBUG
			if (!ok)
				Com_Printf("fanstrip: end mismatch (in %ld/%ld last %d, out %ld/%ld last %d)\n",
					(long)(ei.p - in), (long)(in_end - in),
					ei.p > in ? ei.p[-1] : -999,
					(long)(eo.p - out), (long)(out_end - out),
					eo.p > out ? eo.p[-1] : -999);
#endif
			return ok;
		}
		if (!ie || !oe)
		{
#ifdef FANSTRIP_DEBUG
			Com_Printf("fanstrip: length mismatch (in %d, out %d)\n",
				ie, oe);
#endif
			return false;
		}
		if (!FS_TriEqRot(te, to))
		{
#ifdef FANSTRIP_DEBUG
			Com_Printf("fanstrip: tri mismatch #%d: exp idx (%d,%d,%d) vs got (%d,%d,%d)\n",
				ntri, te[2], te[5], te[8], to[2], to[5], to[8]);
#endif
			return false;
		}
		ntri++;
	}
}

/* Rewrite hdr's glcmd fans as strips (see header comment). The glcmd
 * stream must live inside [file_start, file_end) (the file image).
 * Returns the extra hunk bytes allocated (0 = kept original / disabled). */
int
Mod_ConvertFanStrips(dmdl_t *hdr, const byte *file_start, const byte *file_end, const char *mod_name)
{
	int *in, *out;
	const int *end;
	fstrip_t st;
	qboolean converted;
	int need;

	if (!r_fanstrip || !r_fanstrip->value)
	{
#ifdef FANSTRIP_DEBUG
		Com_Printf("fanstrip: %s: cvar off\n", mod_name);
#endif
		return 0;
	}
	if (!hdr || !file_start || !file_end || hdr->num_glcmds <= 0 || hdr->num_glcmds > (1 << 20))
	{
#ifdef FANSTRIP_DEBUG
		Com_Printf("fanstrip: %s: bad header\n", mod_name);
#endif
		return 0;
	}

	in = (int *)((byte *)hdr + hdr->ofs_glcmds);
	end = in + hdr->num_glcmds;
	if (in < (const int *)file_start || end > (const int *)file_end)
	{
#ifdef FANSTRIP_DEBUG
		Com_Printf("fanstrip: %s: stream outside file (%ld + %d not in [%ld, %ld))\n",
			mod_name, (long)((const byte *)in - file_start),
			hdr->num_glcmds,
			(long)0, (long)(file_end - file_start));
#endif
		return 0;
	}

	/* pass 1: validate input + count output */
	st.out = NULL;
	st.pos = 0;
	st.hdr = -1;
	st.have_lap = false;
	converted = false;
	if (!FS_Walk(&st, in, end, &converted))
	{
#ifdef FANSTRIP_DEBUG
		Com_Printf("fanstrip: %s: input rejected\n", mod_name);
#endif
		return 0;
	}
	FS_PutInt(&st, 0);
	need = st.pos;
	if (!converted)
	{
#ifdef FANSTRIP_DEBUG
		Com_Printf("fanstrip: %s: nothing convertible\n", mod_name);
#endif
		return 0;
	}

	/* pass 2: emit (input unchanged, cannot fail) */
	out = Hunk_Alloc(need * sizeof(int));
	st.out = out;
	st.pos = 0;
	st.hdr = -1;
	st.have_lap = false;
	converted = false;
	if (!FS_Walk(&st, in, end, &converted))
	{
#ifdef FANSTRIP_DEBUG
		Com_Printf("fanstrip: %s: pass2 walk failed\n", mod_name);
#endif
		return 0;
	}
	FS_PutInt(&st, 0);
	if (st.pos != need)
	{
#ifdef FANSTRIP_DEBUG
		Com_Printf("fanstrip: %s: pass1/2 size drift %d != %d\n",
			mod_name, st.pos, need);
#endif
		return 0;
	}

	/* pass 3: lockstep proof, else keep the legacy stream */
	if (!FS_Validate(in, end, out, out + need))
	{
		Com_Printf("%s: %s: fan->strip validation failed, keeping legacy glcmds\n",
			__func__, mod_name);
		return 0;
	}

	hdr->ofs_glcmds = (int)((byte *)out - (byte *)hdr);
	hdr->num_glcmds = need;
	Com_DPrintf("%s: %s: fans->strips (%d -> %d ints)\n",
		__func__, mod_name, (int)(end - in), need);
	return need * (int)sizeof(int);
}