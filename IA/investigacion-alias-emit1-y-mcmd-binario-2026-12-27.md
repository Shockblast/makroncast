# Investigaciones: `R_AliasEmit1` (PVR) y huella de MCMD2 en el binario

Fecha: 2026-12-27
Estado: análisis estático + A/B de compilación en copia temporal; sin cambios
de código ni de assets en el repo.

---

## 1. `R_AliasEmit1` en el renderer PVR

### 1.1 Qué mide

`R_AliasEmit1` (`pvr_alias.c:1504-1508`) envuelve `PVR_WalkAliasGlcmds()` y
por tanto **incluye**:

1. sombreado direccional por vértice único (`pvr_alias.c:1020-1062`);
2. `R_AliasXform` (timer anidado, `1065-1177`): FTRV + `FSRRA`+Newton,
   escritura de `s_scr` y `s_clip`/`s_vis`;
3. recorrido de glcmds y emisión TA (`PVR_EmitAliasGlcmdsWalk`, `846-1003`).

No incluye `R_AliasLerp`, `R_AliasSetup`, `R_AliasCull` ni el glow diferido
(`R_AliasEmit2` sólo encola). En release las métricas son no-op, pero queda un
resto de `PVR_MetricCount` (ver §1.4).

### 1.2 Carga real de los modelos actuales

Sobre los 154 `.md2` del mirror (`gamedata/quake2/baseq2`, ya sin fanes):

| Modelo | `num_xyz` | LNI únicos/frame (media) | Vértices emitidos/frame | Prims/strips | Ruta de sombreado |
|---|---:|---:|---:|---:|---|
| soldier/tris | 227 | 118,6 | 760 | 132 | directa (`<=384`) |
| infantry/tris | 240 | 121,3 | 812 | 139 | directa |
| flyer/tris | 215 | 111,4 | 652 | 115 | directa |
| gunner/tris | 329 | 135,7 | 1086 | 184 | directa |
| boss1/tris | 936 | 158,0 | 2794 | 465 | LUT 256 (`>384`) |
| boss3/rider | 493 | 150,3 | 1538 | 244 | LUT 256 |
| barrels/tris | 92 | 61,3 | 275 | 47 | directa |
| v_shotg/tris | 138 | 81,8 | 486 | 84 | directa |

- **149 de 154 modelos** usan la ruta directa de sombreado; sólo 5 (`boss1`,
  `boss2`, `jorg`, `rider`, `tank`) superan `384` y construyen la LUT de 256
  entradas. Todos los monstruos comunes (soldier 227, infantry 240, flyer 215,
  gunner 329, berserk 322, gladiatr 342) caen en la ruta directa.
- **0 fanes** en el mirror actual; 10.522 strips, longitud media ~5,8–6,0.
- Los vértices emitidos son ~2,5–3,35× los vértices únicos (soldier 760/227).
- 63 modelos tienen `.glowmask` (prácticamente todos los monstruos): en el
  pase base `need_clip` es `true` y se escriben también los `s_clip`.
- Los LNI se repiten mucho dentro de un frame: ratio LNI únicos/`num_xyz`
  ponderado por vértices: **0,442** en todo el corpus, **0,348** en monstruos,
  **0,662** en ítems y **0,316** en players. Casos extremos: viewmodels como
  `w_rlauncher` tienen ~1,4 normales únicas/frame (frente a 119 vértices).

### 1.3 Reparto estático (SH-4, `pvr_alias.o` release `-O2` fresco)

Contando instrucciones de los bucles generados:

| Fase | Coste aproximado | Observaciones |
|---|---|---|
| Sombreado directo (`<=384`) | **~50–55 instr/vértice único** | 3× `(l * shadelight * 255)` + clamp + `r_lightpacktable` + pack ARGB, con ramas de clamp por canal. Incluye lookup a `shadedots`. |
| Sombreado LUT (`>384`) | ~45 instr/entrada LUT + ~10–11 instr/vértice | 256 entradas fijas (~11,5 K instr/entidad) + lookup. Sólo 5 modelos la usan. |
| `R_AliasXform` | **~38–40 instr/vértice único** | FTRV + FSRRA+Newton + escritura `s_scr`/`s_clip`; 4 vértices por iteración. |
| Emisión strip directa | **~35–37 instr/vértice emitido** + ~40–50 instr/prim | 8 stores de 32 B al SQ, `pref`, lecturas de `s_scr` y glcmd. |
| `PVR_MetricCount` residual release | ~12–15 instr/prim | 3 checks `if (*id<0) *id=-1` inlinados aunque `ENABLE_METRICS=0`; contado dentro del overhead de prim. |

Presupuesto orientativo por entidad (asumiendo `all_front`, sin glow):

| Entidad | Sombreado | Xform | Emit | Total aprox. | Reparto |
|---|---:|---:|---:|---:|---|
| soldier (227 únicos, 760 emitidos, 132 prims) | ~12,3 K | ~9 K | ~34 K | **~55 K instr** | emit ~62 %, shade ~22 %, xform ~16 % |
| barrels (92, 275, 47) | ~5,0 K | ~3,7 K | ~12 K | **~21 K instr** | emit ~58 %, shade ~24 %, xform ~17 % |
| boss1 (936, 2794, 465, LUT) | ~21 K | ~37 K | ~126 K | **~184 K instr** | emit ~68 %, xform ~20 %, shade ~12 % |

Con la referencia histórica de `bench_items` (~12,5 ms de `R_AliasEmit1` con
~94 entidades / ~83 alias), el orden de magnitud encaja: el emisor manda, pero
el sombreado directo pesa más de lo que sugiere su tamaño porque lo ejecutan
149/154 modelos, incluidos todos los enemigos frecuentes.

### 1.4 Candidatos de optimización (ordenados por retorno/riesgo)

1. **Caché perezosa por normal para el camino directo (prioridad alta,
   bajo riesgo).** Sustituir el bucle directo por una caché de 256 colores
   empaquetados + bitmap de 32 B (8 palabras) por entidad: en el primer uso de
   un `lightnormalindex` se calcula el color con la **misma aritmética exacta**
   que la ruta directa; en los siguientes sólo se hace lookup. Con ratio de
   normales únicas 0,35–0,66, el coste de sombreado baja ~30–50 % (soldier
   119/227; viewmodels casi a cero) y el total de `R_AliasEmit1` ~8–12 % en
   monstruos/ítems. Mantener la LUT actual para `>384` en el primer paso (o
   probarla también con la caché perezosa). El bitmap evita limpiar 1 KiB por
   entidad. Sería bit-idéntico a la ruta directa actual y no toca la ruta LUT.

2. **Copiar el vértice PVR como 8 palabras enteras en el emisor (prioridad
   alta, riesgo medio, medir A/B).** En `PVR_EmitAliasGlcmdsWalk` los campos
   son sólo bits de `float`: GCC usa `fmov` + muchos `add` de dirección porque
   `fmov` no tiene direccionamiento con desplazamiento. Un prototipo SH-4 con
   vistas `uint32_t` (8 words, mismo layout de 32 B) baja el cuerpo del bucle
   de ~37 a ~27 instrucciones (−27 % en el bucle de emisión). Es copia
   bit-exacta y aplica también a `PVR_EmitAliasPrim`; el límite real puede ser
   SQ/TA, así que validar con `R_AliasEmit1`/frame y no sólo con instrucciones.

3. **Eliminar el resto de `PVR_MetricCount` en release (fácil, ganancia
   segura).** En `pvr_alias.c:62-68` el helper sigue emitiendo
   `if (*id < 0) *id = -1` aunque `Metrics_CounterId`/`Metrics_CountById` sean
   no-op; el objdump release muestra los tres checks por prim. Envolver el
   helper/llamadas con `#if ENABLE_METRICS` (macro no-op en release) elimina
   ~12–15 instr/prim (~3 % del total de soldier y algo más en escenas con
   muchas primitivas cortas). El mismo patrón existe en
   `pvr_surf.c`/`pvr_flare.c`. En debug, además, las 3 llamadas por prim
   inflan la medición de `R_AliasEmit1`; no confundir debug con release.

4. **Menores (medir antes):**
   - `need_clip` sólo si realmente se va a encolar glow (`PVR_GlowAllowed &&
     !translucent && ...`): evita los stores a `s_clip` para glowmask cuando el
     glow está desactivado/lejano; en gameplay normal con glow activo no ahorra.
   - Precalcular `lr/lg/lb = shadelight * 255` una vez por entidad en la ruta
     directa: ahorra 3 `FMUL`/vértice, pero cambia el orden de redondeo
     (`l*s*255` vs `l*(s*255)`), no bit-exacto; validar visualmente.
   - Separar el bucle `all_front` del de visibilidad y/o hoist de la rama
     `white` por prim; ganancia pequeña.
   - Si se quiere bajar `PVR_ALIAS_LUT_MIN`, el punto de corte estático ronda
     ~260–300 entradas (no 384), pero sólo afecta a 5–10 modelos; la caché
     perezosa del punto 1 cubre mucho mejor a todos los modelos pequeños.

### 1.5 Validación pendiente

No hay dump DC fresco de `R_AliasEmit1` en el workspace; las cifras de
instrucciones son estáticas y las de milisegundos son la referencia histórica.
Al implementar: A/B con `metrics_dump` en `bench_items`, `bench_enemies`,
`base1`/`base2`, viewmodel, `give powersuit` (shell), glow on/off y
translúcidos; comparar `R_AliasEmit1` (recordar que incluye `R_AliasXform`) y
frame total, no sólo conteos de instrucciones.

---

## 2. RAM ahorrada al sacar MCMD2 del binario compilado

### 2.1 Método

Copia temporal del árbol (`/tmp/nomcmd`) con **MCMD2 compilado fuera** (no
borrado del repo): se excluyó `mcmd2.o`, se anularon el loader/validador/
`MCMD_EnsureFrames`, la sonda de `Mod_ForName`, los remaps de
`pvr_alias.c`/`gl_mesh.c`, `r_mcmd2`, el fallback `.mcmd2` de `fs_api`, la
sonda de `ui_main`, el parser MCMD de `cl_download` y los contadores/parser
`MCMD_*`+`MLOAD-MCMD` de debug. Se compilaron PVR+AICA debug y release con el
toolchain KOS y flags actuales, y se comparó contra la misma copia sin tocar
(objetos release refrescados con el decoder v3 actual).

### 2.2 Resultado medido

| Métrica | Debug base | Debug sin MCMD | Δ | Release base | Release sin MCMD | Δ |
|---|---:|---:|---:|---:|---:|---:|
| `.text` | 1.171.676 B | 1.160.700 B | **−10.976 B** | 1.125.060 B | 1.115.076 B | **−9.984 B** |
| `.rodata` | 166.104 B | 165.076 B | **−1.028 B** | 150.640 B | 149.992 B | **−648 B** |
| `.data` | 87.940 B | 87.940 B | 0 | 87.936 B | 87.936 B | 0 |
| `.bss` | 932.460 B | 917.736 B | **−14.724 B** | 822.892 B | 822.888 B | **−4 B** |
| Suma de contenido | — | — | **−26.728 B** | — | — | **−10.636 B** |
| Fin de imagen (`_end`) | `8c251d4c` | `8c249fc8` | **−32.132 B** | `8c2274cc` | `8c225248` | **−8.836 B** |
| `.bin` plano | 1.434.312 B | 1.416.900 B | −17.412 B | 1.369.692 B | 1.360.852 B | −8.840 B |
| `.elf` en disco | 10.212.696 B | 10.127.060 B | −85.636 B | 9.886.432 B | 9.806.328 B | −80.104 B |

Notas:

- La diferencia de `.text`/`.rodata`/`.bss` es el contenido eliminado; el
  desplazamiento de `_end` incluye el reajuste de huecos de alineación entre
  segmentos (en debug el hueco text→rodata se reduce y `_end` baja 32,1 KiB;
  en release el hueco crece y `_end` baja 8,8 KiB).
- `ramcast_pool_total` se calcula como `(_arch_mem_top - stack_margin) -
  sbrk(0)`, y `sbrk(0)` arranca al final de la imagen; por tanto el margen
  liberado se traslada ~1:1 al pool y al **HunkPool** (≈31,4 KiB debug /
  ≈8,6 KiB release en estas builds; la suma de secciones es 26,7/10,6 KiB).
- El grueso de debug es `mcmd_dbg_stats` (`160 × 92 B = 14.720 B` de BSS) más
  `MCMD_DebugReset/Emit` y el catálogo/parser de métricas MCMD. En release no
  existe ese BSS de debug: quedan ~10 KiB de código/rodata MCMD.
- Reparto debug por objeto (aprox.): `mcmd2.o` ~4,5 KiB text+ro; `models.o`
  ~3,4 KiB text+ro + 14,7 KiB BSS; `model_validate.o` ~2,0 KiB;
  `r_model.o` ~1,1 KiB; `pvr_alias.o` ~0,3 KiB; `fs_api`, `ui_main`,
  `cl_download`, `r_cvar`, `r_alias`, `metrics`/`metrics_load` el resto.

### 2.3 Residencias dinámicas MCMD2 (no confundir con el binario)

En el mirror actual **MD2-only** (154 `.md2`, 0 `.mcmd2`) las asignaciones
MCMD ya son cero: `mcmd_chain` (8 KiB en `globals_island`) y `mcmd_vlc` LUT
(8 KiB, v3) se crean de forma perezosa en el primer uso MCMD, y los pools/
tablas por modelo no existen. Sacar MCMD del binario **no vuelve a ahorrar**
esos bytes en el estado actual.

Si se usaran assets `.mcmd2`, quitar el soporte evitaría además 16 KiB de
`StaticPool` una sola vez (8 KiB de scratch + 8 KiB de LUT v3) y el scaffolding
por modelo (en el corpus completo, 859.484 B de pools/tablas; p. ej. soldier
13.980 B por modelo residente), a cambio de cargar MD2 y su mayor tamaño de
fichero (ver `IA/investigacion-mcmd2-coste-cpu-ram-2026-12-27.md`).

### 2.4 Conclusión

Si el runtime oficial pasa a ser MD2-only, compilar MCMD fuera (manteniendo
código/formato/lab en el repo, idealmente tras un flag de build `WITH_MCMD2`)
libera **~8,6–10,6 KiB en release** y **~31–32 KiB en debug** de imagen/RAM
(la mayor parte del debug es el BSS de estadísticas), sin coste de runtime.
Es una ganancia modesta frente a los ~2,7 MiB libres de Hunk, pero gratuita y
sin tocar el formato; si se quiere conservar la opción MCMD en el binario, no
compensa por sí sola.
