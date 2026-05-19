# Makroncast - Roadmap & TODOs

## Dreamcast Optimizations Pending
### `models.c` (Tier 4 Override Candidate)
El archivo base de Yamagi (`yquake2/src/client/refresh/files/models.c`) actualmente carga los modelos 3D, sprites y el mundo estático (BSP). Esta es la lista de intervenciones críticas a programar a futuro para reducir el *"Loading..."* y raspar ciclos a la CPU (SH-4):

- [x] **Inyección de Prefetching en BSP**: ¡Completado! Se ha implementado en `Mod_PointInLeaf` dentro de `models.c`, inyectando `pref()` en los nodos hijos mientras se calcula el plano, eliminando latencia en el recorrido del mapa.
- [x] **Erradicar los bucles Endian**: ¡Completado! Se han eliminado las conversiones redundantes en `Mod_LoadVertexes` (utilizando ahora `Sys_SQCopy` para ráfagas de 32 bytes) y en la carga de nodos/planos, aprovechando que el SH-4 es Little Endian nativo.
- [x] **Implementar Store Queues (`sq_cpy`) para Vértices**: ¡Implementado! Se ha integrado `Sys_SQCopy` (basado en `sh4zam`) para la carga de vértices en `Mod_LoadVertexes`, permitiendo transferencias de ráfaga de 32 bytes que optimizan el ancho de banda hacia la memoria RAM.
- [x] **Alineación de Hunks (EN OBSERVACION) (`YQ2_ALIGNAS_SIZE`)**: ¡Implementado! Se han alineado `mnode_t` y `mleaf_t` a 32 bytes en `r_shared.h`. Esto garantiza que los nodos y hojas del BSP coincidan con las líneas de caché de la CPU SH-4, eliminando latencias por desalineación durante el recorrido del mapa.

### `common.c` (Tier 4 Override Candidate)
El puente base de Yamagi para impresiones de consola y errores (`yquake2/src/client/refresh/files/common.c`) aloja dinámicamente *buffers* innecesariamente gigantes para un entorno de consola, representando un riesgo masivo para la estabilidad del hilo.

- [x] **Ataque de Prevención a Stack Overflow**: ¡Implementado! Se ha subido `clientserver.c` a Tier 4 y se ha reducido `MAXPRINTMSG` a `1024`. Esto protege globalmente los hilos de KallistiOS contra desbordamientos de stack en funciones de log y error, tanto en el motor como en el renderer.
### Módulo Matemático (Aptitud Global)
- [x] **Aceleración con `sh4zam` (Ensamblador Inline)**: Implementación de macros/funciones dependientes de la FPU, muy específicamente `DotProduct`, usando aceleración directa en ensamblador (`sh4zam`). Dado que `DotProduct` es el cuello de botella más grande invocado en los mapeos recursivos del BSP de los archivos *Tier 4* (`surf.c`, `models.c`, `sw_light.c`, y en especial procesando vectores verticiales en `sw_alias.c`), una optimización SH-4 nativa multiplicará el rendimiento global del motor en general.

### `sw_alias.c` (Alias Model Logic)
- [x] **Eliminar if() del bucle de Prefetch**: Remover la sentencia condicional `if (i + 1 < numpoints)` que envuelve los `pref()` dentro del bucle colosal de `R_AliasTransformFinalVerts`. Los *Branch Prediction Misses* le roban más ciclos a la CPU que los que el caché está salvando. La FPU dejará fluir los saltos silentes fuera del array ciego de manera segura al ser evaluados contra el Hunk local. 
- [x] **Revisión de Instrucciones `pref()` mediante `sh4zam`**: Validar si tu biblioteca especializada para consola (`sh4zam`) provee rutinas de *Store Queue / Prefetch* aún más puras para vaciar esta geometría que los simples reemplazos del compilador general manejando alineación interna.

### `sw_bsp.c` (BSP Transversal & Culling)
- [x] **Inyección de Prefetch en Nodos B-Tree (`R_RecursiveWorldNode`)**: Añadir los macros `sh4_prefetch(node->children[X])` justo antes de las ramificaciones recursivas `R_RecursiveWorldNode` tal como se estableció en los otros módulos matemáticos relacionados al BSP traversal, ocultando el coste de latencia entre el *Frustum Culling* y los volcados de polígonos asíncronos.

### `sw_edge.c` (AET & Span Generation)
- [x] **Resolver Prefetch Pendiente en `R_GenerateSpans`**: ¡Hecho! Se ha habilitado `pref(edge->next)` en el bucle principal de generación de spans, sincronizándolo con la lógica optimizada de `R_GenerateSpansBackward`.
- [x] **Aceleración FPU `fmac` en `R_LeadingEdgeSearch`**: ¡Hecho! Se ha implementado el uso de `fmaf()` (mapeado a `fmac` en SH-4) para los cálculos de `newzi`, eliminando ciclos de CPU redundantes y usando un factor de escala pre-calculado.

### `sw_polyset.c` (Alias Model Rendering)
- [x] **Investigar Artefactos de Escenario BSP**: Validado. La precisión de 24 bits (`lzi >> 8`) es coherente con el mundo y no genera artefactos. Las superficies se renderizan correctamente sin colisiones de profundidad indebidas.
- [x] **Test de Estrés de Precisión Z**: Validado. Se confirma que el factor de escala actual es el "punto dulce". Reducir más la precisión (ej. `>> 16`) introduciría *Z-fighting* visible, y aumentar la precisión arriesgaría *overflows* en enteros de 32 bits.

### `sw_poly.c` & `sw_main.c` (Software Sprite Depth & Alpha Blending Fix)
- [x] **Z-Buffer Precision Correction**: ¡Completado! Corregido el bug crítico en `R_DrawSpanletOpaque` en `sw_poly.c` donde se usaba `s_spanletvars.izi` directamente sin el desplazamiento por 8 bits (`>> 8`), lo cual provocaba que se guardaran valores de profundidad 256 veces mayores, canteando y rompiendo el depth-testing de cualquier superficie transparente/translúcida subsecuente.
- [x] **Orden de Dibujo de Alpha Surfaces**: ¡Completado! Modificado `RE_RenderFrame` en `sw_main.c` para dibujar `R_DrawAlphaSurfaces` antes que `R_DrawEntitiesOnList` y `R_DrawParticles`. Esto permite que los sprites 2D y partículas translúcidas se dibujen correctamente por delante del agua u otras superficies alfa, solucionando el solapamiento visual incorrecto en escenarios mixtos.

### `sw_scan.c` (Low-Level Pixel Pipelines)
- [x] **Validar Precisión Z en Scanlines**: Verificado. El desplazamiento `izi >> 8` es consistente en todos los módulos (`sw_scan`, `sw_polyset`, `sw_alias`), garantizando una oclusión perfecta entre modelos y arquitectura del nivel.
- [x] **Optimización de Store Queues (SQ)**: Evaluar si el empaquetado de 32 bits en `D_DrawSpan` puede beneficiarse de un vaciado directo mediante registros SQ para evitar contaminar la caché L1 de datos con píxeles que van directo al framebuffer.

## OpenGL (Hardware) Refactor & Fixes
- [x] **Modular Architecture**: Refactored backend into `Arch_InitConfig`.
- [x] **Centralized CVARs**: Moved config to `gl_cvar.c`.
- [x] **RAM Optimization**: Removed duplicate planes in `Mod_LoadPlanes`.
- [ ] **CRITICAL: Fix Map Loading on Dreamcast**: Investigar posibles desbordamientos en el Hunk o fallos en la carga de texturas NPOT.
- [x] **Texture Sorting for Alpha Surfaces**: Implementar un ordenador de texturas dentro de `R_DrawAlphaSurfaces` para minimizar los cambios de estado en la lista de polígonos translúcidos de la PVR.
- [x] **PVR Transparency Optimization**: Evaluado. Mantener `autosort_enabled = GL_FALSE` es la mejor opción. El auto-sorting de la PVR interfiere con el depth-testing clásico de OpenGL de GLdc (rompiendo efectos) y añade sobrecarga a la GPU, ya que el motor ya ordena las transparencias eficientemente con su árbol BSP.
- [ ] **Hardware Palette Support**: Investigar si el fondo blanco en `glClear` está relacionado con una inicialización incorrecta de la paleta de hardware de la PVR.
- [ ] **SH-4 Vertex Loading**: Research Store Queues or SIMD for `Mod_LoadVertexes`.

## Modular Backend Architecture (The Functional Bridge)
- [x] **Unificación de Backends Funcionales**: ¡Completado! El motor ahora está organizado por categorías funcionales (`system/`, `filesystem/`, `video/`, `input/`, `sound/`, `net/`, `os/`, `cpu/`) en `src/backends/`.
- [x] **Arquitectura de Bridges Modulares**: ¡Completado! Implementadas cabeceras de contrato específicas (`bridge_*.h`) para cada subsistema, garantizando independencia entre el "Cerebro" (Motor) y el "Músculo" (Hardware).
- [x] **CPU Backend (SH-4 Optimized)**: ¡Completado! Aislamiento de optimizaciones de bajo nivel (FPU, Store Queues, Prefetch) usando SH4ZAM y KOS. Nomenclatura estandarizada y segura para PC.
- [x] **System & Filesystem Bridge**: ¡Completado! Estandarización de `Sys_` y `FS_` bajo una interfaz de backend común. Erradicados los `#ifdef` de plataforma del código común.
- [x] **Sound & Music Bridge (OpenAL/ALDC)**: ¡Completado! Arquitectura totalmente desacoplada. Implementado streaming de música delegado al backend. Optimización de PC (stb_vorbis integrada en el Bridge) y Dreamcast (hardware managed vía ALDC).
- [x] **Fase 5: RAM Architecture**: ¡Completado! Implementado sistema de detección dinámica 16MB/32MB. Perfiles de memoria escalables ("Compatibility" vs "High Detail") y gestión de islas de ramcast optimizada para el Hunk de Quake II.
