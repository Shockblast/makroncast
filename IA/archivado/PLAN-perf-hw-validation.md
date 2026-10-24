# PLAN-perf-hw-validation — siguiente escalón de rendimiento PVR

Fecha: 2026-10-20. Estado: `master` incluye culling HW, emit −30%, caché
FindImage, instrumentación completa (ver commit `a173e6fe`).

## 1. Dónde estamos (base1, Flycast, debug, builds con `pvr_cull* = 1`)

| Chunk | ms | Nota |
|---|---|---|
| Mundo submit | ~4.6 | FTRV + FDIV + SQ por vértice, vértices blancos |
| Entidades alias | ~0.11/ent | lerp+setup ~0.02, emit resto; glow +30% |
| Arma vista | ~0.6–1.1 | proporcional a su densidad + glow |
| 2D (`SCR_2D`) | ~7 (emu) | ~14µs/quad = overhead fijo, inflado ~10× por traps SQ del emu; en HW ≈1ms |
| `R_BeginFrame`/`R_EndFrame` | ~0.01 | wait al TA inexistente en emu |
| `rnd` TA | 7.5 fijo | FICCIÓN de Flycast, no medir nada con esto |
| Server | 0.3–2.8 | spikes = IA monstruos, inocente de base |

Culling HW (alias+mundo, CCW) validado visualmente sin agujeros.

## 2. Regla de medición (no negociable)

Quietos, misma vista, mismos cvars (`vid_maxfps`, `r_glow`,
`r_dynamic`, `pvr_lightmaps`, overlays OFF), `metrics_dump` ×3.
El fps del emu no sirve para deltas; mandan `reg` y timers.

## 3. Siguiente escalón: probar en HW real

En emu son invisibles y solo existen allí:
- `rnd` real (TA+ISP) y pressure de fill/overdraw (lista TR).
- Límites duros: vertex buffer 640KB (`PVR_VtxBufMax` sigue a 0 en
  emu — artefacto KOS, revisar), OOM del ISP, strip halts, OPB overflow.
- Confirmar que el 2D cae a ~1ms y que el culling no abre agujeros
  en escenas no probadas (তার: conmutar `pvr_cullalias/cullworld`
  0/1/2 desde el menú dev ante cualquier anomalía).

## 4. Si no hay HW: R_LightPoint por entidad

Hoy escondido en `R_AliasSetup` (11µs/ent en bench). Disparador: si
algún mapa muestra el setup disparado, el sospechoso nº1 es el muestreo
recursivo de luz por origen de entidad. Ataque: caché por entidad+frame
(invalidar con dlights/lightstyles). No tocar a ciegas.

## 5. Aparcado a propósito (riesgo > beneficio en emu)

- **FDIV→FSRRA** en `1/w`: ~10% teórico; rompe empates de profundidad
  (glow `GEQUAL`, pies/suelo) y diverge mundo/entidad. Solo con HW
  donde validar píxel a píxel.
- **Batch 2D** (strip continuo por textura): ataca overhead emu-inflado;
  en HW el 2D ya ronda ~1ms. Reevaluar con `PVR_2DQuads` en HW.
- **Reordenar strips MD2**: descartado — los glcmds los fija el asset.
- **Sprite headers / user-clip / presort / YUV / mipmaps / modifier
  volumes**: ver notas de la revisión KOS (sesión 2026-10-20); ninguno
  mueve la aguja actual.

## 6. Deuda de instrumentación conocida

- `PVR_VtxBuf(VtxBufMax)=0`: KOS lo computa en evento REGDONE que en
  modo directo-SQ lee fuera de momento. Revisar o leer
  `PVR_TA_VERTBUF_POS` directamente.
- Overlay 2D formatea gauges como MB/KB (los ms se leen con letra
  cambiada); el `metrics_dump` serie es la referencia.
