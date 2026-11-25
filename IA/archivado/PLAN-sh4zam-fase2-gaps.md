# PLAN: SH4ZAM fase 2 — cerrar gaps (FSRRA / FIPR / FSCA / memcpy / XMTRX)

**Status**: Planning only — **DO NOT IMPLEMENT**
**Target**: Dreamcast SH-4 (`PLATFORM_DC`), sin cambiar PC salvo guards
**Base**: `reference/sh4zam` (v0.7+, `-lsh4zam`) vs uso real Makroncast
**Fecha**: 2026-10-31

> No copiar código SH4ZAM al repo (`IA/archivado/plan-sh4zam.md`, `reference/sh4zam/AGENTS.md`). Solo usar como librería.

---

## 1. Resumen

Lo gordo ya está bien usado y no se toca:

| En uso | Dónde |
|---|---|
| `XMTRX load/apply/store 3x4`, `transform_point3/vec4`, `init_rotation_xyz` | `src/backends/cpu/cpu_dc.c:61-159,247-318` |
| `FSCA x3` (`shz_sincosf_deg`) en `CPU_AngleVectors` | `src/backends/cpu/cpu_dc.c:214-216` |
| `sqrtf/fabsf -> shz_` | `src/backends/cpu/arch_sh4.h:36-40` |
| `shz_invf + Newton` en fast-path `1/w` | `src/backends/video/pvr/pvr_alias.c:153-154`, `pvr_clip.c:91` |
| `SQ >=64B` (`CPU_Memcpy32 -> Mem_CopySQ`) | `src/backends/cpu/cpu_dc.c:42-48` |

Gaps con margen real (ordenados por impacto/coste):

1. `VectorNormalize/Length` con `sqrt(double)` + `FDIV` — cientos de llamadas/frame.
2. Divisiones `/len /dist /speed` en game/sonido sin `shz_divf/invf`.
3. `cosf/sinf` libm residuales + `M_PI` double en paths con FTRV (riesgo `PR=1`).
4. `shz_memcpy*` especializado + `SHZ_PREFETCH` sin usar (0 usos en `src/`).
5. `FIPR` (`dot6f/dot8f/mag_sqr`) sin usar; `_DotProduct` escalar.
6. `XMTRX` recargado por superficie en vez de por entidad/frame.

---

## 2. P1 — `VectorNormalize/Length` → FSRRA (alto impacto, bajo riesgo) ✅ HECHO 2026-10-31

**Problema**: `src/common/shared/shared.c:416-434`:

```c
length = (float)sqrt(length);   // sqrt double -> PR=1, lento
ilength = 1 / length;           // FDIV ~30 ciclos
```

`VectorLength:498-504` igual. Llamadas: `g_weapon.c:158,311,459`, `g_combat.c:276`, `cl_effects.c:1071+` (~20 callsites), `pmove.c:571,609,982`, `pvr_alias.c:746`, `pvr_flare.c:170,236`.

**Implementación** (solo DC, PC intacto):

```c
// shared.c — rama __sh__ en VectorNormalize/Length
#ifdef __sh__
#include <sh4zam/shz_vector.h>  // ya visible vía arch_sh4.h en DC
// length = shz_sqrtf_fsrra(x*x+y*y+z*z); ilength = shz_inv_sqrtf(...)
// o shz_vec3_normalize(shz_vec3_deref(v)) + store
#else
// path actual
#endif
```

Variantes `shz_vec3_normalize_or/safe` para el caso `len==0` (hoy `if (length)`).
Respetar semántica: retorna `length` original, no normalizada.

**Riesgo**: Bajo — SH4ZAM tiene software backend, paridad PC verificable con `gcc -fsyntax-only`.

**Hecho 2026-10-31**: rama `__sh__` en `VectorNormalize`/`VectorLength` con `shz_inv_sqrtf(len2)` + 1 paso Newton (`il*(3-a*il²)*0.5`, patrón `pvr_alias`) + `length=len2*il`. Verificado: `gcc -fsyntax-only` PC ok, `sh-elf-gcc -fsyntax-only` DC ok (toolchain KOS + kos-ports), `./mkdc lint` verde. Notas: FSRRA puro NO lleva Newton en sh4zam (por eso el paso explícito); `VectorLength` en DC ya iba por `sqrtf→shz_sqrtf` (crudo), ahora queda refinado; subnormales con `FPSCR_DN=1` devuelven 0 (igual que el HW real haría).

---

## 3. P1b — Divisiones calientes → `shz_divf/invf`

**Problema**:

| Sitio | Código |
|---|---|
| `pvr_alias.c:156` | ✅ split correcto (`__sh__` invf+Newton / PC FDIV), verificado 2026-10-31, sin cambio |
| `pvr_clip.c:91` | ✅ ya tiene Newton (`inv*(2-w*inv)`, verificado 2026-10-31, sin cambio) |
| `cpu_dc.c:333` | DESCARTADO 2026-10-31: `1.0f/d.x` en `CPU_ProjectPointOnPlane`, un solo caller tibio (`PerpendicularVector`) — no hot, se deja FDIV |
| `aica_dc.c:336`, `sfx_stream.c:481` | `Dot/len` por voz/frame |
| `g_func.c:393,434`, `g_weapon.c:63,94` | `/distance /speed` en física |

**Regla**: `w>0` o `d>0` garantizado → `shz_invf_fsrra` + Newton donde importe (proyección, normalización visible); FSRRA puro en IA/sonido.

---

## 4. P2 — `FSCA` residual + doubles con FTRV ✅ HECHO 2026-10-31

**Problema**:

* `cpu_dc.c:273-274`: `cosf/sinf(degrees*DC_DEG2RAD)` — 2 libm donde basta 1 `shz_sincosf(DC_DEG2RAD*degrees)`.
* `view.c:1356`: `fabs(sin(bobtime*M_PI))` — `sin`+`M_PI` double en path render → riesgo scheduler `FTRV con PR=1` (`cpu_dc.c:12-16`, `pvr_backend.c:136-148`).
* `cpu_pc.c:288-290`: `(float)cos/sin(DEG2RAD())` — solo PC, no tocar.

**Implementación**: `shz_sincosf` / `shz_sinf_deg`, `SHZ_F_PI` en vez de `M_PI`, sufijos `f` en constantes (`40.0f`, no `40.0`). Verificar con `grep -rn "M_PI\|[^f]sin(\|[^f]cos(" src/backends/video/pvr/`.

**Hecho 2026-10-31**: `cpu_dc.c:273` (`cosf/sinf` → 1× `shz_sincosf`, mismo patrón que `CPU_AngleVectors`); `view.c:1356` (`fabs(sin(bobtime*M_PI))` double → rama `__sh__` con `shz_fabsf(shz_sinf(SHZ_F_PI*float))`, PC intacto). Verificado: `gcc -fsyntax-only` PC ok, `sh-elf-gcc -fsyntax-only` DC ok (solo warning preexistente de `pvr_header.h:248`), `./mkdc lint` verde. **Confirmado en HW por el usuario: reparó la velocidad de cámara acelerada (bug solo-DC del bob) — era corrupción de valor por math double en path FPU, no solo coste.**

---

## 5. P2b — `memcpy` especializado + prefetch (streaming) ✅ HECHO 2026-10-31 (parcial, resto auditado)

**Problema**: 0 usos de `SHZ_PREFETCH`, `shz_memcpy*`, `shz_dot*` en `src/` (grep 2026-10-31). `CPU_Memcpy32` es genérico; MCBSP hace `seek+read` por sección con scratch reutilizado, MCMD decodifica a pool LRU 8 slots (`mcmd2.h`) — ambos streaming, sin prefetch.

API disponible (`reference/sh4zam/include/sh4zam/shz_mem.h:77-360`):

* `shz_memcpy` — dispatch por alineación (reemplazo `memcpy` genérico).
* `shz_memcpy32_1 / memcpy64 / memcpy128` — copias fijas (`dlight_t`, `entity_t`, scratch MCBSP).
* `shz_memcpy32` (caché) vs `shz_sq_memcpy32` (externa, TA/VRAM) — no confundir (`shz_mem.h:187-212`).
* `shz_dcache_alloc_line` (`MOVCA.L`), `SHZ_PREFETCH`.

**Implementación**:

```c
// r_light.c:R_AddDynamicLights inner luxel loop (cf. PLAN-lightmap §3.6)
CPU_Prefetch(pfBL + 3 * smax);  // o SHZ_PREFETCH
// pvr_surf.c:938-978 texturechain walk: prefetch s->polys / next img
// models.c:931 CPU_Memcpy32 ya SQ — extender a shz_memcpy128 en blobs >=128B
```

**Riesgo**: Bajo (hint). `shz_sq_*` solo a VRAM/TA; a RAM cacheada usar `shz_memcpy32` o es más lento.

**Hecho 2026-10-31**: prefetch en el walk de `texturechain` (`pvr_surf.c:R_DrawPVRChains`: next-link + `s->polys`). Auditado y DEJADO FUERA con motivo: luxels ya tienen `CPU_Prefetch` (`r_light.c:186,295,313,591`); `models.c:931` es load-time con SQ; `shz_memcpy` dispatch no tiene bulk caliente desalineado que lo pida (verificado, sin cambio).

**Hecho 2026-10-31 (follow-up lightmaps)**: A+B implementados en `pvr_lightmap.c`: scratch de pack persistente (`pvr_lm_dyn_packed`, 32KB `TAG_RENDERER`, adiós al `Z_TagMalloc`+free por frame) + pack solo de filas sucias (`pvr_lm_dyn_tmin/tmax` del placement, el emit diferido solo muestrea lo colocado). El upload sigue completo (KOS `pvr_txr_load_ex` no tiene sub-rect, verificado en `pvr_txr.h:125-143`). Sintaxis DC ok, lint verde. A testear en mapa con flicker (comparar `cl_showfps` con luz parpadeante a la vista).

---

## 6. P3 — `FIPR` (`dot6f/dot8f/mag_sqr`) ✅ HECHO 2026-10-31 (parcial, resto auditado)

**Problema**: `_DotProduct:452-456` escalar, `VectorLengthSquared:491-494` escalar, culling/física con `x*x+y*y+z*z` manual (`pvr_surf.c:105,109`, `r_world.c`).

**Implementación**: `shz_dot6f/dot8f`, `shz_mag_sqr3f/4f` (`shz_scalar.h:311-324`) en:

* `R_MarkSurfaceLights` / `R_AddDynamicLights` (dist2 calientes).
* `VectorLengthSquared` → `shz_mag_sqr3f`.
* `shz_vec3_dot2/dot3` batch (commit `7072aee` upstream) donde haya N dots seguidos.

**Hecho 2026-10-31**: `VectorLengthSquared` → `shz_mag_sqr3f` en rama `__sh__` (cubre el cull caliente `sv_entities.c:543`). Hallazgo: `DotProduct` YA iba por FIPR (`shz_vec3_dot` = `shz_dot6f`, verificado en `shz_vector.inl.h:366`), así que el grueso estaba hecho. `g_trigger.c:152` (`_DotProduct` en chequeo de signo) se deja escalar a propósito: FIPR podría voltear el signo en grazing, riesgo > beneficio. Sintaxis PC+DC ok, lint verde.

**Re-sweep 2026-10-31 (red ancha: todas las `/` en paths de emisión, no solo `1.0f/`)**: `pvr_surf.c` vertex-rescale `racc*255/m` eran 3 divisiones ENTERAS (peor que FDIV: la SH-4 no divide enteros por HW, cada una era llamada a librería) → hoist a `rscale=255.0f/m` + 3 mults (±1 LSB invisible en color). Re-evaluados y descartados en 2ª pasada: convexidad `pvr_surf.c:303` (ya FSRRA vía macro + tocarla arriesga el emitter); flares `c/255*i*255` (conteo ridículo); `pvr_draw.c` UVs (load-time); `models.c:931` (load-time + SQ); `cpu_dc:333` (un caller tibio). `PVR_TransformVertex` confirmado código muerto (candidato a eliminar, sin ganancia).

---

## 7. P4 — `XMTRX` batch (auditar, no reescribir a ciegas) ✅ HECHO 2026-10-31 (auditoría + 2 fixes)

**Auditoría (verificado en código, no en teoría)**:

| Sospecha | Resultado |
|---|---|
| `load_rows_3x4` por superficie | FALSA ALARMA: `pvr_rmath.c` carga 1× por entidad (`PVR_SetupEntityMatrices:67`, `PVR_SetupBrushMatrices`, arma) o 1× por frame (world/gun base); el fast path de superficies solo transforma. Batching correcto, sin cambios. |
| Trasposición escalar previa a `load_apply_store_3x4` (`cpu_dc.c:69-79`) | CORRECTO ASÍ: las matrices Quake son `float[3][4]` (12 floats); la variante `unaligned_4x4` leería 16 (over-read). 24 asignaciones vs 1 FTRV en batch: ruido. Sin cambios. |
| `vec4_init+transform_vec4` por vértice | Aceptable: 1 FTRV por vértice igual que `transform_point3`; el alias encima hoistea por vértice único (`pvr_alias.c:34`). Sin cambios. |
| `R_SetupFrame` escalar | YA SH4ZAM: `PVR_SetupGLMatrices/GunMatrices` (`pvr_rmath.c:100-169`) usan `init_identity/apply_screen/apply_perspective/rotate_*/translate/store_4x4`. Sin cambios. |
| `PVR_TransformVertex` (`pvr_rmath.c:177`, FDIV por vértice) | CÓDIGO MUERTO: sin llamadas (solo decl en `pvr_local.h:286`). No se toca en esta fase; candidato a eliminar. |
| `EMITV` fast path (`pvr_surf.c:346`) con FDIV crudo | **FIX**: era el único `1/w` caliente sin rama SH4. Nuevo helper `PVR_EMITV_INVW` (`pvr_local.h`, FSRRA+Newton / FDIV) y `EMITV` lo usa. |
| `pvr_warp.c:157-158` `s2*(1/w)` por vértice | **FIX**: `w/h` son constantes por superficie → hoist a `iw/ih` (2 FDIV por superficie en vez de 2 por vértice). Exacto, sin aproximación. |

Verificado: `sh-elf-gcc -fsyntax-only` DC ok, `gcc` PC ok, `./mkdc lint` verde.

---

## 8. Tipos de datos — 12B vs 6B (gate obligatorio, todas las fases)

**El bug que ya mordió**: `arch_sh4.h:32,43-47` redefine `DotProduct/VectorCopy/Subtract/Add/Clear/Negate` como ops de `struct shz_vec3_t` de 12B (`*(shz_vec3_t*)(c) = ...`). En PC las macros son elemento-a-elemento y aceptan `short[3]`/`int[3]`; en DC `short[3]` = 6B → sobre-lee/sobrescribe 6B (`prediction miss: -16716743`), `int[3]` coincide en tamaño pero reinterpreta bits int como float. Familia del mismo bug: `long` 32-bit en SH-4 (ILP32) vs 64-bit en PC (LP64).

Precedentes ya saneados (no reabrir): `cl_input.c:475-480` (`cmd->angles`), `pmove.c:1175-1211` (`pm->s.origin`), `cl_prediction.c:48-53`. Patrón correcto: ops explícitas elemento-a-elemento + comentario `NOTE`.

**Reglas para todo §2-§7 y Anexo R** (ninguna fase se da por hecha sin esto):

1. `shz_vec3_*` / macros vectoriales SOLO con `float[3]` (`vec3_t`). Nunca `short*` (`pmove.origin/velocity`, `cmd->angles`, `predicted_origins`), `int*`, ni `long`. `./mkdc lint` (`stuff/tools/python/lint/vectypes.py`) falla en verde/rojo — correr **antes y después** de cada fase.
2. `shz_vec4_t` exige 16B: seguir patrón `pvr_alias.c:68-72` (over-alloc +16 + `ALIGN_UP`). `shz_mat*` 8B. `shz_memcpy32`: `dest 32B / src 8B / size%32`; `memset8`: 8B/8B; `sq_*`: solo memoria externa (ver §5/R3).
3. `double` prohibido en paths con FTRV/FIPR (`M_PI`, `40.0`, `cos/sin`, `GLdouble`): fuerza `PR=1` y el scheduler puede meter el FPU-op en la ventana (`cpu_dc.c:12-16`, `pvr_backend.c:136-148`). Solo `float` + `shz_*` + `SHZ_F_PI`, sufijos `f`.
4. Desalineados a propósito: seguir patrón ramcast `core.c:192-204,218-231` (`Mem_Set32/16` con rama byte-stream si `addr&3/&1`) y `MSG_*` byte-a-byte (`movemsg.c:1027-1091`). Nunca `*(uint32_t*)` sobre buffer de red/directorio salvo alineación probada (`collision.c:1938` solo vale por `MCB1_HEADER 32 + DIR 12`).
5. `ramcast` replica el contrato: `Mem_CopySQ:core.c:304` valida `&31` antes de `shz_memcpy32`; si R1 relaja a `src&7`, el assert sh4zam (`assert` en debug) es la red de seguridad — compilar una vez sin `-DNDEBUG` en HW antes de dar por buena la fase.

**Puerta**: cada fase P1-P4 y R1-R3 incluye `lint` + `grep -rn "short\[3\]\|int\[3\]\|long " <tocado>` + `test_sq_unaligned` donde aplique. Si `lint` falla, la fase no existe. `lint` hoy es manual (`./mkdc lint` → `vector-types: OK`, verificado 2026-10-31) — no corre en `make`/`mkdc dc`; proponer gate en CI/build antes de cerrar fase 1.

**Conversión short→float para usar lowlevel: ¿compensa?** No en general, sí en frontera. Un `DotProduct` aislado son 3 mul + 2 add escalares (~10 ciclos encauzados); convertir `short[3]`→`float[3]` (3x int→float + escala `SHORT2ANGLE`) + setup FIPR (`shz_vec3_dot`) cuesta lo mismo o más. Casos:
- NO convertir: `delta` predicción (`cl_prediction.c:51-53`, int/short, un dot + `abs`), `PM_SnapPosition` (`pmove.c:1179`), `cmd->angles` (`cl_input.c:478-480`). Escalar elemento-a-elemento ya es óptimo.
- SÍ convertir (una vez, reutilizar N veces): `SHORT2ANGLE(ucmd->angles)` → `float[3]` (`client.c:2143-2144`) y luego `CPU_AngleVectors` (FSCA x3) — eso ya se hace. Igual `origin short → float` en frontera render/física si el vector alimenta N dots/transforms (batch `dot2/dot3`, `transform_point3`).
- Regla: si el dato short se usa 1 vez → escalar; si alimenta ≥3 ops float o un batch XMTRX/FIPR → convertir una vez a `float tmp[3]` alineado y operar en float desde ahí.

---

## 9. Orden de implementación (Makroncast)

| Fase | Items | Motivo |
|---|---|---|
| 1 | §2 + §3 (`Normalize/Length`, `1/w` Newton unificado) | ✅ hecho 2026-10-31 (solo §2 cambió; §3 ya estaba) |
| 2 | §4 (FSCA residual, eliminar doubles) | ✅ hecho 2026-10-31 |
| 3 | §5 (memcpy fijo + prefetch luxels/texturechain) | ✅ hecho 2026-10-31 (prefetch chains; resto auditado/innecesario) |
| 4 | §6 (FIPR) | ✅ hecho 2026-10-31 (mag_sqr; dots ya eran FIPR vía macro) |
| 5 | §7 (XMTRX audit) | ✅ hecho 2026-10-31 (auditoría + 2 fixes: EMITV invw, warp hoist) |
| — | §8 (tipos 12B/6B) | Transversal: puerta de TODAS las fases |

---

## 10. Anexo R — Mejoras ramcast (librería, repo `../ramcast/`)

**Estado**: ramcast DC ya compila con SH4ZAM (`config.mk:17` `USE_SH4ZAM:=yes` → `-DWITH_SH4ZAM` en `Makefile:119-123,141`; objeto `shz_mem_sh4.o` embebido en `libramcast_dc.a` en `Makefile:155-167`). Mismo `kos-ports/sh4zam` que Makroncast; el linker resuelve duplicados (`-lramcast_dc -lsh4zam`, `-Wl,--allow-multiple-definition` en `makroncast/Makefile:57,122`). Uso actual limitado a 3 sitios:

| En uso | Dónde |
|---|---|
| `Mem_Set(0)` → `shz_memset8` (8B aligned, size%8) | `include/ramcast/internal/cache.h:52-56` |
| `Mem_Move` → `shz_memmove` | `src/core.c:174-175` |
| `dc_mem_copy_sq` → `shz_memcpy32` | `src/platform/dreamcast/sq.c:58-59` |

Gaps (solo DC, guards `WITH_SH4ZAM && __DREAMCAST__` ya existentes):

### R1. `Mem_CopySQ` demasiado estricto → cae a `memcpy`
**Problema**: `src/core.c:304-306` exige `size&31==0 && dest&31==0 && src&31==0`. sh4zam `shz_memcpy32` solo pide `dest 32B, src 8B, size%32` (`shz_mem.h:176-181`). Copias con `src 8B pero no 32B` (típico scratch MCBSP, blobs MCMD) pierden SQ.
**Cambio**: relajar check `src` a 8B (`(uintptr_t)src & 7`), mantener `dest&31/size&31`. Fallback a `shz_memcpy` genérico (dispatch por alineación) en vez de `memcpy` cuando `WITH_SH4ZAM`.
**Riesgo**: Bajo — mismo contrato sh4zam, asserts solo en debug (`-DNDEBUG` release).

### R2. `ramcast_mem_copy_fast` plano
**Problema**: `cache.h:65-67` es `memcpy` siempre. Es el fast-path de `Mem_Copy` (islas, hunk, texturas).
**Cambio**: con `WITH_SH4ZAM`, `if (size>=32 && alineado) shz_memcpy(...)` (dispatch `memcpy2/4/8/32/64/128` en `shz_mem.h:77-259`) o directo `shz_memcpy32_1/64/128` para tamaños fijos conocidos (`dlight_t`, headers 32B). PC intacto.
**Riesgo**: Bajo — `shz_memcpy` documentado como drop-in sin requisitos de alineación.

### R3. `dc_mem_zero_sq` / `dc_mem_set32_sq` manuales
**Problema**: `sq.c:6-55,91-153` reimplementan head/body/tail + `QACR` + `ram_sq_flush_real` + `ram_cache_inval`. sh4zam ya cubre `memset8` y `sq_memcpy32` probados en HW.
**Cambio**: evaluar sustituir cuerpo por `shz_memset8` (zero) y `shz_sq_memcpy32` (set/copy a externa) donde aplique; mantener `QACR_AREA_RAM` + `inval` wrappers propios. No tocar `core.S:ram_sq_flush_real` (ABI sensible).
**Riesgo**: Medio — medir `test_sq_bench`/`test_sq_stress` (`tests/dreamcast/`) antes/después; cualquier regresión revierte a loop manual.

### R4. Path frágil del objeto ASM
**Problema**: `SH4ZAM_ASM_SRC := $(KOS_PORTS)/sh4zam/dist/sh4zam-/source/sh4/shz_mem_sh4.s` (`Makefile:155`) — layout `dist/` cambia entre versiones kos-ports; si rompe, `make dc` falla aunque el flag siga activo.
**Cambio**: resolver vía `$(KOS_PORTS)/sh4zam` con `find`/`wildcard` + `$(warning)` si no aparece, o documentar pin de versión en `config.mk.example`. Hacer `make config` imprimir `SH4ZAM_ASM_SRC` existente/no.
**Riesgo**: Nulo en runtime.

### R5. Deriva de versión embebida
**Problema**: `libramcast_dc.a` embebe el `.s` en el momento del build; si kos-ports actualiza sh4zam y solo se relinka Makroncast, se mezclan headers nuevos + asm viejo.
**Cambio (proceso, no código)**: tras update kos-ports → `make dc install_dreamcast` en ramcast + rebuild Makroncast. Añadir nota a `TODO.md`/release checklist. Opcional: `strings`/sello de versión en `make config`.
**Riesgo**: Nulo.

### Orden (ramcast) y verificación
| Fase | Items | Puerta |
|---|---|---|
| R1 | R1 + R2 (checks + `shz_memcpy` dispatch) | `test_sq_unaligned`, `test_buffers`, `test_bench` PC + `test_sq_bench` DC |
| R2 | R3 (zero/set32) | `test_sq_stress`, `test_hw_smoke` DC, serial |
| R3 | R4 + R5 (build/proceso) | `make config`, `make dc` en contenedor KOS limpio |

---

## 11. Anexo M — Desfragmentación por isla + ModelPool 1MB + VRAM/SRAM

**Caso de uso**: isla dedicada 1MB solo modelos (precache), desfragmentar solo entre cargas de mapa; estudiar VRAM y SRAM (futuro) con el mismo patrón.

**Estado actual (verificado)**:

| Zona | Allocator | ¿Fragmenta? | Free entre mapas |
|---|---|---|---|
| RAM `StaticPool` 512KB / `HunkPool` resto / `ManagedHeap` 2.5MB | `ram_main.c:95-199` islas lineales (`Mem_IslandAlloc` bump `island.c:92-93`) | No (lineal). Solo `ManagedHeap` free-list sí | `Mem_ClearIsland` (`used=0`, `epoch++`, `island.c:131-132`) = reset O(1) |
| Modelos (MCMD hunk-residente + LRU 8) | `Hunk_Free` en `Mod_Free` (`r_model.c:75-81`), seq en `R_RegisterModel:660`, barrido en `R_EndRegistration:678-696` | No (hunk lineal) | `R_BeginRegistration:617` bump seq → `Mod_Free` mundo si cambia → `EndRegistration` barre no tocados |
| `ManagedHeap` general | `Mem_EraseTag` batch (`core.c:263-302`) | Sí, mitigado con batch | `Z_FreeTags(TAG_RENDER_TEMP:629)`, `GAME_FreeTags(LEVEL/GAME)` |
| VRAM texturas | `pvr_alloc.c:47-82` wrapper `pvr_mem_malloc/free`, round 32B, tabla 4096 | KOS coalesce en free | `Mod_BeginRegistrationImplementation` (`pvr_main.c:154-162`) libera VRAM **PRIMERO** (evita pico old+new; `power2` ~95% heap). "Bulk free IS the defrag" (`pvr_main.c:151-153`) |
| Sonido/SPU-RAM AICA 2MB (8MB devkit) | KOS `snd_mem_malloc/free` best-fit + coalesce (`snd_mem.c:138-257`) vía `snd_sfxmgr.c:263,486`, `snd_stream.c:408`; `snd_mem_available:259` (gauge `aica_dc.c:794`) | KOS coalesce en free | bulk free sonidos entre mapas |

### M1. ModelPool 1MB (propuesta, en llano)

**Lo que queremos**: un cajón de 1MB solo para modelos, separado del cajón grande (hunk) donde va el mapa. Entre mapa y mapa se vacía el cajón de un golpe (`ClearIsland` = poner el contador a cero, `island.c:131-132`). No se libera modelo a modelo porque el cajón lineal no sabe reutilizar huecos: solo sabe vaciarse entero.

**Si no cabe, rebosa al hunk**: `Mem_SetFallback(ModelPool, hunk)` (`island.c:99`). Los ~10.6MB de `power2`+modelos incluyen modelos; sacarlos ahorra ~1MB de presión en el hunk (no de lectura de disco: el `.mcmd2` se lee igual).

**Antes de crearlo, medir**: `Mod_GetModelMemory` (`r_model.c:702`) en 3 mapas + `modellist`. Ojo: el hunk va justo (`power2` necesita ~10.6MB de 16MB) — robar 1MB sin medir puede romperlo. Vigilar `RAM_Hunk_Free`.

**Cuánto pesa cada cosa (censo medido 2026-10-31: se leyó la lista de bichos y objetos dentro de cada mapa y se cruzó con el tamaño de sus ficheros)**:
- Todos los modelos juntos: 12.06MB. No caben ni de broma; hay que elegir.
- Los 16 bichos más vistos en toda la campaña, juntos: 2.87MB. No caben en 1MB.
- Lo que usa UN mapa típico (mediana de 39 mapas): 0.94MB en bichos. El peor (`fact1`, 10 bichos): 1.83MB.
- Los 4 bichos más vistos (`gunner` 27 mapas, `soldier` 20+20+17, `flyer` 20, `berserk` 19), juntos: ~0.9MB. SÍ caben en 1MB.
- Objetos (botiquines, munición): todos juntos 0.9MB, pero cada mapa usa un puñado y cada uno pesa 10-30KB (calderilla).

**Veredicto 1MB (corregido con tus 3 dudas)**:
- Sin duplicados: el censo cuenta cada bicho UNA vez por mapa (aunque salga 50 veces, el motor lo carga una vez — sello `registration_sequence`, `R_RegisterModel:660`), y el peso suma carpetas únicas. Los 150 de `bunk1` son apariciones, no ficheros.
- Lo que MÁS se ve no son los bichos: son tus manos (`v_*`, 12 armas en 1ª persona = 408KB, siempre en pantalla) + armas del suelo (`g_*` = 67KB) + objetos del mapa (~230KB). Base fija campaña ≈ 700KB antes de contar bichos. Los `players/*/w_*` de 7MB son multijugador — en campaña no se cargan.
- Todo medido en `.mcmd2` (el motor lo prefiere al `.md2`). Hueco visto: los `g_*` aún no tienen `.mcmd2` (solo `.md2`) — pasarlo por `cook --mcmd2`. Residencia real = contenedor + ranuras LRU (`mcmd2.h`: 8 por modelo). Las pieles (`.pvr`) viven en VRAM, no en este cajón.
- Con 1MB cabe: manos (408) + suelo (67) + objetos (~230) = ~700KB, más 1-2 bichos gordos (~300KB). Los 4 bichos top + manos son 1.3MB: NO caben. Opciones: (a) caliente = manos + 2 bichos (`soldier`+`gunner` ≈ 520KB → ~1.2MB, subir cajón a 1.25MB); (b) frío de 1.5MB para el mapa mediano (0.94 + margen). Detalle: carpetas recortadas a 8 letras (`gladiatr`, `bitch`=chick, `float`=floater); `soldier_light/ss` comparten carpeta con `soldier`.

### M1b. Río: lo muy usado se queda, lo demás se lava (diseño elegido: rankeo por apariciones)

**Tu propuesta, tal cual**: cada modelo lleva un contador de apariciones + su peso. +1 cada vez que el mapa lo pide (aunque ya estuviera cargado: cuenta el uso, no la carga). Al cargar mapa se ordena por contador y se suma peso desde el top hasta rozar 1MB: esos al cajón caliente, el resto al hunk. Los que más aparecen se quedan solos.

**Dos matices para que no se vicie**:
1. Envejecido: con contador total puro, el soldado del mapa 1 suma y ya nadie lo echa aunque no salga en 5 mapas (ocupa caliente sin usarse). Barato: al empezar cada mapa, todos los contadores se parten por la mitad (512 operaciones, nada). Lo reciente pesa más.
2. Contar donde se cuenta una vez por mapa y modelo: `R_RegisterModel` (`r_model.c:653`, una llamada por nombre único), no por cada bicho clonado. Peso = `extradatasize` (geometría RAM; las pieles viven en VRAM y no cuentan).

**Cómo, sin tecnicismos**: dos cajones de distinta naturaleza.
- `ModelHot` (1MB): vive en el managed heap (etiqueta `TAG_MODEL`), que SÍ sabe echar modelos sueltos y juntar el hueco. Imprescindible: "lleno → echo a los 1-2 últimos" solo se puede ahí; un cajón lineal solo sabe vaciarse entero. El movimiento aquí es bajo (las `v_*` no se tiran, el rankeo cambia despacio), así que no debería fragmentar; se vigila con el medidor por etiqueta.
- `ModelCold`/hunk: cajón lineal como hoy, se tira entero en cada cambio de mapa.
- Orden de carga: primero las `v_*` con pin (sitio garantizado; si ni vaciando lo echable cupieran — imposible con techo 408KB — caen al hunk), luego el rankeo hasta llenar, el resto al hunk.
- **Armas en 1ª persona: pin directo, sin rankeo.** Los `v_*` (12 armas, 408KB en total) son inventario: en campaña una vez recogida no se pierde entre mapas, y es lo que se dibuja cada frame. Regla: primer +1 → PIN permanente, sin pasar por el top ni el envejecido. No es precarga (si no hay railgun en `base1`, no se carga), es no-tirar-lo-ya-cargado. Acotado por construcción (techo 408KB) y se limpia al salir de la partida.
- Cada modelo vive en uno u otro y nunca se mueve de sitio mientras vive. Promoción = la próxima vez se carga en el caliente (recarga desde `.mcmd2`, no mover bytes).
- `modellist` enseña contador y PIN.
- Coste: 4B por ficha en el registro existente (`MAX_MOD_KNOWN` 512, isla global, ya reservado) = 2KB. Contadores en global (el hunk se borra y perdería la cuenta). La opción "mover supervivientes copiándolos" queda descartada (arreglar direcciones internas).

### M2. VRAM (nada que desfragmentar a mano)

Entre mapas ya se libera TODA la VRAM de texturas de un golpe y KOS junta los huecos libres en uno grande (coalesce) = desfragmentación gratis. Dentro de un mapa sí puede fragmentarse (cargar/liberar skins sueltos). Si eso da OOM, el futuro es un repartidor de páginas fijas de 2KB estilo QuakeSpasm-DC (anotado en `pvr_alloc.c:6-8`): al ser todas iguales no se parten y no fragmentan. Nunca mover bloques con la GPU dibujando (punteros TA vivos).

### M3. SPU-RAM AICA — CERRADO, no hacer nada

Sí existe en KOS (2MB, 8MB en devkit) con su propio repartidor que también junta huecos al liberar (`snd_mem.c`). Quake le dice qué liberar con el truco del sello: `S_BeginRegistration` sube el sello (`sound.c:678`), cada sonido del mapa queda sellado (`S_RegisterSound:702`), `S_EndRegistration` tira lo no sellado (`:852-864`, ahí KOS libera su RAM) y carga lo sellado (`:868-875`). Igual que modelos e imágenes. Solo exponer el medidor `snd_mem_available` si apetece.

### Puertas M1
- [ ] REGLA DE ORO: el `ModelHot` solo se toca entre mapas (`R_BeginRegistration`/`R_EndRegistration`). En caliente (jugando) es solo-lectura: ni echar, ni mover, ni reordenar. Lo único que se mueve en caliente son las ranuras LRU dentro de cada modelo residente (ya existe, `mcmd2.h`).
- [ ] `Mod_GetModelMemory` en 3 mapas → cuota (1MB válido o ajustar).
- [ ] `RAM_Hunk_Free` + `VRAM_Recompute` sin regresión; `power2` carga sin OOM.
- [ ] Orden: VRAM primero, luego bake (`PVR_LM_Shutdown`), luego `Mod_Free` — nunca sweep-then-FreeAll (doble-free, `pvr_main.c:157-159`).
- [ ] `R_EndRegistration` barre igual (seq), solo cambia el allocator destino.

---

## 12. Checklist verificación

* [ ] `gcc -fsyntax-only` en TUs PC-compilables; resto revisión a mano (sin toolchain DC en contenedor).
* [ ] `./mkdc lint` verde (macros `short/int` — `AGENTS.md` gate).
* [ ] Bin `*_debug` + `WITH_SERIAL=yes`; `Com_Printf` auto-echo (no duplicar `Sys_DebugPrintf`).
* [ ] `r_cull 0` vs `1` (planos vs proyección), `menu_load mkdc_dev.menu` para A/B sin rebuild.
* [ ] Mapas: `base1`, `power2` (OOM atlas), agua `TRANS33/66`, entidades rotadas.
* [ ] Métricas: `Metrics_Begin/End` en `Normalize`, `EmitPoly/Clip`, `ReadDirect` antes/después.

## 13. Referencias

* `src/backends/cpu/arch_sh4.h:32-47`, `src/backends/cpu/cpu_dc.c:42-48,208-235,247-318`
* `src/common/shared/shared.c:416-504`, `src/backends/video/pvr/pvr_alias.c:147-169`, `pvr_clip.c:27-34,96-132`, `pvr_surf.c:314-373,938-978`
* `reference/sh4zam/include/sh4zam/shz_{mem,scalar,trig,xmtrx,vector}.h`
* `IA/archivado/plan-sh4zam{,-adopcion}.md`, `IA/plan-euler-optimization.md`, `IA/PLAN-lightmap-optimization.md` §3.3/3.6
* `mcp_docs: KOS dc/pvr.h:680,695` (`dma_enabled`, `autosort_disabled`)

---
> **REMINDER**: Planning only. No modificar `src/` en esta sesión.
