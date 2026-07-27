# Diagnóstico de Contaminación de Memoria — Makroncast

## Resumen Ejecutivo

Tras analizar exhaustivamente la arquitectura de memoria (ramcast, islas, hunk, --wrap malloc/free), el sistema de colisiones (CM_LoadMap, CM_BoxTrace, CM_RecursiveHullCheck, box hull), el pipeline de renderizado (vid_restart, RI_Init/Shutdown, RE_Init/Shutdown), y el mecanismo de reload, se identificaron **5 áreas de riesgo** que explican los 3 síntomas reportados. No es un solo bug, sino una combinación de fragilidades introducidas por la refactorización agresiva de BSS y la integración de ramcast.

---

## Síntomas Reportados

| ID | Descripción | Mapa | Ubicación |
|----|-------------|------|-----------|
| S1 | Láseres móviles colisionan en el aire como sólidos, no todos. En boss1 además el extremo B es "sólido" (te puedes subir, te desplaza, sigue haciendo daño) | boss1 | Parte final |
| S2 | Piso no responde bien a colisión: micro-saltos, como si intentara acomodarse constantemente | boss1 | Cerca del final |
| S3 | Tras `vid_restart`, partes de la geometría desaparecen cerca del jefe. Dependiendo de posición de cámara, desaparecen otras secciones | security | Zona del jefe |

---

## 1. Áreas de Riesgo Identificadas

### Riesgo A — CRÍTICO: `vid_restart` limpia y recarga el hunk innecesariamente

**Archivo**: `src/client/vid/vid.c:237-273`
**Afecta**: Ambos renderers (síntomas S1, S2, S3)
**Severidad**: Causa raíz de múltiples ventanas de corrupción — el diseño es incorrecto

#### El problema de fondo

`vid_restart` existe para reiniciar el **contexto gráfico** (GPU/GL context, ventana SDL, texturas GL). El mapa no cambió. Los datos de colisión y modelo BSP en RAM **siguen siendo válidos**. Sin embargo, el código actual **limpia el hunk, borra la caché de modelos, y re-parsea el BSP desde disco** como si fuera un cambio de nivel.

```
vid_restart path ACTUAL (roto):
  VID_Shutdown()
    → RI_Shutdown()
      → Mod_FreeAll()          ← borra mod_known[] (modelos cacheados)
      → Cmd_RemoveCommand()    ← riesgo de corrupción de cmd list
  VID_Init()
  Mem_ClearIsland(hunk_island) ← BORRA todo (colisión + modelo BSP)
  CM_LoadMap()                 ← re-parsea BSP colisión desde disco
  CL_PrepRefresh()
    → RE_BeginRegistration()
      → Mod_ForName()          ← NO encuentra nada en mod_known[] (borrado)
      → recarga TODO el BSP desde disco (ventanas de corrupción)
```

**Cada paso de recarga es una ventana donde `CM_HeadnodeForBox` puede escribir en memoria reutilizada** (ver Riesgo B), corrompiendo datos de colisión o renderizado.

#### El diseño correcto

`vid_restart` debería **preservar** el hunk y `mod_known[]`, aprovechando que:

1. `mod_known[]` está en `globals_island` (no se limpia nunca) — sobrevive al restart
2. El hunk contiene los datos correctos del mapa actual — no hay que recargarlos
3. `Mod_ForName()` busca por nombre en `mod_known[]` y retorna inmediatamente si encuentra coincidencia
4. Lo ÚNICO que se pierde con la destrucción del contexto GL son las texturas GPU, que `CL_PrepRefresh` ya re-registra correctamente

```
vid_restart path CORRECTO:
  VID_Shutdown()
    → RI_Shutdown() sin Mod_FreeAll()  ← preserva mod_known[]
    → sin Cmd_RemoveCommand            ← sin riesgo de corrupción
  VID_Init()                            ← solo recrea GL context + ventana
  // sin Mem_ClearIsland                ← hunk intacto
  // sin CM_LoadMap                     ← colisión intacta
  CL_PrepRefresh()
    → RE_BeginRegistration()
      → Mod_ForName("maps/security.bsp")
        → strcmp en mod_known[] → ¡MATCH!
        → retorna inmediatamente (sin tocar disco, sin tocar hunk)
      → R_RegisterModel para cada modelo de entidad
        → todos en caché, solo re-registran texturas en nuevo contexto GL
```

Esto elimina DE RAÍZ todas las ventanas de corrupción del Riesgo B, el Riesgo D, y la doble limpieza/recarga de los Riesgos A y B. Cero asignaciones en el hunk durante `vid_restart`.

#### Qué SÍ necesita reiniciarse (y ya se maneja correctamente)

| Recurso | ¿Se pierde al destruir GL context? | ¿Quién lo reinicia? |
|---------|-----------------------------------|---------------------|
| Texturas GL | Sí | `CL_PrepRefresh` → `R_RegisterModel` → `GL_FindImage` |
| Lightmap atlas | Sí | `LM_BeginBuildingLightmaps` → `glTexImage2D` |
| UI atlas | Sí | `Draw_InitLocal` → `R_InitAtlas` |
| Surface cache (soft) | Sí (depende de framebuffer) | `R_InitCaches` desde `R_NewMap`/`R_InitGraphics` |
| Vértices/índices GL buf | No (en globals_island) | Se reusan (`R_InitGLBuffer` detecta no-NULL) |
| `mod_known[]` | No (en globals_island) | NO debe limpiarse |
| Datos BSP en hunk | No (en hunk_island) | NO debe limpiarse |
| Datos colisión en hunk | No (en hunk_island) | NO debe limpiarse |

---

### Riesgo B — CRÍTICO: `CM_HeadnodeForBox` escribiendo en memoria reutilizada durante transiciones de mapa

**Archivos**: `src/common/collision.c:397-414`, `src/server/sv_world.c:557`
**Afecta**: Ambos renderers (síntomas S1, S2, posiblemente S3)
**Severidad**: Corrupción silenciosa de datos arbitrarios en el hunk

`CM_HeadnodeForBox` escribe 12 valores `float` en `box_planes[0..11].dist` **cada frame** para cada entidad no-BSP. `box_planes` apunta a `&map_planes[numplanes]`.

```c
// collision.c:397-414
int CM_HeadnodeForBox(vec3_t mins, vec3_t maxs)
{
    box_planes[0].dist = maxs[0];
    box_planes[1].dist = -maxs[0];   // ← ESCRITURA INCONDICIONAL
    // ... 12 escrituras float en total
    box_planes[11].dist = -mins[2];

    return box_headnode;  // ← si es -1, se ignora en CM_BoxTrace:1045
}
```

Durante la recarga de mapa en `CM_LoadMap`:
1. `numplanes = 0` (línea 1756)
2. `Mem_ClearIsland(hunk_island)` (línea 1785) — `map_planes` ahora es puntero dangling
3. `box_planes = &map_planes[0]` — **sigue apuntando al hunk viejo** (seteado en `CM_InitBoxHull:327`)
4. Si cualquier entidad se mueve entre paso 2 y `CM_InitBoxHull()` (línea 1830), `CM_HeadnodeForBox` escribe en memoria que puede haber sido reasignada para otros fines

Aunque `box_headnode = -1` protege contra **usar** el headnode incorrecto (guard en `CM_BoxTrace:1045`), **las escrituras a `box_planes[i].dist` ocurren de todos modos** antes de que el guard evalúe.

**Esto corrompería silenciosamente datos arbitrarios en el hunk**, potencialmente:
- Planos de colisión (causando láseres "sólidos" — S1)
- Distancias de planos de piso (causando micro-saltos — S2)
- Datos de renderizado (causando geometría faltante — S3)

**Verificación**:
```c
// En CM_HeadnodeForBox, al inicio:
if (box_headnode < 0 || !map_planes || numplanes == 0) {
    Com_Printf("WARNING: CM_HeadnodeForBox called with invalid state: "
               "box_headnode=%d, map_planes=%p, numplanes=%d\n",
               box_headnode, (void*)map_planes, numplanes);
    return 0;  // evitar la escritura
}
```

---

### Riesgo C — ALTO (Dreamcast, sin verificar): `cplane_t` (20 bytes) en arrays — alineación

**Archivo**: `src/common/header/shared.h:159-166`
**Afecta**: Potencialmente Dreamcast/SH-4. **No explica los síntomas en PC** (x86 tolera accesos no alineados), pero **no se ha verificado en DC**.
**Severidad**: Podría causar datos de colisión incorrectos en SH-4

```c
typedef struct cplane_s {
    vec3_t normal;   // 12 bytes (3 floats de 4 bytes cada uno)
    float dist;      // 4 bytes
    byte type;       // 1 byte
    byte signbits;   // 1 byte
    byte pad[2];     // 2 bytes — padding explícito
} cplane_t;          // total = 20 bytes
```

`map_planes = Hunk_Alloc((count + 12) * sizeof(cplane_t))` garantiza que `map_planes[0]` esté alineado a 32 bytes. Pero:

| Elemento | Offset | ¿Alineado a 32? | ¿Alineado a 4? |
|----------|--------|-----------------|----------------|
| [0] | 0 | ✅ Sí | ✅ Sí |
| [1] | 20 | ❌ No | ✅ Sí |
| [2] | 40 | ❌ No | ✅ Sí |

**PC (x86)**: Acceso `float` no alineado es legal y correcto. **Este riesgo NO explica los síntomas en PC.**

**Dreamcast (SH-4)**: Accesos `float` no alineados causan traps. Podría causar datos incorrectos en colisiones si `CPU_Memcpy32` (Store Queues) se usa directamente sobre arrays de `cplane_t` con offset no alineado a 32 bytes. El fallback a `memcpy` en `Mem_CopySQ` mitiga esto parcialmente.

**Verificación (solo DC)**:
```c
// Después de CMod_LoadPlanes en collision.c:1469
for (int i = 0; i < count + 12; i++) {
    if (((uintptr_t)&map_planes[i] & 3) != 0) {
        Com_Error(ERR_FATAL, "cplane_t[%d] misaligned", i);
    }
}
```

---

### Riesgo D — ALTO: `Cmd_RemoveCommand` en `RI_Shutdown` del renderer GL1

**Archivos**: `src/client/refresh/gl1/gl1_main.c:1497-1500`, `src/client/refresh/soft/sw_main.c:395-405`
**Afecta**: Renderer GL1 (el primario). Síntoma S3 en GL.
**Severidad**: Posible corrupción de lista de comandos — el renderer software ya aplicó el fix

El renderer **GL1** llama explícitamente durante `RI_Shutdown`:
```c
// gl1_main.c:1497-1500
ri.Cmd_RemoveCommand("modellist");
ri.Cmd_RemoveCommand("screenshot");
ri.Cmd_RemoveCommand("imagelist");
ri.Cmd_RemoveCommand("gl_strings");
```

El renderer **software** tuvo este mismo código pero fue **comentado explícitamente** con esta justificación (`sw_main.c:396-404`):
```c
// DC Fix: Do not remove commands during renderer restart.
// Cmd_RemoveCommand involves freeing memory nodes in the command list,
// which seems to be causing corruption or breaking the list chain
// (losing 'map', 'vid_restart', etc).
// Since Cmd_AddCommand handles duplicates safely (by ignoring them),
// we can skip removal.
```

`Cmd_RemoveCommand` hace `Z_Free(cmd)` en un nodo de lista enlazada (`cmdparser.c:756-781`). En sí mismo no es peligroso (la remoción ocurre fuera de cualquier traversal de comandos). Pero si hay corrupción de heap subyacente (del Riesgo B), la operación `Z_Free` podría propagar la corrupción a la lista de comandos, causando pérdida de comandos como `map` o `vid_restart`.

Dado que `Cmd_AddCommand` ya ignora duplicados (`cmdparser.c:736-737`), no hay razón para removerlos durante shutdown.

**Mitigación**: Comentar los 4 `Cmd_RemoveCommand` en `RI_Shutdown`, igual que en el renderer software.

---

### Riesgo E — MEDIO: `__wrap_free` en PC sin guarda + bug cross-allocator en `cin.c`

**Archivos**: `src/common/wrappers.c:55-68`, `src/backends/video/files/cin.c:868,873`
**Afecta**: Solo PC
**Severidad**: Leaks garantizados + corrupción potencial por bug en `cin.c`

#### Problema 1: `__wrap_free` en PC no tiene guarda

En PC (sin `#ifdef PLATFORM_DC`), `__wrap_free` se compila así:
```c
void __wrap_free(void *ptr) {
    // (todo el bloque #ifdef PLATFORM_DC está ausente)
    Mem_Free(ptr);  // ← INCONDICIONAL, sin verificar procedencia
}
```

Cuando `strdup()` o `realpath()` internamente usan glibc `malloc` (no wrappeado, porque son símbolos ya resueltos en libc), y luego el código llama `free()` → `__wrap_free` → `Mem_Free`, ramcast rechaza el puntero (fuera de su pool) → **memory leak**.

#### Problema 2: BUG en `cin.c` — `Z_Free` sobre puntero de `malloc`

**Archivo**: `src/backends/video/files/cin.c:868,873`

```c
// cin.c:857-873
SCR_LoadImageWithPalette(filename, &data, &palette_in, ...);
// → PCX_Decode() internamente usa malloc() para *data y *palette_in
// → stbi_load_from_memory() con STBI_MALLOC=malloc también usa malloc()

if (palette_in) {
    *palette = Z_Malloc(768);
    Z_Free(palette_in);    // ← linea 868: BUG! malloc() → Z_Free()
}

pic = Mem_Alloc(...);
Mem_Copy(pic, data, ...);
Z_Free(data);              // ← linea 873: BUG! malloc() → Z_Free()
```

**Con `--wrap` activo**: `malloc` → `__wrap_malloc` → `Mem_Alloc`, y `Z_Free` → `Mem_Free`. Ambos van a ramcast. **Funciona por accidente.**

**Sin `--wrap`**: `malloc` → glibc, `Z_Free` → ramcast. **Crash o corrupción.**

Este es el **único caso en todo el código** donde se mezclan los allocadores de forma incorrecta.

#### Resto del código: consistente

- `palette.c`, `stb.c`, `sw_main.c`: `malloc` → `free`, `Z_Malloc` → `Z_Free`, correctamente emparejados
- `cmdparser.c`: `malloc` → `free` en scope local, correcto
- `fs_api.c`: `malloc`/`strdup` → `FS_FreeList` con `free`, correcto
- `download.c`, `music_main.c`, `g_main.c`: `strdup` → `free`, correcto

#### Estrategia recomendada: arreglar `cin.c` y eliminar `--wrap`

1. **Fix `cin.c`**: cambiar `Z_Free(data)` → `free(data)` y `Z_Free(palette_in)` → `free(palette_in)` (líneas 868, 873)
2. **Mover stb_image en PC a `Mem_Alloc`/`Mem_Free`**: como ya hace `stb_image_resize` (`STBIR_MALLOC=Mem_Alloc`), cambiar `STBI_MALLOC=malloc` por `STBI_MALLOC=Mem_Alloc` en `stb.c:62` y `cl_image.c:35`
3. **Eliminar `--wrap` del linker** en `objs_common.mk:7`

Resultado:
- `malloc`/`free`/`strdup` → glibc (sin interferencia)
- `MEM_*`/`Z_*`/`Hunk_*` → ramcast (control explícito)
- Sin Riesgo E, sin magia de linker, arquitectura limpia

---

## 2. Mecanismo de Corrupción: Hipótesis Unificada

La hipótesis más probable que explica los tres síntomas simultáneamente:

```
Fase 1: vid_restart se ejecuta (usuario teclea "vid_restart" o el engine lo dispara)
        → VID_Shutdown() → RI_Shutdown() → Mod_FreeAll() borra mod_known[]
        → Mem_ClearIsland(hunk_island) borra colisión + modelo BSP
        → CM_LoadMap() re-parsea el BSP desde cero

Fase 2: Durante la recarga, CM_HeadnodeForBox es llamado por entidades activas
        con box_planes apuntando a memoria ya reutilizada/sobrescrita
        → Escribe 12 floats en ubicación arbitraria del hunk

Fase 3: Esos floats sobreescriben parte de map_planes (planos de colisión)
        o parte de los datos de renderizado (vértices, superficies, PVS)

Fase 4: Si se corrompieron planos de colisión:
        → CM_RecursiveHullCheck interpreta normales/distances incorrectos
        → Aparecen superficies sólidas fantasma (láseres "sólidos" — S1)
        → Planos de piso con distancia incorrecta (micro-saltos — S2)

Fase 5: Si se corrompieron datos de PVS o superficies de renderizado:
        → R_MarkLeaves marca hojas incorrectas
        → R_RecursiveWorldNode salta nodos que deberían ser visibles
        → Geometría desaparece según posición de cámara (S3)
```

**Nota**: Esta corrupción ocurre durante `vid_restart`, pero sus efectos persisten hasta el siguiente cambio de nivel porque la corrupción queda grabada en el hunk. Por eso los láseres y el piso se comportan mal incluso sin haber ejecutado `vid_restart` recientemente — la corrupción pudo ocurrir en un `vid_restart` anterior y permanecer latente en los datos del hunk.

### Por qué es inconsistente (no siempre reproducible)

- La corrupción depende del **orden de asignación** en el hunk (bump allocator secuencial)
- Diferentes mapas tienen diferente cantidad de datos de colisión y modelo
- La posición exacta donde `CM_HeadnodeForBox` escribe depende de qué entidades están activas durante la transición
- En boss1, la disposición de memoria hace que los floats corrompan planos de colisión
- En security, la disposición hace que corrompan datos de PVS/visibilidad
- Si no se ha ejecutado `vid_restart` en la sesión actual, la corrupción puede provenir de una sesión anterior (poco probable con bump allocator fresco) o de un cambio de nivel que también pasa por `CM_LoadMap`

---

## 3. Plan de Corrección por Prioridad

### Fase 1 — CRÍTICO: Eliminar limpieza/recarga del hunk en `vid_restart` (Riesgo A)

**Principio**: `vid_restart` solo necesita recrear el contexto gráfico. El mapa no cambió, el hunk y `mod_known[]` siguen siendo válidos. No limpiar ni recargar.

#### Cambio 1a: `src/client/vid/vid.c` — Eliminar `Mem_ClearIsland` y `CM_LoadMap`

```c
// En VID_CheckChanges(), eliminar estas líneas del path vid_restart:
// Mem_ClearIsland(hunk_island);                          ← ELIMINAR
// CM_LoadMap(bsp_path, false, &checksum);                ← ELIMINAR

// El hunk ya contiene los datos correctos del mapa actual.
// CM_LoadMap solo debe llamarse en cambio de nivel, no en vid_restart.
```

#### Cambio 1b: `src/client/refresh/gl1/gl1_main.c` y `src/client/refresh/soft/sw_main.c` — No llamar `Mod_FreeAll()` durante `RI_Shutdown`/`RE_Shutdown`

```c
void RI_Shutdown(void)
{
    // ... limpiar recursos GPU ...
    LM_FreeLightmapBuffers();
    // Mod_FreeAll();            ← ELIMINAR o condicionar
    R_ShutdownAtlas();
    R_ShutdownRendererImages();
    R_ShutdownImages();
    // ...
}
```

`Mod_FreeAll()` borra `mod_known[]` y fuerza la recarga completa en `CL_PrepRefresh`. Si `mod_known[]` se preserva, `Mod_ForName()` encuentra los modelos por nombre y retorna instantáneamente sin tocar el hunk.

#### Cambio 1c (opcional): Flag para distinguir `vid_restart` de shutdown real

```c
// En vid.c:
qboolean vid_restart_in_progress = false;

void VID_CheckChanges(void) {
    if (vid_restart_state == RESTART_FULL) {
        vid_restart_in_progress = true;
        VID_Shutdown();
        VID_Init();
        vid_restart_in_progress = false;
        // sin clear, sin CM_LoadMap
        cl.refresh_prepped = false;
    }
}
```

Y en `RI_Shutdown`:
```c
if (!vid_restart_in_progress) {
    Mod_FreeAll();  // solo en shutdown real (cambio de nivel)
}
```

**Impacto**: Elimina de raíz TODAS las ventanas de corrupción del hunk durante `vid_restart`. Cero asignaciones, cero clears, cero recargas. Los modelos y la colisión se preservan intactos. `CL_PrepRefresh` solo re-registra texturas en el nuevo contexto GL.

---

### Fase 2 — CRÍTICO: Agregar guard en `CM_HeadnodeForBox` (Riesgo B)

**Archivo**: `src/common/collision.c:397`

Aunque la Fase 1 elimina las ventanas de corrupción en `vid_restart`, el Riesgo B sigue existiendo durante cambios de nivel reales (donde `CM_LoadMap` sí debe limpiar y recargar). Agregar un guard temprano:

```c
int CM_HeadnodeForBox(vec3_t mins, vec3_t maxs)
{
    // Guard: evitar escritura si el box hull no está inicializado
    if (box_headnode < 0 || !box_planes || !map_planes)
    {
        return 0;  // world node como fallback seguro
    }

    box_planes[0].dist = maxs[0];
    box_planes[1].dist = -maxs[0];
    // ... resto del código sin cambios
}
```

**Impacto**: Previene la escritura ciega en `box_planes` durante la ventana entre `Mem_ClearIsland` y `CM_InitBoxHull` en cambios de nivel.

---

### Fase 3 — ALTO: Comentar `Cmd_RemoveCommand` en GL1 (Riesgo D)

**Archivo**: `src/client/refresh/gl1/gl1_main.c:1497-1500`

El renderer **GL1 es el primario** y es el que está activo cuando ocurren los síntomas en PC. Aplicar el mismo fix que ya tiene el renderer software:

```c
void RI_Shutdown(void)
{
    // DC Fix: Do not remove commands during renderer restart.
    // Cmd_RemoveCommand involves freeing memory nodes in the command list,
    // which can cause corruption. Cmd_AddCommand handles duplicates safely.
    // ri.Cmd_RemoveCommand("modellist");
    // ri.Cmd_RemoveCommand("screenshot");
    // ri.Cmd_RemoveCommand("imagelist");
    // ri.Cmd_RemoveCommand("gl_strings");
    
    LM_FreeLightmapBuffers();
    // ... resto sin cambios
}
```

**Impacto**: Elimina un vector de corrupción de lista de comandos. Los comandos se re-registran en `RI_Init` sin problema porque `Cmd_AddCommand` ignora duplicados.

---

### Fase 4 — Recomendado: Eliminar `--wrap` del linker (Riesgo E)

**Principio**: Tras la refactorización, toda la gestión de memoria intencional usa `MEM_*`/`Z_*`/`Hunk_*`. Los `--wrap` son un vestigio que crea más problemas de los que resuelve (Riesgo E). Eliminarlos requiere 3 pasos:

#### Paso 4a: Arreglar `cin.c` — bug cross-allocator

**Archivo**: `src/backends/video/files/cin.c:868,873`

```c
// Cambiar Z_Free por free (el puntero viene de malloc vía PCX_Decode/stbi):
if (palette_in) {
    *palette = Z_Malloc(768);
    free(palette_in);        // ← era Z_Free, incorrecto sin --wrap
}
// ...
free(data);                  // ← era Z_Free, incorrecto sin --wrap
```

Este es el **único lugar** en todo el código donde se pasa un puntero de `malloc` a `Z_Free`. Con `--wrap` funciona por accidente (ambos van a ramcast). Sin `--wrap`, crashea.

#### Paso 4b: Mover stb_image a `Mem_Alloc`/`Mem_Free`

**Archivos**: `src/backends/video/files/stb.c:62`, `src/client/cl_image.c:35`

```c
// Actualmente (usa --wrap para rutear malloc→ramcast):
#define STBI_MALLOC(sz)    malloc(sz)
#define STBI_FREE(p)       free(p)

// Cambiar a (explícito, sin depender de --wrap):
#define STBI_MALLOC(sz)    Mem_Alloc(sz)
#define STBI_FREE(p)       Mem_Free(p)
```

Esto iguala el comportamiento de `stb_image_resize.h` que ya usa `STBIR_MALLOC=Mem_Alloc`.

#### Paso 4c: Eliminar `--wrap` del linker

**Archivo**: `objs_common.mk:7`

```makefile
# Eliminar esta línea:
# WRAP_LDFLAGS := -Wl,--wrap=malloc -Wl,--wrap=free -Wl,--wrap=calloc -Wl,--wrap=realloc
```

Y eliminar las referencias a `WRAP_LDFLAGS` en el `Makefile` (líneas 80, 97).

También se puede eliminar `src/common/wrappers.c` completo y su entrada en `objs_common.mk:35`.

**Impacto**: Arquitectura de memoria limpia — `malloc`/`free`/`strdup` van a glibc, `MEM_*`/`Z_*`/`Hunk_*` van a ramcast. Sin interferencia del linker, sin Riesgo E, sin leaks por `strdup`→`Mem_Free`.

---

### Fase 5 — Pendiente verificación DC: Alineación de `cplane_t` (Riesgo C)

**Archivo**: `src/common/header/shared.h:159`
**Plataforma**: Dreamcast/SH-4. En PC no causa los síntomas, pero **no se ha verificado en DC**.

`cplane_t` mide 20 bytes. En arrays asignados con `Hunk_Alloc`, solo el elemento `[0]` está alineado a 32 bytes. Los elementos `[1..N]` están alineados a 4 bytes.

En **PC (x86)**: el acceso `float` no alineado es legal y correcto. Descartado como causa de los síntomas reportados.

En **Dreamcast (SH-4)**: el acceso `float` requiere alineación a 4 bytes, que `cplane_t` sí cumple (offsets 0, 4, 8, 12, 16 son múltiplos de 4). El requisito de 32 bytes es solo para Store Queues. Verificar si `CPU_Memcpy32` se llama sobre arrays de `cplane_t` con offset no alineado a 32 bytes. Si `Mem_CopySQ` hace fallback silencioso a `memcpy`, el riesgo es bajo. Si no, podría manifestar síntomas similares o peores en DC.

---

## 4. Diagrama de Flujo de Memoria

```
┌─────────────────────────────────────────────────────────────────┐
│                        RAMCAST POOL                             │
│  (posix_memalign en PC, sbrk+align en DC — 32-byte aligned)    │
│                                                                 │
│  ┌──────────────────┐  ┌──────────────────────────────────┐    │
│  │ globals_island   │  │         MANAGED HEAP              │    │
│  │ (STATIC)         │  │  (Mem_Alloc/Mem_Free/Mem_Realloc) │    │
│  │                  │  │                                    │    │
│  │ • mod_known[512] │  │  • Z_Malloc/Z_TagMalloc          │    │
│  │ • gl_buf (vtx,   │  │  • Z_Free/Z_FreeTags             │    │
│  │   tex, clr, idx) │  │  • Cmd_AddCommand nodes          │    │
│  │ • scrap_texels   │  │  • strdup (via __wrap_malloc)    │    │
│  │ • s_lerped       │  │  • FS_LoadFile buffers           │    │
│  └──────────────────┘  └──────────────────────────────────┘    │
│                                                                 │
│  ┌──────────────────────────────────────────────────────────┐   │
│  │ hunk_island (TRANSIENT — se limpia en cada mapa)         │   │
│  │                                                          │   │
│  │  Offset 0                                                │   │
│  │  ├─ [CM_LoadMap] Datos de colisión:                      │   │
│  │  │   map_planes, map_nodes, map_brushes, map_leafs,     │   │
│  │  │   map_visibility, pvsrow, phsrow, etc.               │   │
│  │  │   + box hull (+6 nodes, +12 planes, +1 brush, etc.)  │   │
│  │  │                                                      │   │
│  │  ├─ [Mod_LoadBrushModel] Datos de modelo BSP:            │   │
│  │  │   vertices, edges, surfedges, texinfo, surfaces,     │   │
│  │  │   lightdata, leafs, nodes, marksurfaces, submodels   │   │
│  │  │                                                      │   │
│  │  └─ [Software Renderer Init] Buffers del renderer:       │   │
│  │      sorted_surfaces, bverts, bedges, sc_base            │   │
│  │      (asignados con Mem_IslandAlloc directo,            │   │
│  │       NO pasan por Hunk_Begin/Hunk_End)                  │   │
│  └──────────────────────────────────────────────────────────┘   │
└─────────────────────────────────────────────────────────────────┘
```

**Nota crítica**: El hunk es un bump allocator secuencial. `Mem_ClearIsland` solo pone `used = 0`. La memoria física sigue mapeada y los punteros anteriores siguen siendo direcciones válidas (aunque lógicamente liberadas). La siguiente asignación empieza desde offset 0 y sobrescribe.

---

## 5. Resumen de Archivos Involucrados

| Archivo | Riesgo | Rol |
|---------|--------|-----|
| `src/common/wrappers.c` | E | `--wrap malloc/free/calloc/realloc` — sin guarda PC |
| `src/common/collision.c` | A, B, C | `CM_LoadMap`, `CM_HeadnodeForBox`, `CM_InitBoxHull`, `CMod_LoadPlanes` |
| `src/common/memory.c` | A | `Hunk_Begin_f`, `Hunk_Alloc_f`, `Hunk_End_f` |
| `src/common/header/memory.h` | — | Macros `Hunk_Alloc`, `Hunk_Free`, `Z_Free`, `Z_TagMalloc` |
| `src/common/header/shared.h` | C | `cplane_t` struct (20 bytes) — riesgo en SH-4, descartado en PC |
| `src/client/vid/vid.c` | A | `VID_CheckChanges` — limpia y recarga el hunk innecesariamente en `vid_restart` |
| `src/client/refresh/gl1/gl1_main.c` | A, D | `RI_Shutdown` — `Mod_FreeAll()` + `Cmd_RemoveCommand` destructivos en restart |
| `src/client/refresh/soft/sw_main.c` | A | `RE_Init` asigna en hunk; `R_UnRegister` fix de Cmd_RemoveCommand ya aplicado |
| `src/client/refresh/soft/sw_surf.c` | A | `R_InitCaches` — `Mem_IslandAlloc` directo |
| `src/client/refresh/soft/sw_bsp.c` | A | `R_InitBSP` — `Mem_IslandAlloc` directo |
| `src/client/refresh/soft/sw_edge.c` | A | `R_InitEdges` — `Mem_IslandAlloc` directo |
| `src/client/refresh/r_model.c` | — | `Mod_LoadBrushModel`, `RE_BeginRegistration`, `Mod_FreeAll` |
| `src/client/refresh/gl1/gl1_surf.c` | — | `R_MarkLeaves`, `R_RecursiveWorldNode` (PVS rendering) |
| `src/client/cl_view.c` | — | `CL_PrepRefresh` |
| `src/common/cmdparser.c` | D | `Cmd_RemoveCommand`, `Cmd_AddCommand` |
| `src/server/sv_world.c` | B | `SV_HullForEntity` → `CM_HeadnodeForBox` |
| `src/backends/ram/ram_main.c` | — | Creación de islas (`hunk_island`, `globals_island`) |
| `libramcast: src/island.c` | A | `Mem_ClearIsland`, `Mem_IslandAlloc` |
| `libramcast: src/managed.c` | E | `Mem_Alloc`, `Mem_Free` — validación de alineación |

---

## 6. Verificaciones para Desarrollo

### Después de aplicar Fases 1-3:

```bash
# Compilar y ejecutar en PC con el mapa boss1
./mkdc pc --rend soft --debug
# Navegar al final de boss1, verificar láseres y piso
# Ejecutar vid_restart, verificar que geometría no desaparezca

# Repetir con security
./mkdc pc --rend soft --debug  
# Ir a la zona de láseres y a la zona del jefe
# Ejecutar vid_restart, verificar geometría

# Verificar que vid_restart es rápido (sin recarga de BSP)
# Verificar que no hay mensajes de "WARNING: CM_HeadnodeForBox called with invalid state"
```

### Instrumentación de debug sugerida:

```c
// En vid.c, VID_CheckChanges — verificar que NO se llama clear/load:
Com_Printf("[VID] restart: preserving hunk (used=%zu), skipping clear+reload\n",
           MEM_GetIslandUsed(TAG_MAP));

// En collision.c, CM_HeadnodeForBox — verificar guard:
if (box_headnode < 0 || !box_planes || !map_planes) {
    static int warn_count = 0;
    if (warn_count++ < 5) {
        Com_Printf("WARNING: CM_HeadnodeForBox called with invalid state: "
                   "box_headnode=%d, map_planes=%p, numplanes=%d\n",
                   box_headnode, (void*)map_planes, numplanes);
    }
    return 0;
}

// En r_model.c, Mod_ForName — verificar cache hit en vid_restart:
if (mod_known[i].name[0] && !strcmp(mod->name, mod_known[i].name)) {
    Com_Printf("[MOD] vid_restart cache hit: %s (no reload)\n", mod->name);
    // ...
}
```

---

## 7. Conclusión

### Contexto corregido

Los síntomas ocurren en **PC con renderer OpenGL (GL1)**, no en Dreamcast ni software. Esto descarta el Riesgo C (alineación `cplane_t` en SH-4) como causa. El foco está en los Riesgos A, B, D y E.

### Problema raíz

`vid_restart` trata el reinicio del contexto gráfico como si fuera un cambio de nivel: limpia el hunk, borra `mod_known[]` con `Mod_FreeAll()`, y re-parsea el BSP desde disco con `CM_LoadMap()`. En el modelo antiguo (arrays estáticos en BSS), esto era inofensivo porque los datos nunca se "perdían". En el modelo nuevo (asignación dinámica vía hunk/ramcast), cada clear + reload crea una **ventana de corrupción** donde `CM_HeadnodeForBox` escribe 12 floats en memoria reutilizada del hunk, corrompiendo planos de colisión o datos de renderizado.

### La solución

**`vid_restart` no debe tocar el hunk ni `mod_known[]`.** El mapa no cambió. Solo necesita recrear el contexto GL. El hunk y la caché de modelos se preservan intactos, y `CL_PrepRefresh` encuentra todo en caché sin tocar disco.

### Cambios concretos por prioridad

| Prioridad | Fase | Qué | Plataforma |
|-----------|------|-----|------------|
| CRÍTICO | 1 | Eliminar `Mem_ClearIsland` + `CM_LoadMap` + `Mod_FreeAll` del path `vid_restart` | PC + DC |
| CRÍTICO | 2 | Agregar guard en `CM_HeadnodeForBox` para `box_headnode < 0` | PC + DC |
| ALTO | 3 | Comentar `Cmd_RemoveCommand` en `RI_Shutdown` de GL1 | PC + DC |
| ALTO | 4 | Arreglar `cin.c` + eliminar `--wrap` del linker | Principalmente PC |
| PENDIENTE | 5 | Verificar alineación `cplane_t` + `CPU_Memcpy32` en SH-4 | DC (sin verificar) |

**PC/GL1**: Las Fases 1-4 atacan el mecanismo raíz. Fase 4 elimina los `--wrap` que son la causa del Riesgo E.
**Dreamcast**: Mismas fases aplican, más verificación de la Fase 5.
