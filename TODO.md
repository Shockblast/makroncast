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

- [ ] **Ataque de Prevención a Stack Overflow**: Modificar la directiva estática `#define MAXPRINTMSG` de `4096` bajándola a `1024` o `512`. Esto mitigará inyecciones súbitas de **4 Kilobytes** en el minúsculo L1 Stack de los hilos de KallistiOS cuando ocurren errores fatales y salvaguardará la integridad contra los temidos *Screen Freezes* silenciosos de la Dreamcast.
### Módulo Matemático (Aptitud Global)
- [ ] **Aceleración con `sh4zam` (Ensamblador Inline)**: Evaluar la implementación profunda de las macros/funciones dependientes de la FPU, muy específicamente `DotProduct`, usando aceleración directa en ensamblador (`sh4zam`). Dado que `DotProduct` es el cuello de botella más grande invocado en los mapeos recursivos del BSP de los archivos *Tier 4* (`surf.c`, `models.c`, `sw_light.c`, y en especial procesando vectores verticiales en `sw_alias.c`), una optimización SH-4 nativa multiplicará el rendimiento global del motor en general.

### `sw_alias.c` (Alias Model Logic)
- [ ] **Eliminar if() del bucle de Prefetch**: Remover la sentencia condicional `if (i + 1 < numpoints)` que envuelve los `pref()` dentro del bucle colosal de `R_AliasTransformFinalVerts`. Los *Branch Prediction Misses* le roban más ciclos a la CPU que los que el caché está salvando. La FPU dejará fluir los saltos silentes fuera del array ciego de manera segura al ser evaluados contra el Hunk local. 
- [ ] **Revisión de Instrucciones `pref()` mediante `sh4zam`**: Validar si tu biblioteca especializada para consola (`sh4zam`) provee rutinas de *Store Queue / Prefetch* aún más puras para vaciar esta geometría que los simples reemplazos del compilador general manejando alineación interna.

### `sw_bsp.c` (BSP Transversal & Culling)
- [ ] **Inyección de Prefetch en Nodos B-Tree (`R_RecursiveWorldNode`)**: Añadir los macros `sh4_prefetch(node->children[X])` justo antes de las ramificaciones recursivas `R_RecursiveWorldNode` tal como se estableció en los otros módulos matemáticos relacionados al BSP traversal, ocultando el coste de latencia entre el *Frustum Culling* y los volcados de polígonos asíncronos.

### `sw_edge.c` (AET & Span Generation)
- [ ] **Resolver Prefetch Pendiente en `R_GenerateSpans`**: Habilitar el macro comentado `sh4_prefetch(edge->next)` dentro del escaneo activo de la tabla (Active Edge Table), ya que el código hermano (`R_GenerateSpansBackward`) sí fue habilitado con éxito.
- [ ] **Aceleración FPU `fmac` en `R_LeadingEdgeSearch`**: Convertir el cálculo costoso de profundidad (Z-buffer fraccional de divisiones y multiplicaciones lentas del coprocesador) a instrucciones de Multiplicación-Acumulación unificadas del SH-4 (`fmac`) para acelerar dramáticamente el ordenamiento por hardware a través de punteros ensamblados (`sh4zam`).

### `sw_polyset.c` (Alias Model Rendering)
- [ ] **Investigar Artefactos de Escenario BSP**: Analizar si la reducción de precisión en el Z-buffer (`lzi >> 8`) está causando los artefactos visuales detectados en las superficies del mundo.
- [ ] **Test de Estrés de Precisión Z**: Realizar pruebas comparativas volviendo a `>> 16` (con el coste de performance asociado) para confirmar si el *Z-fighting* desaparece, y buscar un punto de equilibrio o un factor de escala intermedio en el cálculo de `izi` que mantenga la velocidad sin sacrificar la estabilidad visual de las texturas.

### `sw_scan.c` (Low-Level Pixel Pipelines)
- [ ] **Validar Precisión Z en Scanlines**: Verificar que el desplazamiento `izi >> 8` en `D_DrawZSpans` es coherente con los otros módulos y no introduce errores acumulativos en la rasterización de líneas largas.
- [ ] **Optimización de Store Queues (SQ)**: Evaluar si el empaquetado de 32 bits en `D_DrawSpan` puede beneficiarse de un vaciado directo mediante registros SQ para evitar contaminar la caché L1 de datos con píxeles que van directo al framebuffer.

## OpenGL (Hardware) Refactor & Fixes
- [x] **Modular Architecture**: Refactored backend into `Arch_InitConfig`.
- [x] **Centralized CVARs**: Moved config to `gl_cvar.c`.
- [x] **RAM Optimization**: Removed duplicate planes in `Mod_LoadPlanes`.
- [ ] **CRITICAL: Fix Map Loading on Dreamcast**: Investigar posibles desbordamientos en el Hunk o fallos en la carga de texturas NPOT.
- [ ] **Texture Sorting for Alpha Surfaces**: Implementar un ordenador de texturas dentro de `R_DrawAlphaSurfaces` para minimizar los cambios de estado en la lista de polígonos translúcidos de la PVR.
- [ ] **PVR Transparency Optimization**: Evaluar el uso de `autosort_enabled = GL_TRUE` en GLdc frente al ordenamiento manual del BSP para maximizar la eficiencia del *tile-rendering*.
- [ ] **Hardware Palette Support**: Investigar si el fondo blanco en `glClear` está relacionado con una inicialización incorrecta de la paleta de hardware de la PVR.
- [ ] **SH-4 Vertex Loading**: Research Store Queues or SIMD for `Mod_LoadVertexes`.
