# MKVL v0 — spec del contenedor de guardado VMU (lab)

Derivada de `IA/PLAN-vmu-saves.md` (revertido en `ba3bd400`) y de
`vmu.h` v2. Contrastada contra el KOS de referencia
(`reference/KallistiOS`: `util/vmu_pkg.c`, `fs/fs_vmu.c`,
`fs/vmufs.c`, `net/net_crc.c`) — §8 recoge lo que cambió del diseño.

## 0. Decisiones congeladas para v0

- Un fichero VMU = **una unidad** (unit-save: cabecera + un payload por
  mapa visitado, tope 8; jail tiene 5).
- Formato propio **MKVL v0** (antes MKV1): checkpoint, no snapshot.
  1 bit/entidad + records solo de lo que el bit no expresa (monstruos
  vivos, muros a medio dañar, drops del jugador, pose del jugador).
- Sin zlib. Checksums propios: Fletcher-16 del payload + CRC-16/CCITT
  del contenedor (con su campo a cero, como KOS — el mismatch del
  2026-10-30 era bug nuestro, no de la tarjeta).
- `serverflags` (máscara `0xFF`) y `spawnpoint` (64 B) **se guardan**
  (softlocks probados sin ellos: `base3$base2a` vs `base3$train`).
- Nombre/controles/gráficos fuera (van en `config.cfg`).
- Cadáveres/gibs/proyectiles fuera (cosmético). Trenes resetean al
  inicio. Puertas a medio mover hacen snap al extremo cercano.

## 1. Presupuesto: 10 KB

Bloque VMU = 512 B. Contenedor VMS (`vmu_pkg_build` NO redondea:
`out = 128 + 512*icon_cnt + data_len`; el redondeo a bloques lo hace
`vmufs_write` con `__align_up`):

```
bloques(payload, icons) = ceil((128 + 512*icons + payload) / 512)
```

Icono: **1 frame (firmado)**. La variante de 3 animados queda
aparcada y, si vuelve, el arte vive en **fichero aparte** (`.ico`
cocinado, cargado en runtime), nunca compilado dentro del ejecutable,
para no engordarlo. Con 1 frame:

| Caso | Payload | Total VMS | Bloques |
|---|---|---|---|
| 1 mapa típico (base1) | ~0,7 KB | ~1,3 KB | 3 |
| 1 mapa peor medido (lab: 81 mons, 1629 ents) | ~2,2 KB | ~2,8 KB | 6 |
| unidad típica (3 mapas) | ~4 KB | ~4,7 KB | **~10** |
| unidad peor medida (jail 1–5: 6652 B + cabecera) | ~6,7 KB | ~7,8 KB | **~16** |

Con icono animado de 3 frames (+1024 B): sumar 2 bloques a cada fila.
Aparcado (ver Icono arriba): si vuelve, el arte va en fichero aparte,
nunca compilado en el ejecutable.

Por unidad (derivado de los lumps, no a mano: `analyze_classic.py`
corta donde hay transición `*`, que es donde el engine borra los
mapas archivados — `SV_GameMap_f`):

| Unidad | Mapas | Payload | VMS 1 icono | VMS 3 iconos |
|---|---|---|---|---|
| U1 base (base1-3, train) | 4 | 5190 B | 6272 B / 12 blq | 7296 B / 14 blq |
| U2 búnker (bunk1, ware1-2) | 3 | 4482 B | 5248 B / 10 blq | 6272 B / 12 blq |
| U3 cárcel (jail1-5, security) | 6 | 7191 B | 8320 B / 16 blq | 9344 B / 18 blq |
| U4 minas (mintro, mine1-4) | 5 | 5386 B | 6272 B / 12 blq | 7296 B / 14 blq |
| U5 fábrica (fact1-3) | 3 | 2628 B | 3712 B / 7 blq | 4736 B / 9 blq |
| U6 planta (power1-2, cool1, waste1-3) | 6 | 7609 B | 8320 B / 16 blq | 9344 B / 18 blq |
| U7 biggun | 1 | 528 B | 1664 B / 3 blq | 2688 B / 5 blq |
| U8 hangar (hangar1-2, lab, command, strike, space) | 6 | 8182 B | 8832 B / 17 blq | 9856 B / 19 blq |
| U9 ciudad (city1-3) | 3 | 5785 B | 6784 B / 13 blq | 7808 B / 15 blq |
| U10 bosses (boss1-2) | 2 | 810 B | 1664 B / 3 blq | 2688 B / 5 blq |

Techo v1 firmado: **típico ≤ 10 KB** (mejor de lo esperado; la peor
unidad real mide 8,8 KB con 1 icono). Cotas superiores: máscara
completa + todos los monstruos vivos.

## 2. Layout del payload (todo LE, offsets explícitos)

```
 0  magic[4]      "MKVL"
 4  version u8    (= 0)
 5  fletcher u16  Fletcher-16 de los bytes [7..len)
 7  skill u8      0-3
 8  map_id u8     índice en la tabla §4
 9  serverflags u8
10  health u8     clamp 1-255
11  max_health u8
12  weapon u8     índice de item, 0 = ninguna
13  itemcount u16 nº de entradas de inventario que siguen
15  spawnpoint[64] (nunca truncar: >63 → rechazo)
79  inventory u16[itemcount]
..  moncount u16 + records de 22 B:
      spawn_idx u16, cls u8, health u16, origin 3xf32, yaw f32, mflags u8
      bit0 mflags = aggro (enemy = jugador, caza inmediata)
      escape spawner: spawn_idx = 0xFFFF, cls = type_id + 1 (tabla §4)
..  entcount u16 + ceil(entcount/8) bytes de máscara
      bit i = entidad i del lump en estado alterno/consumida (§3)
..  k2count u16 + records de 5 B (kind u8=2, idx u16, health u16):
      muros/explosivos dañados-no-destruidos
..  k5count u16 + records de 14 B (kind u8=5, item u8, origin 3xf32):
      items dropeados por el jugador (típico 0 en SP)
..  player: origin 3xf32 + pitch,yaw 2xf32 + pflags u8 (21 B)
..  caps: 6x u16 topes de munición (bullets/shells/rockets/grenades/
      cells/slugs, 12 B). Cola opcional: ausente en saves v0
      tempranos → defaults `{200,100,50,50,200,50}` (InitClientPersistant).
      El parse tolera la cola ausente pero rechaza restos de otro tamaño
      (extensibilidad sin bump de versión). Sin topes, el apply dejaba
      `max_*` a 0 y el engine rechazaba todos los pickups (bug real
      cazado jugando en PC).
      bit0 = onground al guardar; bit1 = exact-respawn permitido
      (aire/caída → fallback a la entrada del nivel, nunca una caída mortal)
```

Tamaños: `VMU_BASE_SIZE` = 79, `VMU_MONREC_SIZE` = 22,
`VMU_K2REC_SIZE` = 5, `VMU_K5REC_SIZE` = 14, `VMU_PLAYER_SIZE` = 21.
`VMU_MAX_PAYLOAD` = 4096 (un mapa nunca lo supera; peor medido ~2 KB).

## 3. Semántica de la máscara (bit i ↔ entidad i del lump, orden estable)

Build: por cada edict de clase listada con estado distinto del spawn → 1.
Restore: `switch (classname del lump en i)`:

- `func_door/rotating/plat/train` en alterno → snap a abierta/extendida/fin.
- `func_wall/explosive` destruido, `trigger_once/counter` disparado,
  `item/weapon/ammo/key` recogido → `G_FreeEdict`.
- `func_button`, relays, `target_*`, timers, agua, areaportals → sin
  acción (stateless o derivados: portales siguen a puertas,
  `crosslevel_target` a `serverflags`).
- Monstruos → nunca bit (van en records). `entcount` ≠ lump → rechazo.
- `target_laser` → bit = estado difiere del spawn (apagado o
  `killtarget`-eliminado). Medido con `wiring.py`: 150 láseres en
  18 mapas; 27 con one-shot aguas arriba (city3 com3–com7,
  jail1 t35–t119, mine3 t8/t9, base3 t145) + 9 de boss1
  eliminados por killtarget. Sin bit, un campo apagado por evento
  restauraría encendido (bloqueo). Coste cero: la máscara ya es
  tamaño fijo.
- `func_rotating` con START_ON → sin bit (auto-animado; en fresco
  sigue girando solo). Sin esta excepción el snap lo congelaba.
- Monstruos dormidos (`SVF_NOCLIENT`, trigger-spawn) → sin record y
  el cull los perdona (en fresco esperan igual; borrarlos rompería
  el trigger).
- `misc_explobox` (144 barriles, 22 mapas) → bit = destruido
  (si no, respawnean). `turret_breach` (brush `*N`) → bit = destruida;
  `turret_base` (brush indestructible) → sin acción; `turret_driver`
  (entidad puntual, spawnea infantry) → records de monstruo.
  `func_clock` se ignora (cosmético). Verificado en los lumps:
  breach/base traen `model: *74/*75` (jail1), el driver no trae modelo.

## 4. Tablas canónicas (orden estable = IDs estables)

- `map_id` ↔ 39 mapas SP (`base1`…`waste3`, sin `q2dm*` ni bench).
  Desconocido/custom → rechazo con mensaje.
- `type_id` ↔ 25 clases de monstruo (`monster_berserk`…`misc_insane`).

## 5. Unit-save (cabecera + N payloads)

```
 0  magic[4] "MKLU", version u8, fletcher u16 [7..len)
 7  skill u8, serverflags u8, nmaps u8, curmap u8
11  map_ids[nmaps] u8
..  lens[nmaps] u16 + payloads concatenados
```

Tope 8 payloads. Carga: el mapa en curso aplica full (pers+pos si
exact-respawn), el resto queda como backtrack (world-only, spawn en
entrada). Regla backtrack: `game.autosaved=1` al aplicar stash para que
`ClientConnect` no resetee `pers`; `map` fresco lo pone a 0.

## 6. Transporte (futura reintegración, no parte del lab)

Propuesta de alcance v1 (a confirmar): slots manuales + AUTO +
`MKQ2_SYS` (finished), comandos `savevmu`/`loadvmu`/`vmu_check`.
Sin browser in-game (las entradas de menú quedan como placeholders);
el resto del stack viejo vuelve por iteración. El bug que tumbó el
stack anterior (freeze security) manda: el loop mínimo testeable
primero (build→pack→write→read→apply), la chrome después.

- Game: `G_BuildVMUSave` / `G_ApplyVMUSave` (nunca toca la VMU).
- Server: VMS + FS + comandos `savevmu`/`loadvmu`/`vmu_check`.
- DC: lectura por `vmufs_read` + parse propio (NO `fopen`: KOS salta la
  cabecera pero reporta tamaños con padding). Icono desde fichero
  aparte (nunca compilado en el ejecutable). Sin VMU/bloques → mensaje,
  nunca crash.
- Memoria: payload y stash viven en **zone** (`TAG_SAVEGAME`,
  `memory.h`, heap gestionado: 2,5 MB en DC-16MB, 8 MB en DC-32MB).
  El payload (~10 KB) se libera tras escribir; el stash de unidad
  (tope ~20 KB, 8 entradas con evict-oldest) vive y muere con el
  nivel (crear en transición, wipe en juego nuevo / wipe de unidad /
  carga de unit-save; fallos no-fatales). Nada en hunk ni en
  StaticPool (512 KB, para persistentes).
- Tracking edict↔lump: arrays **estáticos** dimensionados por
  `VMU_MAX_LUMP` (2048; peor mapa power2 = 1658), no en zone:
  en PC el `Z_TagMalloc`+wipe+realloc por nivel corrompía la
  free-list del heap (crash determinista en el 2.º `gamemap`,
  cazado por bisección; en BSS cero problemas). Con gracia:
  índices fuera de cota se ignoran con aviso.
- Checklist HW: no se duplica aquí; la fuente es `wiring.py`
  (misma versión siempre): city3 com3–7, jail1 t35–119, boss1 arena,
  barriles (22 mapas), torretas (jail1/strike).

## Criterios de salida del lab

1. `verify` + `simworld` en verde; peor sintético (city3) ≤ 6 bloques.
2. `analyze_classic.py` sobre los 39 `.bsp` reales: todos ≤ presupuesto.
3. Roundtrip byte-idéntico salvo CRC; `entcount` distinto → rechazo.
4. Run en HW (flycast + VMU formateada, serial): bloques, `base3$train`,
   puerta abierta que persiste, muro destruido que no vuelve + checklist
   de `wiring.py` (no duplicada: la genera el script).
5. Techo v1 firmado: típico ≤ 10 KB (peor unidad real: U8, 8,8 KB).

## 8. Notas contra el KOS de referencia (2026-11-08)

Fuentes: `kernel/arch/dreamcast/util/vmu_pkg.c`,
`fs/fs_vmu.c`, `fs/vmufs.c`, `kernel/net/net_crc.c`,
`include/dc/vmu_pkg.h`, `include/dc/vmufs.h`.

- **CRC con seed 0.** `vmu_pkg_build`/`parse` llaman
  `net_crc16ccitt(buf, n, 0)` — el tercer parámetro es el seed, y es 0,
  no 0xFFFF. El lab copió el loop literal (`mkvl_crc16`); vector
  "123456789" → **0x31C3** (XModem). Un CRC con init FFFF (0x29B1)
  habría fallado contra `vmu_pkg_parse` en HW — el lab lo habría
  cazado antes de tocar `src/`, que es para lo que está.
- **`vmu_pkg_build` no redondea a 512.** `out_size = 128 +
  512*icon_cnt + data_len` exacto; el `__align_up` a bloques lo hace
  `vmufs_write`. La fórmula vieja `2 + ceil(payload/512)` truncaba mal
  (daba 2 bloques para 1088 B, que son 3); la correcta es §1.
- **Cabecera = 128 B exactos** (`sizeof(vmu_hdr_t)`: 16+32+16+6+4+20+32;
  descs con espacios, app_id con ceros, `data_len` u32 = payload exacto).
- **Lectura: `data_len` manda.** `vmu_open` parsea la cabecera y fija
  `fd->start` tras ella, pero `filesize` son bloques → `fread`/`ftell`
  ven padding. Exactitud solo por cabecera, como ya decía el plan.
- **Iconos 512 B/frame, 4bpp + paleta ARGB4444** (`icon_cnt` ≥ 1;
  el stack anterior usó 3 animados). `sim_vmu.c` parametriza el conteo.
- **Nombres ≤ 12, MAYÚSCULAS** (`VMU_FILENAME_SIZE`; `simvms_name_ok`).
- **Escritura solo al cerrar** (`vmu_write_close` → `vmufs_write` con
  `VMUFS_OVERWRITE`): cada save reescribe el fichero completo, wear
  despreciable a este tamaño. Sin VMU/bloques → error, nunca crash.
