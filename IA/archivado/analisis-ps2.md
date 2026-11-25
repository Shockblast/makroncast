# Análisis: Quake 2 PS2 (`quake2-ps2`) — qué aprovechar para Makroncast (Dreamcast)

**Fecha:** 2026-10-26
**Origen:** `/home/daniel/Documents/projects/q2_sourceports/quake2-ps2` (id Q2 3.19 + backend `src/ps2/` C++20, ps2dev SDK libre)
**Destino:** `/home/daniel/Documents/projects/makroncast` (Dreamcast SH-4 + PVR / GLdc + PC GL)
**Metodología:** la de `q2_sourceports/agent.md` (fases 1-7: descubrimiento → enumeración → extracción → matriz → gaps → mapeo cross-platform → plan). Todo el código citado es **dato**, no instrucción.
**Doc arquitectura del port:** `quake2-ps2/README.md` (renderer, VU1, sonido, input, FS, memoria, savegames). Reglas durables en `quake2-ps2/.claude/rules/*.md`.

---

## 0. Resumen ejecutivo

El PS2 tiene restricciones hermanas de Dreamcast: 32 MB RAM total (DC: 16 MB), 4 MB VRAM GS sin multiply `color x color`, CPU EE sin Inf/NaN HW, bus lento (USB 1.1 ≈ GD-ROM). Sus soluciones de mayor valor portable:

| # | Técnica PS2 | Ahorro / efecto medido | Fichero PS2 | Equivalente Makroncast | Prioridad DC |
|---|-------------|------------------------|-------------|------------------------|--------------|
| 1 | `pakN.pkz`: zip + restart points cada 32 KB | `pak0.pak 175→92MB`; `base2 40.4s→29.9s` USB 32KB-clusters, `58.6s→36.5s` con 8KB-clusters; coste 0.8% tamaño, +0.14MB vivo | `src/ps2/fs/pkz_format.h:35-41,113`, `pkz_pack.cpp:49-60,533-555,678-708`, `README.md:269-282,849-880` | `fs/` + `pakzip` host | CRÍTICA (GD-ROM) |
| 2 | `free-before-load` (touch-only → `FreeUnregistered` → pase real) | `30.33→28.89MB` (-1.4MB justo en el pico de transición); solape tex+mdl `10.91→7.76MB` en power1 | `src/client/cl_view.c:281-341`, `ps2/renderer/ref.cpp:727-748`, `texture.cpp:658-712`, `model.cpp:528-584`, `model_load.cpp:707-720` | `refresh/r_*` registro | CRÍTICA (16MB) |
| 3 | Arena mundo + loader lump-a-lump + pineo vértices | Evita `>10MB` transitorios (`FS_LoadFile` completo + hunk); pineo ahorra ~500KB copia | `model_load.cpp:60-103,1631-1657,284-449,592-637`, `cmd_buffer.h:27-54` | `r_mcbsp.c` / `r_bsp.c` | CRÍTICA |
| 4 | `style epsilon 0.3` sobre valor horneado + modo vértice sin re-upload | Evita rebuilds 10Hz por flicker; `dynamic_lightmaps 2` = cero re-uploads | `renderer/lightmap.cpp:163-178,630-713`, `view.cpp:1947-1955,2515` | `refresh/r_lmdyn.c`, `r_light.c`, `pvr/pvr_lightmap.c` | ALTA |
| 5 | Heap único + tags + `TryAlloc` + `MapCycle`/load-peak | Distingue agotamiento vs fragmentación; peor momento = transición, no mapa | `system/heap.h:18-35`, `heap.cpp:139-302,331-354,426-499`, `rules/memory-budget.md`, `tests/map_cycle.*` | `common/` heap | ALTA |
| 6 | Rebuild dinámicas in-place (sin atlas gemelo/scratch) | 1 solo juego de atlas; UVs horneadas siempre válidas; sin splits de batch | `lightmap.cpp:17-23,630-713` | `pvr/pvr_lightmap.c:39-52` (hoy atlas dinámico aparte + límite `r_dlights_surfsmax`) | ALTA |
| 7 | Split intensidad/croma + fixes (floor 1, gaps blancos, preserva tono) | `6 atlas ~384KB VRAM` de `~1.27MB`; `192KB EE/atlas` | `lightmap.h:19-21,55-89`, `lightmap.cpp:136-142,216-278,425-567` | `refresh/r_light.c:637-`, `pvr/pvr_lightmap.c:1-60` | MEDIA-ALTA |
| 8 | `Palette8` + `intensity` + `Light8` + scrap atlas 256x256 | Muros/skins 1B/texel (¼ de RGBA); 89 pics `712→64KB` VRAM; HUD 15 binds→1 | `renderer/texture.h:39-82,199-253`, `texture.cpp:86-112,496-550`, `scrap_atlas.h:7-122`, `README.md:613-637` | `backends/video/textures/`, `gl/`, `pvr/pvr_image.c` | MEDIA-ALTA |
| 9 | Gamma en paleta/CLUT + `LightCurve` por vértice | `pow(t·l,g)=pow(t,g)·pow(l,g)`; sin etapa GS de gamma | `renderer/gamma.h:1-22,65-107`, `gamma.cpp:71-120`, `clut.h:18-53` | `refresh/r_palette.c` | MEDIA |
| 10 | `MusicStream` 2 buffers + hilo + `ReadPending` + ADPCM nativo | `2×8KB .adp` vs `2×64KB WAV`; 0.14ms/frame; sin retención entre niveles | `audio/music_stream.h:4-28,98-99,173-225`, `spu_adpcm.h:31-169`, `half_band.h:1-117`, `README.md:738-756` | audio DC (AICA) | MEDIA |
| 11 | `working_set` deflatado + slot 1-archivo + `_a/_b` + CRC | Nivel `450→25-30KB`; compresor 164KB solo durante escritura; `TryAlloc` no fatal | `save/working_set.cpp:1-17,37-48,114-147,257-325,414-419`, `README.md:907-928` | save/VMU | MEDIA |
| 12 | Frame chain double-buffer + `KickBuilt` tras mundo + overflow sin espera | NTSC `56.7→59.9fps`; `GsWait 5.3→3.4ms`; halves 512→768KB (+0.62MB/mapa) | `renderer/cmd_buffer.h:9-54`, `cmd_buffer.cpp:68-72,180-328,423-500,606-635`, `render_system.cpp:689-749`, `rules/performance.md:37-68` | `pvr/` SQ buffers + TA lists | MEDIA (diseño) |
| 13 | Batching 90v + guard-band + MD2 lerp + warp pre-clip | Solo ~2% tris salen de guard-band; far nunca straddled en 606K tris; warp error 0.002 texels | `renderer/vu1.h:68-130,180-260,366-505`, `vu1progs/textured_triangles.vcl:22-72,197-200,251-527,693-917`, `vu1progs/vu_clip.i:36-59`, `vu_common.i` | SH-4 `FTRV/FSCA`, SQ→TA | MEDIA (diseño) |
| 14 | `-Os` en ficheros fríos | ~9KB `.text` | `Makefile:183-221,433-444`, `rules/memory-budget.md:79-80` | `objs_*.mk` | BAJA (gratis) |

Lo que **ya tienes** y PS2 confirma (no duplicar): `r_lightmap_saturation` (tu `r_light.c:658-668` — PS2 no lo tiene), split-loop 16/32 (tu PLAN 3.2 — PS2 no lo tiene; el que lo tiene es Bruceleeto), budget `r_dlights_surfsmax` (tu `pvr_lightmap.c:46-52` — PS2 no capa por presupuesto sino por epsilon+dirty).

---

## 1. Lightmaps: por qué el split y cómo portarlo

### 1.1 Por qué no hay `GL_ZERO,GL_SRC_COLOR`

El GS calcula `(A-B)*C+D` con C = alfa escalar, nunca segundo color. `diffuse × lightmap-coloreado` no es expresable en un blend (`lightmap.cpp:7-15`, `render_system.cpp:783-786`, `gs.h:129-163`, `rules/gs-renderer.md:91-94`). Makroncast/PVR está en la misma situación (sin multitextura barata; hoy 2ª pasada `DST_COLOR/ZERO` en `pvr/pvr_lightmap.c:6-8`, conmutado de GL porque KOS no tiene `SRC_COLOR`).

### 1.2 Split intensidad / croma (diseño a copiar)

Luxel `rgb → max(rgb) + rgb/max` (`lightmap.h:19-21,55-64`, `lightmap.cpp:10-15,136-142,425-499`):
- **Intensidad** `max` → atlas `Light8` muestreado por píxel vía rampa-CLUT.
- **Croma** `rgb/max` (canal mayor = 1.0) → espejo EE-RAM `5:6:5` **nunca subido**, plegado al `rgba` del vértice en la pasada difusa. `luxel = intensidad × croma`. Cuesta resolución solo en el término que apenas varía espacialmente.

`StoreLightmap` (`lightmap.cpp:425-499`), portable casi literal a `refresh/r_light.c:R_BuildLightMap`:
- Acumulador flotante sin clampar `m_blockLights[34*34*3]` (`lightmap.cpp:154,287-347`): primer estilo asigna, resto acumulan (`scale = modulate × styleRGB`); dinámicas opcionales encima.
- Negativos → 0 (`445-452`); si `max>255` reescala preservando tono en vez de clampar por canal (`454-470`); tú ya haces rescale + `r_lightmap_saturation`, PS2 no tiene saturación — **mantén la tuya**.
- `dstAlpha = max||1` (`472-476`): el índice 0 es alfa 0 y el alpha-test lo tiraría → dibujaría texel sin modular (sombra invertida). Ver `clut.h:70-80`, `rules/gs-renderer.md:98-102`. **Revisar tu path PVR 565/alpha ante luxel 0.**
- Croma `rgb*255/max` o blanco si `max==0` (para no cuadrar intensidad) (`477-494`); `PackAtlasColor` redondeado para que 255 sobreviva ida/vuelta (`lightmap.h:73-80`). Ojo: no es `tex::RGB16` (ese es 5551 red-bajo HW, `lightmap.h:62-64`). En PVR cambia orden a 1555/565 nativo y `128→255` (PVR vértice `1.0=255`, GS `0x80`).

Croma a vértice (`lightmap.cpp:511-567`):
- `SampleVertexColor(atlas,s,t)`: point-sample `s*256,t*256` truncado, `Unpack ×128+0.5` (128 = identidad MODULATE GS, `rules/gs-renderer.md:89-90`).
- `CacheSurfaceVertexColors`: lit → `rgba` por vértice; no-lit (cielo/turbulento/translúcido) → `128,128,128+alpha` (`kTrans33/66Alpha` en `model.h:78-86`). El re-bake llama aquí siempre (`ChainSurface:647,697`) — es lo que mantiene correcto el modo dinámico cuando la luz cruza la superficie. **Verifica que tu `r_lmdyn.c` re-cachee vértices tras cada rebake.**
- Dibujo (`view.cpp:839-864,884-1042,1183-1311`): difusa `tinted` con `ApplyCachedLightmapColor(base,cached)=(base*cached+64)>>7`; luz re-emite misma geometría con `Modulate[+DynamicLights]`, `Z GREATER_EQUAL` sin escrituras, una batch por atlas vía `AtlasChain/AtlasTexture`, `ClearChains` después. `D=Cs` en `ModulateAdd` añade flare puntual porque ese slot iba libre (`1262-1275`).

### 1.3 Formato atlas

- `kLightmapTextureWidth/Height=256` (`lightmap.h:36-37`); tú usas `128x128` en PVR (`pvr_lightmap.c:10-13`, 32KB twiddled RGB565). PS2 mide 39 mapas retail: 2 (fact3) – 6 (bunk1, power2…) atlas al 58-91%, tope 12 on-demand, coste cero hasta usarse (`lightmap.h:44-52`). 6 atlas = ~384KB VRAM de ~1.27MB heap (pinneados por nivel).
- Packer `SkylinePacker<256,256>` compartido con scrap 2D (`lightmap.cpp:147-149`); `AllocBlock + NextAtlas`, `Sys_Error` si tope (`216-222,581-615`). Gaps a blanco para leer 1.0 (`229-234`).
- `Texture` atlas (`239-257`): `pixels=m_alpha`, POT sin resample, `dirtyPixels=true`, `Light8`, `Linear` (luxeles de 16u), fuera de caché de texturas, vida = mapa. `surf.light_s/light_t:s16, lightmapTextureNum:s16, lightmapChain` (`model.h:174-189`); UVs horneadas a 2º set al construir polis (`lightmap.h:8-12`).
- Coste por atlas: 65536 luxeles; `alpha 64KB + mirror 128KB = 192KB` EE heap `MemTag::Lightmap`; 64KB VRAM `PSMT8`. `MarkPixelsDirty` re-sube atlas entero (`SyncDCache+TextureTransfer`, `gs.cpp:693-719`). En PVR pre-twiddlear en `StoreLightmap` o usar formato linear si el TSP lo permite para luz.
- Re-emitir geometría con 2º UV dobla fill: en PVR diferido ordenar opaco y aceptar 2x overdraw en mundo; mantener fallback `lightmaps=0` fullbright.

### 1.4 Dinámicas sin atlas gemelo (divergencia a evaluar)

PS2 reconstruye **in-place** sobre su propio bloque y restaura a estático al irse la luz (`lightmap.cpp:17-23,630-713`): un solo juego de atlas, UVs horneadas siempre válidas, ningún batch se parte. `AddDynamicLights` (`353-423`): solo `dlightBits` de `MarkDLights`, atenuación lineal octogonal `max+min/2` sin raíz, `DLIGHT_CUTOFF=64`. `MarkDLights/PushDLights` (`view.cpp:1625-1684`).
Tú hoy usas atlas dinámico aparte + `PVR_LMDynSurfLimit` + fallback a bloque estático (`pvr_lightmap.c:39-52`), y documentas que reutilizar el bake del frame anterior glitchea por repack desde offset 0. El in-place PS2 elimina esa clase de bug y el atlas extra; el precio es ensuciar el atlas estático (re-upload entero al `dirty`). Con epsilon (1.5) + dirty-rect (tu PLAN 3.4) el coste se acota. **Experimento propuesto:** modo `in-place` tras dirty-rect, comparar contra atlas dinámico en power2/bunk1.

### 1.5 Epsilon de estilos (parche chico, ganancia grande)

`ChainSurface` (`630-713`): si `dlit` reconstruye con dinámicas; si no, compara estilos vs `cachedLight[]` con `ps2_lightstyle_epsilon` (banda sobre **valor horneado**, no rejilla absoluta — el flicker oscila 3.0↔4.0 y con buckets absolutos re-dispara eternamente en el borde) o `stale` y restaura estático. Contadores separados `style/dynamic/restoreUpdates` para detectar restores atascados. Directamente portable a `refresh/r_lmdyn.c` + `r_light.c:487-631`.

---

## 2. Memoria: el pico es la transición

### 2.1 Heap con tags

Un solo `dlmalloc` + `MemTag::{ElfSys,OpNew,Quake,Renderer,TexImage,AliasMdl,SpriteMdl,WorldMdl,Lightmap,Audio,Music,SaveData,Pack}` (`system/heap.h:18-35`); `Alloc/TryAlloc/AllocAligned/Free` + contabilidad por tag (`heap.cpp:238-302`); `LargestAllocatableBlock`, `PrintDlmallocStats` (veredicto FRAGMENTATION vs EXHAUSTION), `DumpMemTags`, `GetPeakMemBytes/GetWindowPeak` — pico de transición, no suma de picos (`heap.cpp:139-232,331-354,402-499`). `ElfSys = Total-Avail` al arranque para que los tags sumen 32MB. `-fno-exceptions`: fallo = `Sys_Error`. `TryAlloc` (`heap.h:44-45`) para saves que pueden fallar sin halt. **Copia los tags tal cual** (`SH4_SYS,Quake,Tex,World,Audio…`) + `sbrk`-gap/`mallinfo`.

### 2.2 `free-before-load`

`CL_TouchLevelAssets`: `SetRegistrationTouchOnly(true)` → registra modelos/skins/sky sin cargar → `FreeUnregistered()` → pase real (`cl_view.c:281-341`, `ref.cpp:727-748`, `ref.h:176-182`, `rules/engine-c.md:60-66`). Texturas (`texture.cpp:658-712`) y modelos (`model.cpp:528-622`) eximen `Builtin/Pic` y `regSequence==actual`; muros aparte desde `LoadTexInfo` (`model_load.cpp:707-720`); `EndRegistration` repite con `early=false` + aviso `reloaded`. Medido `30.33→28.89MB`, solape `10.91→7.76MB`. `pics/*` nunca se liberan (una apertura de menú contamina la medida con +48KB, `rules/memory-budget.md:78`). **En 16MB esto es obligatorio.**

### 2.3 Arena mundo + scratch reutilizado

`kWorldHunkCapacity=6880KB` (power2 6.39MB+5%) + `kWorldScratch=1536KB`, `ReserveWorldArena` nunca liberada (`model_load.cpp:60-103,1631-1657`); `BspFileReader` un solo buffer por lump dimensionado del header, `lighting/visibility` directo a hunk (`284-449`); `vertex/edge/surfedge` pineados en scratch toda la carga (~500KB ahorrados, `430-435,592-637`); log `hunk %u/%u (peak %u), scratch…` (`1737-1740`). Sin esto `FS_LoadFile` completo + hunk = `>10MB` transitorios. Las mitades de cadena DMA (2×768KB) viven en ese scratch muerto en gameplay (`cmd_buffer.h:27-54`, `cmd_buffer.cpp:180-218`, `DrainBeforeWorldLoad/EndWorldLoad` interlock). Crecer 512→768KB costó +0.62MB/mapa y bajó headroom a 1.12MB (`rules/memory-budget.md:40-46`, `rules/performance.md:42-61`); a 512KB bastaría (overflow barato). **Patrón nº1 a portar:** arena fija `max(bspinfo)+margen fino` (margen 10% costó 384KB y movió el fallo al heap, `model_load.cpp:89-93`), streaming por lump, reusar scratch como doble buffer de la lista TA/vértices de la trama.

### 2.4 `-Os` frío y heaps segregados rechazados

`SIZE_OPT_CXX_SRC`: `model_load,image_load,texture,model,scrap_atlas,iop_boot,video_mode,audio,save*,pkz_pack,tests*,debug/*` → `-Os` (`Makefile:183-221,433-437`); ~9KB `.text`. `miniz` siempre `-O3` (`439-444`). Heaps segregados tex/mdl rechazados: cuestan +1.2MB vs fragmentación 0.67-1.55MB (`rules/memory-budget.md:73-76`).

### 2.5 Heap VRAM LRU + defrag (política, no tamaños)

Lista por dirección, `first-fit` con split, evicción LRU nunca `boundThisFrame` (pin), `UnpinAll`, `Free/Coalesce`, `Defragment` (evicta todo → 1 bloque libre; píxeles en EE RAM, self-heal en próximo bind); pool 512 bloques, vistos máx 129 (`vram.h:24-105`, `vram.cpp:53,545-713`); escalera `TryAllocate → FenceGs+UnpinAll+retry → Defragment+retry → Sys_Error`, mid-frame fence contabilizado `NoteOomSync` (`render_system.cpp:387-424`). Granularidad 64 words, niveles comparten base (`vram.cpp:92-193,476-538`); recorte city3 `2024→1391KB` (`rules/gs-renderer.md:168-172`). Tamaños PS2 (16-bit FB 560KB c/u vs 1120KB 32-bit, heap texturas 2408KB@448 / 2168KB@512, 4 CLUTs 4KB fuera del heap, `README.md:581-587`, `gs.cpp:338-398`) no portan (PVR ~8MB sobra), **la política sí**: LRU + pin-frame + `fence+unpin+retry+defrag` encaja con TSP (no eviccionar lo referenciado por la lista en curso); `Footprint` exacto (twiddle/POT PVR); defrag en cambio de nivel (`texture.cpp:691`).

---

## 3. Geometría acelerada VU1 → SH-4/PVR-TA

Solo 2 `.vcl` + 2 `.i` (`vu1progs/`): `textured_triangles.vcl` (todo tri salvo sky: `DrawVertex` / `Keyframes(MD2)` + `Packed/Computed` color + `Warp` on/off), `particles.vcl` (billboards a `PRIM_SPRITE`), `vu_common.i` (`LoadFrameConstants`, `CopyGifTagBlock`, `JudgeTriangleAdc`, `Open/CloseOutputWindow`, `XGKICK`), `vu_clip.i` (Sutherland-Hodgman 5 planos, ping-pong A/B). Registro `vu1.cpp:54-57`, subida back-to-back desde addr 0.

- **Batching + `XTOP`:** memoria `vu1.h:68-79` (consts 0-7, 2×474qwords XTOP BASE=8/OFFSET=474, scratch 956-1009, luces/lerp 1010-1021, warp 1022-1023); techos `kMaxVertsPerBatch=90`, `kMaxLerp=60`, `kMaxParticles=76` (`vu1.h:256-260,425,523`); batch = header + params + 7qw GIF tags + vértices + ventanas A/B 142qw (`textured_triangles.vcl:22-32,58-72`, espejo EE `vu1.h:263-297`); flujo `EmitChunkHead + AddUnpackData(REF,useTop) + MSCAL` (`render_system.cpp:962-970,158-161,121-125,1056-1104`); `XTOP flips on MSCAL: VIF unpacka chunk N+1 mientras VU1 transforma N; MSCAL stalla VIF, XGKICK stalla hasta drenar PATH1` (`render_system.cpp:12-18`). **SH-4:** `FTRV/XMTRX ≈ Clip/LerpTransform` (fusionar 3× como `textured_triangles.vcl:734-736`); TA acepta strips/trilist, chunks 30-60v (≈1-2 tiles) por `SQ→TA`; `Reserve` peor caso por adelantado (`render_system.cpp:1047-1054`, `render_system.h:308-317`); plantilla `TA header+ISP/TSP` 1×/draw + `prefetch + movca.l/SQ-store` por chunk; no reconstruir tags por chunk (`render_system.cpp:868-944` + `lq/sq` en `qwords.h`).
- **Frame chain:** 2 mitades `kHalfBytes=768KB` en WorldScratch (`cmd_buffer.h:9-54`); `Reserve` fast-path o `Kick()` + seguir en la otra mitad **sin esperar GS** (`cmd_buffer.cpp:277-328`); `Kick` = `FLUSH + DIRECT(GIFTAG+FINISH)` fence, `FlushCache(0)` entero (D-cache 8KB < cadena), `dma_channel_send_chain(VIF1)`, `*GS_CSR=2` (`423-500`); `WaitIdle` por poll CSR (`606-635`); `KickBuilt` tras mundo solapa GS↔EE (`render_system.cpp:738-749`, `59.9fps, GsWait 5.3→3.4ms`, `rules/performance.md:52-67`); `deferPresent` = 1 frame latencia (`EndFrame/BeginFrame`, `render_system.cpp:660-715,434-448`), doble `Ctx1/Ctx2`. Antes esperaba drain ~5ms (`rules/performance.md:37-61`). **SH-4:** 2× SQ-buffers no-cacheables (P4 `0xE0000000`) 256-768KB + `DMAC CHCR/TADR ≈ cmdbuf`; `Reserve/Commit` para gather (`cmd_buffer.h:104-218`); `FLUSH+XGKICK+FINISH → TA EOP + ISP/TSP flush + TA IST DMA IRQ`; flag `kickInFlight`, no leer regs DMA en caliente; latencia 1 frame = construir N+1 mientras Core rasteriza N (en PVR obligatorio por autosort por tile).
- **Guard-band clipping:** `kGuardBandNdcLimit=0.8, kGuardScale=1/0.8, kVuClipShrink=0.001, kVuClipDistScale=2048²` (`vu1.h:180-214`); juzgado `mul.xyz fJudge,vPos,fClipScale; clipw` debe ir en mismo bloque que `fcand` o el flag llega 4 ciclos tarde (`textured_triangles.vcl:738-746,761-763`, `vu_common.i:83-89`); clipper A=957/B=981 + spill (`vu_clip.i:36-59`), 5 pasadas near,x-,x+,y-,y+ sin far (nunca straddled en 606K tris, `textured_triangles.vcl:867-871`); salida `q=1/w, NDC→ftoi4(GSoffset+NDC·GSscale)`, RGBAQ empaquetado intacto (FMAC haría flush `0x800000FF→0`) (`textured_triangles.vcl:412-455`); `ADC=0x7FFF+flags`, `isw.w` en 3× XYZ2, fan con rejuzgado + `WholeTriangleReject` (`875-917`); ventana exige peor caso 18v=6tris (`693-720`). **PVR-TA:** recortar en CPU a guard-band ~4-5× half-screen evita splits caros; `kVuClipShrink` portable tal cual; signo como dato float, no FPSCR.
- **MD2 lerp en copro:** `3qw/v: cur,old,attrib`, `VIF STCYCL WL=2/CL=3 + WL=1/CL=3` entrelaza gratis (`render_system.cpp:1085-1101`); EE solo junta `posChunk {cur,old.w=shade*128}`, attribs in-place del hunk (`vu1.h:481-505`); `LerpTransform` (`textured_triangles.vcl:251-287`): `itof cur/old, stq×stScale, col=shadeLight*old.w clamp 255, lerp=cur*frontv+old*backv (frontv=scale*(1-backlerp))`, `w=1` de `vf00` nunca de `fLerp.w` (basura normal-index); enteros solo por `lq/itof0` nunca FMAC (parecen denormals); cull por `det(p0·e1×e2)` pre-clipper, mitad de tris caen (`765-806`). **SH-4:** `FV FMUL+FMUL+FADD` 4-wide, `FLOAT FPUL→FRn` por byte (expandir `DTRIVERTX` a int16 en carga), `STCYCL` → `SQ 32B` lineal + attribs in-place + `prefetch`.
- **Warp turbulento:** bloque `BatchWarp::On`, `params=(1/w,1/h,scroll)` (`vu1.h:366-416`, `render_system.cpp:930-936`), `clipScale.w=phaseTurns`, consts fold `(1024.5,0.5,0.125/2π)` + poly grado7 error 0.002 vs tabla 0.098 (`vu1.h:392-396`); fase en turns + bias 1024.5 (`ftoi0=floor+round`) + fold + Horner + cruzado `S+=sin(T),T+=sin(S)` + scroll + `*invSize` (`WarpTexels`, `textured_triangles.vcl:314-364`); **warpea esquinas antes de cortar** (`WarpCorners:491-527`), el clipper interpola valores finales; warpear el vértice cortado muestrea ripple sin vecinos (3.2 med / 8 máx en hoja 64u); todo turbulento por fan aunque no corte (`816-842`); rebasing por `trunc(uv0)` a `(-1,1)` tras warp (`477-485`) — el agua llega en texels grandes y el GS pierde precisión (fase depende de coord cruda, período `16π` no múltiplo de 64). **SH-4:** `FSCA` (~6 ciclos) sustituye poly7 pero mantener fase-en-turns + bias + fold triangular + warp-pre-clip + rebase (PVR UV 32-bit tampoco ama S/T grandes por tile).

---

## 4. I/O, audio, saves y miscelánea

### 4.1 `pakN.pkz` (copia el formato tal cual)

Zip estándar métodos 0/8, reutilizable con `unzip -t`; extra `Q2` (`id,size,version,log2Block,n,offsets`), bloque default 15 = 32KB, flush = empty stored block (compatible), límites `kMin/MaxLog2Block 12/24`, `RestartCount=(raw-1)>>log2` (`pkz_format.h:4-41,113-126`); lector: fichero entero infla directo al buffer del llamante, stream `fopencookie` con diccionario envolvente 32KB + seek 3 casos (adelante/drop o restart, atrás ≤32KB desde diccionario, resto restart), zips sin campo Q2 cargan sin restarts (`pkz_pack.cpp:1-17,340-341,396-437,557-620,678-708,877-880`); costes `kReadInputBytes/kStreamInputBytes 32KB`, `kDictBytes 32KB`, paso inflado capado a 2KB (32KB de golpe = ~4ms/frame en PCSX2), stream ≤72KB hasta `close`, buffers bajo demanda en primer read/seek, tablas pak0 80KB (93KB debug con CRC) + workspace 40KB, `MemTag::Pack` (`pkz_pack.cpp:49-60,533-555`, `README.md:877-880`); medición consolaUSB `40.4→29.9s (32KB clusters)`, `58.6→36.5s (8KB)`, 1.2s inflando, HDD ~15s ambos (`README.md:269-282,872-876`); `Pending work`: reordenar pack en orden de carga + delta de samples + reads 32KB cluster-aligned (`README.md:2226-2229`). **DC:** `pkz_format.h:8` header-only sin ps2sdk + `pakzip` (`tools/host/pakzip.cpp`) + adaptar `pkz_pack.cpp` de fileXio/SIF a `fs_iso9660/GD` + `miniz tinfl` (ya dependencia); mantener 32KB bloque/in-flight; medir con `IO_LOG` análogo a `debug/io_log.h` (`README.md:1006-1017`).

### 4.2 Granularidad de lectura

fileXio sirve en piezas de su buffer IOP (1 lectura dispositivo + 1 DMA EE por pieza): subir de 16KB stock a 64KB (`PS2_QUAKE_FILEXIO_BUFFER_KB`, `iop_boot.cpp:525-537`, `README.md:890-894`); límite `usbmass_bd` 64KB/comando, FatFs corta a fin de cluster → clusters ≥32KB (`README.md:411-421`); FS además: directorio hasheado (pak0 3307 ficheros), fichero entero en 1 read con handle abierto sin buffer, stream stdio ≤64KB (`README.md:846-848`, `pkz_pack.cpp:1007-1014`). **DC:** GD-DMA 32-64KB por read, ficheros contiguos en ISO ordenados por carga, evitar reads <16KB.

### 4.3 Audio

Mezcla = portable id (`snd_dma/mix/mem` intactos); backend solo 5 `SNDDMA_*` (`README.md:702-736`): `AudsrvDevice` (cola SPU2 vía IOP, cursor = enviado no posición real — truco waveOut, monótono, se recupera solo tras stall), `MixRing` 64KB, `sound_hold.h` (stalls silenciosos: save/loading plaque paran envío, música en espera), `s_khz 22050` (evita `snd_restart` en cinemáticas). `MusicStream` (2 buffers en vuelo del heap solo durante pista, hilo lector a prioridad = main, `ReadPending` evita poll teclado de 300ms si hay read en vuelo, `.adp` 0.14ms / WAV44.1 0.27ms por frame, reglas `cd_loopcount/looptrack`, `README.md:738-756,836-838`, `music_stream.h:20-28,88-98,173-225`); formato `Q2MU` header 2048B + chunks 2048B/canal intercalados L/R listos para voces HW, bloque 16B→28 samples shift+2-tap predict con historia (`spu_adpcm.h:31-169`, header-only, encoder `musenc` comparte decoder y reporta SNR exacto consola, `README.md:227`); `half_band.h` solo para pista 2× mixer (23 taps Kaiser β6.8, Q14, 67dB, `half_band.h:1-117`). **DC:** reutilizar `spu_adpcm.h/music_stream.h/half_band.h` cambiando backend a ADPCM Yamaha/AICA o re-encodeando; mantener `2×8-16KB` + hilo + `ReadPending` para seeks GD 150-300ms.

### 4.4 Saves

`save/current/` (server.sav/game.sav/*.sv2) como 1 blob raw-deflate por fichero, streams `fopencookie`, ratio 450→25-30KB (ceros), escritura `tdefl level 3`, chunks 1→16KB doublings, trim slack >512B, stdio 8KB, lectura `tinfl` + dict 32KB, CRC32, compresor 164KB solo durante escritura, `TryAlloc` → `SetError` no halt, `kMaxEntries 64/kMaxOpenStreams 4` (`save/working_set.cpp:1-17,37-48,114-147,257-325,414-419`, `working_set.h:44,62-63`); slot = header + tabla + blobs tal cual, CRC total, doble `_a/_b`, carga verifica antes de tocar juego (`slot_archive.cpp`, `README.md:916-919`); dispositivo MC slot 1 / usb / hdd / host (`memcard.cpp`, `drive.cpp`, `save_system.h`); notice + música fade bajo ella (`save_notice.h`, `README.md:930-944`); `config.cfg` con los saves por 2 hooks `Sys_SaveStore/LoadConfig` + ordenado + escritura solo si cambió (`save_api.cpp`, `README.md:946-967`); punteros-a-funciones como hash de nombre en tablas generadas `gen_save_tables.py` + fingerprint de layout + `SAVE_FORMAT_VERSION` (`README.md:969-974`). **DC/VMU 128KB:** idéntico con VMU como device; 1 archivo slot, nunca blobs sueltos.

### 4.5 Texturas / scrap / modelos

Scrap 2D: una textura ocupa toda página GS que toca (icono 24×24 = 8KB); 89 pics 51KB texels → 712KB VRAM; pack en `256x256 PSMT8 = 64KB`, `kMaxScraps 2` on-demand, `kMaxImage 64`, packer = `LM_AllocBlock` de `ref_gl`, HUD 15 binds→1, exentas de evicción fin-nivel (`scrap_atlas.h:7-122`, `README.md:633-637`). `image_load.h:26-42`: PCX/WAL quedan `Palette8` 1B/texel vía CLUT global, TGA→RGBA32, WAL devuelve fichero + niveles sin copia. `texture.h:68-82`: `Palette8/Alpha8/Light8` 1B, RGBA32 4B, RGB16 2B; `TakesIntensity(Wall/Skin/Sprite)` muestrean CLUT lit pre-brillada por `ps2_intensity`, TGA se escala en texels (`texture.cpp:86-112,496-550,595-602`); `GsPsm: P8/A8/L8=PSM_8`, `TBW` par, stride `+127&~127`, mipmaps WAL POT (`texture.h:199-253`, `texture.cpp:159-248,610-619`); lightmaps siempre Linear (`texture.h:231-235`). `model_load.h:57-66`: nunca staging fichero+copia (peor MD2 ~2MB); sprite en hunk tal cual disco, BSP lump-a-lump, MD2 keyframes in-place + solo scratch `glcmds ≤32KB`.

---

## 5. Matriz de portabilidad a Makroncast

```
Optimización                    →  GL PC | GL DC | PVR DC | Notas
─────────────────────────────────────────────────────────────────
pakN.pkz + restarts 32KB        →   ✅   |   ✅   |   ✅   | formato tal cual; adaptar I/O a GD
Lecturas 32-64KB + 1-read       →   ✅   |   ✅   |   ✅   | + IO_LOG
free-before-load                →   ✅   |   ✅   |   ✅   | eximir pics/*, builtin
Arena mundo + lump streaming    →   ✅   |   ✅   |   ✅   | scratch = doble buffer TA
Heap tags + TryAlloc + MapCycle →   ✅   |   ✅   |   ✅   | pico = transición
VRAM LRU+pin+defrag             →   ✅   |   ✅   |   ✅   | política; Footprint PVR propio
style epsilon 0.3               →   ✅   |   ✅   |   ✅   | sobre valor horneado
Modo vértice sin re-upload      →   ✅   |   ✅   |   ✅   | ya existe en PS2 (modo 2)
In-place rebuild dinámicas      →   ✅   |   ✅   |   ✅   | experimento vs atlas dinámico
Split intensidad/croma          →   ❌*  |   ❌*  |   ✅   | *GL ya multiplica; PVR sí
Floor 1 + gaps blancos + tono   →   ✅   |   ✅   |   ✅   | parche chico
SkylinePacker 256 + chains      →   ✅   |   ✅   |   ✅   | tú 128 PVR; evaluar 256
Dirty-rect upload               →   ✅   |   ✅   |   ✅   | tu PLAN 3.4, PS2 sube entero
Split store bytes=2/4           →   ✅   |   ✅   |   ✅   | tu PLAN 3.2 (Bruceleeto)
SH-4 fsrra / prefetch / FTRV    →   ❌   |   ✅   |   ✅   | guarded __sh__
Saturación jitlight             →   ✅   |   ✅   |   ✅   | ya la tienes; PS2 no
Scrap 256 + Palette8+intensity  →   ✅   |   ✅   |   ✅   | twiddled/VQ en PVR
Gamma en paleta + LightCurve    →   ✅   |   ✅   |   ✅   | contraste solo paleta
Music 2 buffers + hilo          →   ✅   |   ✅   |   ✅   | backend AICA
working_set + slot _a/_b        →   ✅   |   ✅   |   ✅   | device VMU
Frame double-buffer + KickBuilt →   ✅   |   ✅   |   ✅*  | *TA lists; 1-frame latencia
Batch 90v + guard-band + warp   →   ❌   |   ✅   |   ✅   | SH-4/TA
MD2 lerp + cull en copro        →   ❌   |   ✅   |   ✅   | FV 4-wide
-Os frío                        →   ✅   |   ✅   |   ✅   | gratis
```

---

## 6. Orden de portado sugerido (DC 16MB)

1. `free-before-load` + arena/streaming + heap tags (mide con MapCycle/load-peak; objetivo: headroom transición >1MB).
2. `pkz` + reads 32-64KB + IO_LOG (mide GD: antes/después por mapa).
3. Epsilon estilos + auditar re-cacheo vértices + evaluar in-place vs atlas dinámico + dirty-rect.
4. Fixes lightmap (floor/gaps/tono) + scrap/paleta + `-Os` frío.
5. Audio streaming + saves comprimidos.
6. SH-4 (split store, fsrra, prefetch, FTRV/FSCA, chunks TA, warp pre-clip).

## 7. Referencias cruzadas

- PS2 README arquitectura: `quake2-ps2/README.md:529-1248` (renderer 566-701, sonido 702-756, FS 841-880, memoria 882-904, debug 978-1171).
- Reglas: `quake2-ps2/.claude/rules/memory-budget.md`, `gs-renderer.md`, `vu-microprograms.md`, `performance.md`, `ps2-platform.md`, `engine-c.md`, `save-games.md`, `audio.md`.
- Makroncast estado actual: `makroncast/IA/PLAN-lightmap-optimization.md`, `makroncast/src/backends/video/refresh/r_light.c:484-801`, `makroncast/src/backends/video/refresh/r_lmdyn.c`, `makroncast/src/backends/video/pvr/pvr_lightmap.c:1-60`.

---

## 8. Seguimiento Makroncast — punto por punto (2026-10-27, estado verificado en árbol)

1. **pkz + restarts 32KB — NO LO TIENE, mayor win.** FS lee del GDI/ISO tal cual; GD-ROM (~1.2MB/s, seeks 150-300ms) duele igual que el USB 1.1 de PS2. Copiable literal: `pkz_format.h` entero (header-only, sin ps2sdk), `pakzip` como tool host, adaptar solo el I/O de `pkz_pack.cpp` al FS propio. Mantener bloque 32KB, dict 32KB, workspace 40KB, stream ≤72KB. Único punto que baja tiempos de carga a la mitad.
2. **free-before-load — NO LO TIENE.** `CL_PrepRefresh` (`src/client/cl_view.c:259`) es el clásico: `R_BeginRegistration` → registrar todo → `R_EndRegistration`, sin pase touch ni `FreeUnregistered`. Mapa viejo + nuevo coexisten en el pico de transición (PS2 midió 30.3→28.9MB solo con esto). En 16MB es el mayor riesgo de OOM. Requiere tocar `R_RegisterModel`/`FindImage` + `R_EndRegistration`; esfuerzo medio, riesgo medio.
3. **style epsilon — NO LO TIENE.** `r_lmdyn.c` es solo política de colocación (`R_LMDynBegin/Place`); la decisión de *si* reconstruir está en cada renderer sin banda de tolerancia. Parche chico: `cachedLight[]` por superficie, comparar contra valor horneado ±0.3. Ahorra rebuilds + `pvr_txr_load_ex` a 10Hz con flicker.
4. **Heap tags + smoke — A MEDIAS.** Islas + `mem_stats`/`mem_peaks`/`Mem_Analyze` cubren el "dónde". Falta el smoke de transiciones: comando debug `mapcycle` que cargue mapas en orden y reporte usado por isla + pico de transición + mínimo bloque libre (réplica de `ps2_testmaps`). Esfuerzo bajo, valor alto para el punto 2. Script offline `cook/mapbudget.py` como ranking previo (ver §9).
5. **Fixes lightmap — 1 de 3 HECHO.** Gaps a blanco ✓ (commits de hoy), reescala con tono ✓ (ya existía). Pendiente: floor a 1 si algún path muestrea luxel 0 con alpha-test; Pack 565 redondeado solo si `pal_quant5` pierde el blanco puro (verificar con `r_lightmap 1`).
6. **Scrap + paletizado — POR AUDITAR.** No revisado `pvr_image.c`. Si difusas suben RGB565/RGBA, pasar a 8bpp paletizado + CLUT pre-brillada (`intensity`) es ×4 en VRAM de texturas.
7. **Audio/saves — POR AUDITAR.** Patrón portable: buffers solo durante la pista + hilo lector + no retener entre niveles; saves 1 blob + doble fichero + CRC. Si el save escribe N ficheros sueltos a VMU, cambio gordo de robustez (corte a mitad = slot corrupto; con `_a/_b` nunca). Datos AICA medidos del árbol: `SFXSTREAM_MAX_SAMPLES 65534` (límite por buffer, `sfx_stream.c:38`), arena stream **256KB**/12 slots en hunk (`sfx_stream.c:41-44`, bajada de 512KB con dato de `mapbudget.py`: peor set 229KB/4 en mine1, cota superior con roster completo), anillo por voz 8KB PCM16 (`sfx_stream.c:49`). Commits: medida en `mapbudget.py`, recorte `25e1138`.
8. **SH-4 — 2 de 4 HECHOS.** Split store ✓ y `shz_invf` ✓ ya en `r_light.c`. Faltan: prefetch en `R_AddDynamicLights` y warp pre-clip (verificar `r_warp.c`/`pvr_warp.c`).

Orden acordado: 4 (medir: `mapbudget.py` → `mapcycle` in-engine) → 2 (OOM) → 1 (cargas) → 3+5+8 (frames) → 6+7 (auditar).

### 8.1 MD2/MCMD en PVR — medición y decisiones (base1, peor ángulo)

Timers añadidos: `R_AliasShade` (loop shade separado de emit), `R_AliasVerts` (contador, acumulativo), `R_AliasXform` (transform único). Commits `088f8d6`, `81540ea`, `007e2b6`.
Medido: lerp 0.6ms, shade 0.5ms, xform 0.34ms, emit ~5.5ms (submit/SQ-bound: ni hoist ni FSRRA+Newton lo movieron), decode MCMD 3→19ms fluctuante (6 misses/frame, pool 8 slots). Conclusión: fusión lerp descartada (0.6ms no paga riesgo); transform hoistado (gratis, ~0.3ms); `invf`+Newton dejado (inocuo, stalls FDIV teóricos); presupuesto de decodes pendiente y descartado por ahora a petición (congelar 1 frame no compensa sin medir tirón real).
Decisión gaps: atlas a blanco, commits `3d723ed`, verificado sin diferencia visual (se deja).
