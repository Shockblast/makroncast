# PLAN: saves en VMU (formato MKV1)

Fecha: 2026-10-29. Estado: diseño congelado (v2 con changed-entities),
sin implementar.
Copia de staging: este fichero manda hasta moverlo a
`IA/PLAN-vmu-saves.md` al salir de Plan mode.
Relacionado: `IA/PLAN-menu.md` (widgets `_loadgame`/`_savegame` con backend
pendiente), `q2_sourceports/Radquake5.0/vmu_*.c` (precedente),
`reference/KallistiOS` (`dc/vmu_pkg.h`, `dc/vmufs.h`, `dc/fs_vmu.h`).

## 0. Decisiones congeladas

- Un fichero VMU = **una unidad** (unit-save: cabecera + un payload
  v2 por mapa visitado, tope 8; jail tiene 5). Típico 3 mapas ≈ 4 KB →
  10 bloques; peor 5 mapas ≈ 11 KB → 23 bloques. Unidad entera clásica
  ni comprimida cabe (medido: 153-226 bloques) — por eso el formato es
  v2, no `.sav`.
- Formato propio **MKV1**: base v1 ~161 B (2 bloques) + **sección v2**
  (peor medido city3: 1938 B → **6 bloques** con VMS): records de monstruos vivos
  + **bitmask 1 bit/entidad** con dispatch por clase (§2b).
  Sin zlib (global/zone ajustados): checksums propios (Fletcher-16 +
  CRC-16 estilo `VMU_calcCRC` de Radquake).
- Opción zlib-full (snapshot exacto, 48-79 bloques/slot) **aparcada** con
  diseño hecho (streaming por `sg_*`, §11). Solo se retoma si v2 resulta
  inaceptable jugablemente.
- `serverflags` (1 B, máscara `0xFF`) y `spawnpoint` (64 B) **se guardan**:
  los datos reales (`base3$base2a` vs `base3$train`) prueban que la entrada
  al mapa depende de ambos; sin `serverflags` hay softlocks
  (`g_target.c:771`).
- Nombre de jugador, controles y gráficos **fuera** del save (userinfo /
  `config.cfg`). `finished` va en fichero global `MKQ2_SYS`.
- Respuestas al feedback de pérdidas: pose IA → Tier 1 (como PC) + bit
  aggro; puertas/destructibles/triggers/items → bitmask §2b (+ excepción
  `kind 2` para muro dañado-no-destruido); botones stateless (efectos
  capturados); cadáveres/proyectiles → se descartan (cosmético).

## 1. Bug previo requerido: `#ifdef` del menú está roto

`ui_script.c:666,670` usa `Cvar_Get(nombre, NULL, 0)` para `#ifdef`, pero
`src/common/cvar.c:325` devuelve `NULL` si `var_value == NULL` → **`#ifdef`
siempre salta, `#ifndef` nunca salta**. Hoy el bloque `#ifdef RENDERER_GL`
de `mkdc.menu:125` es código muerto en todas las plataformas.

Fix (sin cambiar el formato `.menu`, que no tiene `#if` con expresiones):
1. Exponer `Cvar_FindVar` (`src/common/cvar.c:109`, hoy sin declarar en
   `common.h`) y usarlo en `ui_script.c:666,670`.
2. Marcador = **`vmu_port`**: lo registra el backend VMU solo en
   `PLATFORM_DC`. `#ifdef vmu_port` ⟺ backend VMU presente. Cero marcadores
   extra, auto-consistente.

## 2. Formato MKV1 v1 (base, ~161 B → 2 bloques con VMS)

Payload (LE explícito), fichero 1664 B = **4 bloques**:

| Campo | B | Origen |
|---|---|---|
| magic `"MKV1"`, versión `2` | 5 | versión 2 = con sección changed (loader lee v1) |
| Fletcher-16 (del resto) | 2 | impl. propia, cero tablas |
| flags: `skill` 2b + reservados | 1 | cvar `skill` (0-3) |
| `map_id` | 1 | tabla fija §3 (~39 mapas SP) |
| `serverflags` (máscara `0xFF`) | 1 | `game.serverflags` |
| `health`, `max_health` | 2 | clamp 1-255 (muerto ya bloquea `sv_save.c:503`) |
| arma en mano (índice item) | 1 | `ITEM_INDEX(pers.weapon)` |
| `itemcount` (`game.num_items`) | 2 | al cargar difiere → rechazo |
| `spawnpoint` | 64 | `game.spawnpoint`; >63 → rechazo, nunca truncar |
| `inventory` denso `u16` ×`num_items` (~82 B) | 2+82 | índices 1–41
  (incluye entrada bonus "Health" índice 41, classname NULL); `itemcount`
  como gate: si difiere del juego actual → rechazo |

VMS la empaqueta KOS (`fs_vmu_set_header` + `fwrite` + `fclose`;
`vmu_pkg_build` interno). Cabecera 128 B + icono 512 B = 640 B,
`VMUPKG_EC_NONE`, CRC-16 propio del contenedor. El payload se rellena
con ceros a múltiplo de 512 ANTES del CRC, así `data_len` de KOS
coincide byte a byte con lo construido (determinista).
v1: 640+512 = 1152 → 3 bloques; v2 peor (city3): 640+2048 = 2688 →
6 bloques. Reglas KOS: nombre ≤12 MAYÚS, path
`/vmu/<puerto><slot>/` (`vmufs.h:12-39`).
LECTURA DC: directa por `vmufs_read` + parse propio (NO por `fopen`:
`vmu_open` salta la cabecera de forma transparente pero reporta
tamaños con padding y lee basura tras el payload, así que `fread` /
`ftell` no sirven para extracción exacta).
Se valida CRC-16 del contenedor (¡con su campo a cero, como hace KOS!
no hacerlo da mismatch siempre) + MKV1 interno.
Hallazgo 2026-10-30: el mismatch reportado era bug nuestro (falta el
zero del campo CRC), no de la tarjeta. Fix verificado contra el
algoritmo exacto de KOS (`net_crc16ccitt`, test vector 0x31C3 OK).

- Slots: `/vmu/a1/MKQ2_S<0-9>` (+ `vmu_port` 0-3 def `a`, `vmu_unit` 1-2
  def `1`, cvars persistentes). `desc_short "MKV1 SLOT n"`,
  `desc_long` = `comment` del server, `app_id "MAKRONCAST_Q2"`.
- `MKQ2_SYS` (global, 2 bloques): `finished` + reservados + mismo esquema.
  El game lo escribe al completar la campaña (punto exacto a definir:
  muerte de `boss2` / endgame).

## 2b. Extensión v2: monstruos + bitmask 1 bit/entidad (~6 bloques)

Bit `i` <=> índice `i` en el entity lump (orden de spawn, estable para el
mismo `.bsp`; máx 1658 en power2). El juego deduce la clase del lump, no
se guarda. 1 bit basta: todo es binario salvo monstruos (records) y muro
a medio dañar (excepción).

- **Monstruos vivos** (records, `count u16`): `health u16` + `origin`
  3x f32 + `yaw` f32 + `flags u8` (bit0 = aggro/vio al jugador →
  `enemy` = jugador y caza inmediata, equivale a `FoundTarget`) = **21 B**.
  `spawn_idx 0xFFFF` + `tipo u8` = escape para spawneados sin spot.
- **Statemask** (`entcount u16` + `ceil(n/8)` B; power2 208 B, bunk1
  147 B, base1 80 B). Build: por cada edict de clase listada con estado
  distinto del spawn -> bit 1. Restore: `switch(classname del lump en i)`:
  - `func_door/rotating/plat/train` en alterno -> snap a abierta/extendida
    /fin (a medio mover, extremo cercano, sin sonido).
  - `func_wall/explosive` destruido, `trigger_once/counter` disparado,
    `item/weapon/ammo/key` del mapa recogido -> `G_FreeEdict`.
  - `func_button`, relays, `target_*`, timers, agua, areaportals ->
    sin acción (stateless o derivados: portales siguen a puertas,
    `crosslevel_target` a `serverflags`).
  - Monstruos -> nunca bit (records). Si `entcount` difiere del lump ->
    rechazo ruidoso.
- **Jugador** (respawn exacto si es seguro): `origin` 3x f32 + `view`
  pitch/yaw 2x f32 + bit `onground` (en flags) = 20 B. Regla: si
  `groundentity != NULL` al guardar -> reaparece en el punto exacto
  mirando igual (el mundo restaurado es el mismo: el punto sigue siendo
  válido); si estaba en el aire/cayendo -> fallback a la entrada del
  nivel (nunca restaurar una caída mortal). Sin velocidad (reaparece en
  reposo).
- **Items**: jugador -> `inventory` (`u16` ×`num_items`, §2). Mapa ->
  recogidos van al bitmask (no respawnean, anti-dupe). Dropados por el
  jugador (`Cmd_Drop_f`, sin `spawn_idx`): record excepción `kind 5` =
  `(item_id u8, origin 12 B)` = 13 B c/u; típico 0 en SP.
- **Excepción `kind 2`**: muro dañado-no-destruido (1 bit no guarda vida)
  -> record `(spawn_idx u16, kind u8=2, health u16)` = 7 B, solo si
  `0 < health < max`. Raro, exactitud total.
- **Identidad edict->spawn_idx al guardar**: array paralelo persistente
  `spawn_idx[edictnum]` (`u16`, ~3.3 KB en `TAG_LEVEL`, vive y muere con
  el nivel). Sin campo nuevo en `edict_t`, sin strings.
- **Identidad al restaurar**: mismo array en transitorio durante
  `SpawnEntities` -> aplicar bits/records -> respawnear jugador.
- Estimación peor caso (city3, 75 monstruos, 1162 ents): 161 + 2 +
  75x21 + 2 + 146 + 20 + 32 (margen excepciones) = 1938 B -> +640 VMS
  = 2578 B = **6 bloques**. Rango medido en los 39 mapas SP: 2-6
  bloques. Multi-slot viable (30+ slots/VMU a tope).
- Límites asumidos: pose IA Tier 1; trenes resetean al inicio; puertas a
  medio mover hacen snap; cadáveres/gibs/proyectiles fuera.
## 3. Tabla `map_id` (compartida game/server)

`src/common/header/vmu.h`: `map_id ↔ nombre` para los ~39 mapas SP de
`assets/maps/` (excluye `q2dm*`, bench). Mapa desconocido/custom →
guardado rechazado con mensaje. Orden fijo = índice estable.
Medido en `.bsp` (39 mapas SP): 0–75 monstruos/mapa, 5–12 tipos
(city3 peor: 75 mons, 1162 ents, máscara 208 B; fact1: 12 tipos
peor variedad; fact3: 0 monstruos).

## 4. Split game/servidor (frontera DLL)

- **Game** (`src/game/savegame/savegame.c`): `G_BuildVMUSave(payload*)`
  (lee `level`, `game`, `g_edicts[1].pers` + barre edicts vivos para la
  sección changed) y `G_RestoreVMUSave(payload*)`. El game nunca toca
  la VMU.
- **Server** (`src/server/sv_save.c`): `SV_SaveVMU_f` / `SV_LoadVMU_f`
  (guards de `SV_Savegame_f`), VMS + FS. Llaman al game por los exports.
- **Carga**: validar → `skill` por latch → `map <mapa>` fresco → **en el
  punto de `SV_CheckForSavegame`** (`sv_init.c:196`): fijar
  `spawnpoint`+`serverflags` antes de `SpawnEntities`, aplicar payload
  (bits+records §2b; en backtrack con `exact-respawn` = 0 se ignora la
  posición guardada y spawnea en la entrada), restaurar `pers`,
  re-spawnear. Fallback a entrada principal + aviso si el spawn no existe.

## 5. Menús (Menu v2): rama `#ifdef` + backend de widgets

- `[loadgame]` / `[savegame]`: rama `#ifdef vmu_port` / `#else` para
  secciones que difieran (bloques libres, selector de tarjeta solo DC).
  Items `_loadgame saveN` / `_savegame saveN` iguales en ambas; backend
  **dual**: DC → VMU, PC → `save/*/server.ssv` (restaura menú PC).
- Backend (`MTYPE_SAVEGAME`/`MTYPE_LOADGAME`): `peek` ligero por slot.
  Escaneo **al entrar al menú**, nunca por frame. Carga en slot vacío →
  `QMF_GRAYED` dinámico; guardado sobrescribe (`fs_unlink` + `fopen "w"`,
  chequeo de bloques libres contando el existente como libre).
- Comandos `savevmu` / `loadvmu` = entry points (consola + menú dev).
  Sin cambios al parser ni a `menumigrate.py`.

## 6. Doble formato + unit-save (juego vivo + VMU)

En unidades con idas y vueltas (jail 5 mapas, power, fact) persistir un
solo mapa obliga a rehacer mapas tras apagar. El fichero VMU guarda la
**unidad entera**: cabecera + un payload v2 por mapa visitado (tope 8,
jail tiene 5). 5 mapas × ~2 KB + cabecera ≈ 11 KB → **~23 bloques**;
típico 3 mapas ≈ 4 KB → 10 bloques.

### 6a. Transitorio: stash v2 en zone (reemplaza al clásico en DC)

En cada transición, antes de cambiar de mapa, `G_BuildVMUSave()` del
mapa saliente -> buffer en zone con tag propio `TAG_SAVEGAME`
(`Z_TagMalloc`, ~2 KB/mapa, tope 8 entradas, unas 20 KB, con
evict-oldest). Al entrar a un mapa: si hay stash (backtrack) -> se
aplica; si no -> fresco. En DC **no se usan `.sav` clásicos ni `/ram`**:
el stash no necesita ser fichero (nada lo lee fuera del proceso), no
toca el KOS heap/headroom y queda contabilizado en métricas. En PC el
flujo clásico no cambia.
- Ciclo de vida explícito: crear en transición; liberar en juego nuevo,
  wipe de unidad (`*`) y carga de unit-save.
- Fallos no-fatales: peor caso = mapa fresco.

### 6b. VMU: unit-save + `MKQ2_AUTO` (HECHO p19: spill en gamemap, `vmu_continue`, entrada Continue)

### 6b. VMU: unit-save + `MKQ2_AUTO` (apagado)

Fichero = cabecera de unidad (`skill`, `serverflags`, nº mapas, lista
`map_id`, mapa en curso) + payloads v2 de cada mapa con stash + payload
del mapa en curso. Se escribe en el mismo punto (`sv_cmd.c:275-278`):
primero stash del mapa saliente (§6a), luego empaquetado a VMU.
- Manual (`savevmu <n>`): congela la unidad visitada hasta ese momento.
- AUTO (`MKQ2_AUTO`): se sobrescribe en cada transición.
- Carga: desempaqueta stashes a `/ram`, entra al mapa guardado y aplica
  su payload; el resto de la unidad queda como backtrack con estado.
- Nunca fatal/bloqueante; wear despreciable (23 bloques/escritura máx).
- Follow-up (no v1): "Continue" en menú si AUTO válido.
- Bit `exact-respawn` en flags: 1 = carga explícita (respawn en el punto
  guardado si onground); 0 = backtrack (spawn en la entrada del mapa,
  se ignora la posición guardada).

## 7. Sistema DC

- `INIT_VMU` en `KOS_INIT_FLAGS` (`main_dc.c:89`, hoy ausente).
- Icono 32×32 4bpp + paleta ARGB4444 compilados (placeholder sustituible).
- Sin VMU / sin bloques / error FS → mensaje, nunca crash.
- Garantías VMU: payload en zone (`Z_TagMalloc` + `Z_Free`); cero
  hunk/global, cero zlib, sin staging. Stash §6a en zone
  (`TAG_SAVEGAME`, ~20 KB cap, volátil, no-fatal). En DC no se usan
  `.sav` clásicos ni `/ram`.

## 8. Ficheros (orden de implementación)

0. **Simulación PC**: `vmusim` tras `loadgame testN` → tamaño + desglose
   + fixture `./vmu_sim/MKQ2_Sn`. Cvar `vmu_simulatesave` (solo PC,
   default 0): con `!= 0`, cada guardado clásico (manual + transición)
   escribe además el sidecar MKV1 `save/<slot>/MKQ2` (~2 KB) — captura
   orgánica jugando normal, incluidos stashes de transición.
   `loadvmu_sim <slot>` (restore) = incremento 2.
   ESTADO 2026-10-29/30 (implementado y verificado en PC64+PC32):
   base1 656 B, base2 1182 B, train real 1272 B; parse byte-exacto + CRC;
   mascara limpia en spawn (regla reposo vs pos1); k2 con health>0;
   sidecar manual + transiciones OK (auto-tick diferido); itemcount=42.
   RESTORE verificado end-to-end en PC32 con test3 real: full
   (pers+shell+placement exacto con pflags=3, cull 63->42 monstruos,
   roundtrip byte-identico salvo CRC) y world-only (backtrack: pers/pos
   live intactos, 37 items + arma 16 tras volver). Crash intermitente
   en shell fixeado (faltaba FetchClientEntData; 6/6 limpio). Segundo
   bug de backtrack fixeado: sin shell, ClientConnect reseteaba `pers`
   salvo `game.autosaved==1` (flag que vanilla nunca pone a 1; save0 lo
   trae en fichero). Ahora: apply pone autosaved=1 (continue), `map`
   lo pone a 0 (fresh start, sin cambio de comportamiento clásico).
   DC compila (rend pvr + snd aica); KOS API verificada contra headers.
   Pendiente: onground en juego real; run DC real.
   Valida `map_id`, anchos, bits de `serverflags`, bitmask v2 contra
   entidades con estado del `.sav`, records de monstruos contra edicts
   vivos, jugador (origin, view, onground) e inventario. Fixtures: `test*`
   (campaña) + `allentities`/`alleverithing` (bench, 22 tipos incl. bosses
   y topes 300/200/100 verificados). Ajustar formato antes del código DC.
   (El script Python cubre el lado mundo —clases, conteos, bitmask
   simulado—; vida/posición exactas y `pers` se confirman en `vmusim` C
   sobre memoria viva.)
1. `src/common/header/vmu.h`, game build/restore (v1 + §2b),
   server core + `savevmu`/`loadvmu` (HECHO PC, DC compila).
2. Stash v2 en zone en cada transición + apply-on-entry (HECHO:
   store/wipe/apply world+full verificados en PC; DC compila, falta
   run real).
3b. Wire v6 (lowlevel, sin tablas ni heap): reanudar movers
   (lump+dir+origen; el bit de mascara indica "lejos de reposo", el
   record indica "en movimiento hacia X"; relanza Move_Calc/
   AngleMove_Calc con su endfunc en vez de congelar; la puerta
   sigue abriendo/cerrando tras el load, verificado: registro
   (278,dir0,0,0,72) -> tras load sigue hasta reposo), lasers on/off
   por lump (target_laser_on/off), found_goals u16, func_wall
   trigger-spawned en la seccion de spawneados, misc_explobox como
   WALL (los barriles resucitaban), pm_ducked en bit libre de pflags
   (0 bytes), STATE_* a local.h (los mirrors engañaban: el snap
   comparaba contra la pose fresca).
3b. Wipe rapido y silencioso: el borrado de autos hacia 39
   unlinks ciegos (lento en maple bus + 39 gritos de KOS por
   fichero ausente, visible hasta en `map idlog.cin`). Ahora lista
   una vez (vmufs_readdir / opendir) y borra solo lo que existe.
3b. Trail persistente (ida y vuelta entre mapas): verificado que
   TODOS los mapas vanilla tienen salidas de vuelta (base2->base1,
   red jail/waste/city...). El stash solo cubria la sesion (RAM);
   ahora savevmu derrama la unit viva a autos por mapa (MKQ2_A00-38)
   y la entrada a un mapa aplica el auto en modo mundo (el jugador
   conserva spawn de entrada + loadout). Bug real encontrado por el
   camino: el record del jugador solo se parseaba en full, asi que
   el modo mundo desincronizaba la cola desde v3 (payload truncated)
   -> ahora parsea siempre, aplica solo en full. Verificado cross-
   boot: shells recogidos siguen recogidos tras volver. Wipe de autos
   en nueva partida (el slot manual sobrevive). vmu_check acepta Ann.
3b. Casos especiales + v5: explosivos con spawnflag (solo lab y
   ware2 en 53 mapas) se respawnean al cargar via seccion propia
   (lump list); trenes moved: origen + esquina destino + stopped,
   restore re-ancla target/target_ent y retoma con train_resume
   (verificado sintetico: el tren sigue avanzando tras el load).
   Trenes inertes (think==func_train_find) se omiten: el spawn
   fresco los repite identico. Decorativos misc_deadsoldier: sin
   estado (no se liberan al gibear), nada que guardar por diseno.
   v5 rechaza v4 con "unsupported version".
3b. Tablas a extern: vmu_map/monster_names eran static en vmu.h
   (7 TUs -> 668 B duplicados en .rodata, medido con nm). Ahora
   extern + definicion unica en common/vmu_tables.c (256 B) con
   typedef-assert de conteo (el orden es wire format). Ahorro 412 B.
   Las constantes de bajo nivel (enum) no ayudarian: el wire ya son
   enteros, el engine entrega strings (hay que convertir en el borde
   igual), los strings se necesitan tal cual para SV_Map, y estas
   tablas no tocan ningun hot path (1-5 usos por save).
   Invariante de test precisado: save->load->save es punto fijo en
   todo menos cinematica viva (lump/tipo/hp/flags/mascara/inv/
   player/topes iguales; posiciones/frames de monstruos patrullando
   derivan, es gameplay, no formato).
3b. Formato v4 (+10 B cola): power_cubes u16 + quad/invuln/
   breather/enviro restantes en frames u16 (absolutos no sirven:
   level.framenum se reinicia). Restore re-ancla a framenum actual.
   Verificado PC32: give all + use quad -> save (253 frames) ->
   load -> save (242, decae correcto); dump muestra la cola.
3b. Formato v3 (wire bump, invalida v2): records 22->24 B (frame
   u16: live retoma animacion, muertos guardan death pose); muertos
   con flag DEAD -> cadaver visible sin IA (verificado: kill lump ->
   load -> corpse hp 0 -> re-save conserva DEAD); target_secret como
   TRIGGER + found_secrets u16; trigger_counter en seccion propia;
   func_button (wait -1 clavados) via CLS_BUTTON + snap; topes de
   municion en payload (con defaults si corruptos). Peor caso
   ~2.6 KB -> ~7 bloques VMS (tope payload 4 KB intacto). vmu_check
   avisa version vieja; loadvmu_sim rechaza v2.
3b. Fixes pickup verificados en PC32 (fixed-point save->load->save):
   (1) kind-5 restauraba con think/owner rancios -> item fantasma
   minutos; ahora settled (touch directo). (2) el restore ponia
   max_bullets/shells/... = 0 -> Add_Ammo fallaba siempre tras
   loadvmu (esta era la "atraviesa"); ahora defaults de
   PutClientInServer. Prueba: drop shells -> save -> load ->
   teleport encima -> save: k5n 1->0, shells 0->10. La sospecha del
   indice quedo refutada: mascara/inventario/k2/k5/player son punto
   fijo (B==C byte a byte salvo la puerta en movimiento, que
   converge en un ciclo).
3b. Abstraccion I/O: el slot VMU baja al backend. `hal_fs.h` define
   `IO_VMURead/Write/CardStatus` (+ `io_vmustatus_t`); `fs_dc.c` lleva
   el codigo KOS (vmufs, vmu_pkg, VMS CRC, iconos) y `fs_pc.c` el sim
   con ficheros planos; `fs_vmu.c` nuevo expone `FS_VMU*` (forwarder).
   `server/` queda 100% portable (cero includes KOS): `savevmu`/
   `loadvmu`/`vmu_check`/`vmu_info` resuelven port/unit y delegan.
   Verificado: `savevmu` escribe byte-identico al path anterior.
3b. Split game-side: `savegame.c` queda con el save clasico (1620 lin);
   el bloque VMU se parte en `savegame_vmu.c` (tracking+accesores+censo,
   370 lin), `savegame_vmubuild.c` (writer, 663 lin) y
   `savegame_vmuapply.c` (reader, 942 lin) + `savegame_vmu.h`
   privada (defines CLS/MSTATE + `VMU_IsMonsterClass`). Los estaticos
   del spawn map se exponen via `VMU_Spawn*` getters (misma semantica,
   -1 = desconocido); verificado con roundtrip PC32 (pm NORMAL,
   model 255, monstruos con spawnidx).
3b. Split server-side: `sv_savevmu.c` nuevo (transporte MKV1: sidecar,
   stash, slots VMU, comandos `savevmu`/`loadvmu`/`vmu_check`/`vmusim`/
   `vmustat`); `sv_save.c` queda solo con el save clasico (563 lin).
   Prototipos ya estaban en `server.h`, cero cambios de API.
3b. Hardening verificado en PC: shell completo a paridad con
   `PutClientInServer` (modelindex/modelindex2/skinnum/frame,
   `ChangeWeapon`+`KillBox` al final); fallback de respawn: sin
   exact-respawn se spawnea en la entrada vía `SelectSpawnPoint`
   (exportado de client.c) en vez de quedar en (0,0,0); `vmustat`
   (game-side, ve pers/inventario/pm_type) + `savevmu` con slot.
3. Comandos de diagnóstico: `vmu_info` (HECHO, censo a1-d2 + bloques),
   `vmu_check <slot>` (HECHO: valida fichero sin cargar — parse, CRC
   VMS+MKV1, dump; PC: sidecars, DC: VMU). Pendiente: probar en HW.
4. Fix crítico init (2026-10-30): `loadvmu` no llamaba a `SV_InitGame()`
   (el classic `load` sí vía `SV_ReadServerFile`). En frío `svs.clients`
   nunca se alojaba: reconnect sin slot ("server is full") y `status`
   decía "No server running". Ahora `loadvmu` llama a `SV_InitGame()`
   igual que el classic + `SV_VMUStashWipe()` (contexto nuevo).
   Verificado PC32/64 (roundtrip intacto); DC compila limpio.
3. `ui_script.c` (fix `#ifdef`) + backend widgets + peek dual.
4. Ramas `#ifdef vmu_port`, entradas dev.
5. Autosave `MKQ2_AUTO` (§6b).
6. `INIT_VMU` (HECHO: en flags + `vmu_port`/`vmu_unit` en SV_Init),
   icono placeholder compilado, `MKQ2_SYS`/`finished` (pendiente),
   `vmu_info` + sección `[vmu]` en mkdc_dev.menu con selector a-d/1-2
   (HECHO, DC compila limpio; falta run en emulador con 2 VMUs).

## 9. Datos reales

`save/test*`: `mapcmd = mapa$spawnpoint`, `*bunk1` limpió 1.4 MB,
`edict_size = 592 B`. gzip-9: 6.9-9.1% → full 48-79 bloques/mapa.
`.bsp`: 0–75 monstruos/mapa (5–12 tipos campaña; bench_entities: ~23
vivos de 22 tipos incl. makron/jorg/boss). v2 ≈ 2-6 bloques (10× menos
que full). Inventario verificado en `game.ssv` reales: give-all =
37/41 nonzero, topes exactos (300,200,100,100,300,100) → `u16`
obligatorio; índice 41 = bonus "Health" (classname NULL) → guardar
`u16` ×`num_items` (82 B, con gate `itemcount`).

## 10. Tests

- PC: `static_assert` de tamaños, vector Fletcher, `save/test*` como
  fixtures (peek PC + validación changed vs `.sav`).
- DC: `./mkdc dc` + `cdi --update-bin`, flycast + VMU formateada, serial:
  bloques, errores, `base3$train`, `*bunk1`, puerta abierta que persiste,
  muro destruido que no vuelve, trigger que no re-dispara.

## 11. No-objetivos

Multi-mapa en VMU, recolocar `config.cfg`, emulación VMU en PC,
zlib-full aparcado (streaming por `sg_*`, residencia simple garantizada
por `GAME_FreeTags` en `savegame.c:1186,1504`).

## 12. Futuro: menú unificado + política de refresh (2026-10-31)

- Refresh solo al entrar a save/load (hook `UI_PushMenu`, ya así) +
  acción manual `refresh list` (`menu_vmu_refresh`, ya en mkdc.menu).
  Sin polling, sin scan-once en boot.
- Menú unificado save+load (pendiente de diseño): una sola lista de
  slots; Enter sobre slot → sub-menú de acción
  (load|save|delete|copy) → confirm modal existente. Requiere widget
  o sub-menú nuevo; el modal YES/NO ya es reutilizable.

## 13. Icono: aparcado (2026-10-31)

3 frames es el tope BIOS (4 = red-X), velocidad 8, fondo oliva 4b5b27.
La rotación con 3 frames no convence: pendiente de rediseño (2 frames
ping-pong, otro arte, o estático). Sin cambios de código hasta entonces.

## 14. MKQ2_SYS: finished (2026-10-31, HECHO p21)

Fichero global diminuto (MKS1 v1, 8 B): bit finished. Se marca en
salida gameplay desde boss2 (su exit es gamemap "base1": hay
transición real), se limpia en `map`, cambio de unidad (wipe),
load de slot y al reabrir otra salida. `vmu_continue` rehúsa con
finished=1 ("campaign completed"). Cvar `vmu_finished` (no archivada)
para futuro menú. Reserva para settings (nombre/skin/sensibilidad).
