# Plan: port quake2-ps2 → Makroncast

## Estado (02-dic-2026)

- Fuente: `/home/daniel/Documents/projects/q2_sourceports/quake2-ps2/` @ `7cbbdbc` (main, pull del 02-dic-2026).
- Informes previos en el chat (4 subagentes): renderer/VRAM, memoria/datos, audio/saves/plataforma.
- Este plan consolida TODO lo accionable. Nada aplicado aún: cada punto está `[ ]` pendiente.
- Convención de estados: `[ ]` pendiente, `[x]` aplicado, `[-]` descartado con motivo.

## Lista de puntos a modificar (arriba, para no perder nada)

### A. Bugfixes genuinos del engine (verificar contra `src/`)
- [-] A1. `snd_mix.c` — N/A por arquitectura (sin path de mixer 8-bit; SFX van ADPCM→16-bit→HW).
- [x] A2. `m_boss32.c:582` — llaves del `else` (chances de dolor de Makron). Aplicado (`fa66e549`).
- [x] A3. `cl_fx.c:2213` — verificado ya correcto (`50 + (randk() & 63)`), sin cambio.
- [x] A4. `cl_scrn.c:1031` — verificado ya correcto (`[0] != '\0'` en `cl_screen.c:1273`), sin cambio.
- [-] A5. `cl_cin.c` — N/A: `kos_stream` cambia de fuente sin `S_Shutdown`; `ps->sfx` siempre seteado + fallo de carga manejado.
- [x] A6. Trampa `COM_Parse` — verificado ya blindado (`len < MAX_TOKEN_CHARS` + reset). Lint de tokens largos opcional.

### B. Audio (`src/backends/sound/`, `stuff/tools/python/cook/`)
- [ ] B1. Disciplina musenc: header ADPCM compartido cooker↔engine, búsqueda closed-loop, reporte de SNR del decode exacto de DC.
- [ ] B2. Gapless con reads que cruzan el wrap (`kos_stream`).
- [ ] B3. Posición de play = cursor de submit, no cursor de lectura AICA.
- [ ] B4. Fade-before-hold de 500 ms en holds de save/carga.
- [ ] B5. Brazo 2:1 half-band 22 k→11 k + fallback lineal.
- [ ] B6. Gate "defer submit si hay lectura FS en vuelo" (nunca DMA de audio tras lock de FS).

### C. Saves MKVL (`src/common/vmusave.c`, `src/game/savegame/savegame_vmu*.c`, `src/server/sv_savevmu.c`)
- [ ] C1. Crash-safety: archivos `a/b` + secuencia + CRC header/payload + verificar TODO antes de tocar el juego.
- [ ] C2. Fingerprint de structs+tablas + `SAVE_FORMAT_VERSION` manual para `VMU_IMPL_VERSION`.
- [ ] C3. UX de fallos: notice mínimo 1 s, re-listar slots al abrir, popups con motivo.
- [ ] C4. Config determinista (ordenada, skip-when-unchanged) + registrar cada `CVAR_ARCHIVE` en todos los builds.

### D. Memoria (`src/backends/ram/`, `src/common/metrics*`)
- [ ] D1. Free-before-load en precache (touch-only → `FreeUnregistered` → pass real).
- [ ] D2. Pico de ventana por mapa + pico global muestreado en cada alloc (`metrics_ram.c`).
- [ ] D3. Probe de mayor bloque alocable solo en path OOM, veredicto FRAGMENTATION vs EXHAUSTION.
- [ ] D4. Split `TryAlloc` (null) vs `Alloc` (fatal).
- [ ] D5. Bookear KOS+ELF+stack como tag para que islas+tags = 16 MB.
- [ ] D6. Pools fijos con error ruidoso (revisar caps existentes estilo `kMaxTextures/kMaxModels`).
- [ ] D7. `-Os` para TUs de load-only y debug-only.
- [ ] D8. Auditoría `pics/*` nunca liberados.

### E. VRAM/render (`src/backends/video/pvr/`, `src/backends/video/gl/`, `src/backends/video/refresh/`)
- [ ] E1. Eviction en 2 niveles: retener copia CPU al evictar de GPU.
- [ ] E2. Pin de lo bindeado en el frame en curso.
- [ ] E3. Defrag explícito en cambio de nivel tras `FreeUnregistered`.
- [ ] E4. Contadores `uploadsThisFrame`/`oomSyncsThisFrame` + knob debug de force-eviction.
- [ ] E5. Kick opaco a mitad de frame (someter lista TA opaca pronto, construir translúcido/2D mientras rasteriza).
- [ ] E6. Auditoría interleave 2D/3D (flush antes de cada emisor 3D, no bracket global).
- [ ] E7. Verificar path MODULATE color×color en PVR (en GS no existe; confirmaron split luxel+vertex).
- [ ] E8. Auditoría POT/NPOT + `MKOO` + twiddle (ST abarca extensión POT, no imagen).
- [ ] E9. Semántica alpha 0x80 vs 0xFF por blend mode + cutout de alpha cero.
- [ ] E10. Auditoría rebase de UV grandes (bug solo visible en HW real, no en emulador).
- [ ] E11. Hazard de banco de paleta stale tras reprogramar.
- [ ] E12. Dimensionar VRAM por bloques tocados, no `w*h`.

### F. Data pipeline (`stuff/tools/python/cook|sync|cdi|`, `mkdc`)
- [ ] F1. Decisión: deflate seekable por bloques sobre `.mcbsp/mcmd2/pvr/adp` cocinados (solo si el GD-ROM manda).
- [ ] F2. Verify-after-write en cada stage del cook.
- [ ] F3. Equivalente `bspinfo`: picos de sección MCBSP + peor mapa.
- [ ] F4. Política de rate en el cooker: aceptar 22 kHz→decimar, resto rechazar con receta.

### G. Plataforma/input (`src/backends/`, `System`)
- [ ] G1. Marcador `// [TAG]: porqué` en cherry-picks al engine compartido.
- [ ] G2. Deadzone con re-escalado + margen 0.25 por sticks gastados.
- [ ] G3. Regla held-keys ante cambios de foco (para UI de rebind).
- [ ] G4. Hooks + gating de rumble Maple (sitios y lista de inhibición).
- [ ] G5. Economía de poll teclado/serial (saltar si hay lectura pendiente).
- [ ] G6. Re-verificar `alignas(64)` + líneas completas + sync/invalidate caché contra KOS.

### H. Asset sizing (validación, no RAM)
- [ ] H1. Método `bspinfo`: caps a ~1.2× del peor mapa shipeado.
- [ ] H2. Revisar caps estilo `kMax*` con error ruidoso.

---

## Detalle por punto

### A1. `snd_mix.c` `>>11` vs `>>3`
- Evidencia: `q2-ps2/src/client/snd_mix.c:377` + tag `// [PS2_QUAKE]`. El path C desplazaba `>>11` un volumen clampado a 0–255 (siempre 0 → SFX 8-bit en silencio); el asm x86 usaba `>>3`.
- Acción: buscar el shift equivalente en `src/backends/sound/` (path de mezcla/SFX 11 kHz) y corregir a `>>3` si reproduce el bug.
- Verificación: `gcc -fsyntax-only` + test de oído con SFX 8-bit en PC y DC.

### A2. `m_boss32.c:582` llaves del `else`
- Evidencia: `q2-ps2/src/game/m_boss32.c:582`. Sin llaves, el `else` se aparea con el `if` equivocado; cambian las chances de dolor de Makron (~64% @111–150, ninguna arriba, según su fix "as-shipped").
- Acción: comparar `src/game/monster/boss2/boss32.c` (o `boss3*` según tu árbol) con el hunk y portar.
- Verificación: diff + `grep` del patrón; sin cambio de conducta esperable salvo las chances.

### A3. `cl_fx.c:2213` velocidad colapsada
- Evidencia: `(50+rand)&63` produce ristra 50–63 con baja varianza efectiva; el original es `50+(rand&63)` (ver `CL_TeleportParticles` como referencia).
- Acción: portar a `src/client/cl_fx.c` (o `cl_tempentities.c` según tu layout).
- Verificación: visual (partículas de teletransporte).

### A4. `cl_scrn.c:1031` test siempre-true
- Evidencia: `if (array_address)` sobre array (siempre true); debe testear `[0]`.
- Acción: localizar el equivalente en `src/client/` y corregir.
- Verificación: `gcc -fsyntax-only`; conducta solo cambia en el caso que el test pretendía cubrir.

### A5. `cl_cin.c` rate + NULL-deref
- Evidencia doble: (a) test `<` (no `!=`) en el switch de `s_khz` — sus cinemáticas 11 kHz `eou1–8` disparaban `S_Shutdown`+reregistro (2.8 s USB + 1.7 s vuelta); (b) `S_IssuePlaysound` con retry pendiente-con-deadline (0.5 s, 10 ms) ante NULL-deref + campo `deadline` en `playsound_t`.
- Acción: (a) auditar cualquier restart-por-cinemática atado a `s_khz` en tu `kos_stream`/cin; resamplear hacia abajo en vez de reiniciar. (b) Si tu `S_IssuePlaysound` (o equivalente AICA) puede correr con lista muerta, portar el retry.
- Verificación: cinemáticas 11 kHz sin corte/reinicio; `gcc -fsyntax-only`.

### A6. Trampa `COM_Parse` (+1 en tokens largos)
- Evidencia: `q2-ps2/.claude/rules/engine-c.md` — escribe `com_token[MAX_TOKEN_CHARS]=0` pasado el array con tokens quoted de 128+ chars. Ellos lo documentaron sin arreglar.
- Acción: evitar tokens largos en menus/scripts propios; candidato a `./mkdc lint` (misma familia que los macros vectoriales SH-4).
- Verificación: `grep` de strings largos en `stuff/q2stuff/configs/*.menu`.

### B1. Disciplina musenc
- Evidencia: `q2-ps2/src/tools/host/musenc.cpp` + `src/ps2/audio/spu_adpcm.h`. Búsqueda closed-loop 5×13 a través del decoder exacto del juego; el SNR reportado es lo que la consola reproduce (10 WAVs 289 MB → 41.36 MB, 26–42 dB). Header compartido cooker↔engine.
- Acción: mismo patrón con tu IMA: un solo `adpcm_*.h` entre `cook --adpcm` y `adpcm_sfx/music.c`, búsqueda cerrada, reportar SNR del decode DC.
- Verificación: A/B de SNR por batch de `cook`; sin cambio de formato (solo calidad/tamaño).

### B2. Gapless con wrap cruzado
- Evidencia: `q2-ps2/src/ps2/audio/music_stream.{h,cpp}` — buffers `Empty→Queued→Ready`, los reads corren por delante *cruzando* wraps (`RequestNext` envuelve offset, decrementa loops); el decode envuelve por separado (suelta parcial, cero `History`, `m_framesDecoded=0`, `++m_wraps`). Loop semantics copiadas de `cd_win.c`. Verificado bit-exacto por hash FNV-1a.
- Acción: aplicar el patrón a `kos_stream` (gapless música/cinemática).
- Verificación: loops sin click en transición de track; test con tonos sintéticos como el suyo.

### B3. Cursor de submit
- Evidencia: `q2-ps2/src/ps2/audio/mix_ring.h`, `snd.cpp` — `SNDDMA_GetDMAPos` devuelve frames *sometidos* (módulo del ring), monótono por construcción (copiado de `snd_win.c`). Un stall que drena se auto-resincroniza.
- Acción: si reportas posición de lectura AICA en algún path, cambiar a cursor de submit.
- Verificación: sin drift tras stalls inducidos (load/save).

### B4. Fade-before-hold
- Evidencia: `q2-ps2/src/ps2/audio/cd_audio.h` — fade in-place de frames ya encolados (Q14, 500 ms out / 1 s in, pump+`S_Update_` cada 5 ms hasta pasar el fin del fade). Su `s_mixahead` 0.2 s sonaba a full 564–688 ms antes del fade.
- Acción: mismo para holds de save/level-load en tu backend AICA.
- Verificación: medir que el hold no suena a full antes de mutear.

### B5. Ladder de rate: brazo 2:1
- Evidencia: `q2-ps2/src/ps2/audio/half_band.h` — igual→memcpy; exactamente 2×→half-band 23-tap (β=6.8, Q14); resto→lineal fase 15-bit.
- Acción: solo necesitas 22 k→11 k + fallback lineal en el cooker (o en runtime si algún path lo pide).
- Verificación: `gcc -fsyntax-only` + oído en SFX downsampleados.

### B6. Gate de submit vs FS
- Evidencia: lección de su `submit_thread.h` — nunca RPC/DMA de audio tras un lock de filesystem; diferir o threar el submit + gate "hold un frame si hay lectura en vuelo".
- Acción: revisar que tu submit AICA no bloquee tras I/O (KOS fs / GD-ROM) en el mismo hilo.
- Verificación: stalls de I/O sin stutter inducido.

### C1. Crash-safety MKVL
- Evidencia: `q2-ps2/src/ps2/save/slot_archive.{h,cpp}` — dos archivos `<slot>_a/_b.q2s` (sin `rename`, igual que VMU), write inactivo + secuencia+1, borrar el otro solo al completar; CRC header + payload + largo exacto; leer+verificar TODO antes de tocar el juego.
- Acción: portar las 4 reglas a `vmusave.c`/`sv_savevmu.c`.
- Verificación: corte de energía simulado (apagado a mitad de write) → slot intacto o slot viejo, nunca corrupto.

### C2. Versionado con fingerprint
- Evidencia: `ArchiveStamp{gameFingerprint,engineFingerprint}` al frente; cubre tamaños de structs + tablas de campos + itemlist; `SAVE_FORMAT_VERSION` a mano para cambios semánticos del mismo tamaño; incompatible → popup, nunca garbage-load.
- Acción: misma regla para `VMU_IMPL_VERSION` en `vmusave.h`.
- Verificación: save viejo contra binario nuevo → rechazo limpio.

### C3. UX de fallos
- Evidencia: `save_notice.cpp`, `save_api.cpp` — todo acceso bajo notice (mínimo 1 s), re-`ListSlots` al abrir, motivo + consejo ("switch save device"), autosave-fail una vez por sesión, líneas a 36 chars.
- Acción: copiar patrón de copy + duración mínima a tu UI de VMU.
- Verificación: manual (caso sin bloques, VMU llena, sin VMU).

### C4. Config determinista
- Evidencia: binds en orden de tecla + cvars ordenadas (derrota el churn newest-first de id → skip-when-unchanged); registrar cada `CVAR_ARCHIVE` en todos los builds o un quit la pierde.
- Acción: aplicar a tu `config.cfg` si no lo hace ya.
- Verificación: diff de `config.cfg` entre dos sesiones sin cambios → vacío.

### D1. Free-before-load
- Evidencia: `memory-budget.md` — 30.33 → 28.89 MB (el overlap tex+mdl en power1 era 10.91 MB contra 7.76 steady).
- Acción: pass touch-only → `FreeUnregistered` → pass real en tu precache (`cook` ya pre-resuelve flares/skins; revisar `CL_PrepRefresh` equivalente).
- Verificación: métricas de pico por mapa antes/después (tu `metrics` Fase 0b ya mide por asset).

### D2. Picos de ventana
- Evidencia: `q2-ps2/src/ps2/system/heap.cpp:113-134,408-426` — `s_liveTotal/s_peakTotal` en cada alloc + `ResetWindowPeak/GetWindowPeak` por mapa.
- Acción: copiar ambos contadores a `metrics_ram.c`.
- Verificación: transients de transición visibles que el muestreo por frame no atrapa.

### D3. Probe OOM con veredicto
- Evidencia: `heap.cpp:148-214` — walk read-only (`dlmallinfo`) + binary-search del mayor bloque + `FRAGMENTATION vs EXHAUSTION` solo en path OOM.
- Acción: equivalente read-only sobre ramcast en tu path de muerte.
- Verificación: forzar OOM en bench y leer el veredicto.

### D4. `TryAlloc` vs `Alloc`
- Evidencia: `heap.cpp:239-289` — null gracioso (saves) vs fatal.
- Acción: split en `MEM_*` donde el llamante pueda degradar (saves, caches).
- Verificación: save sin memoria → error limpio, no crash.

### D5. Bookear sistema
- Evidencia: `heap.cpp:313-350` — `sbrk(0)-EndOfHeap` + `TagsAddSystemMem` mete el resto en `ElfSys` al boot; islas+tags = 32 MB exactos.
- Acción: lo mismo para KOS+ELF+stack → islas+tags = 16 MB.
- Verificación: suma de tags + islas = 16 MB en `Mem_Analyze_f`.

### D6. Pools fijos ruidosos
- Evidencia: `kMaxTextures=640`, `kMaxModels=320`, etc. con `Sys_Error+BumpConstant`.
- Acción: revisar tus caps fijos (slots MCMD, pool de flares/sombras) con el mismo tratamiento.
- Verificación: exceder en bench → error con el número, no corrupción silenciosa.

### D7. `-Os` load-only
- Evidencia: `SIZE_OPT_CXX_SRC` ahorra ~9 KB `.text`.
- Acción: flag por TU en tu `Makefile` para cook-time/load-only/debug-only.
- Verificación: tamaño de `.bin` antes/después.

### D8. `pics/*` retenidos
- Evidencia: nunca se liberan; un stray keypress contamina el ciclo (+48 KB `inventory.pcx`).
- Acción: auditar tu path de `pics/`/`pop.lmp` con la misma sospecha.
- Verificación: diff de tag TEXTURE con menú abierto vs cerrado.

### E1–E4. Heap VRAM con LRU
- Evidencia: `q2-ps2/src/ps2/renderer/vram.{h,cpp}`, `render_system.cpp:387-424,509-564`.
- Acción: (E1) retener copia CPU al evictar; (E2) pin de lo bindeado este frame; (E3) defrag tras `FreeUnregistered` en cambio de nivel; (E4) contadores + knob de force-eviction. Tu `pvr_alloc.c` + tracker VRAM es la base.
- Verificación: `oomSyncs != 0` ⇒ working set no cabe; forzar eviction en bench y ver repacks.

### E5. Kick opaco a mitad de frame
- Evidencia: `view.cpp:2714-2720` — dropped frames 5.8% → 0.4%; `GsWait` 5.3 → 3.4 ms.
- Acción: someter lista TA opaca pronto; construir translúcido/2D mientras rasteriza.
- Verificación: métricas de frame antes/después en escena pesada (base2/demo1).

### E6. Interleave 2D/3D
- Evidencia: `gs-renderer.md:19-25` — el 2D hornea direcciones VRAM que un upload 3D posterior puede evictar; cada emisor 3D hace `FlushPending2D()`.
- Acción: auditar tu orden 2D/3D con la misma sospecha (direcciones horneadas vs eviction).
- Verificación: HUD corrupto tras presión de VRAM en escena pesada → no repro.

### E7. MODULATE color×color
- Evidencia: `gs-renderer.md:132-135` — GS no tiene color×color; lo resolvieron con luxel de intensidad + chroma en vertex colour.
- Acción: verificar qué promete tu path PVR MODULATE antes de lightmap×difuso en un pass.
- Verificación: test de escena con `r_dynamic` 1/2 comparando GL vs PVR.

### E8–E12. Disciplina de texturas/alpha/UV/paleta
- E8 (POT): ST abarca extensión POT (`texture.h:374-396`); tiling exige resample. Tu `MKOO` + twiddle es la misma guerra — auditar.
- E9 (alpha): GS `0x80`=1.0, `0xFF`≈2×; verificar identidad y cutout por blend mode en PVR.
- E10 (UV grande): rebase por repeats enteros; solo falla en HW real, el emulador no lo muestra — auditar scrollers con |UV| grande.
- E11 (paleta): hazard de banco stale tras reprogramar (su `CLD` + address-compare).
- E12 (sizing): dimensionar por bloques tocados, no `w*h` (les ahorró ~600 KB en city3).

### F1. Deflate sobre cocinado (decisión)
- Evidencia: `pkz_format.h:35-42`, `pakzip.cpp`, `performance.md:344-419` — zip + extra `Q2` con restarts cada 32 KB; 175→92 MB, -25-40% desde USB; streams con refill 64 KB.
- Acción: solo si el GD-ROM manda. `.dm2` stored, `.cin` fuera. No inventar formato.
- Verificación: A/B de tiempos de carga desde GD-ROM antes de decidir.

### F2–F4. Cook
- F2: verify-after-write por stage (como `pakzip` que verifica inflando todo).
- F3: `bspinfo` para MCBSP — picos por sección + peor mapa (tu métrica Fase 0b es la base).
- F4: coerción de rate en el cooker (22 k→decimar, resto rechazar con receta `afconvert`-like).

### G1. Marcadores en engine
- Evidencia: ~355 `// [PS2_QUAKE]: porqué` con fecha/motivo/medición; engine diff-revisable.
- Acción: mismo marcador en tus cherry-picks yquake2 al `src/` compartido (el mensaje de commit ya lo hace; el marcador facilita el diff).
- Verificación: `grep -c` marcadores por área; diff contra yquake2 legible.

### G2–G5. Input
- G2: deadzone 0.25 (subida de 0.15 por stick gastado que giraba la cámara) con re-escalado pasado el umbral.
- G3: held-keys a través de cambios de foco (release manda la key del press).
- G4: 4 hooks de rumble + gating (no en menús/consola/pausa/demo; stop antes de loads y notices).
- G5: poll 4 Hz idle, cada frame 10 s tras tecla o mientras held, saltar si hay lectura pendiente.
- Verificación: en consola con mando gastado (G2), rebind UI (G3), motor parado en pausa (G4).

### G6. DMA y caché vs KOS
- Evidencia: `ps2-platform.md` — `alignas(64)`, líneas completas, sync-before/invalidate-after, no confiar en stubs libc.
- Acción: re-verificar tu uso (Store Queues, `MEM_Upload8to16`, `MEM_CopyVRAM`) contra KOS con checklist, no de memoria.
- Verificación: `./mkdc lint` + revisión de callsites DMA.

### H1–H2. Caps
- H1: `bspinfo` + caps a ~1.2× del peor mapa (ellos: PLANES 65536→16384, LEAFS →12288…).
- H2: para tu MCBSP los caps son validación (streameas), no RAM — pero el método vale para arrays estáticos; con error ruidoso estilo `kMax*`.
- Verificación: `cook --mcbsp` de los 39 mapas contra caps sin falsos positivos.

## Descartado (no portar)

- Microprogramas VU / detalles GS / SPU2 / IOP / threading audsrv.
- Saves completos deflatados (tu MKVL ya gana), menu recortado, `pakzip` como sustituto del cook.
- Contenido remaster/KEX (fuera de scope DC).

## Orden de ataque propuesto

1. A1–A6 (verificación, horas, posible bug real hoy).
2. D2 + E4 (instrumentación: ver antes de optimizar).
3. D1 + E5 (los dos con número medido al otro lado).
4. B2 + B4 + C1 + C2 (robustez audio/saves).
5. Resto por área cuando se toque el subsistema.
