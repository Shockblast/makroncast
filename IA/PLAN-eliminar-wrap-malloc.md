# Plan: Eliminar `--wrap malloc/free` — Migración a ramcast puro

## Objetivo

Eliminar los flags `--wrap=malloc --wrap=free --wrap=calloc --wrap=realloc` del linker y el archivo `wrappers.c`, migrando **todo** uso de `malloc`/`free`/`strdup`/`calloc`/`realloc` a las APIs de ramcast (`MEM_Alloc`, `Z_Malloc`, `Z_Free`, `Mem_StrDup`, etc.).

**Resultado**: ramcast como backend único de memoria. Sin interferencia del linker. Sin Riesgo E del diagnóstico de contaminación.

## Prerrequisito

Fases 1-3 del [diagnóstico de contaminación](./diagnostico-contaminacion-memoria.md) aplicadas y verificadas.

---

## Archivos a migrar

### Grupo 1 — Trivial (buffers temporales locales)

Archivos donde `malloc`/`free` son pares emparejados en el mismo scope. Migración mecánica.

| # | Archivo | Líneas | Cambio |
|---|---------|--------|--------|
| 1 | `src/backends/video/files/wal.c` | 123, 137 | `malloc` → `Mem_Alloc`, `free` → `Mem_Free` |
| 2 | `src/common/cmdparser.c` | 855, 939, 945 | `malloc` → `Z_Malloc`, `free` → `Z_Free` |
| 3 | `src/common/cmdparser.c` | 968, 1044 | `malloc` → `Z_Malloc`, `free` → `Z_Free` |
| 4 | `src/backends/filesystem/files/pak.c` | 50, 55, 71 | `malloc` → `Z_Malloc`, `free` → `Z_Free` |
| 5 | `src/game/g_main.c` | 239, 266, 278 | `strdup` → `Mem_StrDup`, `free` → `Mem_Free` |
| 6 | `src/client/cl_download.c` | 575, 583, 588 | `strdup` → `Mem_StrDup`, `free` → `Mem_Free` |
| 7 | `src/backends/system/sys_pc.c` | 652, 661 | `realpath(NULL)` → copiar a `Z_Malloc`, `free` original |

---

### Grupo 2 — PCX_Decode (crítico, afecta a múltiples callers)

`PCX_Decode` está **duplicado** en dos archivos. Ambos deben migrarse.

| # | Archivo | Función | Cambio |
|---|---------|---------|--------|
| 8 | `src/backends/video/files/pcx.c` | `PCX_Decode()` | `malloc` → `Z_Malloc`, `free` → `Z_Free` en todas las líneas: 226, 262, 280, 289, 301, 325, 334, 365, 374, 385, 397, 426, 432, 447 |
| 9 | `src/client/cl_image.c` | `PCX_Decode()` | Idéntico a pcx.c. Líneas: 151, 187, 205, 214, 226, 250, 259, 290, 299, 310, 322, 351, 357, 371 |

**Callers de PCX_Decode — verificar consistencia post-migración**:

| Caller | Archivo | Actualmente | Post-migración | ¿OK? |
|--------|---------|-------------|----------------|------|
| `LoadPCX` → `Palette_Init` | `palette.c:91-93` | `free(colormap)` + `free(pal)` | Debe cambiar a `Z_Free` | Requiere cambio |
| `LoadPCX` → `Palette_Init` | `palette.c:94-95` | `Z_Free(pal)` (fallback) | Sin cambios | OK |
| `LoadPCX` → `R_LoadImage` | `stb.c:561,570` | `free(palette_rgb)` + `free(pic)` | Debe cambiar a `Z_Free` | Requiere cambio |
| `LoadPCX` → `RE_Init` | `sw_main.c:477-478` | `free(temp_cmap)` + `free(temp_pal)` | Debe cambiar a `Z_Free` | Requiere cambio |
| `LoadPCX` → `SCR_LoadHiColor` | `cin.c:868,873` | `Z_Free(palette_in)` + `Z_Free(data)` | Sin cambios | OK (ya usa Z_Free) |

**Cambios en callers**:

| # | Archivo | Línea | Cambio |
|---|---------|-------|--------|
| 10 | `src/backends/video/files/palette.c` | 92-93 | `free` → `Z_Free` |
| 11 | `src/backends/video/files/stb.c` | 561, 570 | `free` → `Z_Free` |
| 12 | `src/client/refresh/soft/sw_main.c` | 477-478 | `free` → `Z_Free` |

---

### Grupo 3 — stb_image (PC)

Actualmente `STBI_MALLOC=malloc` depende de `--wrap` para rutear a ramcast. Hacerlo explícito.

| # | Archivo | Línea | Cambio |
|---|---------|-------|--------|
| 13 | `src/backends/video/files/stb.c` | 62 | `#define STBI_MALLOC(sz) malloc(sz)` → `Mem_Alloc(sz)` |
| 13b | `src/backends/video/files/stb.c` | 63 | `#define STBI_FREE(p) free(p)` → `Mem_Free(p)` |
| 13c | `src/backends/video/files/stb.c` | 64 | `#define STBI_REALLOC(p,sz) realloc(p,sz)` → `Mem_Realloc(p,sz)` |
| 14 | `src/client/cl_image.c` | 35-37 | Idéntico a stb.c |

---

### Grupo 4 — Filesystem (FS_ListFiles / FS_FreeList)

La API de filesystem usa `calloc`/`strdup`/`malloc`/`free`. Migrar manteniendo la interfaz.

| # | Archivo | Función | Cambio |
|---|---------|---------|--------|
| 15 | `src/backends/filesystem/fs_api.c` | `FS_ListFiles()` | `calloc` → `Z_TagMalloc(..., TAG_FILESYSTEM)`, `strdup` → `Mem_StrDup` |
| 16 | `src/backends/filesystem/fs_api.c` | `FS_ListFiles2()` | `malloc`/`realloc`/`strdup` → `Z_Malloc`/`Z_Realloc`/`Mem_StrDup` |
| 17 | `src/backends/filesystem/fs_api.c` | `FS_FreeList()` | `free` → `Z_Free` |
| 18 | `src/backends/filesystem/fs_api.c` | `FS_ListMods()` | `malloc`/`strdup` → `Z_Malloc`/`Mem_StrDup`. Crear `FS_FreeModList()` o documentar dependencia en caller. |

**Callers de FS_FreeList — verificar que no haya `free` crudo**:

Buscar todos los `FS_FreeList` y verificar que el caller no haga `free` adicional. Si `FS_FreeList` ya usa `Z_Free`, el caller no debe volver a liberar.

---

### Grupo 5 — Download y red

| # | Archivo | Líneas | Cambio |
|---|---------|--------|--------|
| 19 | `src/backends/filesystem/curl/download.c` | 99, 108, 111 | `malloc`/`realloc` → `Mem_Alloc`/`Mem_Realloc` |
| 20 | `src/backends/filesystem/curl/download.c` | 206, 274, 536, 918, 946, 954, 1008, 1017 | `free` → `Mem_Free` |
| 21 | `src/backends/filesystem/curl/download.c` | 1031, 1040 | `strdup` → `Mem_StrDup`, `free` → `Mem_Free` |
| 22 | `src/backends/filesystem/curl/download.c` | 1125 | `malloc` → `Mem_Alloc` |

---

### Grupo 6 — Audio

| # | Archivo | Líneas | Cambio |
|---|---------|--------|--------|
| 23 | `src/backends/sound/music/music_main.c` | 100 | `strdup` → `Mem_StrDup` |
| 24 | `src/backends/sound/music/music_main.c` | 50, 260 | `free` → `Mem_Free` |

---

### Grupo 7 — Gráficos (buffers persistentes)

| # | Archivo | Línea | Cambio |
|---|---------|-------|--------|
| 25 | `src/backends/video/gfx_gl_pc.c` | 254 | `malloc` → `Mem_Alloc` |
| 26 | `src/backends/video/gfx_pvr_dc.c` | 84, 95, 105 | `malloc` → `Mem_Alloc`, `free` → `Mem_Free` |
| 27 | `src/client/refresh/soft/sw_main.c` | 2169 | `free(sw_rgb_buffer)` → `Mem_Free(sw_rgb_buffer)` (verificar origen de asignación) |

---

### Grupo 8 — Terceros (evaluar)

Estos archivos son librerías vendored. Sus `malloc`/`free` internos no se tocan — se configuran vía macros.

| Archivo | Estrategia |
|---------|-----------|
| `stb_image.h` | Ya configurado vía `STBI_MALLOC`/`STBI_FREE` (Grupo 3) |
| `stb_image_resize.h` | Ya usa `STBIR_MALLOC=Mem_Alloc`. Sin cambios. |
| `stb_vorbis.h` | No usa allocators externos (tiene stubs `#define malloc(s) 0`). Sin cambios. |
| `unzip.c` / `miniz_*.h` | Ya configurado vía `ALLOC`/`MZ_MALLOC`. Verificar que usen `Z_Malloc`. Si aún no, migrar macros. |

---

## Paso final: eliminar `--wrap` y `wrappers.c`

### 19. `objs_common.mk`

```makefile
# Eliminar línea 7:
# WRAP_LDFLAGS := -Wl,--wrap=malloc -Wl,--wrap=free -Wl,--wrap=calloc -Wl,--wrap=realloc

# Eliminar línea 35 (objeto):
# $(MAKRONCAST_SRC)/common/wrappers.o \
```

### 20. `Makefile`

Eliminar referencias a `$(WRAP_LDFLAGS)` en las líneas de link (80, 97 para PC; equivalentes para DC).

### 21. Eliminar archivo

```bash
rm src/common/wrappers.c
```

---

## Verificación post-migración

```bash
# 1. Compilar sin --wrap
./mkdc pc --rend gl --debug

# 2. Verificar que no hay símbolos de malloc/free en el binario
nm build/pc/debug/gl/makroncast | grep -E '\bmalloc\b|\bfree\b|\bcalloc\b|\brealloc\b'
# Solo deberían aparecer los de glibc (U malloc@@GLIBC), no __wrap_*

# 3. Verificar que ramcast recibe todas las métricas
# Ejecutar con cl_metrics_mem 1, verificar que TAG_FILESYSTEM, TAG_TEXTURE, etc. muestran actividad

# 4. Cargar boss1 y security, verificar colisiones y vid_restart

# 5. valgrind --leak-check=full para confirmar sin leaks
```

---

## Riesgos

| Riesgo | Mitigación |
|--------|-----------|
| `stb_vorbis.h` usa `malloc` internamente | Ya tiene stubs que deshabilitan allocación. Verificar. |
| `unzip.c`/`miniz` usan `malloc` vía macros propias | Verificar que sus macros (`ALLOC`, `MZ_MALLOC`) apunten a `Z_Malloc` |
| `FS_ListMods` tiene esquema complejo sin free dedicado | Migrar con cuidado, crear `FS_FreeModList` |
| `sw_rgb_buffer` origen de asignación no visible en sw_main.c | Rastrear asignación antes de migrar el `free` |

---

## Orden de aplicación

1. **Grupo 1** (triviales) — bajo riesgo, se pueden hacer todos juntos
2. **Grupo 2 + callers** (PCX_Decode) — crítico, requiere cambios coordinados en 5 archivos
3. **Grupo 3** (stb_image) — trivial
4. **Grupo 4** (filesystem) — medio, verificar callers de FS_FreeList
5. **Grupos 5-7** (resto) — bajo riesgo
6. **Grupo 8** (terceros) — verificación solamente
7. **Eliminar `--wrap` + `wrappers.c`** — paso final
8. **Verificación completa**
