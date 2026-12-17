# Plan: sweep sh4zam 0.11.0 en Makroncast

## Estado (01-dic-2026)

- P1 ✓ aplicado (`pvr_rmath.c:186`, `pvr_clip.c:86-93`): `PVR_EMITV_INVW` canónico en transform + clipper. Métrica: `R_AliasXform` clavado (control), `R_WorldLightmap` 4.99→~4.55 en 2 muestras post-cambio (sugestivo, pendiente de promedio). `./mkdc lint` OK.
- P2 ✓ (era el mismo cambio que P1b: `SubmitVert` ya era FSRRA, se unificó quitando la rama de signo de `shz_invf`).
- P3 ✓ aplicado (`pvr_rmath.c:31-43,139`): `aligned(32)` + `store_aligned32_4x4` en world/gun MVP. Métrica: neutro a resolución del timer (esperado, ~µs), corrección validada (conteos de escena idénticos, sin deformaciones).
- P4 ✓ aplicado (`pvr_surf.c:986,1001,1173,1188`): `shz_inv_sqrtf`+Newton y `shz_invf_fsrra`+Newton en `PVR_DrawDlightsQ3`. Visual OK; medición con dlights activas pendiente (ruido de disparo, muestra única no concluyente).
- P5 aplicado (`shared.c: AngleVectors2`): `atan2/sqrt` dobles → `shz_atan2f/shz_sqrtf` + `SHZ_RAD_TO_DEG` en DC, `atan2f/sqrtf` float en PC (sin paridad GL por decisión: PC es banco de herramientas). Símbolos verificados presentes en 0.10.0 (gate intacto); `gcc -fsyntax-only` PC OK; `./mkdc lint` OK. Sin regresión posible en alias/surf (no se tocaron sus paths).
- Limpieza aplicada: `PVR_TransformVertex` eliminada (def en `pvr_rmath.c` + decl en `pvr_local.h:305` + comentario de cabecera recompuesto).

## Protocolo de medición promediada (pendiente de ejecutar en DC)

Motivo: muestras sueltas no sentencian nada bajo ~0.5 ms (`SV_Frame` contamina, cull varía).
1. Misma mapa y encuadre fijo (cargar, noclip al punto, no tocar input). Para P4: escena con dlights activas (combate); para P5: sombras blob visibles.
2. 5× `metrics_dump` con segundos entre sí. Anotar por muestra: `R_WorldLightmap`, `R_EntLightmap`, `R_Flares`, `R_Shadows`, `R_AliasXform` (control, debe clavar), `R_RenderFrame`, `SV_Frame`.
3. Descartar muestras con `SV_Frame > 0.1` (corrió tick de servidor).
4. Comparar medias. Efectos esperados: P1/P4 en lightmap+flares con dlights; P3 bajo el suelo del timer (solo corrección); P5 en `R_Shadows`.
- P6/P7 cerrados como no-aplicables.
- Limpieza pendiente (propuesta, sin aplicar): eliminar `PVR_TransformVertex` (muerta: solo def+decl, ningún emitter la llama).

## Contexto

- Referencia local `reference/sh4zam`: `cff97e8` (pre-0.11.0, ~18-nov-2026) → actualizada por `git pull --ff-only` a `4fb8aa0` (30-nov-2026, **v0.11.0**).
- Rango evaluado: `v0.10.0..v0.11.0` (~7200 inserciones netas, ~30 commits). Los commits se vieron con `git log cff97e8..origin/master` y `git diff --stat`.
- Gate del engine (`src/backends/cpu/arch_sh4.h:30-32`): `SHZ_VERSION >= 0.10.0`. **v0.11.0 lo pasa sin tocar nada.** Sin cambio de build obligatorio al actualizar kos-ports.
- Uso real de sh4zam en Makroncast (inventario por `grep -rhoE 'shz_[A-Za-z0-9_]+' src`, distinct):
  - vectores: `shz_vec3_dot` (vía `DotProduct`, `arch_sh4.h:36`), `shz_vec3_dot2` (`cpu_dc.c:334`), `shz_vec3_{deref,add,sub,neg,fill}`, `shz_vec4_init`, `shz_mag_sqr3f`, `shz_inv_sqrtf` (`shared.c:429,537`).
  - escalares: `shz_sqrtf`, `shz_fabsf` (shadows de libc en `arch_sh4.h:40-44`), `shz_invf_fsrra` (alias), `shz_invf`, `shz_sinf/cosf/sincosf[_deg]` (`cpu_dc.c:214-216`, `view.c`, `weapon.c`).
  - XMTRX: `load/store_4x4`, `load_rows_3x4`, `load_apply_store_3x4`, `apply_3x4`, `store_3x4`, `transform_point3/vec4`, `init_rotation_xyz`, `translate/scale/rotate_{x,y,z}_u16`, `screen/perspective` (`pvr_rmath.c`, `pvr_alias.c`, `pvr_surf.c`, `pvr_flare.c`, `cpu_dc.c`).

## Qué trae 0.11.0 (verificado en el diff)

1. **Fix `shz_vec3_dot3()` (#97, `4fb8aa0`):** 2º `FIPR` con constraint `=f` en vez de `+f` (leía `FR3` stale). Una línea en `shz_vector_sh4.inl.h`. `dot2` ya tenía `+f` correcto — verificado en el fuente.
2. **Fix `xmtrx/mat4x4_lookat` con perspectiva (`37f2a87`):** clobber de `FR15`. Makroncast no llama a `lookat` — sin efecto.
3. **Fix determinante/inversa/add-sub 4x4 (#93) + `mat4x4_translate/scale()` reescritas en C puro** (antes clobberaban XMTRX, ahora acumulan estilo `glTranslatef`). Makroncast usa `xmtrx_translate/scale`, no las `mat4x4_*` — sin efecto.
4. **`fminf/fmaxf` sin `-ffast-math` (#91), `asin/acos/atan2` más precisos (#92).** Sin callsite en el engine — sin efecto.
5. **Novedad XMTRX:** `store_aligned32_4x4`, billboards axiales (`init_billboard_{x,y,z}` + `billboard_{x,y,z}`), rotaciones `*_yz/xz/xy` (`init_rotation_x_yz`, `rotate_y_xz`, …), variantes `_u16` de `rotate_xyz/zyx/zxy/yxz`, `rotate_dir_u16`.
6. **Novedad vector:** `vec3_rotate_{xyz,zyx,zxy,yxz}[_u16]`, `rotate_dir`, `vec{2,3,4}_{divf,inv,sqrtf}_fsrra`, `div_fsrra`, `sqrtf_fsrra_safe`, renombre `shz_aliasing_vecN_t` → `shz_alias_vecN_t` (quita `vecN_cast`).
7. **Novedad quat/matrix/misc:** `quat_load/store_{wxyz,xyzw}`, `alias_quat_t`, `backend_linked()`, renombres `mat4x4_3x3_*` → `mat4x4_*_3x3` (viejos quedan como `deprecated` forwards — compilan igual), `mat4x4_translate/scale/scale_3x3` en C, `memset8`/`memcpy` SH4 más rápidos.
8. **Lo que 0.11.0 NO trae** (relevante para `IA/plan-euler-optimization.md`, que sigue vigente): `euler_angles_to_basis`, `mat3x4_init_rotation_zyx`, `quat_from/to_angles_zyx`, `xmtrx_transform_point3_batch`.

## Metodología de esta evaluación

- `git diff v0.10.0..v0.11.0 -- <headers>` para el catálogo de APIs; `grep -E '^\+\s*SHZ_INLINE.*shz_'` para nombres nuevos.
- `grep` en `src/backends/video/pvr` de patrones manuales: `VectorNormalize|PerpendicularVector|RotatePointAroundVector|CrossProduct|AngleVectors|VectorMA|1.0f\s*/`.
- Lectura de los loops calientes: `pvr_alias.c:551-626` (xform unroll x4, ya FSRRA), `pvr_rmath.c:182-191`, `pvr_clip.c:93`, `pvr_surf.c:437` (único usuario de `PVR_EMITV_INVW`), `pvr_alias.c:1272-1389` (beams), `pvr_flare.c:41-86`, `pvr_sprite.c:78-92`.
- Criterio: frecuencia (por-vértice > por-entidad > por-superficie > por-frame > por-beam) × coste SH-4 (FDIV/FTRC evitables, FSRRA+Newton ya aplicado) × riesgo de paridad GL.

## Hallazgos (orden de ataque propuesto)

### P1. `PVR_TransformVertex` hace FDIV en DC — alto, fácil
- Evidencia: `pvr_rmath.c:186` `float invw = 1.0f / clip.w;` **sin `#ifdef`**. Es el transform del path mundo/surf (miles de vértices/frame).
- Acción: usar el patrón ya establecido en alias (`pvr_alias.c:577-584`) o la macro (`pvr_local.h:408-414`):
  ```c
  invw = shz_invf_fsrra(clip.w); invw *= (2.0f - clip.w * invw);
  /* o PVR_EMITV_INVW(clip.w, invw); */
  ```
- Ganancia: quita un FDIV (~20+ ciclos, no pipelineable) por vértice.
- Riesgo: bajo (bit-exacto tras 1 Newton a efectos visuales).
- Verificación: `gcc -fsyntax-only` en PC + diff visual nulo + métrica `R_AliasXform`/surf antes/después en DC.

### P2. `pvr_clip.c:93` — mismo caso en el clipper compartido — alto, fácil
- Evidencia: `const float invw = 1.0f / cv->pos.w;`. El clipper lo atraviesan surf, alias, flares, sprites y beams.
- Acción: unificar a `PVR_EMITV_INVW(w, invw)`. Revisar que el contexto tenga `shz_sh4zam.h` a mano (lo tiene vía `pvr_local.h`).
- Riesgo: bajo. Misma verificación que P1.

### P3. `store_aligned32_4x4` para `world/gun MVP` — medio, con cuidado
- Evidencia: estáticos `pvr_world_mvp`/`pvr_gun_mvp` (`pvr_rmath.c:31-33`); `Store/Restore` (`:35-43`), `SetupEntity/Weapon/Brush` (`:70-95`), `SetupGun/GLMatrices` (`:105-174`) hacen `store/load_4x4` por frame y por entidad.
- Acción: `alignas(32)` en los dos estáticos + `shz_xmtrx_store_aligned32_4x4` en `PVR_StoreWorldMatrix` y `PVR_SetupGunMatrices:134`. Leer el doc del header ("two cache lines", SQ) antes de tocar `load` (solo existe variante store alineada).
- Ganancia: moderada (decenas de ciclos × entidades/frame).
- Riesgo: **medio** — protocolo SQ + alineamiento estrictos; corrupción silenciosa si se incumple. Revisión a mano + prueba DC obligatorias.
- Verificación: comprobar alineamiento en el `.map`/assert, `cdi --update-bin`, escena con entidades rotando (lever/bridge) para validar `SetupBrushMatrices`.

### P4. `1.0f/sqrtf` y `1.0f/radius` en surf — medio-bajo
- Evidencia: `pvr_surf.c:986,1001` y `1173,1188` (construcción de base UV para lightmaps/dlights, por superficie visible): `len = 1.0f / sqrtf(len)`, `scale = 1.0f / radius`, con `CrossProduct` alrededor (`:982-988`, `:1169-1175`).
- Acción: `shz_inv_sqrtf` (ya usado en `shared.c:429,537`) o `shz_sqrtf_fsrra*` nuevo; batch con `vec3_divf_fsrra` donde aplique.
- Riesgo: bajo-medio (último bit de UVs; vigilar costuras de lightmap).
- Verificación: captura comparativa de luxeles antes/después.

### P5. `AngleVectors` por entidad — medio, sin reemplazo directo
- Evidencia: `pvr_surf.c:69,1159,1868`, `pvr_alias.c:907,1194`, `pvr_shadow.c:59` (`AngleVectors2`), `pvr_main.c:40`.
- 0.11.0 no trae `euler_to_basis`; lo nuevo (`vec3_rotate_zyx[_u16]`, `xmtrx_rotate_zyx_u16`) rota un vector, no genera la base. Sustituir exige reescribir a `sincosf_deg` + composición (precedente: `cpu_dc.c:214-216`) y toca paridad GL.
- Decisión: **solo si el perfilado lo pide**. Ver `IA/plan-euler-optimization.md` (sigue vigente, no obsoleto por 0.11.0).

### P6. Billboards axiales — NO aplicable a código existente (corrección)
- Doc verificada (`shz_xmtrx.h:424` y ss.): axiales sobre **ejes cardinales** (caso Y = árboles/postes).
- Tus usos son incompatibles:
  - flares (`pvr_flare.c:55-65`), sprites SP2 (`pvr_sprite.c:82-92`), partículas: quads **esféricos** con `vright/vup` — un axial los orienta mal;
  - beams 2D (`pvr_alias.c:1325-1334`): billboard cilíndrico sobre **eje arbitrario** (dirección del rayo), no sobre Y. Tu `CrossProduct + Normalize + PerpendicularVector` de fallback es lo correcto.
- Decisión: **no aplicar**. Queda como feature para contenido futuro, no como optimización.

### P7. Resto del sweep — sin callsite, no tocar
- `quat_load/store`, `mat4x4_*_3x3`, `lookat`, determinante/inversa, `memset8/memcpy` SH4, `divf/inv/sqrt_vec` batch, `backend_linked()`: o no los llamas, o los equivalentes son escalares de 1-8/frame (`e->frame / PVR_BEAM_HALF` en beams). Ganancia despreciable.

## Nota sobre "bajas o inestables"

Inestable apunta a **varianza**, no a media. P1-P2 bajan la media (FDIV puros en path caliente); la varianza suele estar en `R_MCMDDecode`, `R_GlowSnapAlloc` (fallback si el pool se llena, `pvr_alias.c:341-350`), uploads de lightmap y stalls de TA. Protocolo: binaria `_debug` + métricas (`R_AliasXform` vs `R_MCMDDecode` vs `R_AliasSetup` en demo1/base2) antes de P4-P5.

## Orden de ejecución

1. P1 + P2 (una pasada, diff mínimo).
2. P3 (alineamiento + store).
3. P4 (surf `inv_sqrtf`).
4. Re-perfilado; P5 solo bajo dato. P6/P7: cerrados como no-aplicables.

## Restricciones SH-4 a respetar en cada punto (ver AGENTS.md)

- `FPSCR.PR=1 + FTRV/FIPR`: float-only en paths con XMTRX (`40.0f`, `cosf/sinf/sqrtf/fabsf`); `PVR_BeginFrame` re-asserts PR=0.
- Disciplina de strips TA: todo `return/break` en emisores pasa por `PVR_ClipAndSubmitTriangle` (EOL siempre).
- `arch_sh4.h` redefine `DotProduct/Vector*` como ops de 12 B (`shz_vec3_t`): no pasar `short[3]`/`int[3]` (precedentes en `cl_input.c:475`, `pmove.c:1175`); `./mkdc lint` tras cada punto.
- Sin toolchain DC en el contenedor: `gcc -fsyntax-only` en TUs PC-compilables, revisión a mano del diff DC-only, y el usuario compila (`./mkdc dc` + `cdi --update-bin`). Hooks de prueba vía `mkdc_dev.menu`, nunca stdin.
