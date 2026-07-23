# Análisis de Rendimiento: Core Engine (Compartido entre Renderers)

## Metodología

Análisis estático del core engine de Quake 2 (Yamagi Q2 + overrides Makroncast)
identificando funciones críticas compartidas entre ambos renderers (soft y GL).
Estas funciones se ejecutan independientemente del backend gráfico.

---

## 1. Core Math Functions — `shared.c`

Todas en `yquake2/src/common/shared/shared.c`. Se llaman desde ambos renderers,
collision, server, y game code.

| Función | Línea | Costo | Frecuencia |
|---------|-------|-------|------------|
| **`AngleVectors()`** | 100 | 6 sin/cos + ~26 FMULs | 10-100/frame |
| **`VectorNormalize()`** | 537 | sqrt() + 3 mul + división | 100s-1000s/frame |
| **`VectorNormalize2()`** | 558 | VectorCopy + VectorNormalize | 100s/frame |
| **`CrossProduct()`** | 604 | 6 FMULs + 3 FSUBs | 100s-1000s/frame |
| **`VectorMA()`** | 566 | 3 FMULs + 3 FADDs | 1000s/frame |
| **`BoxOnPlaneSide()`** | 375 | 3 FMULs + 2 FADDs (generic) | 1000s/frame |
| **`VectorLength()`** | 620 | sqrtf() | 100s/frame |
| **`DotProduct()`** | 574 | 3 FMULs + 2 FADDs (macro) | **10,000+/frame** |

### 1.1 `AngleVectors()` — el bottleneck de math más grande

**Costo**: 6 sin/cos + ~26 FMULs por llamada.
**SH-4**: No tiene sin/cos en hardware nativo. sh4zam provee `shz_sincosf_deg`
(FSCA, ~57 ciclos), pero `AngleVectors` hace 6 llamadas separadas sin usar FSCA.

**Call sites** (~10 por frame):

| Archivo | Línea | Uso |
|---------|-------|-----|
| `sw_main.c` | 1144 | RotatedBBox — AABB de bmodel rotado |
| `sw_misc.c` | 346 | Cámara soft renderer |
| `sw_alias.c` | 364 | Basis de entidad alias |
| `sw_alias.c` | 739 | Vertex lerping MD2 |
| `gl1_main.c` | 646 | Cámara GL |
| `gl1_mesh.c` | 129/425 | Vertex lerping + bbox culling GL |
| `gl1_surf.c` | 1022 | Brush model rendering GL |
| `collision.c` | 588/1156/1177 | Collision detection |

**Optimización**: Lookup table de sin/cos con interpolación lineal, o una sola
llamada a `shz_sincosf_deg` batch + reordenar cuentas para reusar resultados.

### 1.2 `VectorNormalize()` / `VectorNormalize2()`

**Costo**: sqrt() (20+ ciclos) + división (20+ ciclos) + 3 mul.
La versión `VectorNormalize2` además copia el vector antes (3 loads + 3 stores).

**Optimización**: Verificar que todos los call sites usen `shz_sqrtf` (FSQRT).
En SH-4, `rsqrts` (reciprocal sqrt approximation) + Newton-Raphson puede ser
más rápido que FSQRT + FDIV para vectores normalizados.

### 1.3 `BoxOnPlaneSide()`

**Costo**: Path genérico = 3 FMULs + 2 FADDs por plano. Se llama por cada
nodo BSP en frustum culling. Los ejes alineados están optimizados (solo 1-2 FMULs).

**Frecuencia real**: ~1000s/frame. Cada superficie visible requiere al menos
un test de culling contra 4-6 planos de frustum.

### 1.4 `DotProduct()`

**Estado actual**: Ya acelerado vía `shz_vec3_dot()` en `arch_sh4.h`, que usa
FIPR (dot product 4D, ~7 ciclos). En C puro serían ~21 ciclos (3 FMUL + 2 FADD).

**Por qué está en esta lista**: Verificar que **todos** los call sites en
`sw_rast.c`, `sw_bsp.c`, `sw_edge.c`, `collision.c` estén incluyendo
`arch_sh4.h` y no la versión C genérica. Es la función más llamada del engine.

---

## 2. Collision Detection — `collision.c`

Archivo: `yquake2/src/common/collision.c`

### 2.1 `CM_RecursiveHullCheck()` (line 889)

| Campo | Detalle |
|-------|---------|
| **Costo** | DotProduct por nodo BSP + fabs() + división para `idist` |
| **Frecuencia** | Por colisión (10s-100s/frame para player + entidades) |
| **Archivo** | `yquake2/src/common/collision.c` |

**Por qué es cara**: BSP traversal recursivo para collision detection.
Cada nodo visitado hace DotProduct y posible división. La recursión
puede visitar cientos de nodos por trace (`CM_BoxTrace`).

### 2.2 `CM_BoxTrace()` (line 1022)

Entry point: setup de extents de trace + llama a `CM_RecursiveHullCheck`.
10s-100s de llamadas por frame.

### 2.3 `CM_ClipBoxToBrush()` / `CM_TraceToLeaf()`

Test de intersección contra brushes. DotProduct por plano de brush.
Por leaf visitada en el trace.

---

## 3. Ya Acelerado vía SH4 / sh4zam (verificar cobertura)

Estas funciones ya tienen override vía `arch_sh4.h` o bridge SH-4.
La tarea pendiente es verificar que los call sites correctos estén usando
la versión acelerada y no la genérica.

| Función | Aceleración | Archivo | SH-4 |
|---------|-------------|---------|------|
| `DotProduct()` | `shz_vec3_dot()` | `arch_sh4.h` | FIPR (~7c) |
| `VectorSubtract/Add/Copy/Clear/Negate` | `shz_vec3_*` | `arch_sh4.h` | FMOV |
| `sqrtf()` | `shz_sqrtf()` | `arch_sh4.h` | FSQRT |
| `fabsf()` | `shz_fabsf()` | `arch_sh4.h` | bit-op |
| `TransformVector()` | `Bridge_CPU_TransformVector()` | `cpu_dc.c` | FTRV (~7c) |
| `ConcatTransforms()` | `Bridge_CPU_ConcatTransforms()` | `cpu_dc.c` | XMTRX |
| `RotateBmodel()` | `Bridge_CPU_RotateBmodel()` | `cpu_dc.c` | XMTRX |
| `BuildAliasTransform()` | `Bridge_CPU_BuildAliasTransform()` | `cpu_dc.c` | XMTRX |
| `Memcpy32()` | `Bridge_CPU_Memcpy32()` | `cpu_dc.c` | Store Queues |
| `LoadViewBasis()` | `Bridge_CPU_LoadViewBasis()` | `cpu_dc.c` | XMTRX rows |

### Cosas que NO están aceleradas y deberían

| Función | Razón | Propuesta |
|---------|-------|-----------|
| `AngleVectors()` | 6 sin/cos library calls | LUT sin/cos o `shz_sincosf_deg` batch |
| `VectorNormalize()` | sqrt + division | `rsqrts` + Newton-Raphson inline |
| `BoxOnPlaneSide()` | 3 FMUL + 2 FADD | SH4 tiene comparadores, branch bien predicho |
| `CrossProduct()` | 6 FMUL + 3 FSUB | `shz_vec3_cross` (FIPR + swizzle) |

---

## 4. Ranking de Prioridades (Core Engine)

| # | Función | Archivo | Ganancia estimada | Esfuerzo |
|---|---------|---------|-------------------|----------|
| 1 | **`AngleVectors()`** | `shared.c:100` | ~5-10% FPS | Bajo (LUT sin/cos) |
| 2 | **`CM_RecursiveHullCheck()`** | `collision.c:889` | ~1-2% FPS | Bajo |
| 3 | **`VectorNormalize()`** | `shared.c:537` | ~1-2% FPS | Bajo (rsqrts) |
| 4 | **Verificar DotProduct en call sites** | múltiples | ~1-5% FPS | Bajo (debug) |

---

## 5. Checklist de Verificación

- [ ] `DotProduct()` en `sw_rast.c` usa `arch_sh4.h` (no version C)
- [ ] `DotProduct()` en `sw_bsp.c` usa `arch_sh4.h` (no version C)
- [ ] `DotProduct()` en `sw_edge.c` usa `arch_sh4.h` (no version C)
- [ ] `DotProduct()` en `collision.c` usa `arch_sh4.h` (no version C)
- [ ] `DotProduct()` en `gl1_*.c` usa `arch_sh4.h` (no version C)
- [ ] `Bridge_CPU_TransformVector` se llama en vez de 3× DotProduct manual
- [ ] `Bridge_CPU_Memcpy32` se usa para memset/memcpy > 32 bytes
- [ ] `AngleVectors()` tiene lookup table sin/cos
- [ ] `VectorNormalize()` usa `rsqrts` + Newton-Raphson

---

## 6. Notas Arquitecturales SH-4

### FPU
- Doble-precision FPU, single-precision más lenta
- FMUL: 7 ciclos de latencia, 1 de throughput
- FDIV: ~20 ciclos
- FSQRT: ~20 ciclos (via `shz_sqrtf`)
- FTRV (XMTRX × vec4): ~7 ciclos
- FIPR (dot product 4D): ~7 ciclos
- FSCA (sin/cos): ~57 ciclos (disponible en sh4zam vía `shz_sincosf_deg`)

### Cache
- L1: 16KB instrucciones + 16KB datos
- L2: 128KB (Dreamcast) o 256KB (SH-4 vanilla)
- 32-byte cache lines
- Sin HW prefetcher sofisticado

### Store Queues
- 32 bytes por entrada, 8 entradas
- Escritura en ráfaga a memoria secuencial
- `Bridge_CPU_Memcpy32` ya implementado en `cpu_dc.c`
- Ideal para: memset de arrays grandes, framebuffer writes

---

## Documentos Relacionados

- [`analisis-rendimiento-soft.md`](analisis-rendimiento-soft.md) — Software renderer (per-pixel, scanline, surface cache)
- [`analisis-rendimiento-gl.md`](analisis-rendimiento-gl.md) — GL1 code compartido PC+DC (buffer, texture, mesh, surf)
- [`analisis-rendimiento-gl-dc.md`](analisis-rendimiento-gl-dc.md) — GLdc / PVR Dreamcast (internals, cost model, prioridades DC)
- [`analisis-rendimiento-pc.md`](analisis-rendimiento-pc.md) — Optimización PC (draw calls, VBO, PGO, compiler flags)
- [`plan-euler-optimization.md`](plan-euler-optimization.md) — Optimización de rotaciones Euler vía XMTRX

---

*Documento generado el 2026-07-18*
*Basado en análisis estático del código fuente de Yamagi Quake II + Makroncast*
