# PLAN: Métricas — separar timers de frame vs contadores acumulados

Estado: **aprobado — en implementación**
Fecha: 2026-11-01
Categoría: observabilidad (metrics bridge)
Origen: dump `metrics_dump` donde `MCMD_Cold 772.000 (772)` parecía del último
frame pero era acumulado desde el reset, mientras `R_MCMDDecode 40.574 (6)` sí
era del frame. Sin esta separación, toda optimización posterior es a ciegas.

---

## 1. Objetivo

Que `metrics_dump` (y el overlay) distingan sin ambigüedad:

- **Timers de frame** (ms del último frame): `Metrics_Begin/End` — se resetean
  por frame. Ej: `R_MCMDDecode`, `R_DrawEntities`, `SCR_2D`.
- **Contadores de frame** (enteros del último frame): cuántos eventos/sumas
  hubo en este frame. Ej: `MCMD_Cold` del frame, `R_GlowDraw` del frame.
- **Contadores acumulados** (lifetime desde `metrics_reset`): los mismos
  contadores con su total histórico. Ej: `MCMD_Cold` total.
- **Gauges** (valor instantáneo): sin cambios (`PVR_2D*`, `RAM_*`, …).

Sin cambiar ningún callsite: una sola llamada `Metrics_AccumulateCount`
alimenta las dos lecturas (frame + total).

---

## 2. Diagnóstico (estado actual)

`src/backends/metrics/metrics.c`:

| API | Registro | Reset en `EndFrame` | Se muestra como |
|---|---|---|---|
| `Begin/End` | `persistent=false, is_timer=true` | sí (frame) | ms + count — OK |
| `AccumulateTime` | `persistent=true, is_timer=true` | **no** (lifetime) | ms + count, bajo "last frame timers" — ENGAÑA (es lifetime) |
| `AccumulateCount` | `persistent=true, is_timer=false, is_gauge=false` | **no** (lifetime) | `%.3f ms` bajo "last frame timers" — DOBLE ENGAÑO (es lifetime Y no son ms) |
| `SetGauge` | `is_gauge=true` | no (instantáneo) | sección counters filtrada por prefijo — OK |

Nombres afectados (8 `AccumulateCount` + 3 `AccumulateTime`):
`MCMD_Hit/PoolHit/Cold/Resume/Steps`, `R_GlowDraw`, `R_BeamDraw`,
`R_SpriteDraw`, `FS Read Bytes`, `FS Seek/Open/Read Time`.

`FindMetric` casa solo por nombre: el mismo nombre no puede tener dos kinds.
Por eso NO se usan nombres duplicados (`MCMD_Cold` + `MCMD_Cold_f`):
una sola entrada guarda **ambos** valores (frame + total).

---

## 3. Diseño

### 3.1 `metric_t` += acumuladores de frame

```c
uint64_t frame_total;   /* suma del frame en curso (us o raw según kind) */
uint32_t frame_count;   /* eventos del frame en curso */
```

- `AccumulateCount/Time`: suman a `total_time`/`count` (lifetime, como hoy)
  **y** a `frame_total`/`frame_count`.
- `Metrics_EndFrame`: publica el snapshot y pone `frame_*` a cero en **todas**
  las no-gauge (persistentes incluidas). Las persistentes conservan su
  `total_*` lifetime; las de frame (`Begin/End`) se resetean como hoy.
- `Metrics_Reset_f`: limpia también `frame_*`.

### 3.2 `metric_display_t` += lectura dual

```c
qboolean is_timer;      /* timer (ms) vs contador (entero) */
double   frame_value;   /* suma del último frame (ms si timer, raw si contador) */
uint32_t frame_count;   /* eventos del último frame */
double   total_value;   /* suma lifetime (solo persistentes) */
uint32_t total_count;   /* eventos lifetime (solo persistentes) */
```

Campos viejos (`total_time_ms`, `count`, min/max, `is_gauge`) intactos:
el overlay de memoria (gauges) no se toca.

### 3.3 `metrics_dump` en 3 secciones

```
metrics last frame timers (ms):
  R_MCMDDecode      40.574 (6)        <- Begin/End, como hoy
metrics last frame counters:
  MCMD_Cold              0 (0)        <- frame_value (frame_count)
metrics lifetime counters:
  MCMD_Cold            772 (772)       <- total_value (total_count)
metrics counters: (gauges PVR_2D/Vtx, como hoy)
```

Contadores: se listan siempre (aunque el frame sea 0) para que la tabla sea
comparable entre dumps. Timers: solo si hubo actividad (como hoy + threshold).

### 3.4 Overlay (`src/client/cl_metrics.c`)

`SCR_DrawProfilingOverlay` formatea por `is_timer`: timers como
`name: ms (count)`, contadores como `name: frame_value (frame_count)`
enteros. Los lifetime quedan solo en el dump (el overlay es por frame).

---

## 4. Fases

- [x] Fase 0 — este plan (`IA/PLAN-metricas-timers-vs-acumulados.md`).
- [x] Fase 1 — `metrics.h`: nuevos campos en `metric_display_t` + doc.
      `metrics.c`: `frame_*` en `metric_t`, snapshot en `EndFrame`,
      dump en 3 secciones + lifetime con persistentes, `Reset` completo,
      threshold por frame en timers persistentes.
- [x] Fase 2 — `cl_metrics.c`: formato por `is_timer`.
- [x] Fase 3 — verificación: `./mkdc pc --arch 32` y `./mkdc dc`
      compilan y enlazan (debug). `metrics_dump` pendiente de prueba en
      emulador: debe mostrar timers + contadores de frame + lifetime.
- [x] Fase 4a (instrumentación, hecha) — sub-timers `SCR_2D`
      (`SCR_Stats/Layout/Inv/Console/Menu`, anidados); timers PVR
      (`R_FrameSetup/WorldLightmap/EntLightmap/Dlights/WorldGlow/GlowEmit/
      Flash/AlphaSurf/Flares/PolyBlend`); `MAX_METRICS` 64→96.
- [x] Fase 4b-1 (hecha, pendiente de build+dump) — glow sin re-decode:
      `pvr_alias.c`: snapshot post-lerp de `s_lerp` en `TAG_RENDER_TEMP`
      al grabar el glow; el pase TR re-emite desde el snapshot
      (`R_GlowSnap`) con fallback legacy (`R_GlowRebuild`) si OOM.
      Esperado: `R_GlowEmit` 37ms → ~4ms.
- [ ] Fase 4b-2 — tras ver dump: hoist de `MCMD_EnsureFrames`,
      `SCR_Stats`/2D batching, `R_WorldLightmap`, gap ~7ms `SCR_UpdateScreen`.

Fuera de alcance: cambiar callsites (no hace falta), gauges RAM/VRAM,
`cl_metrics_threshold` (sigue aplicando solo a timers).

---

## 5. Riesgos

- `metric_display_t` lo leen `cl_metrics.c` y `metrics.c`: ambos se actualizan
  juntos; release lo ve como no-op igual que hoy.
- `MAX_METRICS 64`: no crece (sin nombres nuevos).
- `FindMetric` por nombre: sin cambios; cada nombre sigue teniendo un kind.
