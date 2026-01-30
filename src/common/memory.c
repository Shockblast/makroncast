/*
 * Unified Memory Architecture (UMA) for Makroncast
 * Integration with libfastmem for SH-4 optimization.
 */

#define MEMORY_IMPLEMENTATION

#include <stdio.h>
#include <string.h>
#include <malloc.h>
#include <dc/sq.h>

/* Import external libfastmem prototypes manually to strict link */
extern void *memset_fast(void *dest, int c, size_t n);
extern void *memcpy_fast(void *dest, const void *src, size_t n);
extern void *memmove_fast(void *dest, const void *src, size_t n);
#include <string.h>
#include <malloc.h>
#include <dc/sq.h>

#include "header/common.h"
#include "header/zone.h"
#include "header/memory.h"

#define ALIGN_32(x) (((x) + 31) & ~31)
#define MEM_BLOCK_MAGIC 0x4D454D42  /* "MEMB" */
#define MEM_BLOCK_SENTINEL 0xDEADBEEF
#define MEM_CANARY_ENABLED 0         /* Set to 1 to enable canary checks */
#define MEM_CANARY_VALUE 0xDEADCAFE  /* Written at end of user data */
#define MEM_CANARY_SIZE 4            /* Size of canary in bytes */

typedef struct mem_block_s {
	size_t size;
	int tag;
	int free;
	uint32_t magic;
	uint32_t sentinel;  /* Guard against small header overwrites */
	struct mem_block_s *prev, *next;
	uint32_t padding[1]; // Pad to 32 bytes
} __attribute__((aligned(32))) mem_block_t;

static uint8_t *mem_pool = NULL;
static mem_block_t *fast_head = NULL; /* Head of the block list in FAST region */
static int in_mem_check = 0;


static uint8_t *hunk_ptr = NULL;
static size_t hunk_used = 0;
static size_t fast_used = 0;

/* Legacy Hunk Support (Private Pools) */
static byte *current_hunk_base = NULL;
static size_t current_hunk_max = 0;
static size_t current_hunk_used = 0;

/* SZ Metrics */
static size_t dc_sz_bytes_written = 0;
static int dc_sz_overflows = 0;

void Mem_Init(void) {
	size_t total_size = (MEM_FAST_REGION_MB + MEM_HUNK_REGION_MB) * 1024 * 1024;
	size_t fast_size_bytes = MEM_FAST_REGION_MB * 1024 * 1024;
	
	if (mem_pool) return;

	/* Use memalign to ensure the entire pool starts at a 32-byte boundary.
	   This is critical so that headers and payloads are aligned. */
	mem_pool = (uint8_t *)memalign(32, total_size);
	if (!mem_pool) {
		Com_Printf("Mem_Init: Failed to allocate %u bytes!\n", (unsigned int)total_size);
		return;
	}

	/* Initialize FAST Region as one big free block */
	fast_head = (mem_block_t *)mem_pool;
	memset(fast_head, 0, sizeof(mem_block_t));
	fast_head->size = fast_size_bytes - sizeof(mem_block_t);
	fast_head->prev = NULL;
	fast_head->next = NULL;
	fast_head->free = 1;
	fast_head->tag = 0;
	fast_head->magic = MEM_BLOCK_MAGIC;
	fast_head->sentinel = MEM_BLOCK_SENTINEL;

	/* Initialize HUNK Region */
	hunk_ptr = mem_pool + fast_size_bytes;
	hunk_used = 0;
	fast_used = 0;
	
	Com_Printf("Memory Manager Initialized: %dMB Total\n", MEM_FAST_REGION_MB + MEM_HUNK_REGION_MB);
	Com_Printf("  FAST: %dMB (managed heap)\n", MEM_FAST_REGION_MB);
	Com_Printf("  HUNK: %dMB (linear stack)\n", MEM_HUNK_REGION_MB);
}

void Mem_DumpTag(int tag, size_t min_size) {
	Com_Printf("--- Memory Dump (Tag %d, Min Size %u) ---\n", tag, (unsigned int)min_size);
	if (!mem_pool) return;

	mem_block_t *block = fast_head;
	while(block) {
		if (!block->free && block->tag == tag && block->size >= min_size) {
			byte *data = (byte *)block + sizeof(mem_block_t);
			Com_Printf("  %p: %7d bytes | ", (void *)data, (int)block->size);
			
			// Print first 16 bytes snippet
			for (int i = 0; i < 16 && i < block->size; i++) {
				Com_Printf("%02x ", data[i]);
			}
			Com_Printf(" | ");
			for (int i = 0; i < 16 && i < block->size; i++) {
				char c = data[i];
				if (c >= 32 && c <= 126) Com_Printf("%c", c);
				else Com_Printf(".");
			}
			Com_Printf("\n");
		}
		block = block->next;
	}
	Com_Printf("----------------------------\n");
}

/* Verify all canaries without crashing - returns count of dead canaries */
int Mem_VerifyCanaries(const char *label) {
	int dead_count = 0;
	if (!mem_pool) return 0;

	mem_block_t *block = fast_head;
	while(block) {
		if (!block->free && block->size >= MEM_CANARY_SIZE) {
			byte *data = (byte *)block + sizeof(mem_block_t);
			uint32_t canary = *(uint32_t *)(data + block->size - MEM_CANARY_SIZE);
			if (canary != MEM_CANARY_VALUE) {
				Com_Printf("[%s] CANARY DEAD at %p (Size: %u, Tag: %d, Got: 0x%08lx)\n",
					label, data, (unsigned int)block->size, block->tag, (unsigned long)canary);
				dead_count++;
			}
		}
		block = block->next;
	}
	return dead_count;
}

void Mem_Check(const char *label) {
	if (in_mem_check) return;
	in_mem_check = 1;

	mem_block_t *curr = fast_head;
	mem_block_t *prev = NULL;
	
	while (curr) {
		if (curr->magic != MEM_BLOCK_MAGIC || curr->sentinel != MEM_BLOCK_SENTINEL) {
			uint32_t m = curr->magic;
			uint32_t s = curr->sentinel;

			Com_Error(ERR_FATAL, "Mem_Check(%s): Corruption at %p!\n"
				"  Magic:    Expected %08x, got %08lx\n"
				"  Sentinel: Expected %08x, got %08lx\n"
				"  Block:    Size %u, Tag %d, Free %d\n"
				"  Prev:     %p (Tag %d)\n", 
				label, curr, 
				MEM_BLOCK_MAGIC, (unsigned long)m, 
				MEM_BLOCK_SENTINEL, (unsigned long)s,
				(unsigned int)curr->size, curr->tag, curr->free,
				prev, (prev ? prev->tag : -1));
		}
		if (curr->prev != prev) {
			 Com_Error(ERR_FATAL, "Mem_Check(%s): Broken linkage at %p! Prev %p != actual %p (tag=%d)\n", 
				label, curr, curr->prev, prev, curr->tag);
		}
		
		/* Sanity check: next block should be exactly after this one (plus header) */
		if (curr->next && (uint8_t *)curr->next != (uint8_t *)(curr + 1) + curr->size) {
			 Com_Error(ERR_FATAL, "Mem_Check(%s): Gap/Overlap detected at %p! Next %p != expected %p (size=%u)\n",
				label, curr, curr->next, (uint8_t *)(curr + 1) + curr->size, (unsigned int)curr->size);
		}

		/* Sanity check: size should be reasonable */
		if (curr->size > (MEM_FAST_REGION_MB * 1024 * 1024)) {
			 Com_Error(ERR_FATAL, "Mem_Check(%s): Impossible size %u at %p\n",
				label, (unsigned int)curr->size, curr);
		}

		prev = curr;
		curr = curr->next;
	}

	in_mem_check = 0;
}


/*
 * Internal helper for Tagged Allocation
 * Note: 'type' parameter is kept for internal logic but effectively unused 
 * as we single-track everything now.
 */
void *Mem_AllocTaggedInternal(mem_type_t type, size_t size, int tag) {
	if (!mem_pool) Mem_Init();
	
	// Check heap integrity before allocation
	// Mem_Check("Alloc_Pre");

	/* Always align allocations to 32 bytes for performance (cache lines) 
	   and enforce a minimum size of 32 bytes to protect headers. */
	if (size < 32) size = 32;
	
#if MEM_CANARY_ENABLED
	/* Add space for canary at end of block */
	size += MEM_CANARY_SIZE;
#endif
	
	if (size > (size_t)-32) {
		Com_Printf("Mem_Alloc: Size %u too big (would wrap)!\n", (unsigned int)size);
		return NULL;
	}

	size = ALIGN_32(size);
	
	if (type == MEM_TYPE_HUNK) {
		size_t total_needed = size + sizeof(mem_block_t);
		
		if (size > (HUNK_MAX_ALLOC_MB * 1024 * 1024)) {
			Com_Printf("Hunk_Alloc: Block %u too big (limit %dMB)\n", 
				   (unsigned int)size, HUNK_MAX_ALLOC_MB);
			return NULL;
		}

		if (hunk_used + total_needed > (MEM_HUNK_REGION_MB * 1024 * 1024)) {
			Com_Printf("Hunk_Alloc: Overflow! Req %u, Used %u/%dMB\n", 
				   (unsigned int)size, (unsigned int)hunk_used, MEM_HUNK_REGION_MB);
			return NULL;
		}
		
		mem_block_t *block = (mem_block_t *)(hunk_ptr + hunk_used);
		block->size = size;
		block->tag = tag;
		block->free = 0;
		block->magic = MEM_BLOCK_MAGIC;
		block->sentinel = MEM_BLOCK_SENTINEL;
		block->next = NULL;
		block->prev = NULL;

		hunk_used += total_needed;
		
		void *ptr = (void *)(block + 1);
		memset(ptr, 0, size);

		
		return ptr;

	} else {
		/* FAST Allocator (Best Fit or First Fit) */
		mem_block_t *curr = fast_head;
		mem_block_t *best = NULL;
		
		/* First Fit logic */
		while (curr) {
			if (curr->magic != MEM_BLOCK_MAGIC) {
				 Com_Error(ERR_FATAL, "Mem_Alloc: Heap Corruption Detected at %p during search!\n", curr);
			}

			if (curr->free && curr->size >= size) {
				best = curr;
				break; 
			}
			curr = curr->next;
		}

		if (!best) {
			Com_DPrintf("Mem_Alloc: Out of FAST memory! Req: %u, Tag: %d\n", (unsigned int)size, tag);
			// Mem_Stats(); /* Disabled automatic stats dump on fail to prevent spam */
			return NULL;
		}

		/* Split block if it's significantly larger than requested */
		if (best->size > (size + sizeof(mem_block_t) + 32)) {
			mem_block_t *new_block = (mem_block_t *)((uint8_t *)(best + 1) + size);
			
			new_block->size = best->size - size - sizeof(mem_block_t);
			new_block->next = best->next;
			new_block->prev = best;
			new_block->free = 1;
			new_block->tag = 0;
			new_block->magic = MEM_BLOCK_MAGIC;
			new_block->sentinel = MEM_BLOCK_SENTINEL;

			if (best->next) {
				best->next->prev = new_block;
			}
			best->next = new_block;
			best->size = size;
		}

		best->free = 0;
		best->tag = tag;
		fast_used += best->size + sizeof(mem_block_t);
		
		void *ptr = (void *)(best + 1);
		memset(ptr, 0, best->size);

		/* Write canary at end of allocated block (after memset) */
#if MEM_CANARY_ENABLED
		*(uint32_t *)((uint8_t *)ptr + best->size - MEM_CANARY_SIZE) = MEM_CANARY_VALUE;
#endif

		
		return ptr;
	}
}
// End of function


/* Public API Implementation */

void *Mem_AllocTagged(size_t size, int tag) {
	return Mem_AllocTaggedInternal(MEM_TYPE_FAST, size, tag);
}

void *Mem_Alloc(size_t size) {
	return Mem_AllocTaggedInternal(MEM_TYPE_FAST, size, 0);
}

void *Mem_Calloc(size_t n, size_t size) {
	size_t total = n * size;
	void *ptr = Mem_Alloc(total);
	if (ptr) Mem_Set(ptr, 0, total);
	return ptr;
}

void *Mem_Realloc(void *ptr, size_t size) {
	if (!ptr) return Mem_Alloc(size);
	if (size == 0) {
		Mem_Free(ptr);
		return NULL;
	}

	mem_block_t *block = (mem_block_t *)((uint8_t *)ptr - sizeof(mem_block_t));
	
	if (block->magic != MEM_BLOCK_MAGIC) {
		 // Fallback if it's a loose pointer? No, we should crash or error.
		 Com_DPrintf("Mem_Realloc: Invalid pointer %p\n", ptr);
		 return NULL; 
	}

	if (block->size >= size) {
		// Shrinking or same size - treated as same block
		// We could split the block here if the difference is large enough.
		return ptr;
	}

	// Growing
	void *new_ptr = Mem_Alloc(size);
	if (!new_ptr) return NULL; // Fail

	Mem_Copy(new_ptr, ptr, block->size);
	Mem_Free(ptr);
	return new_ptr;
}

char *Mem_StrDupTagged(const char *str, int tag) {
	if (!str) return NULL;
	size_t len = strlen(str) + 1;
	char *new_str = (char *)Mem_AllocTagged(len, tag);
	if (new_str) {
		Mem_Copy(new_str, str, len);
	}
	return new_str;
}

char *Mem_StrDup(const char *str) {
	return Mem_StrDupTagged(str, 0);
}

void Mem_Free(void *ptr) {
	if (!ptr) return;

	/* Check if pointer is in our managed pool */
	size_t pool_size_bytes = (MEM_FAST_REGION_MB + MEM_HUNK_REGION_MB) * 1024 * 1024;
	if ((uint8_t *)ptr < mem_pool || (uint8_t *)ptr >= (mem_pool + pool_size_bytes)) {
		return;
	}

	/* ALIGNMENT CHECK: All our blocks are 32-byte aligned. 
	   If it's not aligned, it can't be one of our blocks. */
	if (((uintptr_t)ptr % 32) != 0) {
		Com_DPrintf("Mem_Free: Rejected unaligned pointer %p\n", ptr);
		return;
	}

	/* Check heap integrity before modification */
	Mem_Check("Free_Pre");


	/* Check if pointer is in FAST region */
	if ((uint8_t *)ptr < hunk_ptr) {
		mem_block_t *block = (mem_block_t *)ptr - 1;

		if (block->magic != MEM_BLOCK_MAGIC) {
			Com_DPrintf("Mem_Free: Corrupt magic (FAST) at %p! (Value: %08lx, Tag: %d, Size: %u, Free: %d)\n", 
						ptr, block->magic, block->tag, (unsigned int)block->size, block->free);
			return;
		}

		/* Check canary at end of user data */
#if MEM_CANARY_ENABLED
		uint32_t canary = *(uint32_t *)((uint8_t *)ptr + block->size - MEM_CANARY_SIZE);
		if (canary != MEM_CANARY_VALUE) {
			Com_Printf("\n*** CANARY DEAD! Buffer overflow detected! ***\n");
			Com_Printf("  Block: %p, Size: %u, Tag: %d\n", ptr, (unsigned int)block->size, block->tag);
			Com_Printf("  Expected canary: 0x%08x, Got: 0x%08lx\n", MEM_CANARY_VALUE, (unsigned long)canary);
			Com_Printf("  This block OVERFLOWED its boundary!\n");
			Mem_DumpTag(block->tag, 1024);
			Com_Error(ERR_FATAL, "Canary check failed - buffer overflow!");
		}
#endif
		if (block->free) {
			Com_DPrintf("Mem_Free: Double free detected at %p! Skipping...\n", ptr);
			return;
		}


		size_t block_total = block->size + sizeof(mem_block_t);
		block->free = 1;
		block->tag = 0;
		if (fast_used >= block_total)
			fast_used -= block_total;
		else
			fast_used = 0;

		/* Coalesce next - ONLY if it's a valid free block */
		if (block->next && block->next->magic == MEM_BLOCK_MAGIC && block->next->free) {
			block->size += sizeof(mem_block_t) + block->next->size;
			block->next = block->next->next;
			if (block->next) {
				block->next->prev = block;
			}
		}

		/* Coalesce prev - ONLY if it's a valid free block */
		if (block->prev && block->prev->magic == MEM_BLOCK_MAGIC && block->prev->free) {
			block->prev->size += sizeof(mem_block_t) + block->size;
			block->prev->next = block->next;
			if (block->next) {
				block->next->prev = block->prev;
			}
		}
	} else {
		/* Check for HUNK region pointer (even if we can't free it individually) */
		mem_block_t *block = (mem_block_t *)ptr - 1;
		if (block->magic == MEM_BLOCK_MAGIC) {
			 /* We found a valid Hunk block, but Hunk is linear and we don't 
				support individual frees to avoid fragmentation in a stack-like region. */
		}
	}

	/* Verify heap integrity after every free operation */
	Mem_Check("Free_Post");
}

/*
 * Optimized Memory Operations (LibFastMem Integration)
 */

void Mem_Set(void *dest, int val, size_t size) {
	if (!dest) return;
	
	/* Use libfastmem optimized assembly */
	memset_fast(dest, val, size);
}

void Mem_Copy(void *dest, const void *src, size_t size) {
	if (!dest || !src) return;

	/* Use libfastmem optimized assembly */
	memcpy_fast(dest, src, size);
}

void Mem_Move(void *dest, const void *src, size_t size) {
	if (!dest || !src) return;

	/* Use libfastmem optimized assembly */
	memmove_fast(dest, src, size);
}

void Mem_Zero(void *dest, size_t size) {
	Mem_Set(dest, 0, size);
}

/* Legacy Zone & Hunk Mappings (to be phased out) */

void *Hunk_Alloc(int size) {
	return Mem_AllocTagged(size, TAG_MAP);
}

void *Hunk_TagAlloc(int size, int tag) {
	return Mem_AllocTagged(size, tag);
}

void Hunk_Free(void *buf) {
	Mem_Free(buf);
}

size_t Mem_GetTotalUsed(void) {
	return (fast_used + hunk_used);
}

int Hunk_End(void) {
	return (int)Mem_GetTotalUsed(); // Approximation
}

void *Hunk_Begin(int maxsize) {
	// Hunks are now just generic allocations, so "Begin" doesn't strictly reserve a linear region
	// unless we reimplement the linear allocator. 
	// For now, we return a mock pointer or we rely on the specific usage in the game code.
	// Actually, looking at legacy usage, Hunk_Begin makes a private heap.
	// We Map this to a Tagged Block.
	return Mem_AllocTagged(maxsize, TAG_MAP);
}

void Mem_Stats(void) {
	Com_Printf("--- Memory Statistics ---\n");
	Com_Printf("FAST Used: %u KB / %d KB\n", (unsigned int)(fast_used / 1024), MEM_FAST_REGION_MB * 1024);
	Com_Printf("HUNK Used: %u KB / %d KB\n", (unsigned int)(hunk_used / 1024), MEM_HUNK_REGION_MB * 1024);
	Com_Printf("Total:     %u KB\n", (unsigned int)(Mem_GetTotalUsed() / 1024));

	Com_Printf("- Generic: %u KB\n", (unsigned int)(Mem_GetUsedByTag(TAG_NONE) / 1024));
	Com_Printf("- Render: %u KB\n", (unsigned int)(Mem_GetUsedByTag(TAG_RENDERER) / 1024));
	Com_Printf("- Texture: %u KB\n", (unsigned int)(Mem_GetUsedByTag(TAG_TEXTURE) / 1024));
	Com_Printf("- Model: %u KB\n", (unsigned int)(Mem_GetUsedByTag(TAG_MODEL) / 1024));
	Com_Printf("- Maps: %u KB\n", (unsigned int)(Mem_GetUsedByTag(TAG_MAP) / 1024));
	Com_Printf("- Sound: %u KB\n", (unsigned int)(Mem_GetUsedByTag(TAG_SOUND) / 1024));
	Com_Printf("- UI: %u KB\n", (unsigned int)(Mem_GetUsedByTag(TAG_UI) / 1024));
	Com_Printf("- Game: %u KB\n", (unsigned int)(Mem_GetUsedByTag(TAG_GAME) / 1024));
	Com_Printf("- Level: %u KB\n", (unsigned int)(Mem_GetUsedByTag(TAG_LEVEL) / 1024));
	Com_Printf("- FS: %u KB\n", (unsigned int)(Mem_GetUsedByTag(TAG_FILESYSTEM) / 1024));
	Com_Printf("- Cvar: %u KB\n", (unsigned int)(Mem_GetUsedByTag(TAG_CVAR) / 1024));

	Com_Printf("-------------------------\n");
}


void Mem_FreeTag(int tag) {
/*
	// Iterate and free blocks with matching tag
	// This is a naive implementation; a real one would use a linked list per tag or similar
	mem_block_t *block = (mem_block_t *)mem_pool;
	while ((uint8_t *)block < hunk_ptr) {
		if (block->magic == MEM_BLOCK_MAGIC && !block->free && block->tag == tag) {
			 void *ptr = (void *)(block + 1);
			 Mem_Free(ptr);
			 // After free, block might be coalesced, so we must be careful with 'next'.
			 // However, our coalescing only merges with next/prev if THEY are free.
			 // If we just freed 'block', it's now free.
			 // Simplest approach: Restart scan or use a safe iterator if possible.
			 // Restarting is slow but safe.
			 block = (mem_block_t *)mem_pool;
			 continue;
		}
		block = (mem_block_t *)((uint8_t *)block + sizeof(mem_block_t) + block->size);
	}
*/
	// For now, let's just log a warning as tag freeing might be expensive without an index
	Com_DPrintf("Mem_FreeTag: Request to free tag %d (Not fully implemented for performance)\n", tag);
}

/*
 * SZ_ Functions (Originally in common.c)
 * Moved here to consolidate memory/buffer operations.
 */

void SZ_Init(sizebuf_t *buf, byte *data, int length) {
	Mem_Set(buf, 0, sizeof(*buf));
	buf->data = data;
	buf->maxsize = length;
}

void SZ_Clear(sizebuf_t *buf) {
	buf->cursize = 0;
	buf->overflowed = false;
}

void *SZ_GetSpace(sizebuf_t *buf, int length) {
	void *data;

	if (buf->cursize + length > buf->maxsize) {
		if (!buf->allowoverflow) {
			Com_Error(ERR_FATAL, "SZ_GetSpace: overflow without allowoverflow set");
		}
		if (length > buf->maxsize) {
			Com_Error(ERR_FATAL, "SZ_GetSpace: %i is > full buffer size", length);
		}
		Com_Printf("SZ_GetSpace: overflow\n");
		SZ_Clear(buf);
		buf->overflowed = true;
	}

	data = buf->data + buf->cursize;
	buf->cursize += length;
	return data;
}

void SZ_Write(sizebuf_t *buf, const void *data, int length) {
	if (buf->cursize + length > buf->maxsize) {
		 if (!buf->allowoverflow)
			Com_Error(ERR_FATAL, "SZ_Write: overflow");
		buf->overflowed = true;
		return;
	}

	Mem_Copy(buf->data + buf->cursize, data, length);
	buf->cursize += length;
}

void SZ_Print(sizebuf_t *buf, const char *data) {
	int len;
	
	if (!data) return;
	len = strlen(data);
	
	/* If we want to concatenate and the buffer already ends in a null, 
	   back up so we overwrite it. */
	if (buf->cursize > 0 && buf->data[buf->cursize - 1] == 0) {
		buf->cursize--;
	}

	if (buf->cursize + len + 1 > buf->maxsize) {
		 if (!buf->allowoverflow)
			Com_Error(ERR_FATAL, "SZ_Print: overflow");
		buf->overflowed = true;
		return;
	}

	Mem_Copy(buf->data + buf->cursize, data, len + 1);
	buf->cursize += len + 1; // Include the null terminator in the size
}

/*
 * Additional Memory/Hunk helpers
 */

size_t Mem_GetUsedByTag(int tag) {
	// Scan heap for tag usage (Slow, for debug/metrics mostly)
	size_t total = 0;
	
	if (!mem_pool) return 0;

	// Scan FAST region
	mem_block_t *block = fast_head;
	while(block) {
		if (!block->free && block->tag == tag) {
			total += block->size + sizeof(mem_block_t);
		}
		block = block->next;
	}
	
	// Hunk scan not implemented as it's linear stack
	return total;
}

void *Hunk_BeginTag(int maxsize, int tag) {
	// Map to tagged allocation
	return Mem_AllocTagged(maxsize, tag);
}
