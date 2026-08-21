# Plan: Adopción de mejoras SH4ZAM (master julio 2026)

## Contexto

Review del repo upstream (`reference/sh4zam`, master `4e3b582`, v0.7.0, último commit
21-jul-2026) contra el uso real de Makroncast. Conclusiones del análisis:

- Las funciones que Makroncast usa hoy (`shz_vec3_*`, `shz_sqrtf/fabsf`, `shz_xmtrx_*`
  3x4/rotation_xyz/transform_point3) **no tienen cambios ni fixes upstream recientes**:
  el núcleo actual está estable y no hay urgencia de actualizar por seguridad.
- Hay **3 commits con ganancias reales** para APIs nuevas/mejoradas:

| Commit | Fecha | Contenido |
|---|---|---|
| `7072aee` | 17-jul | `shz_vec3_dot2/dot3` batch FIPR reposicionado (sin barreras de memoria) |
| `47f21bc` | 17-jul | `shz_mat4x4_transform_vec4(_transpose)` sin clobber XMTRX (FIPR, no FTRV) |
| `f3da2bf` | 21-jul | `shz_mat4x4_transform_vec3` reescrito como `dot3` batch, gains mayores |

- Los pedidos propios a Falco (`euler_angles_to_basis`, `mat3x4_init_rotation_zyx`,
  `quat_from/to_angles_zyx`, `transform_point3_batch`, variantes row-major)
  **siguen sin implementar** upstream (verificado con `-S` en todo el historial).
  Ver `plan-euler-optimization.md`.
- ⚠️ `shz_cbrtf()` está roto upstream ("technically fucked", `e9019fa`). No usar.

### Call sites reales verificados (soft renderer eliminado — el mapa cambió)

El doc viejo (`plan-euler-optimization.md`) referenciaba paths de sw_*. Estado actual:

| Función | Ubicación | Frecuencia | Costo actual |
|---|---|---|---|
| `AngleVectors` | `shared.c:101` | ~10+ por frame (gl_main cámara :729, gl_mesh alias :190/:459, pmove :1270/:1479, cl_entities :826) | 6 libm sin/cos + ~26 FMUL |
| `RotatePointAroundVector` | `shared.c:43` | 4/frame fijos vía `R_SetFrustum` (r_cull.c:57-67) + sky (gl_warp.c:693) + beams (gl_main.c:1939) | 6 libm sin/cos + 2× `R_ConcatRotations` (~54 FMUL) + mat·vec |
| `CPU_LoadViewBasis` / `CPU_TransformVector` | `cpu_dc.c:98/114` | **Huérfanos: 0 callers** desde la eliminación del soft renderer | — |
| `R_ConcatRotations` | `shared.c:245` | Solo lo usa `RotatePointAroundVector` | C puro |
| `BoxOnPlaneSide2` | `shared.c:311` | **Sin callers** → descartado como candidato dot2 | — |
| `ProjectPointOnPlane` | `shared.c:196` | Baja frecuencia (setup de efectos) | 2 dots → candidato `dot2` |

---

## Regla row-major (aplicable a todo el plan)

Quake guarda matrices row-major; sh4zam espera column-major. Dos patrones seguros,
ya probados en `cpu_dc.c`:

1. **Vía XMTRX**: `shz_xmtrx_load_rows_3x4(row0, row1, row2)` absorbe la transposición
   en hardware → después `transform_point3` plano es correcto.
2. **Cast directo de memoria**: sh4zam ve `Mᵀ`. Para obtener `M·v` hay que llamar la
   variante `_transpose`. Con `transform()` plano se obtiene la rotación **inversa**
   silenciosamente (bug ya sufrido, ver historial en `plan-euler-optimization.md`).

Aplica limpio a bloques cuadrados 3×3/4×4; la traslación de un `float[3][4]` necesita
manejo aparte (stride 4→3).

---

## Fase 0 — Actualizar libsh4zam en KOSAIO + version gate (manual, usuario)

Prerequisito de las fases 2-4. Requiere acceso al contenedor podman (esta sesión no
puede: `newuidmap` falla bajo el sandbox actual).

```bash
# dentro del contenedor KOSAIO (via ./mkdc shell o manual)
kosaio update libsh4zam    # o: cd /opt/toolchains/dc/kos/components/libsh4zam && git pull
cd .../libsh4zam && make clean && make && make install
```

**Version gate** en `src/backends/cpu/arch_sh4.h` (tras el `#include <sh4zam/...>`):

```c
#include <sh4zam/shz_version.h>

#if SHZ_VERSION < SHZ_VERSION_INIT(0, 7, 0)
#error "SH4ZAM >= 0.7.0 requerida (batch dots, transform sin clobber XMTRX)"
#endif
```

Opcional (runtime, en `Sys_InitCPU` de cpu_dc.c): comparar `shz_version_linked()`
contra `SHZ_VERSION` y abortar si difieren — detecta binario viejo en el contenedor.

**Verificación**: `./mkdc dc --release && ./mkdc dc` (debug+release) sin errores.

---

## Fase 1 — AngleVectors vía FSCA (mayor ganancia; NO requiere actualizar contenedor)

`shz_sincosf_deg(deg)` ya existe en la versión instalada (usa FSCA, ~57 ciclos vs
cientos por par libm). Reemplaza 6 llamadas sin/cos por 3 FSCA.

**Cambios**:

1. `hal_cpu.h`: nueva bridge `CPU_AngleVectors(const float angles[3], float forward[3],
   float right[3], float up[3])` (respetar NULL = "no calcular", igual que shared.c).
2. `cpu_dc.c`: implementación con 3× `shz_sincosf_deg` (yaw, pitch, roll) + misma
   combinación lineal de siempre (FMUL/FMAC amigable para GCC -O2).
3. `cpu_pc.c`: delegar en el `pc_AngleVectors` estático ya existente (:167).
4. `shared.c:101`: `AngleVectors()` pasa a envolver la bridge. Aprovechar para eliminar
   los `static float sr, sp, sy...` (son locales funcionales; static innecesario y
   thread-hostil).

**Riesgo**: FSCA usa tabla+interpolación → precisión ligeramente distinta a libm.
Clase de diferencia ya aceptada en el proyecto (XMTRX vs x87 en ConcatTransforms).
Validar con dump numérico PC vs DC antes/después (ver Validación).

**Ganancia estimada**: ~10 calls/frame × (5 libm trig ahorradas ≈ 1000+ ciclos) ≈
~1% frame budget liberado en escenas típicas; más impacto en pmove (2 calls/frame
en el path de simulación).

---

## Fase 2 — RotatePointAroundVector vía bridge XMTRX

Es el hot path puro restante (60+ FMUL + 2 sincos por llamada, 4+ llamadas/frame).

**Cambios**:

1. `hal_cpu.h`: `void CPU_RotatePointAroundVector(float dst[3], const float dir[3],
   const float point[3], float degrees);`
2. `cpu_dc.c` — estrategia (convención exacta a fijar empíricamente contra salida PC):

   ```
   m  = basis(dir)          // cross products + normalize (igual que shared.c)
   // XMTRX: cargar basis, aplicar rotación Z, transformar point — sin stores intermedios
   shz_xmtrx_load_rows_3x4(rows de m)     // transposición gratis
   shz_xmtrx_apply_rotation_z(±deg_rad)   // signo según mapeo column-major (a calibrar)
   dst = shz_xmtrx_transform_point3(point)
   ```

   El orden/señal de `apply` debe validarse con test de diferencial contra la
   implementación PC (el patrón load_rows→apply post-multiplica en column-major;
   la cadena row-major `m · zrot · im` invierte el orden al transponer).

3. `cpu_pc.c`: mover ahí el cuerpo C actual de `shared.c` (fallback bit-a-bit idéntico).
4. `shared.c`: `RotatePointAroundVector()` delega en la bridge. `R_ConcatRotations`
   queda solo para el fallback PC (o muere si nadie más la usa — verificar en el
   momento de la edición).

**Ganancia estimada**: ~600+ ciclos → ~150-200 ciclos (load+apply+FTRV) ≈ 4× por
llamada; 4 llamadas/frame ⇒ ahorro fijo de ~2k ciclos/frame + simplificación de
`R_SetFrustum`.

**Nota XMTRX-state**: hoy no hay estado residente entre bridges (LoadViewBasis/
TransformVector están huérfanos). Si en el futuro se reviven, esta función debe
migrarse a primitivas no-clobber (`47f21bc`: construir rotación con
`shz_mat4x4_init_rotation_z` + `transform_vec3`) o documentarse el conflicto.

---

## Fase 3 — Batch dots y transforms (post actualización de contenedor)

Adopción oportunista, valor moderado:

| Site | Cambio |
|---|---|
| `ProjectPointOnPlane` (shared.c:202/204) | `shz_vec3_dot2(normal, normal, p)` — mismo operando izquierdo, dos dots en un FIPR-par |
| Futuras mat·vec fuera de XMTRX | Usar `shz_mat4x4_transform_vec3/vec4` nuevos (gains `f3da2bf`); con datos row-major casteados → siempre variante `_transpose` |

Los gains de `vec4_dot2/3` benefician indirectamente el camino de quats
(`shz_quat_from_mat*` los consume internamente) — relevante para la Fase 4
del doc de euler (interpolación de entidades), aún no iniciada.

---

## Fuera de alcance / pendientes upstream

- `euler_angles_to_basis`, `mat3x4_init_rotation_zyx`, quats ZYX, `transform_point3_batch`,
  loaders row-major 3x4: **siguen sin existir**. Follow-up recomendado en
  https://github.com/gyrovorbis/sh4zam/issues citando `plan-euler-optimization.md`.
- No tocar `AngleVectors2` (atan2-based, baja frecuencia, correcto tal cual).

## Validación

1. `./mkdc pc && ./mkdc pc --release` — build limpio ambas configs.
2. Harness de diferencial (temporal, `/tmp/opencode` o bench existente): volcar
   salidas de `AngleVectors` y `RotatePointAroundVector` para ángulos/ejes de prueba
   (0, ±45, ±90, 179.9, negativos >360) en PC referencia vs implementación nueva;
   tolerancia ≤ 1e-4 relativa (frustum planes toleran epsilon de ese orden sin
   cambios visibles de culling).
3. `./mkdc rundc --release` — smoke test visual: sky orbitando (ejercita RPAV),
   armas/monstruos girando (AngleVectors), frustum estable (sin popping de geometría).
4. `./mkdc dc` (debug) con métricas activadas: comparar gauges de frame antes/después.

## Orden de ejecución sugerido

```
Fase 1 (inmediata, sin dependencias) → Fase 0 (usuario, contenedor) → Fase 2 → Fase 3
```

La fase 1 puede mergearse sola; las fases 2-3 comparten el requisito del gate de versión.

---
*Documento generado 2026-08-21 — análisis sobre reference/sh4zam master `4e3b582` (v0.7.0)*
