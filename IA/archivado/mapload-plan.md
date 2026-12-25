# Plan: tiempo de carga de mapa en hardware real

Origen: análisis de código del pipeline `map` (server + cliente), filesystem DC
y loaders de texturas/modelos/sonido. Objetivo: bajar la carga en GD-ROM real
sin regresiones en PC/emulador. Cada item es independiente y verificable.

Lectura previa sugerida: `AGENTS.md` (secciones Debugging Methodology,
SH-4 Pitfalls, MCBSP/MCMD2) + SPECs en `stuff/experiments/mcmd2lab/SPEC.md`.

## Estado (dic-2026, base1 en HW real)

| Fecha | Hito | MAP |
|---|---|---|
| baseline | sin instrumentar | 82.9 s |
| glow.list | allowlist pre-bakeada, 0 probes glow | 23.3 s (−59.6 s) |
| bounds-from-grids | sin decode total en `Mod_LoadMCMD2` | 17.4 s (−5.8 s) |
| **acumulado** | | **−79 %** |
| suelo estimado | ~5 MB mapa + ~3 MB audio a ~1.2 MB/s + seeks | 8-12 s |

Desglose actual (17.4 s): mundo-render 8.9 (bulk ~4.5 + texinfo 4.0 con
texturas anidadas + LM 0.56) + modelos no-mundo 5.3 + sonido 3.1.
Residuo extraíble estimado: ~5-9 s (items 2, 3, 5.1/5.2, 6).

## 0. Modelo mental (por qué emulador ≠ HW)

- GD-ROM real: ~1.2 MB/s sostenido, seek 150-300 ms, sin solape DMA
  (`fs_dc.c:61-76` ya reintenta "DMA request in progress"; `fs_api.c:976-1004`
  reabre ante short-read). Flycast mapea `/cd` a host-FS: seek ~0.
- DC: `IO_FOpen/IO_FRead` = `fs_open/fs_read` directo, sin buffer libc ni
  readahead (`fs_dc.c:10-84` vs `fs_pc.c:8-19`). Cada lectura pequeña = syscall
  + posible seek.
- SH-4 200 MHz: todo loop por texel/luxel/vértice en carga se paga; en PC no.

Pipeline real de un `map x` (trazado completo en el análisis previo):

```
SV_Map (sv_init.c:630) -> SV_SpawnServer (sv_init.c:293)
  -> CM_LoadMap server (collision.c:3123) -> CM_TryLoadMCBSP (collision.c:2557)
  -> SpawnEntities + G_RunFrame x2
  -> changing/reconnect/serverdata (solo red, 0 disco)
  -> CL_RequestNextDownload (cl_download.c:83): stats + FS_LoadFile por .md2 (skins)
  -> CM_LoadMap cliente (cache hit si mismo mapa, collision.c:3131)
  -> CL_RegisterSounds (cl_parse.c:62) -> S_EndRegistration (sound.c:841): N x S_LoadSound
  -> CL_PrepRefresh (cl_view.c:279): R_BeginRegistration (r_model.c:636)
     -> Mod_ForName mundo (r_model.c:147) -> Mod_LoadBrushModelMCBSP (r_mcbsp.c:850)
        + R_LoadMapFlares + loops R_RegisterModel / Draw_FindPic / skies
     -> R_EndRegistration (r_model.c:701) + R_SetSky + Music_PlayTrack
```

## 1. Instrumentación (HECHO vía Fase 0b — supera a 1.1-1.3)

Implementado (`metrics_load.{c,h}`, kinds TEX/MODEL/SND/MCB/LM/MAP, ventana
`CL_RegisterSounds..R_EndRegistration`, reporte + `loadreport_save` a VMU
`MKLOAD` hasta 90 KB, parser `loadreport.py`): censo completo por asset con
ms/bytes + desglose mundo por sección + bake LM. Los 1.1-1.3 originales quedan
subsumidos; no borrar (desactivación por build, hito M5 del plan SH4DER).

## 2. Filesystem: menos opens, menos seeks (pendiente; 2.1 pierde valor)

- [ ] 2.1 No reabrir el `.mcbsp` 3 veces. Hoy: `CM_TryLoadMCBSP`
      (`collision.c:2576`) + peek `Mod_OpenBrushFile` (`r_model.c:200-205`) +
      `Mod_LoadBrushModelMCBSP` (`r_mcbsp.c:870`). NOTA dic-2026: con el
      reorden 3.x cada pasada es 1 barrido; compartir fd ahorra ~2 opens +
      6 reads pequeños (~0.5 s). Hacer solo si sobra.
- [ ] 2.2 Evitar doble `IO_FOpen` por searchPath en miss de caja
      (`fs_api.c:533-565`: prueba normal + `lwr`). Propuesta: probar solo la
      variante que tenga sentido por plataforma, o cache negativo por
      directorio (ya existe para `.pvr`, `pvr.c:169-183`, pero no para wal/pcx).
- [ ] 2.3 Revisar `FS_FileLength` (`fs_api.c:88-149`): 2 seeks extra por cada
      open crudo. Evaluar si el tamaño puede venir del `stat` de `fs_open`
      sin `Seek(END)+Seek(SET)`.
- [ ] 2.4 PAK: hoy cada miembro = reopen del `.pak` + seek (`fs_api.c:471-495`;
      `pak.c:81` no guarda fd persistente). Si algún mapa/modelo sale de PAK
      en disco, cachear el fd del pack abierto durante la carga.
- Criterio: contador 1.2 baja N opens ≥30% sin cambiar assets.

## 3. Streaming MCBSP: secuencial (implementado, pendiente medir)

Hallazgo dic-2026: el baker (`mcbsp.py:assemble`) escribe secciones
**ordenadas por ID** (1→25, contiguas; `parse_mcbsp` lo exige), pero los
loaders leen en otro orden → ~47 seeks+reads para 2.2 MB (~550 KB/s
efectivos contra techo ~1.2 MB/s):

| Paso | Orden de lectura | Salto notable |
|---|---|---|
| Colisión (`collision.c:2632`) | 2, 6, 3, 7, 5, 4, 8, 1, 9, 10, 11, 12 | zigzag total |
| Render (`r_mcbsp.c:976`) | 13, 14, 15, **25**, 16, 17(+18), 19, 20, 22, 23, 24 | 25 (lightdata 580 KB) vive al final pero se lee 4º |

El engine solo usa offsets del directorio: el orden físico es libre.
Discos viejos siguen funcionando (más lentos).

- [x] 3.0 Reorden al orden de lectura implementado (`mcbsp.py:READ_ORDER`:
  bloque C en orden de colisión, bloque R en orden de render con 25 al
  final y 18 pegado a 17; validador relajado a contigüidad en orden de
  directorio; trial base1 verificado: 24 secciones en orden, contiguo).
  Requiere re-bake total + re-medir en HW. Discos viejos siguen valiendo.
- [x] 3.1 Texturas diferidas: REVERTIDO (dic-2026, con lección). El pase
  diferido dejaba `texinfo->image = NULL` durante `MCBSP_LoadFaces`, y
  `LM_FillPolyVert` hornea los UV como `s/width t/height` en tiempo de
  construcción → UVs infinitos → sampling clampado al borde = mundo plano
  (agua warp a salvo por `R_SubdivideSurface`, modelos por skins).
  Confirmado en captura de Flycast. Los UV horneados exigen imagen resuelta
  antes de faces; diferir requeriría partir vert-build de UV-normalize
  (item futuro, solo si GD-ROM lo justifica con números).
- [ ] 3.2 Anillo 64→128/256 KB si la zona lo permite (validar en HW con mem
  stats; el comentario dice que 320 KB no cabía en 2ª carga).
- Esperado: MCB 8.5 s → ~3-4 s (suelo 2.2 MB ≈ 2 s). El mayor mordisco
  restante aislado (~4-5 s).

## 4. Texturas: menos ficheros, menos probes (RESUELTO vía glow.list)

Medición base1: `mcbsp:texinfo` 63.5 s → 4.0 s (−94 %); MAP 82.9 s → 23.3 s.
Allowlist pre-bakeada `textures/glow.list` (`cook --glowlist` → `sync --core`
→ `R_GlowAllowed` en `GetGlowImage`). Sin fichero (discos viejos) se probea
como siempre. Quedan las cargas reales (~200 texturas mundo ≈ 4 s, ~3 MB):
ya no hay probes que eliminar aquí.

- [x] 4.0 glow.list (formato, números y gate en `PLAN-sh4der-pvr.md` §1b).
- [ ] 4.4 Layout de disco vía sort-file mkdcdisc (VIABLE, ver abajo). Los
      4.1/4.2 originales (dispatch wal/m32, cache negativo) quedan obsoletos:
      sin probes de glow el dispatch es 1-2 opens por textura real.
- Criterio: cumplido (4.0).

### 4.4 Sort-file mkdcdisc (infraestructura lista, pendiente validar en disco)

`mkdcdisc -S/--sort-file` existe (`reference/mkdcdisc/docs/topics/sort-file.md`):
`ruta peso` por línea, paths relativos a raíz del disco (`/baseq2/...`),
negativo = borde exterior (más velocidad en CAV), directorios recursivos,
sin match = warning, duplicados comparten extent con el peso mayor.

Implementado dic-2026: `loadreport.py --sort` emite el sort-file desde la
tabla MLOAD (496 paths en orden de carga, pesos −10000+paso 10, todo
outer); `cdi --sort-file <path>` lo pasa a mkdcdisc (verificado en
`--dry-run`). Enganche: 1 flag en `cdi.py` + flag CLI.
Matiz: un disco = un orden. Validar primero con sort mínimo manual
(`maps/base1.mcbsp` + `textures/e1u1/` outer); si mueve aguja, orden global
por campaña (`common/` siempre pronto). Solo full (padding ON); riesgo ~0
(peso 0 = disco igual que hoy).

## 5. Modelos MCMD: menos lecturas, menos CPU en carga (bounds ✓, I/O en curso)

Línea temporal base1 (HW real): 82.9 s → 23.3 s → 17.4 s.
Implementado dic-2026 (pendiente medir en HW):
- Ventana al inicio de `CL_Precache_f` (cubre el loop de sniffing; los
  resumes de `CL_RequestNextDownload` ya no la resetean).
- Filas `:sniff` (`MODEL <modelo>:sniff`, bytes = tamaño fichero) que
  aíslan la lectura fantasma sin colisionar con la fila de registro
  (dedup por kind+nombre).
Queda: 5.2 colapsar opens en `Mod_ForName` (1 open + 1 read).

Línea temporal base1 (HW real): 82.9 s → 23.3 s (glow.list) → **17.4 s**
(bounds). Non-world MODEL: 11.1 s → 5.3 s. Top soldier 5.3 s → 1.1 s
(−80 %); infantry 1.3 s → 0.5 s; male 0.8 s → 0.4 s. Mundo/texturas/
sonido/lightmaps/bulk clavados al ms (cero efectos colaterales).

Resolución bounds (dic-2026, sin cambio de formato): los grids v1 ya eran
los tight del MD2 (verificado con `boundcheck` en mcmd2lab: 160/160
contenidos, 154 exactos; 6 degenerados-pero-contenidos en
`players/*/a_grenades`). El engine ahora lee mins/maxs de los grids
(`models.c:Mod_LoadMCMD2`) en vez de decodificar todos los frames, con
walk estructural (kind+offset) que preserva el fail-fast de carga.
Gate permanente: `make boundcheck-check` en mcmd2lab + invariante en
SPEC.md ("Grids are bounds").

Implementado dic-2026 (pendiente medir en HW):
- Ventana al inicio de `CL_Precache_f` (cubre el loop de sniffing; los
  resumes de `CL_RequestNextDownload` ya no la resetean).
- Filas `:sniff` (`MODEL <modelo>:sniff`, bytes = tamaño) que aíslan la
  lectura fantasma. OJO: `MLOAD_NAMELEN` era 48 y truncaba nombres largos
  (`:sniff` incluido) rompiendo atribuciones y colisionando en dedup;
  subido a 64 (`MAX_QPATH`).
- Contadores `FS_Stat` (probes de existencia) y `DL_Start` (descargas
  iniciadas) para separar stats de transfers en el precache.
- Filas `PHASE` (`phase:endreg`, `phase:sky`) para las zonas ciegas del
  registro (purge VRAM, probes de sky fallidos).

Hallazgo dic-2026: la ventana completa revela que el titular real en
serial-SD es ~92 s, no 17 s: ~66 s sin atribuir entre `CL_Precache_f` y
`R_EndRegistration` (stats `FS_FileExists` por configstring + posibles
esperas de descarga; el sniff suma solo ~1.4 s). Próximo reporte lo
desglosa; candidatos según salga: cachear stats del precache, filtrar
descargas en local, o timeouts HTTP.
Queda: 5.2 colapsar opens en `Mod_ForName` (1 open + 1 read por modelo).

- [ ] 5.1 Eliminar la lectura fantasma de `CL_RequestNextDownload`
      (`cl_download.c:186-236`): lee cada `.md2` entero para enumerar skins
      y lo libera; `Mod_ForName` lo vuelve a leer (`r_model.c:283`).
      Propuesta: cachear `(num_skins, skins)` o presevar el buffer.
- [ ] 5.2 Cachear magia `MCMD` del paso anterior: hoy probe
      `FS_FOpen+close` (`r_model.c:263`) + reopen para leer magic
      (`r_model.c:270-275`) + `FS_LoadFileHunk` (`r_model.c:283`) = 3 opens
      por modelo.
- [ ] 5.3 Precalcular `mins/maxs` en el baker (guardar en el contenedor) y
      saltar el bucle de decode total en `Mod_LoadMCMD2` (`models.c:629-651`).
      Es la única descompresión íntegra en carga; el resto del decode ya es
      diferido al draw (`mcmd2.c:367`, VLC word-fed `mcmd2.c:149-243`, slots
      0/1 + LRU `mcmd2.h:19-29`). Requiere cambio de formato → versionar
      contenedor y actualizar `stuff/experiments/mcmd2lab/SPEC.md`.
- Criterio: tiempo bucle `R_RegisterModel` en HW baja proporcional a nº modelos.

## 6. Sonido: fuera del camino crítico (medido: 3.1 s, pendiente optimizar)

Medición base1: SND 111 ficheros, 3.1 s, prom 28 ms, max 130 ms
(`world/comp_hum3.wav`). Estable entre reportes (±20 ms).

- [ ] 6.1 `S_EndRegistration` (`sound.c:841`) carga TODO de golpe:
      `S_LoadADPCM` o `FS_LoadFile(wav)` + `GetWavinfo` + `S_GetVolume` /
      `S_GetStatistics` (barrido SH-4) + `AL_UploadSfx` (`aica_dc.c:170`;
      cortos 0-decode, `samples>>1` B a SPU; largos a arena hunk
      `sfx_stream.c:44-45,598` con decode bajo demanda). Propuesta: diferir
      lo que no suene en los primeros segundos, o precargar en pack contiguo.
- [ ] 6.2 Medir `S_GetVolume`/`S_GetStatistics` (`sound.c:495-500`) en SH-4:
      si pesa, precalcular en el cook (`.adpcm` ya es nativo AICA).
- Criterio: con 1.3 se sabe el %; objetivo: carga jugable sin esperar colas.

## 7. Lightmaps: CPU SH-4 por luxel (DESCARTADO con datos)

Medición base1: `lm:bake` 561 ms clavados antes/después de todos los
cambios (control de estabilidad). 0.56 s de 17.4 s no justifica pre-bakear
formato ni tocar resolución. Se reabre solo si un mapa futuro muestra
otra cosa.

## 8. Verificación por item

- `gcc -fsyntax-only` en TUs PC-compilables; diffs DC a mano (sin toolchain
  en contenedor, ver `AGENTS.md`).
- `./mkdc lint` tras tocar física/mensajes; `lint-menu` si se añaden entradas.
- Cada item: medir 1.1/1.2 antes y después en el mismo mapa y anotar en este
  documento (tabla fecha/mapa/antes/después).
- No romper emulador/PC: el plan es I/O + bake, no comportamiento.

## Anexos (referencias exactas)

- FS DC sin buffer: `src/backends/filesystem/fs_dc.c:10-84`.
- Open/seek/read: `src/backends/filesystem/fs_api.c:339-578` (open),
  `:594-686` (read+retries), `:768-840` (seek, PK3 re-inflate), `:848-1007`
  (LoadFileInternal + fallback `.bsp→.mcbsp/.md2→.mcmd2`, short-read retry).
- Colisión MCBSP: `src/common/collision.c:2557-2688`.
- Render MCBSP: `src/backends/video/refresh/r_mcbsp.c:28-230` (streaming),
  `:380-556` (texinfo/faces+lightmaps), `:850-1007` (loader).
- Modelos: `src/backends/video/refresh/r_model.c:123-145` (brush peek),
  `:243-334` (mcmd probe+load), `src/backends/video/models/models.c:552-657`
  (bounds loop `:629-651`), `src/backends/video/models/mcmd2.c:149-301` (bit
  reader + `steps_decoded`).
- Texturas: `src/backends/video/textures/loader.c:383-435` (dispatch),
  `:541-708` (GetTexImage/Glow/FindPic), `src/backends/video/textures/pvr.c:164-420`
  (LoadPVR), `src/backends/video/refresh/r_image.c:198-290` (FIND).
- Sonido: `src/client/sound/sound.c:397-553` (S_LoadSound), `:841-879`
  (EndRegistration), `src/backends/sound/aica/aica_dc.c:131-204` (upload),
  `src/backends/sound/sfx_stream.c:560-598` (largos).
- KOS ref: `reference/KallistiOS/doc/RELNOTES.md:220-230` (GD ~12.5× con DMA),
  `doc/CHANGELOG.md:30` (iso9660 DMA multi-sector), `reference/KallistiOS`
  `fs_iso9660` (caché datos/inodos, handles).
