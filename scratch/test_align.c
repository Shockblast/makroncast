#include <stdio.h>
#include <stdint.h>
#include <stddef.h>

#define MEM_ALIGNAS_SIZE(SIZE)  __attribute__((__aligned__(SIZE)))

typedef struct mem_block_s {
	size_t size;
	int tag;
	int free;
	uint32_t magic;
	uint32_t sentinel;
	struct mem_block_s *prev, *next;
	uint32_t padding[1];
} MEM_ALIGNAS_SIZE(32) mem_block_t;

int main() {
	printf("sizeof(mem_block_t) = %zu\n", sizeof(mem_block_t));
	mem_block_t blocks[2];
	printf("offset of blocks[1] = %zu\n", (size_t)&blocks[1] - (size_t)&blocks[0]);
	return 0;
}
