#include "r_flare.h"
#include "../../../common/header/memory.h"
#include <string.h>

mk_flare_entry_t *r_flares = NULL;
int               r_numflares = 0;

void R_InitFlares(void) {
	if (!r_flares) {
		// Reservar buffer estático de 1024 entradas en GlobalPersist etiquetado con TAG_RENDERER
		r_flares = (mk_flare_entry_t *)Z_TagMalloc(MAX_FLARES * sizeof(mk_flare_entry_t), TAG_RENDERER);
	}
	R_ClearFlares();
}

void R_ClearFlares(void) {
	r_numflares = 0;
	if (r_flares) {
		Mem_Zero(r_flares, MAX_FLARES * sizeof(mk_flare_entry_t));
	}
}

void R_LoadMapFlares(const char *mapname) {
	char name[MAX_QPATH];
	byte *buffer = NULL;
	int len;

	R_InitFlares();

	if (!mapname || !mapname[0])
		return;

	Com_sprintf(name, sizeof(name), "maps/%s.flare", mapname);
	len = FS_LoadFile(name, (void **)&buffer);

	if (len < (int)sizeof(mk_flare_header_t) || !buffer) {
		if (buffer)
			FS_FreeFile(buffer);
		return;
	}

	mk_flare_header_t *hdr = (mk_flare_header_t *)buffer;

	if (memcmp(hdr->magic, MK_FLARE_MAGIC, 4) != 0 || hdr->version != MK_FLARE_VERSION) {
		Com_Printf("[FLARE] Archivo corrupto o versión incompatible: %s\n", name);
		FS_FreeFile(buffer);
		return;
	}

	int count = (int)hdr->num_flares;
	if (count > MAX_FLARES) {
		count = MAX_FLARES;
	}

	if (len >= (int)(sizeof(mk_flare_header_t) + count * sizeof(mk_flare_entry_t))) {
		mk_flare_entry_t *entries = (mk_flare_entry_t *)(buffer + sizeof(mk_flare_header_t));
		memcpy(r_flares, entries, count * sizeof(mk_flare_entry_t));
		r_numflares = count;
		Com_Printf("[FLARE] Cargadas %d coronas de luz desde %s\n", r_numflares, name);
	} else {
		Com_Printf("[FLARE] Tamaño de archivo inconsistente: %s\n", name);
	}

	FS_FreeFile(buffer);
}

qboolean R_IsFlareVisible(const vec3_t vieworg, const mk_flare_entry_t *flare) {
	return flare ? true : false;
}
