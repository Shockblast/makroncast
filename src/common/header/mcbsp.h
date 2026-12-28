/*
 * Makroncast - mcbsp.h
 *
 * MCB1 (.mcbsp) pre-parsed map container - shared format definitions.
 *
 * Baked offline by stuff/dreamcast/tools/python/cook/mcbsp.py. Sections
 * 1-12 hold collision data (consumed by collision.c), sections 13-25
 * hold renderer data (consumed by backends/video/gl/gl_mcbsp.c). Every
 * pointer is stored as a u32 index; runtime scratch fields are omitted
 * and come back zero-filled from Hunk_Alloc().
 */

#ifndef SRC_COMMON_HEADER_MCBSP_H_
#define SRC_COMMON_HEADER_MCBSP_H_

#include "shared.h"

#define MCB1_MAKE_ID(a, b, c, d)										\
	((uint32_t)(a) | ((uint32_t)(b) << 8) |								\
	 ((uint32_t)(c) << 16) | ((uint32_t)(d) << 24))
#define MCB1_MAGIC          MCB1_MAKE_ID('M', 'C', 'B', '1')
#define MCB1_VERSION        3
#define MCB1_HEADER_SIZE    32
#define MCB1_DIR_ENTRY_SIZE 12

/* Container flags */
#define MCB_FLAG_HAS_COLLISION (1 << 0)
#define MCB_FLAG_HAS_RENDER    (1 << 1)
#define MCB_FLAG_LIGHT565      (1 << 3) /* SEC_LIGHTDATA packed RGB565 LE */

/* Section ids */
#define MCB_SEC_CMODEL      1
#define MCB_SEC_CMAPSURFACE 2
#define MCB_SEC_CLEAFBRUSH  3
#define MCB_SEC_CBRUSHSIDE  4
#define MCB_SEC_CBRUSH      5
#define MCB_SEC_CLEAF       6
#define MCB_SEC_CPLANE      7
#define MCB_SEC_CNODE       8
#define MCB_SEC_CAREA       9
#define MCB_SEC_CAREAPORTAL 10
#define MCB_SEC_VIS         11
#define MCB_SEC_ENTSTRING   12

/* Renderer section ids */
#define MCB_SEC_RVERTEX     13
#define MCB_SEC_REDGE       14 /* obsolete since v3 (direct ring indexes) */
#define MCB_SEC_RSURFEDGE   15 /* v3+: uint16_t vertex index per ring entry */
#define MCB_SEC_RPLANE      16
#define MCB_SEC_RTEXINFO    17
#define MCB_SEC_RTEXNAME    18
#define MCB_SEC_RFACE       19
#define MCB_SEC_RMARKSURF   20
#define MCB_SEC_RVIS        21
#define MCB_SEC_RLEAF       22
#define MCB_SEC_RNODE       23
#define MCB_SEC_RSUBMODEL   24
#define MCB_SEC_LIGHTDATA   25

typedef struct
{
	uint32_t magic;
	uint32_t version;
	uint32_t flags;
	uint32_t bsp_size;
	uint32_t bsp_crc32;
	uint32_t num_sections;
	uint32_t block_checksum; /* Com_BlockChecksum() of the source .bsp */
	uint32_t reserved;
} mcb_header_t;

/* --- Baked renderer section layouts ----------------------------------- */

/* MCB_SEC_RSURFEDGE v3+: uint16_t vertex index per face ring entry.
   MCB_SEC_REDGE is obsolete (baker v3 no longer emits it). */

/* MCB_SEC_RPLANE: mirrors cplane_t {vec3 normal; float dist;
   byte type; byte signbits; byte pad[2]} */
typedef struct
{
	float normal[3];
	float dist;
	byte type;
	byte signbits;
	byte pad[2];
} mcb_plane_t;

/* MCB_SEC_RTEXINFO: vecs + flags + pre-walked numframes + next index
   (-1 when the chain ends) */
typedef struct
{
	float vecs[2][4];
	int32_t flags;
	int32_t numframes;
	int32_t next_idx;
} mcb_rtexinfo_t;

#define MCB_TEXNAME_SIZE 32

/* MCB_SEC_RFACE */
typedef struct
{
	int32_t firstedge;
	uint16_t numedges;
	int16_t flags;      /* render flags (SURF_PLANEBACK | SURF_DRAWTURB) */
	uint32_t plane_idx;
	int32_t texinfo_idx;
	int16_t texturemins[2];
	int16_t extents[2];
	uint8_t styles[4];
	int32_t lightofs;
} mcb_rface_t;

/* MCB_SEC_RLEAF: minmaxs are float (pre-expanded by the baker) */
typedef struct
{
	float minmaxs[6];
	int32_t contents;
	int32_t cluster;
	int32_t area;
	uint32_t firstmarksurface_idx;
	uint32_t nummarksurfaces;
} mcb_rleaf_t;

/* MCB_SEC_RNODE: children keep the engine encoding
   (>= 0 node index, < 0 leaf as -(1 + leaf)) */
typedef struct
{
	float minmaxs[6];
	int32_t contents;
	uint32_t plane_idx;
	int32_t children[2];
	uint16_t firstsurface;
	uint16_t numsurfaces;
} mcb_rnode_t;

/* MCB_SEC_RSUBMODEL: mins/maxs pre-spread by one pixel, radius
   pre-computed with float32-exact arithmetic */
typedef struct
{
	float mins[3], maxs[3], origin[3];
	float radius;
	int32_t firstnode;
	int32_t firstmodelsurface;
	int32_t nummodelsurfaces;
} mcb_rsubmodel_t;

/* Compile-time layout guards: the converters index these structs
   field-by-field, but a silent size drift would corrupt everything. */
typedef char mcb_sz_check_1[(sizeof(mcb_header_t) == 32) ? 1 : -1];
typedef char mcb_sz_check_2[(sizeof(uint16_t) == 2) ? 1 : -1];
typedef char mcb_sz_check_3[(sizeof(mcb_plane_t) == 20) ? 1 : -1];
typedef char mcb_sz_check_4[(sizeof(mcb_rtexinfo_t) == 44) ? 1 : -1];
typedef char mcb_sz_check_5[(sizeof(mcb_rface_t) == 32) ? 1 : -1];
typedef char mcb_sz_check_6[(sizeof(mcb_rleaf_t) == 44) ? 1 : -1];
typedef char mcb_sz_check_7[(sizeof(mcb_rnode_t) == 44) ? 1 : -1];
typedef char mcb_sz_check_8[(sizeof(mcb_rsubmodel_t) == 52) ? 1 : -1];

#endif /* SRC_COMMON_HEADER_MCBSP_H_ */
