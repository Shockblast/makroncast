/*
 * Makroncast - diag.h
 *
 * Isolated diagnostic core. No engine, client, server or renderer headers:
 * the Quake adapter registers callbacks for console emission, monotonic time
 * and map/view context at startup.
 */
#ifndef MK_DIAG_H
#define MK_DIAG_H

#include <stddef.h>
#include <stdint.h>

#define DIAG_MAP_MAX 64

typedef struct
{
	char map[DIAG_MAP_MAX];
	float view[3];
	float ang[3];
	int ent;
	int dl;
	int part;
	int marked;
} diag_context_t;

typedef struct
{
	void (*emit)(const char *line);
	uint32_t (*now_ms)(void);
	int (*context)(diag_context_t *ctx);
} diag_adapter_t;

void Diag_Init(const diag_adapter_t *adapter);
int Diag_IsInitialized(void);
void Diag_Emit(const char *line);
void Diag_Printf(const char *fmt, ...);
uint32_t Diag_NowMs(void);
int Diag_GetContext(diag_context_t *ctx);

#endif /* MK_DIAG_H */
