/*
 * Makroncast - cl_particles.c
 *
 * [Tier 3 Override: Proxy Include / Virtual Forking]
 *
 * Simulation particle pool allocated from StaticPool instead of BSS.
 */

#include "header/client.h"
#include "../common/header/memory.h"

#undef MAX_PARTICLES
#define MAX_PARTICLES 1

#define CL_ClearParticles CL_ClearParticles_Original
#define particles yq_particles
#define cl_numparticles yq_cl_numparticles

#include "../../yquake2/src/client/cl_particles.c"

#undef MAX_PARTICLES
#undef CL_ClearParticles
#undef particles
#undef cl_numparticles

#define POOL_COUNT 1024

cparticle_t *particles;
int cl_numparticles;

void CL_ClearParticles(void)
{
	if (!particles) {
		cl_numparticles = POOL_COUNT;
		particles = Mem_IslandAlloc(globals_island,
			(size_t)cl_numparticles * sizeof(cparticle_t));
		memset(particles, 0, (size_t)cl_numparticles * sizeof(cparticle_t));
	}

	if (cl_numparticles == 0)
		return;

	int i;

	free_particles = &particles[0];
	active_particles = NULL;

	for (i = 0; i < cl_numparticles; i++)
	{
		particles[i].next = &particles[i + 1];
	}

	particles[cl_numparticles - 1].next = NULL;
}
