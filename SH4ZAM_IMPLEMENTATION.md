# Makroncast - SH4ZAM Integration Plan

Este documento detalla la hoja de ruta para integrar de forma nativa la biblioteca `SH4ZAM` en Makroncast, reemplazando las implementaciones genéricas de Quake 2 por rutinas aceleradas por hardware (SH4) y manteniendo la paridad en PC mediante el backend de software.

## ✅ Fase 1: Preparación y Headers (Completada)
- [x] Configuración del `Makefile` con `KOS_PORTS`.
- [x] Inyección de `shz_sh4zam.h` en `shared.h` (vía `arch.h`).
- [x] Estructura de "Arquitectura de Capas" (Bridge en `common`, implementación en `backends`).

## ✅ Fase 2: Math Macros (Completada)
- [x] Reemplazo de `DotProduct`, `VectorAdd`, etc. en `arch_sh4.h`.
- [x] Solución de estabilidad para PC (fallbacks estándar en `shared.h`).
- [x] Implementación optimizada y segura en `arch_sh4.h` para Dreamcast.

## ✅ Fase 3: Arch Bridge (Completada)
- [x] Implementación de `Sys_Prefetch`, `Sys_SQFlush` y `Sys_SQCopy`.
- [x] Movimiento de utilidades (`Sys_BitwiseOr`, `Sys_FloatToString`, `Sys_Microseconds`) a los backends.
- [x] Eliminación de código de Windows en `arch_pc.h`.

## 🚀 Fase 4: Hotspots del Software Renderer (En curso)
## ✅ Fase 4: Hotspots (Performance Critical) (Completada)
- [x] Optimize `src/client/refresh/soft/sw_alias.c` (MD2 Transformation via XMTRX/ftrv).
- [x] Optimize `src/client/refresh/soft/sw_bsp.c` (BSP Traversal via Prefetching).
- [x] Optimize `src/client/refresh/soft/sw_scan.c` (Rasterization via Store Queues/32-pixel unroll).
- [x] Optimize `src/client/refresh/soft/sw_misc.c` (Z-Buffer clear via SQ Sys_Memset32).

## 📋 Futuro / TODO
- [ ] **Phase 5: Agnostic Backend**:
    - [ ] Mover la lógica de SDL2 desde `client/` a `backends/` para que el motor sea agnóstico de la librería de video/entrada.
    - [ ] Implementar manejadores abstractos de entrada/sonido para DC/Linux.
- [ ] **Alineación de Estructuras**: Aplicar **`SHZ_ALIGNAS(32)`** a estructuras críticas (`mnode_t`, `mvertex_t`).
- [ ] **Sonido**: Investigar si el backend de audio puede beneficiarse de transferencias SQ para el buffer de mezcla.

---
> [!IMPORTANT]
> La arquitectura actual utiliza `common` como puente, delegando la implementación real a los backends. Esto garantiza que la PC use código estable mientras la Dreamcast aprovecha el hardware al máximo.
