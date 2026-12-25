# PLAN: HUD/2D con sprites PVR (nativo Dreamcast)

> Estado (2026-12-20): **sprites integrados en el engine** para glifos 2D
> (`R_DrawStringRow` / `R_DrawCharScaled`) en `pvr_draw.c` + `pvr_context.c`.
> Compila debug/release PVR y arrancó en Flycast con texto de consola/HUD
> visible y correcto. **Validación HW inicial OK** (menú/consola y 3 escenas);
> `vtx_buffer_used` baja ~28–32 KB/frame y el raster ~1–3 %; los `reg`
> puntuales de gameplay salieron ruidosos (snapshot de 1 frame) y falta
> repetirlos/medirlos en media. **Vertex DMA prototipo listo en `pvrlab`**
> (§7): flag runtime `DMA`, buffers OP/TR/PT en RAM, report
> `pvr_buf_ns`/overflow; probado en Flycast SQ↔DMA, pendiente medir en HW.
>
> Este documento es el registro vivo de avances y decisiones de esta línea
> (HUD 2D + transporte TA/PVR). Añadir aquí las mediciones y decisiones nuevas.

## 0. Resumen ejecutivo

- El HUD actual de Makroncast PVR (`pvr_draw.c`) emite **dos triángulos
  explícitos (6 vértices de 32 B = 192 B) por glifo/quad** en la lista PT.
- La TA de Dreamcast tiene una primitiva 2D específica: **sprite**
  (`pvr_sprite_txr_t`, 64 B por quad completo, 1 primitiva, UV compacto de
  16 bits, sin interpolación perspectiva). KOS la expone con
  `pvr_sprite_cxt_txr()` / `pvr_sprite_compile()`.
- Probado en `pvrlab` y medido en HW real (`logs/PLAB12–14.TXT`):
  - `SPRITE` frente a `TRIS6`: TA −3.6 %, raster −4.9 %, buffer de vértices
    TA −18.2 %, mismo OPB overflow. **Ganador claro**.
  - `STRIP4` (strip zig-zag de 4 vértices): TA −2.2 %, raster sin cambio,
    pero **OPB overflow +25 %**. Descartado para texto.
- **Decisión**: el texto/glifos 2D del engine pasan a sprites. No hacen falta
  más pruebas en `pvrlab` para esta decisión.

## 1. Contexto de la investigación (documentación TA/PVR)

Fuentes: `reference/KallistiOS_Handbook.md` (§1.2.16 store queues, §1.6.7–8
DMA/Sort DMA, §2.2.1–4 FIFO, §2.7.5 strips, §2.7.8–9 packets, §2.7.12
object-list formats, §2.10.6 bottlenecks), `reference/dreamcast-docs/POWERVR/`
(`ta-intro.txt`, `ta-reg.txt`, `powervr-reg.txt`) y los headers/fuentes de
`reference/KallistiOS/`.

Hechos relevantes:

- La TA recibe **bloques de 32 bytes** (32 o 64 B por transferencia); el
  paquete mínimo es 32 B. Un sprite es **un único paquete de 64 B** que
  describe un quad de 4 esquinas (la cuarta esquina deriva de las otras tres)
  y es un objeto independiente, no usa el mecanismo de strips.
- El pipeline PVR actual del engine ya usa el fast path oficial de KOS para
  geometría: `pvr_dr_target()` / `pvr_dr_commit()` (store queues alternando
  SQ0/SQ1), strips zig-zag en mundo/modelos y `Strip_Len = PVR_STRIP_LEN_6`.
  No hay un“turbo” oculto para reducir el coste por vértice; el margen real
  está en reducir paquetes/objetos y en el transporte.
- El orden entre listas del renderer PVR es **OP → TR → PT**
  (`pvr_main.c:268-272`, `PVR_ListBegin` en `pvr_backend.c:393-414`). El 2D
  ya se envía a `PVR_LIST_PT_POLY` con depth comparison ALWAYS y depth write
  off (`PVR_SetDepthTest(PVR_DEPTH_OFF)`), por lo que “dibujar delante” es
  una propiedad de la capa/estado, no del tipo de primitiva.
- **El “bug del strip de 4 vértices” era el orden de los vértices**: el orden
  perímetro `TL,TR,BR,BL` comparte la arista `TR-BR` y deja hueco/solape; el
  orden zig-zag `TL,TR,BL,BR` comparte la diagonal `TR-BL` y cubre el quad
  exacto. `pvrline` de KOS usa strips de 4 vértices correctamente.
- Alternativas evaluadas y su decisión:
  - **Compact UV 16-bit (`cxt.fmt.uv`)**: el paquete sigue siendo de 32 B;
    ahorra 1 store por vértice y reduce el registro nativo CORE de 24 a 20 B,
    pero trunca la mantisa float a 16 bits (~0.4 % de error relativo; riesgo
    de costuras/desplazamiento ~1 texel en skins). Ganancia de tiempo
    esperada baja; no prioritario. Para HUD con celdas 1/16 es exacto y los
    sprites ya lo usan obligatoriamente.
  - **Vertex DMA (KOS `dma_enabled=1` + `pvr_set_vertbuf`)**: única forma
    documentada de desacoplar CPU y envío a TA; cuesta RAM principal
    (ping-pong ×2 por lista) y requiere enrutar todos los emisores. El engine
    lo tiene desactivado (`pvr_backend.c:143`). Pendiente como siguiente
    experimento si el transporte sigue siendo cuello; probar primero en
    Flycast 32 MB (estabilidad/corrección) → ajustar a 16 MB → HW real.
  - **Sort DMA** (Holly + SH4 ch0 DDT, Handbook §1.6.8): no lo expone KOS,
    no reduce el trabajo de la TA y no puede coexistir con DMA de canal 2;
    no merece la pena ahora.
  - **`pvr_send_to_ta()`**: sube 32 B sin SQs; solo útil si se necesitan las
    SQs para otra cosa (p. ej. texturas); no es multiplicador de throughput.
  - Culling hardware / user clip: afectan al binning/CORE, no reducen los
    vértices ya enviados a la TA.

## 2. Cambios ya aplicados en `pvrlab` (2026-12-20)

Archivos modificados en `stuff/experiments/pvrlab/` (sin commitear al crear
este documento): `main.c`, `lab_pvr.c`, `lab_pvr.h`, `README.md` (junto con
cambios previos de assets/lab_model del mismo trabajo).

- Nuevo setting por estado `hud` (`IT_HUDMODE`, seleccionable con D-pad en
  `METRICS_MODELS` / `METRICS_DECODE` / `METRICS_GLOW`):
  - `TRIS6`: baseline, 2 triángulos explícitos, **6 bloques TA/glifo**.
    Sigue siendo el default.
  - `STRIP4`: strip zig-zag `TL,TR,BL,BR`, **4 bloques/glifo**.
  - `SPRITE`: `pvr_sprite_txr_t` de 64 B con `PVR_PACK_16BIT_UV`,
    **2 bloques/glifo**.
- Contabilidad y presupuesto del vertex buffer en bloques de 32 B por glifo
  (6/4/2), no en vértices ficticios; `verts_total`/`hud` reflejan el modo.
- Reporte de captura:
  - añade `hud=TRIS6|STRIP4|SPRITE`;
  - añade `pvr_vtx_buffer_used avg/min/max` y
    `pvr_opb_overflow_used avg/min/max` (campos de `pvr_stats_t`);
  - corregida inicialización de `min_vtx` (antes quedaba en 0).
- `cfg_same_settings` incluye `hud_mode`: cambiar el modo invalida la captura
  activa y el reporte siempre corresponde a la configuración mostrada.
- Verificación en Flycast (Xvfb temporal, procesos eliminados): los tres
  modos renderizan el HUD idéntico en `CAMERA`, sin huecos ni artefactos.
  `pvrlab.elf` / `pvrlab.bin` compilan sin warnings.

## 3. Mediciones HW de referencia (`logs/PLAB12–14.TXT`)

Escena: `METRICS_MODELS`, `boss1`, 1×1, `MCMD2`, `RESUME`, cache 12,
`SEP_MASK`, `flags=0x7f` (BASE+TEXTURES+LIGHT+GLOW+MASK+ANIM+SUBMIT).
`frame/render` capados por vsync (~16.6/15.7 ms); se comparan TA (`reg`),
raster (`rnd`) y contadores KOS:

| Log | HUD | Bloques HUD/glifos | TA (`reg`) ms | Raster (`rnd`) ms | `pvr_vtx_buffer_used` B | `pvr_opb_overflow_used` B |
|---|---|---:|---:|---:|---:|---:|
| PLAB12 | `SPRITE` | 898 (≈449×2) | **5.6929** | **4.5871** | **153 391** | 6 842 (6528–7040) |
| PLAB14 | `STRIP4` | 1800 (≈450×4) | 5.7760 | 4.8221 | 160 674 | 8 558 (8256–8768) |
| PLAB13 | `TRIS6` | 2694 (≈449×6) | 5.9078 | 4.8228 | 187 469 | 6 841 (6528–7040) |

Respecto a `TRIS6`:

- `SPRITE`: TA **−3.6 %** (−0.215 ms), raster **−4.9 %** (−0.236 ms), buffer
  TA **−18.2 %**. OPB overflow igual que baseline.
- `STRIP4`: TA **−2.2 %** (−0.132 ms), raster sin cambio real (−0.001 ms),
  buffer TA −14.3 %; **OPB overflow +25 %** (+1717 B, fuera del rango de
  `TRIS6` de forma sistemática, no es ruido).

Interpretación:

- El sprite además de reducir paquetes TA baja el raster porque sustituye 2
  triángulos por 1 primitiva 2D sin interpolación perspectiva.
- La subida de OPB overflow con `STRIP4` se atribuye (hipótesis) a que el
  strip de 2 triángulos registra el bounding box completo del quad en más
  tiles que dos triángulos individuales; el sprite no muestra ese sobrecoste.
- En `1×1 boss1` el modelo domina el frame (~3928 bloques geom) y el ahorro
  absoluto del HUD es ~0.2 ms; en menús/consola/HUD denso o con poco 3D el
  porcentaje será mayor (el ahorro absoluto por frame es ~constante para el
  mismo número de glifos).

Logs antiguos `PLAB00–11.TXT`: formato previo (sin `hud=` ni contadores
nuevos); su conteo `hud≈2700` corresponde a `TRIS6`. Sirven para
cache/decodificación, no para comparar modos HUD.

## 4. Decisiones tomadas

1. **Engine: usar Sprite para el texto 2D/HUD** (`R_DrawStringRow` y glifos
   2D; ver §5). No más pruebas en lab para decidirlo.
2. **No usar `STRIP4` para HUD**: el sprite es mejor en TA, raster y OPB
   overflow. El strip zig-zag de 4 vértices queda como recurso para quads
   genéricos/coloreados donde el sprite no encaje (p. ej. fills con color
   por vértice), con cuidado por el efecto OPB observado en glifos pequeños.
3. **Mantener el orden y capa actuales**: los sprites de texto se emiten en
   `PVR_LIST_PT_POLY` con el mismo estado (REPLACE, alpha SRCALPHA/
   INVSRCALPHA, clamps, nearest, depth ALWAYS / write off). No cambia el
   orden OP → TR → PT ni el “siempre delante” del 2D.
4. **3D del menú del jugador**: en el árbol actual `ModelPreview_Draw` es
   PC-only y en DC queda `(void)item` (`src/client/menu/ui_main.c:501-590`,
   `ui_script.c:555-564`). Un `R_RenderFrame` anidado durante el dibujo 2D
   no encaja con el PVR (`pvr_frame_rendered` en `pvr_main.c:202-213` y
   `PVR_ListBegin` que rechaza reabrir listas). Es un asunto independiente
   de que el 2D use triángulos o sprites, y no lo empeora ni lo arregla.
5. **No prioritario ahora**: UV compacto 16-bit en polígonos 3D (riesgo de
   precisión, ganancia pequeña); Sort DMA (complejidad alta, sin API KOS,
   no reduce el trabajo TA); `pvr_send_to_ta()` (solo caso de uso SQs).
6. **Siguiente candidato de rendimiento**: vertex DMA de KOS, solo después
   de integrar sprites en el engine y si las métricas de TA/envío lo
   justifican. Flujo previsto: probar en Flycast con mod 32 MB para
   estabilidad/corrección → ajustar presupuesto a 16 MB → validar en HW real
   (Flycast no es fiable para tiempos TA/DMA).

## 5. Plan de implementación en el engine (ejecutado; avance en §6)

Objetivo: sustituir la emisión de glifos de `R_DrawStringRow` en
`src/backends/video/pvr/pvr_draw.c:433-552` por un sprite de 64 B por glifo
visible, preservando exactamente píxeles, orden y reglas de TA.

### Pasos

1. **Estado/header de sprite en `pvr_context.c`**
   - `pvr_sprite_cxt_txr(&sc, PVR_LIST_PT_POLY, ...)` + `pvr_sprite_compile`
     con: `txr.env = PVR_TXRENV_REPLACE`, `txr.alpha = 0`,
     `txr.uv_clamp = PVR_UVCLAMP_UV`, `txr.filter` según
     `PVR_Unfiltered2D`, `gen.culling = PVR_CULLING_NONE`,
     `blend.src = PVR_BLEND_SRCALPHA`, `blend.dst = PVR_BLEND_INVSRCALPHA`,
     `depth.comparison = PVR_DEPTHCMP_ALWAYS`, `depth.write = DISABLE`.
   - **Importante**: `PVR_FlushState()` cachea headers poligonales
     (`st_lasttex`, `st_dirty`, `st_lastlist`). Insertar un header de sprite
     no debe dejar la caché creyendo que el último header poligonal sigue
     activo; integrar el header de sprite en la caché (clave con
     kind/list/tex/env/filter) o invalidar la caché poligonal
     (`st_dirty = true`, `st_lasttex = NULL`) al emitir/terminar el sprite,
     y volver a emitir el header poligonal en el siguiente flush. Alternativa
     más simple inicial: validar en cada cambio de header; lo correcto es
     añadir estado/tipo a `pvr_context.c`.
   - Validar dims POT/≤1024 antes de compilar (mismo criterio que
     `PVR_HeaderDimsOK`/`pvr_poly_compile` para no tumbar la TA con una
     textura inválida).
2. **Emisión de glifos**
   - Mantener `started=false`/flush perezoso: no emitir header sprite si la
     fila solo contiene espacios (disciplina TA: header sin vértices).
   - En el primer glifo visible, fijar estado actual (`PVR_SetBlend`,
     `PVR_SetTexEnv`, `PVR_SetWrap(CLAMP)`, filtro nearest/unfiltered según
     `PVR_Unfiltered2D`) y emitir el header sprite.
   - Por glifo: construir `pvr_sprite_txr_t` con `flags=PVR_CMD_VERTEX_EOL`,
     esquinas A=abajo-izq, B=arriba-izq, C=arriba-der, D=abajo-der (como el
     ejemplo `bumpmap` de KOS), `az=bz=cz=1.0f` (`PVR_2D_Z`), UVs con
     `PVR_PACK_16BIT_UV()` calculadas con las mismas fórmulas que el
     `R_DrawStringRow` actual (`u0/v0/u1/v1`, `draw_chars->sl/tl/sh/th`),
     y `pvr_prim(&sp, sizeof(sp))`. Espacios siguen avanzando `fx` sin
     emitir.
   - UV de `conchars`: celdas 1/16 exactas; el truncado a 16 bits no pierde
     precisión. Para escalado (`scale`, `adv`, `xor`) conservar las mismas
     fórmulas de posición/avance.
3. **Restauración de estado**
   - Mantener el flujo actual: `PVR_SetDepthTest(PVR_DEPTH_OFF)` al empezar
     y restaurar `PVR_DEPTH_ON`/filtro al salir si `started`.
   - Asegurar que el siguiente draw poligonal (u otro texto) no herede
     estado de sprite sin re-emitir su header.
4. **Contabilidad/métricas**
   - Actualizar `pvr2d_quads/verts` (`pvr_draw.c:22-27, 552-553`) para que
     el sprite cuente como 1 primitiva/2 bloques (o definir contador
     específico de sprites) y no como 6 vértices.
   - `PVR_2DStat*` / métricas de consola deben seguir siendo coherentes.
5. **2D no texto (evaluar después)**
   - `PVR_Draw2DQuad` (fotos/iconos con UV arbitrario) y `PVR_Draw2DFill`
     (color por paleta): no convertir a ciegas. Opciones:
     - quads coloreados/sólidos: strip zig-zag de 4 vértices si se quiere
       ahorrar 2 de 6 vértices (ojo al efecto OPB visto en glifos pequeños);
     - `PVR_Draw2DQuad` texturizado: sprite si el UV es exacto/predecible y
       se crea header por color/estado; si no, dejarlo como polígono.
   - `PVR_DrawRawFrame`/wrapping/tiled UVs: no tocar en esta fase.
6. **Validación**
   - Flycast: smoke test de menú/consola/HUD (mismo aspecto, sin artefactos,
     sin reordenar capas) y luego HW real.
   - Medir con los stats PVR del engine/freeze-report: `pvr_reg/rnd`,
     `pvr_vtx_buffer_used`, `pvr_opb_overflow_used`, por escena (menú,
     consola, gameplay); comparar antes/después.
   - Verificar que `R_DrawStringRow` con filas vacías no emite header
     huérfano y que la TA no reporta `TA_INPUT_ERR`/`STRIP_HALT`.
   - Revisar `README.md`/docs del engine si aplica.

## 6. Avance 2026-12-20: integración de sprites en el engine

Implementado (sin commitear al escribir esta entrada):

- `src/backends/video/pvr/pvr_context.c` / `pvr_local.h`:
  - Nuevo `PVR_FlushSpriteState()` que compila/sube el header sprite
    (`pvr_sprite_cxt_txr` / `pvr_sprite_cxt_col` + `pvr_sprite_compile` +
    `pvr_prim`, 32 B) con el estado GL-style actual (blend, texenv, wrap,
    filter, depthtest/write, culling) y validación `PVR_HeaderDimsOK`.
  - Caché separada para sprites (`st_sptex/spvram/spfmt/spw/sph/splist`) y
    `st_active_kind` (`NONE/POLY/SPRITE`) para forzar recompilación al
    alternar quads poligonales y texto sprite sin dejar un header obsoleto.
    `PVR_ResetState()` resetea también la caché sprite y el active kind.
- `src/backends/video/pvr/pvr_draw.c`:
  - `PVR_EmitGlyphSprite()`: emite un `pvr_sprite_txr_t` de 64 B por glifo
    (`PVR_CMD_VERTEX_EOL`, A=abajo-izq, B=arriba-izq, C=arriba-der,
    D=abajo-der, `PVR_PACK_16BIT_UV` con las mismas UVs/posiciones que el
    camino anterior).
  - `R_DrawStringRow()` y `R_DrawCharScaled()` usan sprite (eliminando los
    6 vértices/2 triángulos por glifo); conservan flush perezoso del header
    (filas de solo espacios no tocan TA), depth off/restore, `unfiltered`
    y `PVR_ApplyTextureMode()`. `R_DrawCharScaled` cubre también el cursor
    de glifo de los menús.
  - `PVR_Draw2DQuad()` / `PVR_Draw2DFill()` siguen como polígonos (decisión
    §4.2/§5.5; no convertir a ciegas UVs arbitrarias de pics/fills).
  - Métricas `pvr2d_verts`: los glifos sprite suman 2 bloques TA de 32 B
    (mismo estilo que 6 bloques por quad poligonal); `pvr2d_quads` +1.
- Verificación: build DC PVR debug y release OK (`make PLATFORM=dreamcast
  BUILD_TYPE=pvr ...`), binarios copiados a `gamedata/quake2/`; CDI mínimo
  regenerado (`./mkdc cdi --minimal --update-bin`) y arranque Flycast OK:
  consola/texto superior y HUD visibles, sin errores de textura/TA.
  En Flycast se ve el texto de consola ya renderizado por el camino sprite.
- **Pendiente**: repetir `pvr_stats` en media para confirmar `reg` en
  gameplay (los valores son de un solo frame) y validar visualmente menú,
  consola y HUD en HW; no repetir pruebas en `pvrlab` (cerrado).

### 6.1 Medición HW real (binario viejo vs nuevo, 2026-12-20)

Config por defecto (`mkdc.cfg` o fallback hardcodeado). `pvr_stats` es una
instantánea de un frame (lags de KOS), `frame` cae en múltiplos de vsync
(16.67 ms). Valores:

| Escena | Binario | `reg` ms | `rnd` ms | `frame` ms | `vtx/max` KB | `pvr 2d` |
|---|---|---:|---:|---:|---:|---|
| menú/consola | viejo | 1.138 | 8.237 | 16.674 | 62 / — | 132557 quads, 795342 bloques (acum. /822 f) |
| menú/consola | nuevo | 1.1 | 8.0 | 16.6 | **34 / 34** | 90296 quads, 205992 bloques* |
| `base1` | viejo | 22.7 | 20.4 | 33.2 | 276 / 430 | 0 / 0 |
| `base1` | nuevo | 25.1 | 20.0 | 33.3 | **244 / 421** | 0 / 0 |
| `bench_overlap` (sin geo) | viejo | 20.4 | 62.7 | 66.5 | 402 / 450 | 0 / 0 |
| `bench_overlap` (sin geo) | nuevo | 23.4 | 62.3 | 66.5 | **374 / 421** | 0 / 0 |
| `bench_enemies` | viejo | 65.1 | 28.3 | 83.2 | 829 / 1024 | 0 / 0 |
| `bench_enemies` | nuevo | 77.6 | 27.8 | 83.1 | **801 / 1024** | 0 / 0 |

\* Orden del binario: `PVR 2D: %d quads, %d verts` donde `verts` ahora cuenta
bloques TA de 32 B (2 por sprite, 6 por quad poligonal). Con 90296 quads /
205992 bloques: 2.28 bloques/quad frente a 6.0 del binario viejo (≈62 % menos
bloques por primitiva 2D; el resto son quads poligonales). Si el orden leído
fue al revés, confirmar la línea exacta.

Lectura:

- **Sprites activos y correctos**: menú `vtx` 62→34 KB (−45 %), bloques/quad
  6→2.28, `rnd` 8.24→8.0 ms (−0.24 ms); en gameplay `vtx` baja ~28–32 KB por
  frame y `rnd` baja ~0.4–0.5 ms en las tres escenas (1–2 %).
- **`frame` idéntico** en las tres escenas: 33.3 (=2×vsync), 66.5 (=4×vsync),
  83.1 (=5×vsync); sin cambio de categoría.
- **`reg` aparentemente sube** (base1 22.7→25.1, overlap 20.4→23.4, enemies
  65.1→77.6) mientras `rnd` baja y `frame` no cambia. Con `pvr_stats` de un
  solo frame y escenas de gameplay no deterministas (posiciones/IA/animación,
  viewmodel), no se puede atribuir a los sprites: el camino sprite reduce
  paquetes TA y en `pvrlab` bajó `reg`; repetir 3–5 lecturas/medias en la
  misma escena antes de concluir. `bench_overlap` sigue fill-bound (`rnd`
  ~62 ms) y `bench_enemies` TA/geometría-bound (`reg` ~65–78 ms, `vtx max`
  1024 KB): el HUD no es el cuello ahí.
- Los `pvr 2d: 0/0` de gameplay son timing del comando entre frames
  (`PVR_2DStatReset` en `Metrics_EndFrame`), no ausencia de HUD.

## 8. Pendientes / próximos pasos fuera de esta fase

- [x] Integrar sprites en `pvr_draw.c` + `pvr_context.c` según §5
      (implementado 2026-12-20; falta validación HW real).
- [x] Validación HW inicial de sprites (§6.1); repetir medias de `reg` en
      gameplay antes de cerrar.
- [ ] Revisar si `PVR_Draw2DQuad`/`PVR_Draw2DFill` ganan con strip zig-zag o
      sprite; medir antes de aplicarlo.
- [x] Vertex DMA de KOS: prototipo en `pvrlab` implementado (§7);
      pendiente medir en HW real y decidir.
- [ ] UV compacto 16-bit en modelos 3D: solo si se necesita alivio de
      VRAM/parámetros; probar calidad visual/errores de ~1 texel.
- [ ] Sort DMA: descartado por ahora (sin API KOS, no reduce trabajo TA).
- [ ] Investigar por separado el modelo 3D del menú del jugador en DC si se
      quiere habilitar (pase de render propio, no `R_RenderFrame` anidado).

## 7. Prototipo vertex DMA en pvrlab (2026-12-20)

Implementado en `stuff/experiments/pvrlab/` (sin commitear):

- Flag `DMA` (`LAB_F_DMA`, item `dma` en los estados METRICS, default off)
  para A/B SQ ↔ DMA en runtime sin reinit: `pvr_init` usa
  `dma_enabled=1`; con los buffers sin asignar KOS usa el camino híbrido
  SQ directo (`pvr_list_uses_dma()` falso), y al activar `DMA` se llama a
  `pvr_set_vertbuf()` con buffers por lista tras `pvr_wait_ready()` antes
  de `pvr_scene_begin()`; al desactivar se pasan `NULL,0`. Probado en
  Flycast alternando cada 60 frames sin fallos ni diferencias visuales.
- Emisión abstraída (`lab_put_raw`, `lab_put_vertex`, `lab_put_sprite`,
  `lab_list_begin/finish`): en SQ usa `pvr_dr_target/commit` + `pvr_prim`;
  en DMA escribe secuencialmente en RAM (`pvr_vertbuf_tail()` al abrir
  lista, un `pvr_vertbuf_written(bytes)` al cerrar) con cabeceras, vértices
  y sprites HUD en el mismo stream.
- Buffers estáticos alineados 32B en `.bss` (KOS los divide en dos mitades
  ping-pong por frame):
  - OP: 1536 KiB totales → 24574 bloques/frame usables
  - TR: 1536 KiB totales → 24574 bloques/frame usables
  - PT: 512 KiB totales → 8190 bloques/frame usables
  - Reserva `LAB_DMA_MARGIN 64` B por mitad para el blank header de 32B
    que KOS añade en modo DMA + el zero end-marker de 32B.
  - `.bss` total ~5.48 MB, ELF cargado ~10.6 MB; Booteó y renderizó en
    Flycast con RAM de 16 MB (sin necesidad del mod 32 MB), pendiente
    medir/ajustar presupuesto final para HW real.
- Guard de presupuesto por lista en `lab_pvr_render`: las instancias que
  no caben en OP o TR se omiten enteras (`drawn/req` lo refleja; p. ej.
  2×4 boss1 entra, 4×4 de 15 instancias se capa a ~8 con estos buffers);
  HUD se omite si no cabe en PT; `lab_pvr_dma_overflow` marca overrun
  (debe quedar 0).
- Reporte de captura añade:
  - `pvr_buf_ns avg/min/max` (KOS `buf_last_time`; en modo `dma_enabled=1`
    `reg` empieza en `scene_finish` y mide TA/DMA tras construir, mientras
    `buf` mide construcción+submit; comparar ambos + `render/frame`),
  - `pvr_dma_overflow`, `bufs_kb_op/tr/pt`.
- Verificación Flycast: SQ híbrido, DMA y alternancia SQ↔DMA renderizan
  igual (modelo + HUD); pendiente:
  - Medir en HW real 1×1 boss1 y 2×4 (HUD TRIS6 y SPRITE) SQ vs DMA con
    captura SD; comparar `buf`, `reg`, `rnd`, `render_us`, `frame_us`.
  - Confirmar `pvr_dma_overflow=0` y decidir si merece la pena llevar DMA
    al engine (que usa 1 MiB TA + emisores SQ directos en todos los
    módulos) o si el coste de RAM/cambio de emisores no compensa.

Nota 2026-12-23 (Falco, Discord + verificación en `reference/KallistiOS`):
- Históricamente el vertex DMA de KOS estaba roto y las listas bufferizadas
  no se enviaban; por eso los ports antiguos acabaron en SQ directo. KOS
  2.2.0 añadió el modelo **híbrido** DR/DMA (`CHANGELOG.md`: "Enabled hybrid
  PVR DR/DMA vertex submission" y "Rework PVR hybrid mode + IRQ handling").
  En el KOS actual (`dc/pvr.h`, `pvr_scene.c`):
  - `pvr_init_params_t.dma_enabled=1` habilita el modo DMA;
  - `pvr_set_vertbuf(list, buffer, len)` asigna un buffer DMA a **esa lista**
    (KOS lo divide en dos mitades ping-pong por frame);
  - una lista sin buffer asignado usa automáticamente SQ directo
    (`pvr_list_uses_dma()` falso): el híbrido es **por lista**;
  - `pvr_list_flush()` sigue sin implementar, así que no se puede mezclar
    DR/DMA a mitad de una misma lista.
  - En modo DMA `pvr_stats` cambia: `reg` empieza en `scene_finish` (TA/DMA
    tras construir) y `buf_last_time` mide el llenado/construcción; comparar
    `buf` + `reg` + `rnd` + `frame`, no solo `reg`.
- `pvrlab` ya usa `dma_enabled=1` y `pvr_set_vertbuf` por lista con buffers
  en RAM (OP/TR 1536 KiB + PT 512 KiB totales, mitades ~768/768/256 KiB por
  frame); falta la medición en HW real SQ vs DMA/híbrido (Flycast no sirve
  para tiempos de TA/DMA). El engine y `bsplab` siguen con `dma_enabled=0`
  (todo SQ directo).
- Las rutinas de matrices de KOS (`dc/matrix.h`: `mat_apply`,
  `mat_transform`, `mat_multiply`, `matrix3d.c`) son lentas según Falco
  (incluso frente a CGLM en C). Makroncast PVR y los labs usan **sh4zam**
  (`shz_xmtrx_*`, XMTRX/FTRV hardware), no `dc/matrix.h`; no hay uso de
  `mat_*`/`dc/matrix` en `src/` ni en los labs, así que esa parte no nos
  afecta en la ruta PVR nativa.

Auditoría de usos de SQ (2026-12-23):
- **Envío directo PVR (`pvr_dr_*`/`pvr_dr_addr`/`pvr_prim`)**: `pvr_surf.c`
  (mundo), `pvr_alias.c` (alias/glow/beam), `pvr_clip.c` (near clip),
  `pvr_draw.c` (2D), `pvr_context.c` (headers de estado), `pvr_backend.c`
  (test triangle), `roq_dc.c` (quad de cinemática), `metrics_pvr.c`
  (`pvr_testtri`). En modo híbrido `pvr_prim` se enruta solo al buffer DMA
  si la lista lo tiene, pero `pvr_dr_target/commit` y el `pvr_dr_addr`
  manual escriben directo a TA y **no** pasan por el buffer: cualquier lista
  que pase a DMA necesita abstraer todos sus emisores (patrón
  `lab_put_raw/vertex/sprite` de pvrlab). Ojo: los pases directos se envían
  al abrir/finish y los DMA en `pvr_scene_finish`, así que el orden de listas
  importa; `pvr_list_flush()` no existe.
- **Subidas de textura (`pvr_txr_load`/`pvr_txr_load_ex`)**: `pvr_image.c`,
  `pvr_lightmap.c`, `pvr_draw.c`, `textures/pvr.c`, `roq_dc.c`; usan los SQ
  internos de KOS para VRAM. Los uploads dinámicos (`pvr_lightmap.c:917`,
  `roq_dc.c:416`) ya hacen `sq_wait()`; no es vertex DMA ni lo cambia el
  híbrido (KOS tiene `pvr_txr_load_dma`/`PVR_DMA_VRAM64` aparte).
- **Copias/zeros de RAM (`CPU_Memcpy32`/`MEM_CopySQ`/`Mem_ZeroSQ`)**:
  `CPU_Memcpy32` (86 callsites) delega en ramcast `Mem_CopySQ`; en DC con
  sh4zam, destino cacheado usa `shz_memcpy32` (copia cacheada, **no SQ**) y
  solo VRAM/TA/no-cache usa `shz_sq_memcpy32`; `Mem_ZeroSQ`/`Mem_Set32` usan
  `sq_clr`/`sq_set32`+`sq_wait` para operaciones de memoria (islas/borrado).
  No es envío PVR; comparte SQ hardware serializado con `sq_lock`.
- `Sys_SQFlush` (`arch_sh4.h`) no tiene callers; `MEM_CopyVRAM` y
  `MEM_Upload8to16` en `ramcast.c` son memcpy/bucles C, no SQ.

## 9. Referencias rápidas

- `stuff/experiments/pvrlab/lab_pvr.c`: `lab_hud_blocks_per_glyph()`,
  `lab_hud_vertex_count()`, `lab_hud_draw()` (tres modos), contabilidad.
- `stuff/experiments/pvrlab/main.c`: `IT_HUDMODE`/`hud_mode_name()`,
  `capture_report()` (campos `hud=`, `pvr_vtx_buffer_used`,
  `pvr_opb_overflow_used`), `cfg_same_settings()`.
- `stuff/experiments/pvrlab/README.md`: modos HUD y reporte.
- Logs: `logs/PLAB12.TXT` (`SPRITE`), `PLAB13.TXT` (`TRIS6`),
  `PLAB14.TXT` (`STRIP4`).
- KOS: `dc/pvr.h` (`pvr_sprite_txr_t`, `pvr_sprite_cxt_txr`,
  `pvr_sprite_compile`, `PVR_PACK_16BIT_UV` en `dc/pvr/pvr_misc.h`),
  `examples/dreamcast/pvr/bumpmap/bump.c`.
- Engine: `src/backends/video/pvr/pvr_draw.c` (`R_DrawStringRow`,
  `PVR_Draw2DQuad`, `PVR_Draw2DFill`), `pvr_context.c` (`PVR_FlushState`,
  caché de headers), `pvr_main.c` (orden OP→TR→PT), `pvr_backend.c`
  (`PVR_ListBegin`, `dma_enabled=0`).
