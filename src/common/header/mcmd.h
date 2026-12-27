/*
 * Makroncast - mcmd.h
 *
 * MCMD (.mcmd2) compressed MD2 container - shared format definitions.
 *
 * Baked offline by stuff/tools/python/cook/mcmd2.py (vendored from the
 * mcmd2lab reference encoder; spec lives in mcmd2lab/SPEC.md). Frames
 * are grouped by animation name; group heads are absolute, the rest are
 * sequential DPCM deltas with variable-length codes, decoded by
 * backends/video/models/mcmd2.c and expanded to a classic MD2 image.
 *
 * v1: per-frame scale/translate grid (lossless).
 * v2 ("Q" profile): one unified grid per group (lossy, world error
 * capped by `verify --maxerr` at cook time).
 * v3: aligned/word-swapped record layout (+ flags word, optionally Q grid)
 * so SH-4 can read 16 MSB-first stream bits per aligned `mov.w` (no
 * unaligned byte assembly or scratch copy). See mcmd2lab/SPEC.md.
 */

#ifndef SRC_COMMON_HEADER_MCMD_H_
#define SRC_COMMON_HEADER_MCMD_H_

#include "shared.h"

#define MCMD_MAGIC		(('D' << 24) + ('M' << 16) + ('C' << 8) + 'M')
#define MCMD_VERSION_1		1
#define MCMD_VERSION_2		2
#define MCMD_VERSION_3		3

#define MCMD_HEADER_SIZE	68
#define MCMD_V3_FLAGS_OFFSET	68
#define MCMD_V3_HEADER_SIZE	72
#define MCMD_V3_FLAG_QGRID	1u	/* group grid (v2/Q semantics) */
#define MCMD_GROUP_SIZE_V1	24
#define MCMD_GROUP_SIZE_V2	48
#define MCMD_MAXSKINNAME	64

/* Mirror the MD2 caps (files.h) so the decoder TU stays self-contained. */
#define MCMD_MAX_VERTS		2048
#define MCMD_MAX_FRAMES		512

#endif
