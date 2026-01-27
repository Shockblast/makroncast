#include <stdio.h>
#include <string.h>
#include <malloc.h>
#include <dc/sq.h>

#include "header/common.h"
#include "header/zone.h"
#include "header/memory.h"

#define ALIGN_32(x) (((x) + 31) & ~31)
#define MEM_BLOCK_MAGIC 0x4D454D42  /* "MEMB" */
#define MEM_BLOCK_SENTINEL 0xDEADBEEF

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


void *Mem_AllocTagged(mem_type_t type, size_t size, int tag) {
    if (!mem_pool) Mem_Init();
    
    // Check heap integrity before allocation
    // Mem_Check("Alloc_Pre");

    /* Always align allocations to 32 bytes for performance (cache lines) 
       and enforce a minimum size of 32 bytes to protect headers. */
    if (size < 32) size = 32;
    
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
        fast_used += best->size;
        
        void *ptr = (void *)(best + 1);
        memset(ptr, 0, best->size);

        
        return ptr;
    }
}

void *Mem_Alloc(mem_type_t type, size_t size) {
    return Mem_AllocTagged(type, size, 0);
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


        if (block->free) {
            Com_DPrintf("Mem_Free: Double free detected at %p! Skipping...\n", ptr);
            return;
        }


        block->free = 1;
        block->tag = 0;
        fast_used -= block->size;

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

void Mem_FreeTag(mem_type_t type, int tag) {
    if (type == MEM_TYPE_HUNK) return;

    mem_block_t *curr = fast_head;
    mem_block_t *next;

    while (curr) {
        next = curr->next;
        if (!curr->free && curr->tag == tag) {
            void *ptr = (void *)(curr + 1);
            Mem_Free(ptr); 
            /* Mem_Free can coalesce curr with prev and next.
               If it coalesced with prev, curr is invalid.
               If it only coalesced with next, curr is still valid but next is invalid.
               To be safe, we restart from the beginning if a free occurred. */
            curr = fast_head;
            continue;
        }
        curr = next;
    }
}

size_t Mem_GetUsedByTag(int tag) {
    size_t used = 0;

    /* Check FAST region */
    mem_block_t *curr = fast_head;
    while (curr) {
        if (!curr->free && curr->tag == tag) {
            used += curr->size;
        }
        curr = curr->next;
    }

    /* Check HUNK region */
    uint8_t *h_curr = hunk_ptr;
    while (h_curr < (hunk_ptr + hunk_used)) {
        mem_block_t *block = (mem_block_t *)h_curr;
        if (block->magic == MEM_BLOCK_MAGIC) {
            if (block->tag == tag) {
                used += block->size;
            }
            h_curr += sizeof(mem_block_t) + block->size;
        } else {
            break; 
        }
    }

    return used;
}

void Mem_Stats(void) {
    extern char start;
    extern char end;
    size_t binary_size = (size_t)&end - (size_t)&start;
    Com_Printf("--- Memory Statistics ---\n");
    Com_Printf("Binary (DATA/BSS): %u KB\n", (unsigned int)(binary_size / 1024));
    Com_Printf("Fast Region: %u / %d MB used\n", (unsigned int)(fast_used / 1024 / 1024), MEM_FAST_REGION_MB);
    Com_Printf("Hunk Region: %u / %d MB used\n", (unsigned int)(hunk_used / 1024 / 1024), MEM_HUNK_REGION_MB);
    Com_Printf("Total Managed: %u / %d MB used\n", (unsigned int)((fast_used + hunk_used) / 1024 / 1024), MEM_FAST_REGION_MB + MEM_HUNK_REGION_MB);
    
    Com_Printf("--- Tag Breakdown ---\n");
    Com_Printf("GAME:       %u KB\n", (unsigned int)(Mem_GetUsedByTag(TAG_GAME) / 1024));
    Com_Printf("UI:         %u KB\n", (unsigned int)(Mem_GetUsedByTag(TAG_UI) / 1024));
    Com_Printf("MAP:        %u KB\n", (unsigned int)(Mem_GetUsedByTag(TAG_MAP) / 1024));
    Com_Printf("TEXTURE:    %u KB\n", (unsigned int)(Mem_GetUsedByTag(TAG_TEXTURE) / 1024));
    Com_Printf("MODEL:      %u KB\n", (unsigned int)(Mem_GetUsedByTag(TAG_MODEL) / 1024));
    Com_Printf("FILESYSTEM: %u KB\n", (unsigned int)(Mem_GetUsedByTag(TAG_FILESYSTEM) / 1024));
    Com_Printf("RENDERER:   %u KB\n", (unsigned int)(Mem_GetUsedByTag(TAG_RENDERER) / 1024));
    Com_Printf("SOUND:      %u KB\n", (unsigned int)(Mem_GetUsedByTag(TAG_SOUND) / 1024));
    
    Com_Printf("--- Sizebuf Metrics ---\n");
    Com_Printf("SZ Written: %u bytes\n", (unsigned int)dc_sz_bytes_written);
    Com_Printf("SZ Overflows: %d\n", dc_sz_overflows);
}

/* 
 * Sizebuf Implementation (Ported from szone.c with metrics)
 */

void SZ_Init(sizebuf_t *buf, unsigned char *data, int length)
{
	memset(buf, 0, sizeof(*buf));

	buf->data = data;
	buf->maxsize = length;
}

void SZ_Clear(sizebuf_t *buf)
{
	buf->cursize = 0;
	buf->overflowed = false;
}

void *SZ_GetSpace(sizebuf_t *buf, int length)
{
	void *data;

	if (buf->cursize + length > buf->maxsize)
	{
		if (!buf->allowoverflow)
		{
			Com_Error(ERR_FATAL, "SZ_GetSpace: overflow without allowoverflow set");
		}

		if (length > buf->maxsize)
		{
			Com_Error(ERR_FATAL, "SZ_GetSpace: %i is > full buffer size",
					length);
		}

		SZ_Clear(buf);
		buf->overflowed = true;
        dc_sz_overflows++;
		Com_Printf("SZ_GetSpace: overflow\n");
	}

	data = buf->data + buf->cursize;
	buf->cursize += length;
    dc_sz_bytes_written += length;

	return data;
}

void SZ_Write(sizebuf_t *buf, const void *data, int length)
{
	if(length > 0)
		memcpy(SZ_GetSpace(buf, length), data, length);
}

void SZ_Print(sizebuf_t *buf, const char *data)
{
	int len;

	len = (int)strlen(data) + 1;

	if (buf->cursize)
	{
		if (buf->data[buf->cursize - 1])
		{
			memcpy((byte *)SZ_GetSpace(buf, len), data, len); /* no trailing 0 */
		}
		else
		{
			memcpy((byte *)SZ_GetSpace(buf, len - 1) - 1, data, len); /* write over trailing 0 */
		}
	}
	else
	{
		memcpy((byte *)SZ_GetSpace(buf, len), data, len);
	}
}

size_t Mem_GetFastUsed(void) {
    return fast_used;
}

size_t Mem_GetHunkUsed(void) {
    return hunk_used;
}

size_t Mem_GetTotalUsed(void) {
    return fast_used + hunk_used;
}

size_t Mem_GetFastMax(void) {
    return MEM_FAST_REGION_MB * 1024 * 1024;
}

size_t Mem_GetHunkMax(void) {
    return MEM_HUNK_REGION_MB * 1024 * 1024;
}

size_t Mem_GetTotalMax(void) {
    return MEM_TOTAL_SIZE_MB * 1024 * 1024;
}

/*
 * Legacy Zone Memory Redirection
 */

void Z_Init(void) {
    Mem_Init();
}

void Z_Free(void *ptr) {
    Mem_Free(ptr);
}

void *Z_TagMalloc(int size, int tag) {
    return Mem_AllocTagged(MEM_TYPE_FAST, size, tag);
}

void *Z_TagCalloc(int size, int tag) {
    void *ptr = Z_TagMalloc(size, tag);
    if (ptr) memset(ptr, 0, size);
    return ptr;
}

void *Z_Malloc(int size) {
    return Mem_AllocTagged(MEM_TYPE_FAST, size, 0);
}

void *Z_Calloc(int size) {
    void *ptr = Z_Malloc(size);
    if (ptr) memset(ptr, 0, size);
    return ptr;
}

void *Z_TagRealloc(void *ptr, int size, int tag) {
    /* Dreamcast manager doesn't have native TagRealloc yet,
       so we do a simple re-allocation if needed. 
       Note: This is rarely used in the core engine. */
    if (!ptr) return Z_TagMalloc(size, tag);
    
    /* For now, just error out or return same ptr if it fits? 
       Actually, common.h defines Z_TagRealloc. 
       Let's implement a basic one to avoid crashes. */
    mem_block_t *block = (mem_block_t *)ptr - 1;
    if (block->size >= size) {
        block->tag = tag;
        return ptr;
    }

    void *new_ptr = Z_TagMalloc(size, tag);
    if (new_ptr) {
        memcpy(new_ptr, ptr, block->size);
        Z_Free(ptr);
    }

    return new_ptr;
}

void *Z_Realloc(void *ptr, int size) {
    return Z_TagRealloc(ptr, size, 0);
}

void Z_FreeTags(int tag) {
    Mem_FreeTag(MEM_TYPE_FAST, tag);
}

void Z_Stats_f(void) {
    Mem_Stats();
}

size_t Z_GetUsedMem(void) {
    return Mem_GetFastUsed();
}

/*
 * Legacy Hunk Memory Redirection
 */

#define HUNK_HEADER_SENTINEL 0x756e6b00 // "hunk"

void *Hunk_BeginTag(int maxsize, int tag) {
    /* To maintain consistency, we allocate private hunks from the FAST pool.
       This ensures they are tracked in memory metrics. */
    
    // If we already have one, we just 'disconnect' it like the original hunk.c did.
    // It will be leaked until app exit or if someone calls Hunk_Free on it later.
    
    current_hunk_max = maxsize + 64; // buffer for alignment
    current_hunk_base = (byte *)Z_TagMalloc(current_hunk_max, tag);
    current_hunk_used = 0;

    return current_hunk_base;
}

void *Hunk_Begin(int maxsize) {
    return Hunk_BeginTag(maxsize, TAG_MAP);
}

void *Hunk_Alloc(int size) {
    /* If we are inside a private hunk (from Hunk_Begin), use it. */
    if (current_hunk_base) {
        size = ALIGN_32(size);
        if (current_hunk_used + size > current_hunk_max) {
             Com_Error(ERR_FATAL, "Hunk_Alloc: overflow in private hunk (%u + %u > %u)", 
                (unsigned int)current_hunk_used, (unsigned int)size, (unsigned int)current_hunk_max);
        }
        void *ptr = current_hunk_base + current_hunk_used;
        current_hunk_used += size;
        memset(ptr, 0, size);
        return ptr;
    }

    /* Otherwise, use the global shared hunk region. */
    return Mem_AllocTagged(MEM_TYPE_HUNK, size, 0);
}

void Hunk_Free(void *buf) {
    if (buf) {
        Z_Free(buf);
        
        if (buf == current_hunk_base) {
            current_hunk_base = NULL;
            current_hunk_used = 0;
            current_hunk_max = 0;
        }
    }
}

int Hunk_End(void) {
    return (int)current_hunk_used;
}

size_t Hunk_GetUsedMem(void) {
    return current_hunk_used ? current_hunk_used : hunk_used;
}

void *Hunk_TagAlloc(int size, int tag) {
    return Mem_AllocTagged(MEM_TYPE_HUNK, size, tag);
}
