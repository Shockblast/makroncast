# Investigación: coste de CPU y RAM de MCMD2 (SH-4 / Dreamcast)

Fecha: 2026-12-27
Estado: **en curso** (mediciones de corpus, logs PC, y microbenchmark SH-4 con
`sh-elf-gcc` + `qemu-sh4` ya hechas; faltan validaciones A/B finales y decisión).
Alcance: decidir si mantener MCMD2 completo, reducirlo a armas, o abandonarlo,
y qué optimizaciones de decode/cache tienen retorno real en SH-4.

---

## 0. Resumen ejecutivo (parcial)

- **Contexto de RAM actual de DC (corregido 2026-12-27)**: HunkPool cap
  10.734 KB. El pico medido de `power2` **después de `1f71e0ff`** (MCBSP v3
  + high allocator, dic-23) es **7.833 KB (7.984 KB con `give all`)**:
  **~2.750–2.900 KiB libres (~2,7–2,8 MiB)**, no 410 KB. El dato de
  10.324 KB/410 KB libres era del `IA/desglose-zone-hunk-2026-12-12.md`,
  anterior al recorte de hunk de MCBSP. Ojo: el pool persistente de modelos
  (`8e9a3fd1`) está *opt-in* en DC (`r_model_pool 0`); si se activa, en PC
  medía +1.690 KB de mark (+1.040 KB en base1), pendiente de validar en DC.
- **Consecuencia**: con ~2,75 MiB libres, **MCMD2 ya no es obligatorio por
  RAM en los mapas actuales**. En `power2` los 5 monstruos principales sólo
  ahorran ~350 KB netos con MCMD2 (berserk 55, gladiatr 23, gunner 88,
  flyer 25, bitch 159 KB) más objetos/armas/items (poco más); volver a MD2
  esos modelos cabe de sobra. El ahorro de 3,49 MB del corpus es acumulado
  de 80 modelos, no simultáneo por mapa.
- **Decisión revisada**: el mejor reparto probable es **híbrido por modelo**
  (MD2 para monstruos calientes, MCMD2 para modelos grandes/fríos como jefes
  y quizá el resto por disco). Datos medidos: pasar **solo soldier** a MD2
  cuesta **+118 KiB** residentes (4 % del margen actual) y elimina el **87 %
  de los vértices-decode de `base2`/`base3`** (20,99 M de 24,25 M en base2);
  los 4 monstruos calientes (soldier+infantry+flyer+gunner) cuestan
  **+274 KiB** (~10 % del margen) y eliminan ~95–99 % del decode; los 5
  monstruos top (añadiendo berserk) ~+330 KiB. Medido en `power2` (PC32
  debug, `r_model_pool 0`, §5.4): **armas + monstruos MD2 sube el pico de
  hunk sólo +411 KiB** → DC ≈ 8244 KiB (8395 con `give all`), dejando
  ~2,43/2,28 MiB libres. No usar MD2 para armas: su decode ya es ruido y su
  ahorro neto es pequeño (~87 KB en 11 armas g/v).
  Si se prefiere conservar MCMD2 en todo, quedan igualmente las palancas de
  cache/keyframes/decoder rápido (§4–§5), pero ya no es una obligación de RAM.
- **Micro-optimización del decoder (medida)**: con bitstream alineado a 16
  bits en formato v3 (sin copia/bounds-checks), lector MSB + refill inline,
  tabla VLC empaquetada de 12 bits y unroll de las 3 componentes se baja a
  **71,0 instrucciones/vértice (−57 %, 2,33x)**; sin tabla (branchy + unroll)
  son 88,6 instr/vértice (1,87x) con 0 KB de tabla. El formato v3 cuesta sólo
  ~18 KB en los 80 ficheros (0,23 %).

---

## 1. Formato MCMD2 (resumen operativo)

- Contenedor residente: cabecera 68 B + skins/grupos/framedir/geometría
  (st/tris/glcmds) + records de frame.
- Records: grupos por nombre de animación; primer frame del grupo ABS
  (`kind=0`, vértices crudos), resto SEQ (`kind=1`, DPCM secuencial contra el
  frame anterior con VLC de 4 longitudes: `0` 1 bit, `10`+4b =6 bits,
  `110`+6b =9 bits, `111`+9b =12 bits; `lightnormalindex` 1 bit si repite o
  1+8 bits si cambia).
- v2/Q: rejilla de cuantización unificada por grupo (escala/trans en grupo,
  48 B/grupo); v1: escala/trans por frame (24 B/frame).
- El decode es bajo demanda: `MCMD_EnsureFrames()` mantiene slots 0/1 (par de
  dibujo) + 10 slots LRU (`MCMD_POOL_SLOTS=12` en `mcmd2.h`) por modelo.
- El motor sólo re-mapea `frame/oldframe` a 0/1 alrededor del lerp clásico
  (`pvr_alias.c`, `gl_mesh.c`).

---

## 2. Coste de RAM real de los modelos MCMD2

Script de análisis (Python, sobre `gamedata/quake2/baseq2/**/*.mcmd2` y MD2
original en `gamedata/baseq2` / `gamedata/assets`):

- **Fichero**: 80 `.mcmd2` = 7.974.679 B frente a 12.324.641 B de MD2
  equivalentes: **−4.349.962 B (−35,3 %)**. 49 ficheros v1, 31 v2.
- **Residente MCMD2** = fichero + tablas (`groups*24 + framedir*4 + v2
  scale/trans`) + `sizeof(mcmdmodel_t)=272 B` + `12 * (40 + num_xyz*4)` de
  slots (en SH-4 32-bit; debug añade algún puntero) + `mcmd_chain` compartido
  8 KB una vez:
  - Extra total de pools/tablas: **859.484 B**.
  - **Neto vs MD2: 8.834.163 B vs 12.324.641 B → ahorro 3.490.478 B
    (28,3 %)**.
  - Si se usara un pool de sólo 2 slots (sin cache LRU): ahorro **4.127.238 B
    (33,5 %)**; el cache de 12 slots cuesta ~637 KB extra en todo el corpus.
- Por categorías (fichero MD2→MCMD, neto residente con pool 12 / pool 2):

| Categoría | n | MD2 | MCMD2 | ahorro fichero | neto pool12 | neto pool2 |
|---|---:|---:|---:|---:|---:|---:|
| monsters | 21 | 8.214.768 | 5.106.381 | 3.108.387 (37,8 %) | 2.668.963 | 3.008.403 |
| players (tris + armas) | 39 | 3.339.173 | 2.328.978 | 1.010.195 (30,3 %) | 750.851 | 922.691 |
| weapons (v_*/g_*) | 11 | 622.444 | 426.428 | 196.016 (31,5 %) | 86.824 | 172.304 |
| objects | 9 | 148.256 | 112.892 | 35.364 (23,9 %) | **−16.160** | 23.840 |

Modelos clave (bytes residentes; net = MD2 − (mcmd + extra)):

| Modelo | v | nxyz | frames | MD2 | MCMD | extra pool12+tab+struct | neto |
|---|---:|---:|---:|---:|---:|---:|---:|
| soldier/tris | 2 | 227 | 475 | 466.968 | 332.097 | 13.980 | **+120.891** |
| infantry/tris | 2 | 240 | 207 | 224.420 | 169.981 | 13.532 | +40.907 |
| flyer/tris | 2 | 215 | 151 | 150.068 | 113.371 | 12.156 | +24.541 |
| gunner/tris | 2 | 329 | 209 | 306.628 | 201.246 | 17.764 | +87.618 |
| flipper/tris | 2 | 308 | 160 | 224.472 | 193.521 | 16.464 | +14.487 |
| r_explode/tris | 2 | 140 | 49 | 38.136 | 30.306 | 7.812 | +18 |
| boss1/tris | 2 | 936 | 254 | 1.021.864 | 442.099 | 47.320 | +532.445 |
| boss3/rider | 1 | 493 | 491 | 1.021.012 | 598.801 | 26.668 | +395.543 |
| players/male/tris | 2 | 315 | 198 | 278.592 | 204.475 | 17.432 | +56.685 |
| weapons/v_blast | 1 | 158 | 56 | 47.980 | 32.838 | 8.656 | +6.486 |
| weapons/v_shotg (p. ej.) | 1 | 138 | 40 | 33.928 | 27.004 | 7.632 | **−708** |

- **10 modelos tienen neto ≤ 0** con pool 12 (objects pequeños, `v_shotg`,
  `v_chain`, `banner`, `commandr`…): su pool es grande comparado con el
  ahorro. Un pool de 2 slots los haría positivos.
- **Contexto de memoria DC (actualizado)**: HunkPool cap ~10.734 KB; pico
  medido de `power2` tras `1f71e0ff` = **7.833 KiB** (7.984 KiB con
  `give all`) → **~2.750–2.900 KiB libres**. El pico actual de `base1` es
  5.081 KiB según `1f71e0ff`; el valor ~8.406 KB que aparecía en logs/planes
  antiguos corresponde al contenedor previo al recorte, no al working set
  actual.
- La expansión MD2 de los monstruos calientes cuesta, respecto a MCMD2
  residente actual:
  - soldier: **+120.891 B (~118 KiB)**
  - infantry: +40.907 B (~40 KiB)
  - flyer: +24.541 B (~24 KiB)
  - gunner: +87.618 B (~86 KiB)
  - berserk: +55.382 B (~54 KiB)
  - los 4 calientes base2 (soldier+infantry+flyer+gunner): **+274 KiB
    (~10 % del margen actual)**; los 5 top: ~+330 KiB (~12 %).
- Por tanto la afirmación antigua "no cabe" era falsa con los datos actuales;
  el margen permite de sobra el híbrido. Si se activa el pool persistente de
  modelos en DC (`r_model_pool`, hoy 0 por defecto; en PC +1.690 KB de mark y
  +1.040 KB en base1), el margen baja a ~1,0–1,7 MB, y aun así +274 KiB sigue
  cabiendo (mejor medir en HW `mem_peaks` con el pool activo).

---

## 3. Coste de CPU observado en logs (`base2`, etc.)

`gamedata/quake2/baseq2/qconsole.log` (run PC debug con `loadreport`):

| Mapa | records (`steps`) | vértices-decode (`steps*nxyz`) | reparto principal |
|---|---:|---:|---|
| base1 | 73.094 | 16,47 M | soldier 56.312 (12,78 M verts), infantry 13.794 |
| base2 | 106.842 | **24,25 M** | **soldier 92.460 (20,99 M verts, 87 %)**, infantry 12.274; r_explode 1.609 |
| base3 | 114.756 | 26,02 M | soldier 85.484 (19,40 M), infantry 17.209, flyer 7.911 |
| base2 backtrack | 28.660 | 6,68 M | flyer 15.239, infantry 7.103, gunner 2.778, soldier 3.026 |
| strike | 119.156 | 27,79 M | soldier 86.253 (19,58 M), flipper 10.666, flyer 9.037 |

- `MCMD_Steps` cuenta records integrados, no vértices; soldier pesa 227
  vértices/record. **El coste real se dispara por `cold`/`resume`**, no sólo
  por avance secuencial.
- Detalle soldier en base2: `cold=2323 resume=4513 poolhit=11665 hit=2137
  evict=57 steps=92460 events=11306` → **8,18 records por evento de decode**.
  En strike: 86.253/10.348 = 8,34; cold 3145, resume 5096, poolhit 11152,
  evict 44.
- Los viewmodels (`v_*`) suman decenas/cientos de records en todo el mapa
  (ej. strike: v_rail 597, v_hyperb 300, etc.): el decode de armas es
  despreciable; su coste de gameplay es carga de fichero/skin/sonido, no VLC.
- La cadena de dependencia es secuencial desde la cabeza del grupo o desde el
  frame cacheado más cercano; con 12 slots compartidos entre ~35 soldados en
  `base2`, las fases de cada instancia se pisan.

---

## 4. Microbenchmark SH-4 del decoder

### 4.1 Método

- Compilado con el toolchain real del contenedor KOSAIO:
  `sh-elf-gcc 15.2.0`, flags equivalentes al release DC (`-O2 -m4-single -ml
  -fno-PIC -fno-PIE -fomit-frame-pointer -mfsrra -mfsca -ffunction-sections
  -fdata-sections -DPLATFORM_DC -DENABLE_METRICS=0`).
- Enlazado como ELF SH4 estático mínimo y ejecutado con `qemu-sh4` (QEMU 8.2.2).
- Conteo **exacto de instrucciones SH-4 dinámicas** con
  `qemu-sh4 -d in_asm,exec,nochain`, mapeando cada TB a su bloque `IN:` y
  contando ejecuciones; el código de `mcmd_decode_record` se cuenta aparte de
  `_MCMD_DecodeFrom`, `memcpy`, etc.
- Carga: `soldier/tris.mcmd2`, grupo mayor (203 frames: 1 ABS + 202 SEQ), 227
  vértices/frame = 46.081 vértices por pasada; una pasada para el conteo (el
  arranque/runtime es <0,5 %).
- Comprobación de bit-exactitud: checksum de todos los frames decodificados
  comparado contra el decoder actual (debe coincidir; las variantes probadas
  dieron `ok 203 checksum 162`).

### 4.2 Resultados de instrucciones dinámicas (por pasada de 203 records)

`mcmd_decode_record` solo (sin `MCMD_DecodeFrom`/`memcpy`/transform), 46.081
vértices (203 frames, 1 ABS + 202 SEQ de soldier, grupo mayor). Todas las
variantes con bit-exactitud (`checksum 162`) y formato v3 alineado a 16 bits
(parejas de bytes ya en orden big-endian, 2 bytes/word; 1 byte pad tras kind):

| Variante | instr dinámicas | instr/vértice | vs actual |
|---|---:|---:|---:|
| **Actual** (fichero v2 sin alinear, lector word-fed + bmask/bpeek/bget) | 7.617.072 | **165,3** | 100 % |
| v3 alineado, prefijo branchy, **sin tabla** | 4.272.915 | 92,7 | −43,9 % (1,78x) |
| v3 alineado, prefijo branchy + **unroll 3 componentes** | 4.080.514 | 88,6 | −46,4 % (1,87x) |
| v3 alineado, **tabla 12-bit empaquetada (8 KB)** | 4.025.894 | 87,4 | −47,1 % (1,89x) |
| v3 alineado, **tabla 12-bit + unroll** | **3.272.430** | **71,0** | **−57,0 % (2,33x)** |
| v3 alineado, tabla 10-bit (2 KB) + unroll | 4.207.444 | 91,3 | −44,8 % (1,81x) |
| v3 alineado, branchy + unroll + lni branchless | 3.770.849 | 82,2 | −50,3 % (2,01x) |

- La tabla de 12 bits va empaquetada en `int16_t`: `((delta * 16) | len)`;
  `mov.w` de SH-4 ya sign-extiende, y se descompone con `e >> 4` y `e & 15`.
  En rama lenta no hay lecturas no alineadas: el bitstream v3 está alineado a
  16 bits y cada palabra ya viene en orden de bits correcto.
- La tabla de 10 bits (2 KB) cubre 95,6 % de códigos (todo menos `111`+9b),
  pero el branch lento + extra de índice la deja en **91,3** instr/vértice:
  no compensa frente a branchy+unroll (88,6) si se quiere ahorrar RAM; la de
  12 bits (8 KB) sí da el salto a 71,0.
- **lni branchless empeora** (82,2 vs 71,0): el branch sí/flag de 1 bit es más
  barato que máscara+OR+shift variable en SH-4.
- **Overhead del formato v3**: +1 byte de padding por record (tras `kind` para
  alinear el bitstream) + padding a byte par del bitstream. Medido: soldier
  +691 B sobre 332.097 B (0,21 %); total de los 80 `.mcmd2` **+18.131 B sobre
  7.974.679 B (0,23 %)**. No cambia ahorro de RAM de forma apreciable.
- Ojo con el coste de la tabla de 8 KB: en DC `.rodata`/BSS cuenta contra el
  pool, pero ahora el margen es ~2,75 MiB (8 KB = 0,3 % del margen, no 2 %);
  aun así la versión branchy+unroll da 1,87x sin tabla.
- Estimación absoluta: 165 instr/vértice × 24,25 M vértices (base2) ≈
  **4.000 M instrucciones**; a 200 MHz SH-4 y ~0,8–1,2 IPC ≈ **17–25 s de CPU
  por mapa**. Con 71 instr/vértice serían ~1.720 M ≈ **7–11 s**; y encima hay
  que sumar la reducción de vértices-decode por cache/keyframes (§5).

### 4.3 Notas del benchmark y pendientes

- El banco está en `/tmp/opencode/sh4bench/` (temporal): `bench_main.c`,
  `mcmd_opt.c`, `data_v3.S`, `soldier_v3.mcmd2`; el ELF SH4 se ejecuta con
  `qemu-sh4` y se cuenta con `/tmp/parse_q.py` (`-d in_asm,exec,nochain`).
  Compilado con las flags reales del contenedor `KOSAIO`.
- El fichero `soldier_v3.mcmd2` es una transformación ad-hoc del v2 actual
  (records alineados a 2 B, 1 byte pad tras `kind`, bitstream en palabras
  uint16 little-endian con bytes intercambiados) sólo para medir; el cook real
  tendría que emitir el formato v3 y el engine aceptarlo (o mantener fallback
  v1/v2).
- Pendiente: validar la variante sobre los 80 modelos (no sólo soldier) y
  pasar de instrucciones dinámicas a ciclos reales en HW/Flycast; probar
  32-bit output packing; medir A/B de pool/keyframes con `MLOAD-MCMD`.

### 4.4 Implementación v3 + tabla en `StaticPool` (2026-12-27)

Implementado en engine/cook/lab:

- `cook/mcmd2.py` emite **v3** (lossless per-frame o Q vía `flags` bit0);
  overhead medido en los 80 modelos: **+18.451 B sobre 7.974.679 B (0,231 %)**.
- `mcmd2.c`: lector v3 MSB-alineado a 16 bits, refill inline, LUT `int16_t`
  12-bit `(delta<<4)|len` y unroll de 3 componentes; el lector acota por
  `ceil(nbits/16)` palabras (corruptos -> cero, sin OOB). La tabla de **8 KiB**
  vive en `globals_island` con `Mem_BufferCreate("mcmd_vlc", 4096*2, TAG_MODEL)`
  (en PC el Peak Global pasó de 480 a 488 KB/512); si falla la reserva, cae a
  la ruta branchy (1,87x). Mantiene decoder v1/v2 para assets antiguos.
- **Medición final del engine** (mismo banco SH-4, soldier, 203 records):
  `mcmd_decode_record_v3` = 3.467.735 instr → **75,3 instr/vértice**
  (vs 165,3 actual = **2,20x**; el bench daba 71,0 sin el bound-check de
  seguridad). Fallback branchy ya validado.
- **Verificación**: 80/80 modelos v3 decodificados bit-exactos contra el
  decoder v1/v2 equivalente (incluidos scale/trans), tanto con LUT como con
  fallback branchy (`verify_v3_host`); 80/80 aceptados por
  `Alias_MCMDContainerValid`; self-tests del validador OK; PC32 debug cargó
  `power2` entero con los 80 `.mcmd2` v3: **Peak Hunk 8190 KiB** vs 8187 KiB
  (sólo +3 KiB por padding v3) y sin errores; `MCMD` residente 1.728.962 B.
- `SPEC.md` documenta v3; `mcmd2lab` decoder/boundcheck/verify soportan v3.
- Pendiente en HW/Flycast: medir `R_MCMDDecode` real y probar fallback
  estático (ya probado en host), más re-cook/sync de assets con
  `./mkdc cook --mcmd2 --force`.

---

## 5. Palancas algorítmicas (no micro-VLC)

### 5.1 Cache de frames: el elefante en la habitación

Estado actual por modelo:
- 12 slots × `(40 + num_xyz*4)` bytes. Soldier: 12×948 = 11.376 B; ~35
  soldados simultáneos en `base2` (censo: 35 soldier + 9 infantry + 3 flyer +
  3 gunner, 59 monstruos).
- Cada slot sólo guarda un frame; las instancias comparten el pool por modelo.
  Con más fases activas que slots, el `anchor-in-place` se rompe y cada
  `EnsureFrames` re-integra cadenas de media ~8 records (cold/resume).
- **Coste de un pool mayor es nimio frente al ahorro**: para soldier, 40 slots
  = 37,9 KB (+26,5 KB sobre 12). Para el conjunto de un mapa, +50–150 KB
  típicamente. Con el margen actual (~2,75 MiB) no es un problema de RAM; el
  pool adaptativo sigue siendo interesante si se decide conservar MCMD2 en
  los monstruos calientes (en ese caso 2 slots para armas/objetos de 1
  instancia recupera ~637 KB teóricos del corpus y hace positivos los 10
  modelos con neto ≤ 0).
- **Alternativa/mejor**: slot anclado por índice de entidad (reserva 1 slot
  por instancia visible del modelo, o un ring de K slots por modelo dimensionado
  al `max_instances` del mapa) en vez de LRU ciego. En soldier `base2`, con
  ~35 entidades eso acota el coste secuencial a ~1 record por avance de
  animación (paso de ~8× menos records integrados) más los primeros frames de
  cada instancia.
- No confundir con `cold` de `smoke`/`gibs` (1 frame: `cold` alto pero `steps~6`
  totales): priorizar `steps * nxyz`.

### 5.2 Keyframes periódicos en cook

- Los grupos largos de soldier (203, 69, 57, 47, 45 frames…), infantry
  (71, 54…), flyer (45, 38…), gunner (70, 51…) hacen que un `cold` al inicio
  de grupo integre decenas de records. Insertar un ABS (`kind=0`) cada N
  frames en grupos largos acota la integración desde ese keyframe a ≤N.
- **El decoder actual ya decodifica ABS intermedios**: `mcmd_decode_record`
  hace `memcpy` y vuelve sin tocar `ref` para `kind=0`; `MCMD_DecodeFrom`
  itera `i=start+1..target` llamando al record de cada frame (un ABS reinicia
  la cadena). Sólo el head del grupo es obligatorio ABS; verificar que la
  validación de `model_validate.c` no prohíbe `kind=0` intermedio.
- Para que el keyframe evite trabajo hay que cambiar `MCMD_DecodeFrom`:
  antes de integrar, buscar hacia atrás desde `target` (ventana ≤N frames,
  limitada por `base`) el ABS más reciente y usarlo como inicio si es más
  nuevo que el hint de cache (o si no hay hint). El scan son ≤N lecturas de
  byte a `framedir[i]` por evento de decode: coste despreciable frente al
  decode. Si no hay keyframes (ficheros antiguos) el scan se agota en N y se
  comporta igual que hoy (sólo un pequeño coste fijo por evento).
- **Coste medido en bytes** (convertir frames a ABS cada N, contra fichero
  actual):

| Modelo | N=8 | N=16 | N=24 | N=32 |
|---|---:|---:|---:|---:|
| soldier (332.097 B) | +55 ABS / +15.645 B (4,7 %) | +25 / +7.697 B (2,3 %) | +14 / +4.926 B (1,5 %) | +11 / +3.475 B (1,0 %) |
| infantry (169.981 B) | +20 / +5.229 B | +10 / +2.348 B | +4 / +824 B | +3 / +1.475 B |
| flyer (113.371 B) | +13 / +3.934 B | +5 / +1.343 B | +2 / +782 B | +2 / +911 B |
| gunner (201.246 B) | +20 / +11.761 B | +9 / +4.830 B | +5 / +2.841 B | +3 / +1.901 B |
| corpus 80 modelos | — | +397 ABS / +186.520 B (2,3 %) | +169 / +97.290 B (1,2 %) | — |

- Es una opción **sólo cook + pequeño cambio de decoder**, compatible con
  v1/v2 (sin cambio de formato obligatorio), y ataca directamente los
  `cold=2323`/`resume=4513` de soldier en `base2` (13,5 records por evento
  cold/resume de media). Con N=16 el peor caso de cadena desde un keyframe es
  16; con el pool actual muchos `resume` se acortan también al keyframe más
  cercano si el scan se combina con el hint (elegir el más nuevo).
- Ojo: no acelera el avance secuencial normal (1 record/frame) y añade bytes
  al fichero residente; con un pool por instancia que ya elimine cold/resume
  su beneficio baja. Conviene A/B con `steps/events` en `base2` antes de
  hornear en todos los assets.

### 5.3 Híbrido MD2/MCMD2 (ahora opción principal)

- Para un modelo concreto, cargar MD2 en vez de MCMD2 evita su decode (lerp
  clásico directo) a cambio del delta de RAM de la tabla §2. Con el margen
  actual (~2,75 MiB en `power2`) **es perfectamente viable**:
  - **soldier solo:** +118 KiB residentes → elimina 20,99 M de 24,25 M
    vértices-decode de `base2` (87 %), por ~4 % del margen.
  - **soldier+infantry+flyer+gunner:** +274 KiB (~10 % del margen) → elimina
    ~99 % de los vértices-decode de `base2` (y ~95 % de base1).
  - **5 top monstruos** (añade berserk): ~+330 KiB (~12 %).
  - Con `r_model_pool` activo (~1–1,7 MB según PC) sigue habiendo margen,
    pero medir en HW antes de fijarlo.
- **Cómo hacerlo sin tocar engine**: el motor ya acepta MD2 o MCMD2 por
  modelo (`Mod_ForName` prefiere `.mcmd2` si existe, si no `.md2`); sólo hay
  que decidir en cook/sync qué modelos se hornean a `.mcmd2` y cuáles se
  envían como `.md2` (el `.md2` staged ya tiene fanstrip). Alternativa global
  de debug: `r_mcmd2 0` fuerza MD2 en todos (pierde ahorro de disco/RAM).
- **Qué conservar en MCMD2** si se hace híbrido: modelos grandes y fríos
  (jefes `boss1`/`boss2`/`boss3 jorg`/`rider` ahorran 128–532 KB cada uno y
  se decodifican poco), y opcionalmente el resto de modelos raros/objetos si
  interesa el ahorro de disco (4,35 MB en corpus) y casi no cuestan CPU.
- **No usar MD2 para armas**: su decode ya es ruido (decenas/cientos de steps
  por mapa) y MCMD sólo ahorra ~87 KB netos en las 11 armas g/v. "Sólo armas
  en MCMD" sería lo contrario de lo óptimo.

### 5.4 Medición `power2` MCBSP + armas/monstruos MD2 (2026-12-27)

Medido en PC32 debug GL (`+map power2`, `r_model_pool 0`, MCBSP actual, 400
`wait` tras carga, `mem_peaks` + `modellist`; mirror temporal con `.mcmd2`
sustituido por el `.md2` staged de `gamedata/assets`):

| Variante | Peak Hunk PC32 debug | Δ vs base | Modelos residentes (`modellist`) |
|---|---:|---:|---|
| base (MCMD2) | **8187 KiB** | — | total 1.879.871 B: MCMD 20 = 1.725.931 B, MD2 31 = 118.900 B |
| monstruos MD2 | **8528 KiB** | +341 KiB | total 2.236.008 B; MCMD 15 = 696.884 B, MD2 36 = 1.504.084 B |
| armas MD2 | **8256 KiB** | +69 KiB | total 1.954.889 B; MCMD 11 = 1.304.521 B, MD2 40 = 615.328 B |
| **armas + monstruos MD2** | **8598 KiB** | **+411 KiB** | total 2.311.026 B; MCMD 6 = 275.474 B, MD2 45 = 2.000.512 B |
| todos los modelos MD2 | 8647 KiB | +460 KiB | total 2.364.244 B; MD2 51 = 2.329.204 B |

"Armas" = los 11 `models/weapons/v_*` + `players/*/{weapon,w_*,a_grenades}`
(47 ficheros; en `power2` sólo se cargan los del jugador/modelo activo).
"Monstruos" = `models/monsters/**` (21 ficheros; en `power2` se cargan 5:
gunner, flyer, gladiatr, berserk, bitch).

Traslado a DC (el delta de modelos es independiente del renderer; PC32 GL
difiere en el `glpoly`/geometría, por eso se mide **delta** y se suma al pico
DC medido en `1f71e0ff`):

| Variante | DC estimado (sin give all) | DC con `give all` | Libre vs 10734 KiB |
|---|---:|---:|---:|
| base | 7833 KiB | 7984 KiB | 2901 / 2750 KiB |
| **armas + monstruos MD2** | **8244 KiB** | **8395 KiB** | **2490 / 2339 KiB** |
| todos MD2 | 8293 KiB | 8444 KiB | 2441 / 2290 KiB |

- El `modellist` suma +431.155 B para armas+monstruos, y el pico de hunk
  sube +411 KiB (la diferencia son tablas/pools MCMD que se liberan al no
  existir MCMD en esos modelos).
- **Cabe de sobra**: quedan ~2,43 MiB libres (2,28 MiB con `give all`), sin
  contar el pool persistente (desactivado por defecto en DC; si se activa
  habría que medir de nuevo, y sus monstruos también pasarían a MD2).
- Reproducible con `stuff/experiments/mcmd2lab/measure_md2_variants.py`
  (necesita mirror temporal; no modifica el mirror real).

---

## 6. Recomendación preliminar y plan de pruebas

1. **Decisión de formato por modelo (híbrido), primera opción**: usar MD2 para
   los monstruos calientes (empezar por soldier: +118 KiB, −87 % del decode de
   `base2`; luego infantry/flyer/gunner: total +274 KiB de ~2,75 MiB libres)
   y conservar MCMD2 para modelos grandes/fríos (jefes) o para el resto si se
   quiere el ahorro de disco. Verificar en `mem_peaks` con `r_model_pool=0/1`
   en HW; el engine ya soporta ambos formatos por modelo, es política de
   cook/sync. No limitar MCMD a armas.
2. **Si se prefiere mantener MCMD2 en todo** (p. ej. por disco/CDI o porque el
   pool persistente consuma margen):
   - **Prioridad 1 — cache**: pool adaptativo/por instancia (slots por modelo
     según instancias activas o al menos subir el pool de los monstruos
     calientes con evictions, y bajar a 2 en armas/objetos de 1 instancia).
     Medir A/B con `MLOAD-MCMD` (steps/events/evict) y `R_MCMDDecode`.
   - **Prioridad 2 — decoder rápido**: v3 alineado a 16 bits (1 byte pad por
     record; +18 KB / 0,23 % en corpus) + lector MSB/refill inline + unroll:
     88,6 instr/vértice (1,87x) sin tabla; con tabla empaquetada 12 bits (8 KB)
     71,0 instr/vértice (2,33x). Mantener fallback v1/v2 o re-cocinar. No usar
     lni branchless.
   - **Prioridad 3 — keyframes ABS periódicos en cook** (N=16: +2,3 % soldier,
     +186 KB corpus) con scan acotado a N en `MCMD_DecodeFrom`; medir `steps`
     en `base2`.
3. **Validación**: compilar variantes con `sh-elf-gcc` real (debug/release),
   comparar salida bit-exacta en todos los `.mcmd2` (`verify` host o harness
   SH4) y medir en HW/Flycast con `base2` (sin `give all`) usando
   `MLOAD-MCMD`, `R_MCMDDecode`, `mem_peaks`/hunk.

---

## 7. Anexo: reproducir las mediciones

- Corpus/RAM: script Python ad hoc sobre `gamedata/quake2/baseq2/**/*.mcmd2`
  y MD2 de `gamedata/baseq2` / `gamedata/assets` (fórmula residente en §2).
- Logs CPU: `gamedata/quake2/baseq2/qconsole.log` (`MLOAD-MCMD`, `MLOAD-END`).
- Microbenchmark: `stuff/experiments/mcmd2lab/sh4bench/` (`bench_main.c`,
  `mcmd_opt.c`, `make_v3.py`, `parse_q.py`, `sh4.ld`), ejecutado en el
  contenedor `KOSAIO` con `sh-elf-gcc` + `qemu-sh4`. El fichero
  `soldier_v3.mcmd2` se genera con `make_v3.py` a partir de
  `gamedata/quake2/baseq2/models/monsters/soldier/tris.mcmd2`.
