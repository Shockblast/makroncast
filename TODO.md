# Makroncast - Roadmap & TODOs

## Dreamcast Optimizations Pending
### `models.c` (Tier 4 Override Candidate)
El archivo base de Yamagi (`yquake2/src/client/refresh/files/models.c`) actualmente carga los modelos 3D, sprites y el mundo estático (BSP). Esta es la lista de intervenciones críticas a programar a futuro para reducir el *"Loading..."* y raspar ciclos a la CPU (SH-4):

- [ ] **Inyección de Prefetching en BSP**: Al igual que con `surf.c` y las luces, iterar `Mod_PointInLeaf` requiere atravesar el árbol de colisiones con operaciones de punto flotante pesadas (`DotProduct`). Agregaremos macros globales `sh4_prefetch(node->children[0/1])` secuenciales para evitar congelamientos de lectura por *Cache Miss*.
- [ ] **Erradicar los bucles Endian**: Yamagi convierte iterativamente cada vértice uno por uno en la memoria (usando iteraciones gigantes de `LittleLong` / `LittleShort`) previendo hardware Big Endian. La arquitectura SH-4 de la Dreamcast es Little Endian nativa (= al x86 del PC base de Quake2). Podremos reemplazar esos lentos `for()` loops destructivos de CPU por descargas de bus estricto (ya que byte == byte).
- [ ] **Implementar Store Queues (`sq_cpy`) para Vértices**: Los masivos vaciados de miles de frames (MB de RAM de geometría MD2 o mapas) que usan `memcpy` estándar en software de C pueden conectarse al hardware mediante *Store Queues* saltándose completamente la validación local (D-Cache) hacia el búfer del GPU o memoria nativa.
- [ ] **Alineación de Hunks (`YQ2_ALIGNAS_SIZE`)**: Añadiremos cláusulas estáticas a la construcción de los punteros lógicos locales como los nodos (`mnode_t` en `Mod_LoadNodes`) obligándolos a formarse modularmente a 32 bytes (Líneas de Caché de la CPU) para coincidir con cómo `Hunk_Alloc` dibuja el mapa en las estructuras locales.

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

### `sw_scan.c` (Low-Level Pixel Pipelines)
- [x] **Validar Precisión Z en Scanlines**: Verificado. El desplazamiento `izi >> 8` es consistente en todos los módulos (`sw_scan`, `sw_polyset`, `sw_alias`), garantizando una oclusión perfecta entre modelos y arquitectura del nivel.
- [x] **Optimización de Store Queues (SQ)**: Evaluar si el empaquetado de 32 bits en `D_DrawSpan` puede beneficiarse de un vaciado directo mediante registros SQ para evitar contaminar la caché L1 de datos con píxeles que van directo al framebuffer.

## OpenGL (Hardware) Refactor & Fixes
- [x] **Modular Architecture**: Refactored backend into `Arch_InitConfig`.
- [x] **Centralized CVARs**: Moved config to `gl_cvar.c`.
- [x] **RAM Optimization**: Removed duplicate planes in `Mod_LoadPlanes`.
- [ ] **CRITICAL: Fix Map Loading on Dreamcast**: Investigar posibles desbordamientos en el Hunk o fallos en la carga de texturas NPOT.
- [ ] **Texture Sorting for Alpha Surfaces**: Implementar un ordenador de texturas dentro de `R_DrawAlphaSurfaces` para minimizar los cambios de estado en la lista de polígonos translúcidos de la PVR.
- [ ] **PVR Transparency Optimization**: Evaluar el uso de `autosort_enabled = GL_TRUE` en GLdc frente al ordenamiento manual del BSP para maximizar la eficiencia del *tile-rendering*.
- [ ] **Hardware Palette Support**: Investigar si el fondo blanco en `glClear` está relacionado con una inicialización incorrecta de la paleta de hardware de la PVR.
- [ ] **SH-4 Vertex Loading**: Research Store Queues or SIMD for `Mod_LoadVertexes`.
