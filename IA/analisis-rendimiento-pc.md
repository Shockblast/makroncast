# Análisis de Rendimiento: PC (Desktop/Linux)

## Alcance

Este documento cubre optimizaciones específicas para la build de PC del engine
Makroncast (Yamagi Quake II). Se asume hardware moderno (CPU x86-64 con al menos
2 cores, GPU con OpenGL 3.3+, RAM 4GB+).

Para el código compartido entre plataformas, ver:
- [`analisis-rendimiento-motor.md`](analisis-rendimiento-motor.md) — Core engine
- [`analisis-rendimiento-gl.md`](analisis-rendimiento-gl.md) — Renderer GL1 (shared)
- [`analisis-rendimiento-soft.md`](analisis-rendimiento-soft.md) — Software renderer

---

## Perfil de Rendimiento en PC Moderno

En PC moderno, Quake 2 (incluso Yamagi Q2) es **CPU-bound** en la mayoría de
los casos. Un GPU moderno puede renderizar Quake 2 a miles de FPS si el CPU
pudiera alimentarlo. Los bottlenecks son:

1. **Single-threaded CPU** — el engine legacy no escala con múltiples cores
2. **Driver overhead** — draw calls pequeños y state changes frecuentes
3. **OpenGL 1.x legacy path** — vertex arrays client-side, sin VBO/VAO
4. **CPU-side geometry processing** — transform, lighting, lerp en CPU

---

## 1. Bottleneck Principal: Draw Call Overhead

### 1.1 El problema

Quake 2 GL1 renderer hace 200-1000+ draw calls por frame (texture chains,
entities, partículas, UI). Cada draw call en OpenGL moderno tiene overhead
de driver (~50-200µs en drivers de desktop).

Para Quake 2, esto puede significar **5-20ms por frame solo en driver overhead**,
dejando poco tiempo para el resto del frame loop.

### 1.2 Soluciones posibles

**Opción A: Instancing / Batching manual**
Agrupar draw calls por textura (Q2 ya lo hace con texture chains, pero
flushea el buffer por cada textura). Se puede mejorar:
- Aumentar `MAX_VERTICES` en PC (el buffer es pequeño para GPU moderno)
- Acumular más geometría antes de flush

**Opción B: Vertex Buffer Objects (VBO)**
Migrar de client-side vertex arrays (`glVertexPointer` + `glDrawArrays`)
a VBO (`glBindBuffer(GL_ARRAY_BUFFER)` + `glBufferData`). Esto:
- Elimina copy de datos CPU→driver por draw call
- Permite al driver optimizar la ubicación en memoria GPU
- Requiere cambios significativos en `gl1_buffer.c`

**Opción C: Vertex Array Objects (VAO)**
 encapsular estado de vertex pointer en VAOs para reducir state validation
 en el driver. Moderno pero requiere OpenGL 3.0+.

### 1.3 Prioridad de implementación

| Opción | Ganancia | Esfuerzo | Nota |
|--------|----------|----------|------|
| Aumentar MAX_VERTICES | Baja | Trivial | Ayuda marginal |
| VBO | **Alta (2-5x FPS en escenarios CPU-bound)** | Alto | Cambio grande en buffer system |
| VAO | Media | Medio | Complementario a VBO |

---

## 2. CPU-side Geometry Processing

### 2.1 Transform & Lighting (T&L) en CPU

El GL1 renderer hace T&L en CPU: `R_DrawAliasFrameLerp()` (vertex lerp +
light + color) y `R_RotateForEntity()` (matrix ops).

En PC moderno con OpenGL 3.x+, se puede delegar al GPU via shaders:
- Vertex shader para transform + lighting
- Elimina CPU vertex processing completamente
- Pero requiere migrar a shader-based pipeline (no trivial para GL1)

### 2.2 Alternativa: optimizar CPU T&L

Si no se migra a shaders:
- Pre-calcular LUT lighting (propuesto en gl.md) — aplica igual en PC
- SSE/AVX math para vector operations (DotProduct, CrossProduct, etc.)
- Usar `-march=native` para auto-vectorización del compilador

---

## 3. Software Renderer en PC

### 3.1 Relevancia

El soft renderer en PC es útil para comparación/debug, pero no es el target
principal. Sin embargo, los mismos bottlenecks de `analisis-rendimiento-soft.md`
aplican: `R_ApplyLight()` (-22% FPS), `D_DrawSpan()`, surface cache, etc.

### 3.2 SIMD opportunities

En x86-64, los loops per-pixel del soft renderer se pueden acelerar con:
- **SSE2/AVX2** para `D_DrawSpan()` (8-16 píxeles por iteración)
- **SSSE3/SSE4.1** para `R_ApplyLight()` (shuffle + blend)
- `pal_gammatable` cabe en L1 cache (64KB — justo, pero cabe)

---

## 4. Build y Configuración

### 4.1 Compilador

| Flag | Efecto |
|------|--------|
| `-march=native` | Auto-detecta CPU, activa instruction set completo |
| `-O3 -flto` | Optimización agresiva + link-time optimization |
| `-funroll-loops` | Desenrolla loops (útil para soft renderer per-pixel) |
| `-fprofile-generate` / `-fprofile-use` | PGO (Profile Guided Optimization). **Alta ganancia** para Quake 2 |

### 4.2 Ramcast en PC

Makroncast usa ramcast en PC para allocation tracking. En release, el overhead
de wrappers (`--wrap=malloc`) puede afectar performance. Evaluar si conviene
bypass ramcast en PC release build (usar malloc nativo).

| Config | RAM pool size | Nota |
|--------|---------------|------|
| `PC_RAM_MB=512` | Default | Más que suficiente para Quake 2 |
| `PC_RAM_MB=256` | Mínimo recomendado | Ahorra memoria en sistemas limitados |

### 4.3 32-bit vs 64-bit

La build 32-bit tiene ventajas:
- Menor consumo de RAM (punteros de 4 bytes vs 8)
- Mejor cache utilization
- Pero pierde acceso a registros adicionales de x86-64 (menos SIMD)

---

## 5. Renderer GL: OpenGL Moderno

### 5.1 Extensiones útiles

| Extensión | Beneficio | Esfuerzo |
|-----------|-----------|----------|
| `GL_ARB_vertex_buffer_object` | Elimina copy CPU→driver en cada draw | Alto |
| `GL_ARB_vertex_array_object` | Menos state validation en driver | Medio |
| `GL_ARB_map_buffer_range` | Streaming de vertex data eficiente | Alto |
| `GL_ARB_buffer_storage` | Buffer persistente mapeado (zero-copy) | Alto |
| `GL_ARB_debug_output` | Debug de performance de driver | Bajo |

### 5.2 Yamagi Q2 ya tiene VBO?

Yamagi Quake 2 tiene un backend GL3 que usa VBO/VAO/shader. Makroncast
está basado en el GL1 renderer legacy. Evaluar si conviene portar el
backend GL3 de Yamagi en vez de optimizar el GL1.

### 5.3 VSync y Frame Timing

| CVAR | Efecto |
|------|--------|
| `vid_vsync 0` | Desabilita VSync (máximo FPS, pero tearing) |
| `vid_vsync 1` | VSync activado (60 FPS limit, sin tearing) |
| `cl_maxfps` | Limita FPS en CPU side (útil para reducir CPU usage) |

---

## 6. Prioridades para PC

| # | Optimización | Ganancia | Esfuerzo | Dependencia |
|---|-------------|----------|----------|-------------|
| 1 | **PGO (Profile Guided Optimization)** | ~10-20% FPS | Bajo | Build system |
| 2 | **Eliminar `fflush()` en R_Bind** | ~1-5% FPS | Trivial | Código compartido |
| 3 | **`-march=native -O3 -flto`** | ~5-15% FPS | Trivial | Makefile |
| 4 | **Pre-calcular LUT alias lighting** | ~2-5% FPS | Medio | Código compartido |
| 5 | **R_BuildLightMap con LUT gamma** | ~1-3% FPS | Medio | Código compartido |
| 6 | **Pool persistente partículas** | ~1-2% FPS | Bajo | Código compartido |
| 7 | **VBO support** | ~2-5x FPS (CPU-bound) | Alto | Nuevo backend |
| 8 | **Bypass ramcast en PC release** | ~1-3% FPS | Bajo | Build config |
| 9 | **Auto-vectorización SSE/AVX** | ~5-10% FPS (soft) | Bajo | Compiler flags + refactors menores |

---

## 7. Notas sobre el Build de PC

### Render Targets

| Target | Uso | Rendimiento |
|--------|-----|-------------|
| `make pc.gl` | OpenGL 1.x | Buena compatibilidad, overhead de driver legacy |
| `make pc.soft` | Software renderer | CPU-bound, útil para debug |
| Yamagi GL3 (futuro?) | OpenGL 3.3+ | Potencialmente mucho más rápido |

### Debug vs Release

| Modo | Flags | Impacto |
|------|-------|---------|
| `debug` | `-g -DDC_DEBUG -DDEBUG_BUILD -DENABLE_METRICS=1` | ~20-50% más lento que release |
| `release` | `-O2` | Producción |

Para profiling en PC, usar `ENABLE_METRICS=1` en modo release para tener
instrumentación sin el overhead de debug symbols.

---

## Documentos Relacionados

- [`analisis-rendimiento-gl.md`](analisis-rendimiento-gl.md) — GL1 code compartido PC+DC
- [`analisis-rendimiento-gl-dc.md`](analisis-rendimiento-gl-dc.md) — GLdc / PVR Dreamcast
- [`analisis-rendimiento-motor.md`](analisis-rendimiento-motor.md) — Core engine (math, collision)
- [`analisis-rendimiento-soft.md`](analisis-rendimiento-soft.md) — Software renderer
- [`makroncast.md`](makroncast.md) — Project overview

---

*Documento generado el 2026-07-18*
