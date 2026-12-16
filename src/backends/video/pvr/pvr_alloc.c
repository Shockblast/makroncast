/*
 * Makroncast - pvr_alloc.c
 *
 * VRAM texture pool for the PVR renderer. F0: thin wrapper over KOS
 * pvr_mem_malloc/pvr_mem_free with a light tracking list for stats. The
 * page-aware bitmask sub-allocator of QuakeSpasm-DC (2KB blocks) is a later
 * refinement. Entries are capped at PVR_ALLOC_MAX live allocations; past
 * that, allocations fail cleanly (NULL) rather than going untracked.
 * OOM returns NULL; callers fall back to color-only headers instead of crashing.
 */

#include "pvr_local.h"

#ifdef PLATFORM_DC
#ifdef RENDERER_PVR

#define PVR_ALLOC_MAX 4096

typedef struct {
	void *ptr;
	size_t size;
} pvr_alloc_ent_t;

static pvr_alloc_ent_t pvr_alloc_table[PVR_ALLOC_MAX];
static int pvr_alloc_count;
static int pvr_alloc_peak;	/* high-water of pvr_alloc_count since Init (cap sizing) */
static size_t pvr_alloc_used;
static qboolean pvr_alloc_inited;

void PVR_TexAlloc_Init(void)
{
	pvr_alloc_count = 0;
	pvr_alloc_peak = 0;
	pvr_alloc_used = 0;
	pvr_alloc_inited = true;
}

void PVR_TexAlloc_Shutdown(void)
{
	int i;
	for (i = 0; i < pvr_alloc_count; i++) {
		if (pvr_alloc_table[i].ptr)
			pvr_mem_free(pvr_alloc_table[i].ptr);
	}
	pvr_alloc_count = 0;
	pvr_alloc_used = 0;
	pvr_alloc_inited = false;
}

void *PVR_VramAlloc(unsigned bytes)
{
	void *ptr;
	int i;

	if (!pvr_alloc_inited)
		return NULL;

	/* pvr_txr_load aligns its copy to 4 (__align_up(count,4)); allocating
	 * 32-byte aligned (and size-rounded) blocks guarantees the load never
	 * overruns into the next block and corrupts the KOS heap. */
	bytes = PVR_VRAM_ROUND(bytes);

	ptr = pvr_mem_malloc(bytes);
	if (!ptr) {
		Com_Printf("PVR_VramAlloc FAIL %u bytes (avail=%zu tracked=%zu)\n",
			   bytes, pvr_mem_available(), pvr_alloc_used);
#ifdef PLATFORM_DC
		Com_RequestLogFlush();
#endif
		return NULL;
	}

	for (i = 0; i < pvr_alloc_count; i++) {
		if (!pvr_alloc_table[i].ptr)
			break;
	}
	if (i < pvr_alloc_count) {
		/* Reuse a freed hole in place: count is a high-water mark,
		 * it only grows on append. Bumping it here used to inflate
		 * the table by one slot per reuse; after a few map loads
		 * the table hit PVR_ALLOC_MAX and every later alloc took
		 * the untracked path below -- whose ptr PVR_VramFree then
		 * refuses to pvr_mem_free (double-free guard). From that
		 * point nothing was ever freed: tracked bytes froze near
		 * the heap size and the next map OOMed (longrun VRAM leak). */
		pvr_alloc_table[i].ptr = ptr;
		pvr_alloc_table[i].size = bytes;
		pvr_alloc_used += bytes;
		return ptr;
	}
	if (pvr_alloc_count >= PVR_ALLOC_MAX) {
		/* Table full (4096 live allocations, no holes): fail clean
		 * instead of returning an untracked ptr that PVR_VramFree
		 * would refuse to free forever (permanent VRAM leak).
		 * Callers treat NULL as OOM and fall back gracefully. */
		pvr_mem_free(ptr);
		return NULL;
	}
	pvr_alloc_table[pvr_alloc_count].ptr = ptr;
	pvr_alloc_table[pvr_alloc_count].size = bytes;
	pvr_alloc_count++;
	if (pvr_alloc_count > pvr_alloc_peak)
		pvr_alloc_peak = pvr_alloc_count;
	pvr_alloc_used += bytes;
	return ptr;
}

void PVR_VramFree(void *ptr)
{
	int i;

	if (!ptr)
		return;

	for (i = 0; i < pvr_alloc_count; i++) {
		if (pvr_alloc_table[i].ptr == ptr) {
			pvr_alloc_used -= pvr_alloc_table[i].size;
			pvr_mem_free(ptr);
			pvr_alloc_table[i].ptr = NULL;
			pvr_alloc_table[i].size = 0;
			return;
		}
	}
	/* Untracked pointer: DO NOT pvr_mem_free it -- it was either already
	 * freed (double-free would corrupt the heap) or never allocated here. */
	Com_DPrintf("PVR_VramFree: untracked ptr %p\n", ptr);
}

size_t PVR_VramFreeBytes(void)
{
	return pvr_mem_available();
}

size_t PVR_VramTrackedBytes(void)
{
	/* Ground truth: exact bytes currently handed out (32B-rounded),
	 * for cross-checking the estimator displays (imagelist/UI). */
	return pvr_alloc_used;
}

int PVR_VramAllocCount(void)
{
	/* Table slots in use; monotonic high-water incl. freed holes. */
	return pvr_alloc_count;
}

int PVR_VramAllocPeak(void)
{
	return pvr_alloc_peak;
}

#endif /* RENDERER_PVR */
#endif /* PLATFORM_DC */