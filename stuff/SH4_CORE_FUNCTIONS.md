# SH-4 Core Optimizations & Helpers

Este documento registra las funciones críticas creadas o adaptadas específicamente para maximizar el rendimiento y la estabilidad en el hardware de la Dreamcast (SH-4).

---

## 1. `Com_BitwiseOr_Unrolled`
**Ubicación:** `src/common/shared/shared.c`

### Descripción
Realiza una operación lógica OR entre dos arrays de enteros de 32 bits, optimizada para el sistema de visibilidad (PVS).

### Por qué existe (Justificación SH-4)
*   **Loop Unrolling (128-bit)**: El bucle procesa 4 elementos (`int32_t`) por iteración. Esto reduce el overhead del salto del bucle y permite que el compilador aproveche mejor el pipeline de ejecución de la SH-4.
*   **Cache Locality**: Al procesar bloques de 32 bytes (cuando se alinea), se maximiza el provecho de las líneas de caché de la SH-4.
*   **Uso**: Es fundamental para la descompresión y mezcla de los clusters de visibilidad en el motor de Quake II.

---

## 2. `Q_ftos`
**Ubicación:** `src/common/shared/shared.c`

### Descripción
Convierte un número de punto flotante (`float`) a una cadena de texto (`string`) con precisión ajustable, sin depender de `%f` en `printf`.

### Por qué existe (Justificación SH-4)
*   **FPU Stability**: Las librerías estándar (`sprintf`, `printf`) en algunos toolchains de Dreamcast pueden ser inestables o corruptas cuando se trata de flotantes debido a los modos de la FPU (FPSCR).
*   **Integer Math**: Utiliza aritmética de enteros para separar la parte decimal de la fraccionaria, evitando errores de redondeo extraños del hardware.
*   **Circular Buffers**: Implementa un sistema de 4 buffers estáticos circulares (estilo `va()`), lo que permite usar hasta 4 llamadas a `Q_ftos` en una sola línea de `Com_Printf` sin que se sobreescriban los resultados.

---

## Próximas Adiciones
*(Para ser llenado según se muevan más funciones de 'OLD')*
