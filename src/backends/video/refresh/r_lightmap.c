/*
 * Makroncast - r_lightmap.c
 *
 * Shared lightmap geometry builder (renderer-agnostic).
 *
 * LM_BuildPolygonFromSurface reconstructs the glpoly_t for a BSP surface
 * (world geometry in CPU memory) used by BOTH renderers: the GL build
 * uploads the lightmap data to texture atlas, the native-PVR build reads
 * surf->samples directly for per-vertex lighting. This function has no GL
 * calls; it only fills shared structures. The GL-only atlas/upload code
 * stays in gl/gl_lightmap.c.
 */

#include "r_shared.h"
#include "../../../common/header/files.h"
#include "../../../common/header/memory.h"

/* GL lightmap atlas block size (kept local: only used to fill the glpoly
 * lightmap texcoords, shared structure in r_shared.h). */
#define BLOCK_WIDTH  128
#define BLOCK_HEIGHT 128

/* Max ring size the fan-origin search handles (stack-bounded, load-time).
 * Larger polys keep the legacy baked order (same as before this change). */
#define LM_FANROTATE_MAX 64

/* Ear-clip accounting: byte size of one 3-vert triangle poly. */
#define LM_TRISIZE GLPolyArenaSize(3)

/* Proper segment crossing (touching at endpoints does not count).
 * Float-only: this runs on SH-4 at map load. */
static int
LM_SegCross(float px1, float py1, float px2, float py2,
	float qx1, float qy1, float qx2, float qy2)
{
	float d, t, u;

	d = (px2 - px1) * (qy2 - qy1) - (py2 - py1) * (qx2 - qx1);

	if ((d > -1e-9f) && (d < 1e-9f))
	{
		return 0;
	}

	t = ((qx1 - px1) * (qy2 - qy1) - (qy1 - py1) * (qx2 - qx1)) / d;
	u = ((qx1 - px1) * (py2 - py1) - (qy1 - py1) * (px2 - px1)) / d;

	return (t > 1e-9f) && (t < 1.0f - 1e-9f) &&
		(u > 1e-9f) && (u < 1.0f - 1e-9f);
}

/* Boundary test: point on (or epsilon-touching) any ring edge. Split
 * from LM_PointInside so the ear tip gate can demand strict interior
 * (a centroid on the boundary must be rejected). */
static int
LM_PointOnEdge(float x, float y, const float *qx, const float *qy, int n)
{
	int j;
	float x1, y1, x2, y2, ex, ey, dx, lx, hx, ly, hy;

	for (j = 0; j < n; j++)
	{
		x1 = qx[j];
		y1 = qy[j];
		x2 = qx[(j + 1) % n];
		y2 = qy[(j + 1) % n];
		ex = x2 - x1;
		ey = y2 - y1;
		dx = ex * (y - y1) - ey * (x - x1);

		if ((dx <= -1e-6f) || (dx >= 1e-6f))
		{
			continue;
		}

		lx = (x1 < x2) ? x1 : x2;
		hx = (x1 > x2) ? x1 : x2;
		ly = (y1 < y2) ? y1 : y2;
		hy = (y1 > y2) ? y1 : y2;

		if ((x >= lx - 1e-6f) && (x <= hx + 1e-6f) &&
			(y >= ly - 1e-6f) && (y <= hy + 1e-6f))
		{
			return 1;
		}
	}

	return 0;
}

/* Ray-cast point-in-ring, boundary counts as inside (same rule as the
 * baker gate cook/fuse.py _inside, so fused-ring verdicts agree). */
static int
LM_PointInside(float x, float y, const float *qx, const float *qy, int n)
{
	int j, inside;
	float x1, y1, x2, y2;

	inside = 0;

	for (j = 0; j < n; j++)
	{
		x1 = qx[j];
		y1 = qy[j];
		x2 = qx[(j + 1) % n];
		y2 = qy[(j + 1) % n];

		if (((y1 > y) != (y2 > y)) &&
			(x < (x2 - x1) * (y - y1) / (y2 - y1) + x1))
		{
			inside = !inside;
		}
	}

	if (inside)
	{
		return 1;
	}

	return LM_PointOnEdge(x, y, qx, qy, n);
}

/* Diagonal containment on an explicit ring: midpoint of (p0,p1) inside
 * (catches diagonals spanning an empty bay, which no vert blocks) and no
 * proper crossing with the ring boundary. Edges touching either endpoint
 * (skipA/skipB) are ignored: sharing a vert is not a crossing. Used by
 * both the fan-origin gate (baked ring) and the ear search (alive
 * polygon, compacted by the caller). */
static int
LM_DiagStaysInside(float p0x, float p0y, float p1x, float p1y,
	const float *qx, const float *qy, int n, int skipA, int skipB)
{
	int e, f, bad;
	float mx, my;

	mx = (p0x + p1x) * 0.5f;
	my = (p0y + p1y) * 0.5f;

	bad = !LM_PointInside(mx, my, qx, qy, n);

	for (e = 0; e < n && !bad; e++)
	{
		f = (e + 1) % n;

		if ((e == skipA) || (e == skipB) ||
			(f == skipA) || (f == skipB))
		{
			continue;
		}

		if (LM_SegCross(p0x, p0y, p1x, p1y,
				qx[e], qy[e], qx[f], qy[f]))
		{
			bad = 1;
		}
	}

	return !bad;
}

static int
LM_FanValidAt(const float *qx, const float *qy, int n, int off)
{
	int j, oj, o0;

	o0 = off % n;

	for (j = 2; j < n - 1; j++)
	{
		oj = (off + j) % n;

		if (!LM_DiagStaysInside(qx[o0], qy[o0], qx[oj], qy[oj],
				qx, qy, n, o0, oj))
		{
			return 0;
		}
	}

	return 1;
}

/* Coverage check shared by the fan gate and the ear post-hoc: the sum of
 * |tri areas| must match the ring area. Same shoelace expression order as
 * the inline code it replaces, so verdicts are bit-identical. Relative
 * epsilon keeps sub-pixel slivers (which rasterize identically either
 * way) on the cheap single-fan path. Double accumulators: map coords are
 * integers (exact in float32), and double sums stay bit-close to exact,
 * so float rounding never masquerades as a ghost (or hides one). Safe on
 * SH-4: load-time code, no FTRV interleaved (same as the existing sin/cos
 * warp-table init). */
static int
LM_CoversRing(const float *qx, const float *qy, int n,
	const int tris[][3], int nt)
{
	double poly, fan, t, diff;
	int i, a, b, c;

	poly = 0.0;

	for (i = 0; i < n; i++)
	{
		int u = (i + 1) % n;
		poly += (double)qx[i] * (double)qy[u] -
			(double)qx[u] * (double)qy[i];
	}

	if (poly < 0.0)
	{
		poly = -poly;
	}

	poly *= 0.5;

	if (poly <= 0.0)
	{
		return 0;
	}

	fan = 0.0;

	for (i = 0; i < nt; i++)
	{
		a = tris[i][0];
		b = tris[i][1];
		c = tris[i][2];
		t = (double)qx[a] * (double)qy[b] - (double)qx[b] * (double)qy[a] +
			(double)qx[b] * (double)qy[c] - (double)qx[c] * (double)qy[b] +
			(double)qx[c] * (double)qy[a] - (double)qx[a] * (double)qy[c];

		if (t < 0.0)
		{
			t = -t;
		}

		fan += t;
	}

	fan *= 0.5;
	diff = fan - poly;

	if (diff < 0.0)
	{
		diff = -diff;
	}

	return diff <= poly * 1e-3;
}

/* Fan coverage check (catches what the midpoint/segment gate misses when
 * a diagonal grazes a reflex vertex): the implicit fan (off,i,i+1) is
 * materialized once and checked by the shared LM_CoversRing. */
static int
LM_FanCovers(const float *qx, const float *qy, int n, int off)
{
	int fantris[LM_FANROTATE_MAX][3];
	int i;

	for (i = 0; i < n - 2; i++)
	{
		fantris[i][0] = off % n;
		fantris[i][1] = (off + i + 1) % n;
		fantris[i][2] = (off + i + 2) % n;
	}

	return LM_CoversRing(qx, qy, n, fantris, n - 2);
}

/* Usable fan origin: midpoint gate (baker parity) AND coverage gate
 * (grazing diagonals the midpoint test swallows). */
static int
LM_FanUsable(const float *qx, const float *qy, int n, int off)
{
	return LM_FanValidAt(qx, qy, n, off) &&
		LM_FanCovers(qx, qy, n, off);
}

/* Drop strictly-colinear middle verts (comb rails, e.g. face 621's x=128
 * runs): they contribute no area, and their presence stalls the ear search
 * (no strictly-convex tip along a rail). Removal preserves the ring
 * geometry exactly (the edge stays the same segment), so the later
 * triangulation tiles the original ring too; lightmap UVs along the rail
 * stay linear either way. Only continuing-straight runs (dot > 0) are
 * dropped: 180-degree spike backtracks stay for the duplicate/legacy
 * path. Double math: load-time only, no FTRV interleaved. */
static void
LM_DropColinear(const float *qx, const float *qy, int n, int *alive,
	int *premaining)
{
	int changed, i, p, q, r;
	double dx1, dy1, dx2, dy2, cr, dot, scale, tol;

	changed = 1;

	while (changed && (*premaining > 3))
	{
		changed = 0;

		for (i = 0; i < n; i++)
		{
			if (!alive[i])
			{
				continue;
			}

			p = i;

			do
			{
				p = (p + n - 1) % n;
			} while (!alive[p]);

			q = i;

			r = i;

			do
			{
				r = (r + 1) % n;
			} while (!alive[r]);

			if ((p == q) || (q == r) || (p == r))
			{
				continue;
			}

			dx1 = (double)qx[q] - (double)qx[p];
			dy1 = (double)qy[q] - (double)qy[p];
			dx2 = (double)qx[r] - (double)qx[q];
			dy2 = (double)qy[r] - (double)qy[q];

			cr = dx1 * dy2 - dy1 * dx2;
			scale = dx1 * dx1 + dy1 * dy1 + dx2 * dx2 + dy2 * dy2 + 1.0;
			tol = 1e-9 * scale;

			if ((cr > -tol) && (cr < tol))
			{
				dot = dx1 * dx2 + dy1 * dy2;

				if (dot > 0.0)
				{
					alive[q] = 0;
					(*premaining)--;
					changed = 1;
				}
			}
		}
	}
}

/* Ear-tip emptiness test: no other alive vert strictly inside (p,q,r).
 * On-edge points (T-junction splits, float noise) never block, so comb
 * polygons always make progress. Returns 1 when the ear is blocked. */
static int
LM_EarIsEmpty(const float *qx, const float *qy, int n, const int *alive,
	int p, int q, int r)
{
	int k, blocked;
	float ax, ay, bx, by, cx, cy;
	float d1, d2, d3, m, big;

	ax = qx[p]; ay = qy[p];
	bx = qx[q]; by = qy[q];
	cx = qx[r]; cy = qy[r];
	blocked = 0;

	for (k = 0; k < n && !blocked; k++)
	{
		if (!alive[k] || (k == p) || (k == q) || (k == r))
		{
			continue;
		}

		d1 = (qx[k] - ax) * (by - ay) - (qy[k] - ay) * (bx - ax);
		d2 = (qx[k] - bx) * (cy - by) - (qy[k] - by) * (cx - bx);
		d3 = (qx[k] - cx) * (ay - cy) - (qy[k] - cy) * (ax - cx);

		m = (d1 < 0.0f) ? -d1 : d1;

		if (((d2 < 0.0f) ? -d2 : d2) < m)
		{
			m = (d2 < 0.0f) ? -d2 : d2;
		}

		if (((d3 < 0.0f) ? -d3 : d3) < m)
		{
			m = (d3 < 0.0f) ? -d3 : d3;
		}

		big = (d1 < 0.0f) ? -d1 : d1;

		if (((d2 < 0.0f) ? -d2 : d2) > big)
		{
			big = (d2 < 0.0f) ? -d2 : d2;
		}

		if (((d3 < 0.0f) ? -d3 : d3) > big)
		{
			big = (d3 < 0.0f) ? -d3 : d3;
		}

		/* same strict sign on all 3 edges, past a
		 * relative epsilon (on-edge never blocks) */
		if ((((d1 > 0.0f) && (d2 > 0.0f) && (d3 > 0.0f)) ||
			((d1 < 0.0f) && (d2 < 0.0f) && (d3 < 0.0f))) &&
			(m > 1e-4f * (big > 0.0f ? big : 1.0f)))
		{
			blocked = 1;
		}
	}

	return blocked;
}

/* Diagonal containment: the new diagonal (p,r) must stay inside the
 * current (alive) polygon, walked in order (not the baked order), via
 * the shared LM_DiagStaysInside gate. The idx[] translation is gone:
 * compacting only drops dead verts, so the alive boundary edge touches
 * p/r exactly at the compacted endpoints. Returns 1 when usable. */
static int
LM_EarDiagOK(const float *qx, const float *qy, int n, const int *alive,
	int p, int r)
{
	int e, m2, cp, cr;
	float cx2[LM_FANROTATE_MAX], cy2[LM_FANROTATE_MAX];

	m2 = 0;
	cp = -1;
	cr = -1;

	for (e = 0; e < n; e++)
	{
		if (alive[e])
		{
			if (e == p)
			{
				cp = m2;
			}

			if (e == r)
			{
				cr = m2;
			}

			cx2[m2] = qx[e];
			cy2[m2] = qy[e];
			m2++;
		}
	}

	if ((cp < 0) || (cr < 0))
	{
		return 0;
	}

	return LM_DiagStaysInside(qx[p], qy[p], qx[r], qy[r],
		cx2, cy2, m2, cp, cr);
}

/* Full ear-tip verdict: flat rail tips (zero-area, tiling-preserving)
 * clip unconditionally; anything else needs a strictly-inside centroid
 * (a centroid on the boundary is rejected even when the diagonal only
 * touches), an empty triangle, and a contained diagonal.
 * Returns 1 when the ear is safe to clip. */
static int
LM_EarTipOK(const float *qx, const float *qy, int n, const int *alive,
	int p, int q, int r)
{
	int e, m2;
	float cx2[LM_FANROTATE_MAX], cy2[LM_FANROTATE_MAX];
	float mx, my;
	double ax, ay, bx, by, cx, cy, tarea, tscale;

	ax = (double)qx[p]; ay = (double)qy[p];
	bx = (double)qx[q]; by = (double)qy[q];
	cx = (double)qx[r]; cy = (double)qy[r];
	tarea = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
	tscale = (bx - ax) * (bx - ax) + (by - ay) * (by - ay) +
		(cx - ax) * (cx - ax) + (cy - ay) * (cy - ay) + 1.0;

	if ((tarea <= 1e-9 * tscale) && (tarea >= -1e-9 * tscale))
	{
		return 1; /* flat or sliver: removes nothing visible */
	}

	m2 = 0;

	for (e = 0; e < n; e++)
	{
		if (alive[e])
		{
			cx2[m2] = qx[e];
			cy2[m2] = qy[e];
			m2++;
		}
	}

	mx = (qx[p] + qx[q] + qx[r]) / 3.0f;
	my = (qy[p] + qy[q] + qy[r]) / 3.0f;

	if (!LM_PointInside(mx, my, cx2, cy2, m2) ||
		LM_PointOnEdge(mx, my, cx2, cy2, m2))
	{
		return 0;
	}

	if (LM_EarIsEmpty(qx, qy, n, alive, p, q, r))
	{
		return 0;
	}

	return LM_EarDiagOK(qx, qy, n, alive, p, r);
}

/* Post-hoc verification: the emitted set must tile the ring exactly
 * (shared coverage check + no proper tri/ring-edge crossings). Anything
 * uncertain keeps the legacy fan instead of risking a wrong
 * triangulation. Returns 1 when exact. */
static int
LM_EarVerify(const float *qx, const float *qy, int n,
	const int tris[][3], int nt)
{
	double ax, ay, bx, by, cx, cy;
	float p0x, p0y, p1x, p1y;
	int t, e, k, k2;

	if (!LM_CoversRing(qx, qy, n, tris, nt))
	{
		return 0;
	}

	for (t = 0; t < nt; t++)
	{
		ax = qx[tris[t][0]]; ay = qy[tris[t][0]];
		bx = qx[tris[t][1]]; by = qy[tris[t][1]];
		cx = qx[tris[t][2]]; cy = qy[tris[t][2]];

		/* every tri edge must touch the ring exactly at shared
		 * verts: no proper crossing with any ring edge. */
		for (e = 0; e < 3; e++)
		{
			if (e == 0)
			{
				p0x = (float)ax; p0y = (float)ay;
				p1x = (float)bx; p1y = (float)by;
			}
			else if (e == 1)
			{
				p0x = (float)bx; p0y = (float)by;
				p1x = (float)cx; p1y = (float)cy;
			}
			else
			{
				p0x = (float)cx; p0y = (float)cy;
				p1x = (float)ax; p1y = (float)ay;
			}

			for (k = 0; k < n; k++)
			{
				k2 = (k + 1) % n;

				if ((k == tris[t][0]) || (k == tris[t][1]) ||
					(k == tris[t][2]) ||
					(k2 == tris[t][0]) || (k2 == tris[t][1]) ||
					(k2 == tris[t][2]))
				{
					continue;
				}

				if (LM_SegCross(p0x, p0y, p1x, p1y,
						qx[k], qy[k], qx[k2], qy[k2]))
				{
					return 0;
				}
			}
		}
	}

	return 1;
}

/* Ear-clipping triangulation for rings with no usable fan origin
 * (2534/5101-class concave vanilla faces). Emits (n - 2) triangles as
 * ring-ordinal triples; returns the triangle count, 0 when the ring is
 * degenerate (keep the legacy fan instead). Float-only, SH-4 safe
 * (no sqrt/divide-by-variable in the hot test; load-time only anyway). */
static int
LM_EarClip(const float *qx, const float *qy, int n, int tris[][3])
{
	int alive[LM_FANROTATE_MAX];
	int remaining, i, nt, fk, fv;
	float area2;

	if ((n < 3) || (n > LM_FANROTATE_MAX))
	{
		return 0;
	}

	/* duplicate verts (QBSP spike tails) defeat ear clipping; the
	 * legacy fan draws them as harmless degenerate tris (same as GL). */
	for (i = 0; i < n; i++)
	{
		int k;

		alive[i] = 1;

		for (k = i + 1; k < n; k++)
		{
			if ((qx[i] == qx[k]) && (qy[i] == qy[k]))
			{
				return 0;
			}
		}
	}

	area2 = 0.0f;

	for (i = 0; i < n; i++)
	{
		int j = (i + 1) % n;
		area2 += qx[i] * qy[j] - qx[j] * qy[i];
	}

	if ((area2 > -1e-6f) && (area2 < 1e-6f))
	{
		return 0;
	}

	nt = 0;
	remaining = n;

	/* comb rails first: dropping colinear middles can only shrink the
	 * search, never change the tiled area (see LM_DropColinear). */
	LM_DropColinear(qx, qy, n, alive, &remaining);

	/* Every pass either clips one ear (progress) or gives up and keeps
	 * the legacy fan: termination is structural, no watchdog needed. */
	while (remaining > 3)
	{
		int ear, a, b, c;
		double dcr, ddx1, ddy1, ddx2, ddy2, dscale, dtol;

		ear = -1;

		for (i = 0; i < n; i++)
		{
			int p, q, r;

			if (!alive[i])
			{
				continue;
			}

			/* neighbours (q = tip) */
			p = i;
			do
			{
				p = (p + n - 1) % n;
			} while (!alive[p]);

			q = i;

			r = i;
			do
			{
				r = (r + 1) % n;
			} while (!alive[r]);

			/* corner shape in double precision (same tolerance as
			 * LM_DropColinear): clearly-turning reflex corners
			 * stay out; convex corners clip; (near-)colinear
			 * middles clip to a harmless zero-area tri. The
			 * latter unstalls rails that only emerge mid-clip
			 * (oblique when baked, colinear when alive): the
			 * flat tri cannot change the tiled area, and the
			 * empty/diagonal/post-hoc gates still vet the cut. */
			ddx1 = (double)qx[q] - (double)qx[p];
			ddy1 = (double)qy[q] - (double)qy[p];
			ddx2 = (double)qx[r] - (double)qx[q];
			ddy2 = (double)qy[r] - (double)qy[q];
			dcr = ddx1 * ddy2 - ddy1 * ddx2;
			dscale = ddx1 * ddx1 + ddy1 * ddy1 +
				ddx2 * ddx2 + ddy2 * ddy2 + 1.0;
			dtol = 1e-9 * dscale;

			if ((dcr > dtol) && (area2 < 0.0f))
			{
				continue; /* reflex left-turn in a CW ring */
			}

			if ((dcr < -dtol) && (area2 > 0.0f))
			{
				continue; /* reflex right-turn in a CCW ring */
			}

			/* full tip verdict (flat bypass + strict centroid +
			 * empty + diagonal: see LM_EarTipOK) */
			if (!LM_EarTipOK(qx, qy, n, alive, p, q, r))
			{
				continue;
			}

			ear = i;
			a = p; b = q; c = r;
			break;
		}

		if (ear < 0)
		{
			return 0;	/* no ear found: keep the legacy fan */
		}

		tris[nt][0] = a;
		tris[nt][1] = b;
		tris[nt][2] = c;
		nt++;
		alive[b] = 0;
		remaining--;
	}

	/* final triangle: the three survivors form one ear */
	fk = 0;

	for (fv = 0; fv < n; fv++)
	{
		if (alive[fv])
		{
			if (fk >= 3)
			{
				return 0; /* unreachable: kept for safety */
			}

			tris[nt][fk] = fv;
			fk++;
		}
	}

	if (fk != 3)
	{
		return 0;
	}

	nt++;

	if (!LM_EarVerify(qx, qy, n, tris, nt))
	{
		return 0;
	}

	return nt;
}

/* Ear-clip accounting: hunk bytes spent on triangulated (non-fan)
 * polys this map load. Reset once per map by both loaders; Com_Error
 * (loud, with the exact shortfall) instead of a silent hunk overrun if
 * some future map ever exceeds the reserved headroom. */
static struct model_s *lm_earmodel;
static int lm_earbytes;

static void LM_PolyArenaReset(void);

void
LM_EarClipReset(void)
{
	lm_earmodel = NULL;
	lm_earbytes = 0;
	LM_PolyArenaReset();
}

/* Per-map polygon arena: one Hunk_Alloc for all non-warp polys, bump-
 * distributed inside with 4-byte alignment instead of the 32-byte
 * alignment of each Hunk_Alloc call. Keeps geometry bit-identical while
 * recovering the per-polygon padding. Warp polys continue to use the
 * per-call Hunk_Alloc path. */
static byte *lm_poly_cur;
static byte *lm_poly_end;

static void
LM_PolyArenaReset(void)
{
	lm_poly_cur = NULL;
	lm_poly_end = NULL;
}

void
LM_PolyArenaBegin(size_t bytes)
{
	byte *p = Hunk_Alloc(bytes);

	lm_poly_cur = p;
	lm_poly_end = p + bytes;
}

static void *
LM_PolyAlloc(size_t bytes)
{
	if (lm_poly_cur)
	{
		uintptr_t cur = (uintptr_t)lm_poly_cur;
		uintptr_t align = (uintptr_t)GLPOLY_ARENA_ALIGN;
		uintptr_t aligned = (cur + align - 1) & ~(align - 1);

		if ((aligned + bytes) <= (uintptr_t)lm_poly_end)
		{
			lm_poly_cur = (byte *)(aligned + bytes);
			return (void *)aligned;
		}
		Com_Printf("LM_PolyAlloc: arena overflow (%u bytes), "
				"falling back to per-poly Hunk_Alloc\n",
				(unsigned)bytes);
		LM_PolyArenaReset();
	}
	return Hunk_Alloc(bytes);
}

/* Texture-mapped UV (normalized) for one vertex. */
static void
LM_TexUV(const float *vec, const mtexinfo_t *ti, float *u, float *v)
{
	*u = DotProduct(vec, ti->vecs[0]) + ti->vecs[0][3];
	*u /= ti->image->width;
	*v = DotProduct(vec, ti->vecs[1]) + ti->vecs[1][3];
	*v /= ti->image->height;
}

/* Fill one polygon vertex: world + lightmap UVs from the shared texinfo.
 * Identical math for the single-fan and ear-clipped paths (one definition
 * so per-vertex UVs can never fork between them). */
static void
LM_CalcPolyVert(float dst[VERTEXSIZE], const float *vec, const mtexinfo_t *ti,
	const short *tmins, int light_s, int light_t)
{
	float s, t;

	LM_TexUV(vec, ti, &s, &t);

	dst[0] = vec[0];
	dst[1] = vec[1];
	dst[2] = vec[2];
	dst[3] = s;
	dst[4] = t;

	s = DotProduct(vec, ti->vecs[0]) + ti->vecs[0][3];
	s -= tmins[0];
	s += light_s * 16;
	s += 8;
	s /= BLOCK_WIDTH * 16; /* fa->texinfo->texture->width; */

	t = DotProduct(vec, ti->vecs[1]) + ti->vecs[1][3];
	t -= tmins[1];
	t += light_t * 16;
	t += 8;
	t /= BLOCK_HEIGHT * 16; /* fa->texinfo->texture->height; */

	dst[5] = s;
	dst[6] = t;
}

void
LM_BuildPolygonFromSurface(model_t *currentmodel, msurface_t *fa)
{
	int i, vi, lnumverts;
	float *vec;
	glpoly_t *poly;
	vec3_t total;
	/* Fan-origin rotation (fused L-rings + concave vanilla faces): the
	 * runtime fan (0,i,i+1) both renderers draw is only a valid tiling
	 * from a fan-valid origin, so rotate the ring to one when the baked
	 * order is not (baker parity, cook/fuse.py _fan_ok_at). Rings with
	 * no usable origin at all (2534/5101-class) are ear-clipped into an
	 * exact triangulation instead. Gated by r_fanrotate (default on);
	 * legacy order + single fan when the gate is off. */
	int rot, drop;
	float qx[LM_FANROTATE_MAX], qy[LM_FANROTATE_MAX];
	float nx, ny, nz, ax, ay, az;
	int eartris[LM_FANROTATE_MAX][3];
	int earcount, usable;
	float tmp_row[VERTEXSIZE];
	float ear_rows[3][VERTEXSIZE];
	float min_u, max_u, min_v, max_v, u, v;

	/* reconstruct the polygon */
	lnumverts = fa->numedges;

	VectorClear(total);

	rot = 0;
	earcount = 0;

	if ((!r_fanrotate || r_fanrotate->value) &&
		(lnumverts >= 3) && (lnumverts <= LM_FANROTATE_MAX) &&
		fa->plane)
	{
		/* project the ring once (dominant axis of the face normal) */
		nx = fa->plane->normal[0];
		ny = fa->plane->normal[1];
		nz = fa->plane->normal[2];
		ax = (nx < 0.0f) ? -nx : nx;
		ay = (ny < 0.0f) ? -ny : ny;
		az = (nz < 0.0f) ? -nz : nz;
		drop = (ax >= ay && ax >= az) ? 0 : ((ay >= az) ? 1 : 2);

		for (i = 0; i < lnumverts; i++)
		{
			vec = currentmodel->vertexes[
				R_SurfaceVertexIndex(currentmodel, fa, i)].position;

			qx[i] = vec[(drop + 1) % 3];
			qy[i] = vec[(drop + 2) % 3];
		}

		usable = LM_FanUsable(qx, qy, lnumverts, 0);

		if (!usable)
		{
			for (rot = 1; rot < lnumverts; rot++)
			{
				if (LM_FanUsable(qx, qy, lnumverts, rot))
				{
					usable = 1;
					break;
				}
			}

			if (!usable)
			{
				rot = 0;
			}
		}

		/* No usable fan origin: exact triangulation instead of the
		 * legacy fan (whose ghost triangles the multiply pass would
		 * draw over pixels with no base texel). Only lit opaque
		 * faces need it (vertex-lit, sky and translucent paths never
		 * sample the lightmap through a fan). */
		if (!usable)
		{
			if (fa->samples &&
				!(fa->flags & SURF_DRAWTURB) &&
				!(fa->texinfo->flags & (SURF_SKY | SURF_TRANS33 |
					SURF_TRANS66 | SURF_WARP)))
			{
				earcount = LM_EarClip(qx, qy, lnumverts, eartris);
			}
		}
	}

	if (earcount > 0)
	{
		/* exact triangulation: one triangle poly per ear, chained for
		 * every consumer (base, blend, glow, Q3 blob, outlines). */
		if (currentmodel != lm_earmodel)
		{
			lm_earmodel = currentmodel;
			lm_earbytes = 0;
		}

		lm_earbytes += earcount * (int)LM_TRISIZE;

		if (lm_earbytes > LM_EARCLIP_SLACK)
		{
			Com_Error(ERR_DROP, "%s: ear-clipped tris need %d bytes, "
				"slack is %d (raise LM_EARCLIP_SLACK)",
				__func__, lm_earbytes, LM_EARCLIP_SLACK);
		}

		for (i = 0; i < earcount; i++)
		{
			int k;

			poly = LM_PolyAlloc((size_t)GLPolySize(3));
			poly->next = fa->polys;
			poly->chain = fa->polys;
			poly->flags = fa->flags;
			fa->polys = poly;
			poly->numverts = 3;

			min_u = min_v = 1.0e30f;
			max_u = max_v = -1.0e30f;
			for (k = 0; k < 3; k++)
			{
				vi = eartris[i][k];
				vec = currentmodel->vertexes[
					R_SurfaceVertexIndex(currentmodel, fa, vi)].position;

				VectorAdd(total, vec, total);
				LM_CalcPolyVert(ear_rows[k], vec, fa->texinfo,
					fa->texturemins, fa->light_s, fa->light_t);
				if (ear_rows[k][3] < min_u)
					min_u = ear_rows[k][3];
				if (ear_rows[k][3] > max_u)
					max_u = ear_rows[k][3];
				if (ear_rows[k][4] < min_v)
					min_v = ear_rows[k][4];
				if (ear_rows[k][4] > max_v)
					max_v = ear_rows[k][4];
			}
			GLPolySetUVBase(poly, min_u, max_u, min_v, max_v);
			for (k = 0; k < 3; k++)
				GLPolyStoreVert(poly, k, ear_rows[k]);
		}

		return;
	}

	/* draw texture */
	poly = LM_PolyAlloc((size_t)GLPolySize(lnumverts));
	poly->next = fa->polys;
	poly->flags = fa->flags;
	fa->polys = poly;
	poly->numverts = lnumverts;

	min_u = min_v = 1.0e30f;
	max_u = max_v = -1.0e30f;
	for (i = 0; i < lnumverts; i++)
	{
		vi = i + rot;
		if (vi >= lnumverts)
			vi -= lnumverts;
		vec = currentmodel->vertexes[
			R_SurfaceVertexIndex(currentmodel, fa, vi)].position;
		LM_TexUV(vec, fa->texinfo, &u, &v);
		if (u < min_u)
			min_u = u;
		if (u > max_u)
			max_u = u;
		if (v < min_v)
			min_v = v;
		if (v > max_v)
			max_v = v;
	}
	GLPolySetUVBase(poly, min_u, max_u, min_v, max_v);

	for (i = 0; i < lnumverts; i++)
	{
		vi = i + rot;

		if (vi >= lnumverts)
		{
			vi -= lnumverts;
		}

		vec = currentmodel->vertexes[
			R_SurfaceVertexIndex(currentmodel, fa, vi)].position;

		VectorAdd(total, vec, total);
		LM_CalcPolyVert(tmp_row, vec, fa->texinfo,
			fa->texturemins, fa->light_s, fa->light_t);
		GLPolyStoreVert(poly, i, tmp_row);
	}
}

/*
 * Deterministic hash of the final polygon geometry.
 *
 * Hashes, in surface order, every poly's numverts/flags and the raw float
 * bits of every vertex component (no pointers, no padding). Used as a
 * bit-exact non-regression oracle while changing polygon storage/loading:
 * arena allocation, direct vertex indices and the high allocator must not
 * alter it. In DEBUG builds MCBSP logs it after the world is loaded.
 */
uint32_t R_PolyHash(const model_t *mod)
{
	uint32_t h = 2166136261u;
	int si, vi, k;

	if (!mod)
	{
		return h;
	}

	for (si = 0; si < mod->numsurfaces; si++)
	{
		const msurface_t *fa = &mod->surfaces[si];
		const glpoly_t *poly;

		for (poly = fa->polys; poly; poly = poly->next)
		{
			uint32_t nv = (uint32_t)poly->numverts;
			uint32_t fl = (uint32_t)poly->flags;

			for (k = 0; k < (int)sizeof(uint32_t); k++)
			{
				h ^= (uint8_t)(nv >> (8 * k));
				h *= 16777619u;
				h ^= (uint8_t)(fl >> (8 * k));
				h *= 16777619u;
			}

			for (vi = 0; vi < poly->numverts; vi++)
			{
				float v[VERTEXSIZE];

				GLPolyDecodeVert(poly, vi, v);
				for (k = 0; k < VERTEXSIZE; k++)
				{
					uint32_t bits;

					memcpy(&bits, &v[k], sizeof(bits));
					for (int b = 0; b < (int)sizeof(uint32_t); b++)
					{
						h ^= (uint8_t)(bits >> (8 * b));
						h *= 16777619u;
					}
				}
			}
		}
	}

	return h;
}