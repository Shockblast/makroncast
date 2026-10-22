# PLAN — Punto 2 BSP/MCBSP: estado y pendientes (boss1, security, power2)

> Estado al 2026-10-21. Los bugs 1 (mcbsp 4 MB vs 8 MB) y 3/4 (audio) van
> en sus propios hilos. Este documento cubre el punto 2 original:
> objetos móviles power2, colisión boss1, láseres security.

## Verificado y cerrado (no reabrir sin evidencia nueva)

- **Tamaños MCBSP**: `.mcbsp` (4,2 MB power2) es *más grande* que el `.bsp`
  (3,0 MB) por diseño (planos y vis duplicados, edges 4→8 B, etc.).
  4,2 MB en disco → ~7,3 MB en hunk es expansión a punteros + `glpoly_t`.
  `modellist` doble-contaba lightdata (8553K → 7485K reales). Commit `d90e31bf`.
- **Teoría de contaminación de tipos en colisión: REFUTADA.** Structs
  (`cnode/cbrush/cleaf/cplane/cmodel/mapsurface`) byte-idénticos a yquake2
  y quake2-og; trace path, loaders clásico y MCBSP, `SV_LinkEdict/Unlink/
  Area/Clip/Hull/SV_Trace`, `g_phys`, `g_func` movers, `target_laser`,
  ciclo de edicts y culling, idénticos salvo guards defensivos.
- **`shz_sincosf_deg` correcto** (factores exactos 65536/360, wraparound de
  negativos OK) y `CPU_RotatePointAroundVector` DC == PC término a término.
- **Power armor de jugadores: FUNCIONA.** `PowerArmorType()` + inventario,
  sin `MI()` en el path. No hacer nada.
- **Beams no pasan por `r_cull`** (`R_DrawBeam`/`PVR_DrawBeam` dibujan sin
  frustum-cull). Flicker PVR por near-plane drop entero + backface sin
  rotar en `PVR_DrawBrushModel` → corregido (commit `340c9d0e`).
- **Lightmap+glow en bmodels PVR** (multiply diferido + glow diferido),
  **agua fullbright→gris gamma/intensity** (paridad GL): implementado y
  verificado por el usuario (commit `3c8b7f8`).
- **Tope edicts DC 768→1024** (commit `4df3ede4`): security tiene ~755
  persistentes de 768 (crash `G_Spawn: no free edicts` en la pelea del
  supertank). Power2 (~805) y space (~903) en crudo exceden 768.
- **Paths `..` en downloads** (`tank/../ctank`): falso positivo del filtro,
  normalizado antes de validar (mismo commit). Escape reales se siguen
  rechazando (verificado caso por caso).

## Abierto, con causa conocida o acotada

1. **Colisión boss1 (zona teleport/fin, láseres) + detección láseres
   security en PC Makroncast (stock OK).** Engine verificado limpio.
   Falta: retest con binarios actuales (mucho cambió desde el reporte) y,
   si persiste, implementar `cm_trace` (trazas dirigidas desde `viewpos`,
   comparar stock vs Makroncast). Pendiente del usuario: `viewpos` exacto
   y mensaje de muerte del láser-god (el MOD dice qué path lo ignora).
2. **Láser boss1 mata con god activado.** `FL_GODMODE` intacto en
   `T_Damage` (`g_combat.c:626`); power armor descartado como causa.
   Sin el mensaje de muerte no se puede localizar.
3. **Lightmap "raro" cerca de láseres boss1.** Beam no toca lightmaps;
   candidatos: submit diferido de entidades (nuevo) o mundo. Pruebas
   que discriminan sin código: `pvr_lightmaps 0/1` en el punto, y
   `r_dynamic 0/1`. Pendiente respuesta del usuario.
4. **KOS ARM drain 10 ms** (`timer_wait(10)` en
   `reference/.../sound/arm/main.c`): límite conocido, cuantiza los starts.
   Parche de drenaje adaptativo propuesto, pendiente compilar con
   `DC_ARM_CC` (sin él corre el prebuilt y el parche es inerte).
5. **GLdc no compila** (reportado al final): `metrics_pvr.c` parcheado con
   include explícito + notas obsoletas corregidas (commits `77cb375`,
   `6f067b4` en revisión del usuario).
6. **Beams PVR near-plane drop entero** (`pvr_alias.c:474-477`): identificado
   como causa probable del flicker de cerca; fix (clippear el quad en vez
   de dropearlo) propuesto, no implementado.
7. **Archivos del usuario sin commitear** (suyos, no tocar):
   `IA/issues.txt`, `stuff/dreamcast/manifests/{dc-exclude,minimum}.txt`,
   `stuff/tools/python/sync/cdi.py`.

## No hacer

Subir `FRAMETIME`/server rate (rompe física), threads sin locks, reabrir
power-armor, tocar firmware ARM sin `DC_ARM_CC` confirmado, rebajar el
tope de edicts, `s_updaterate` como cura del audio (refutado: se probó
hasta 10 sin efecto).
