# PLAN: Coronas de Luz (Lens Flares) con Preprocesado Offline (.flare)

## Resumen

Sistema de coronas luminosas (lens flares) estilo **q2p** optimizado para **Makroncast** (Sega Dreamcast / PC).

A diferencia del enfoque runtime tradicional, **las coronas se calculan en build-time** mediante un script en Python (`cook_flares.py`). El script analiza los mapas BSP, detecta superficies emisoras de luz, calcula centroides, normales, colores de texturas y asigna el `cluster` PVS de cada corona. Luego genera un archivo binario `.flare` ultra-compacto por mapa.

El motor solo lee el archivo `.flare` listo en memoria (cero cómputo en carga) y renderiza las coronas usando aceleración por hardware (GL1 en PC, PVR en Dreamcast). Se ignora completamente el Software Renderer para esta funcionalidad.

---

## 1. Archivo Binario `.flare` (Especificación del Formato)

Ubicación: `gamedata/quake2/maps/<mapname>.flare`
Estructura alineada a 32-bits (amigable para SH-4 y `ramcast`):

```c
#define MK_FLARE_MAGIC "MCFL"
#define MK_FLARE_VERSION 1

// Encabezado del archivo .flare (16 bytes)
typedef struct {
    char     magic[4];       // "MCFL"
    uint32_t version;        // 1
    uint32_t num_flares;     // Número total de coronas
    uint32_t reserved;       // Reservado (0)
} mk_flare_header_t;

// Estructura de cada corona en disco y RAM (32 bytes)
typedef struct {
    float    origin[3];      // Posición 3D (centroide desplazado en la normal)
    uint8_t  color[3];       // Color RGB (0-255, promedio de textura + gamma)
    uint8_t  size;           // Tamaño del billboard (10–35)
    float    normal[3];      // Vector normal de la superficie (para backface culling)
    uint16_t cluster;        // Cluster PVS del leaf donde reside el origen
    uint16_t flags;          // Flags reservadas (ej: FLARERF_2D_ONLY)
} mk_flare_entry_t;
```

---

## 2. Herramientas Offline (Python Toolchain)

### 2.1. Script `cook_flares.py`
Ubicación: `stuff/dreamcast/tools/python/cook_flares.py`

#### Responsabilidades:
1. **Parsear BSP v38**:
   - Leer lumps de caras, texinfo, vértices, surfedges, edges, planos, leafs y nodos.
2. **Filtrar Superficies**:
   - `texinfo.flags & SURF_LIGHT` con `value > 100`.
   - Excluir superficies invisibles o dinámicas (`SURF_SKY`, `SURF_WARP`, `SURF_TRANS33`, etc.).
   - Heurísticas de fallback para mapas vanilla (nombres de textura como `*light*`, `flats/light*`).
3. **Cálculo Geométrico**:
   - Calcular centroide 3D del polígono de la cara.
   - Extraer la normal del plano.
   - Desplazar el origen 2.0 unidades a lo largo de la normal hacia el exterior.
   - Determinar el `leaf` y `cluster` PVS correspondiente a la posición desplazada.
4. **Análisis de Color de Textura**:
   - Cargar la textura correspondiente (`.wal`, `.pcx`, `.png`).
   - Promediar píxeles RGB (descartando transparente/negro) y aplicar curva de corrección gamma.
5. **Escritura del archivo `.flare`**:
   - Generar `maps/<mapname>.flare`.

### 2.2. Integración en `mkdc`
Modificar los scripts de build/sync en Python:
- `./mkdc cook --flares`: Ejecuta `cook_flares.py` para todos los BSPs de staging.
- `./mkdc sync --flares`: Copia los archivos `.flare` a `gamedata/quake2/maps/`.

---

## 3. Integración en el Motor (Makroncast Engine C)

### 3.1. Tipos y Estado Global - `src/client/refresh/r_flare.h` & `r_flare.c` (NUEVO)

```c
// r_flare.h
#define MAX_FLARES 1024

extern mk_flare_entry_t r_flares[MAX_FLARES];
extern int r_numflares;

void R_ClearFlares(void);
void R_LoadMapFlares(const char *mapname);
```

### 3.2. Carga del archivo `.flare` en Carga de Mapa

En `RE_BeginRegistration()` / `Mod_LoadBrushModel()` (`src/client/refresh/r_main.c` / `r_model.c`):

```c
void R_LoadMapFlares(const char *mapname) {
    char name[MAX_QPATH];
    R_ClearFlares();

    Com_sprintf(name, sizeof(name), "maps/%s.flare", mapname);
    byte *buffer = NULL;
    int len = ri.FS_LoadFile(name, (void**)&buffer);

    if (len < sizeof(mk_flare_header_t)) {
        if (buffer) ri.FS_FreeFile(buffer);
        return;
    }

    mk_flare_header_t *hdr = (mk_flare_header_t*)buffer;
    if (memcmp(hdr->magic, MK_FLARE_MAGIC, 4) != 0 || hdr->version != MK_FLARE_VERSION) {
        ri.Com_Printf(PRINT_ALL, "Advertencia: %s tiene encabezado de flare inválido\n", name);
        ri.FS_FreeFile(buffer);
        return;
    }

    int count = hdr->num_flares;
    if (count > MAX_FLARES) count = MAX_FLARES;

    mk_flare_entry_t *entries = (mk_flare_entry_t*)(buffer + sizeof(mk_flare_header_t));
    memcpy(r_flares, entries, count * sizeof(mk_flare_entry_t));
    r_numflares = count;

    ri.FS_FreeFile(buffer);
    ri.Com_Printf(PRINT_ALL, "Cargadas %d coronas de luz desde %s\n", r_numflares, name);
}
```

---

## 4. Pipeline de Renderizado 3D Billboard & Lens Flare 2D

### 4.1. Culling Ultra-rápido por Frame (`r_flare.c`)

En cada frame, antes de dibujar:
1. **Rejection por PVS**: Si `r_flares[i].cluster` no está marcado en la tabla de visibilidad del frame actual (`r_novis` / PVS actual), se descarta de inmediato.
2. **Backface Culling**: `DotProduct(view_dir, r_flares[i].normal) <= 0` → Descartar.
3. **Raycast BSP / Depth Check**: Verificar si la línea de visión cámara → corona está ocluida.

### 4.2. Render Hardware (GL1 / PVR)

#### GL1 (`gl1_flare.c`)
- Dibujar billboards 3D usando `glBegin(GL_QUADS)` o batched buffers con `GL_BLEND` (`GL_ONE, GL_ONE`) aditivo.
- Dibujar elementos 2D (anillos, spots, streaks) proyectados en pantalla a lo largo del eje centro-de-pantalla → origen-de-luz.

#### Dreamcast PVR (`gfx_pvr_dc.c`)
- Enviar polígonos traslúcidos directos a la PVR en la lista `PVR_LIST_TR_POLY` con blending aditivo (`PVR_BLEND_ONE, PVR_BLEND_ONE`).

---

## 5. CVARs - `src/client/refresh/r_cvar.c`

```c
cvar_t *r_lensflare;          // 0/1 - Activa/desactiva coronas de luz
cvar_t *r_lensflare_intens;   // Factor de intensidad (default: 1.5)
cvar_t *r_lensflare_elements; // 0/1 - Activa elementos 2D (anillo/streak)
```

---

## 6. Archivos Modificados y Nuevos

### Archivos NUEVOS
- `stuff/dreamcast/tools/python/cook_flares.py` (Script preprocesador BSP en Python)
- `src/client/refresh/r_flare.h` / `r_flare.c` (Carga `.flare` y culling compartido)
- `src/client/refresh/gl1/gl1_flare.c` (Renderizador de coronas GL1 / PVR)

### Archivos MODIFICADOS
- `stuff/dreamcast/tools/python/mkdc_cook.py` (Añadir flag `--flares`)
- `stuff/dreamcast/tools/python/mkdc_sync.py` (Añadir flag `--flares` / regla de sync `.flare`)
- `src/client/refresh/r_cvar.c` (Registro de cvars)
- `src/client/refresh/gl1/gl1_main.c` (Llamada a `R_RenderFlares()` en la vista)
- `objs_common.mk` (Registro de `r_flare.o` y `gl1_flare.o`)

---

## 7. Plan de Verificación

1. **Cocinar Flares**:
   Ejecutar `./mkdc cook --flares` y verificar la generación de archivos `maps/*.flare`.
2. **Sincronizar Assets**:
   Ejecutar `./mkdc sync --flares` y comprobar que estén presentes en `gamedata/quake2/maps/`.
3. **Prueba PC (GL1)**:
   Ejecutar `./mkdc pc && ./mkdc runpc`. Comprobar aparición de coronas en mapas con luz y ajustar intensidad con `r_lensflare_intens`.
4. **Prueba Dreamcast**:
   Ejecutar `./mkdc dc && ./mkdc rundc`. Verificar rendimiento en emulador/hardware.
