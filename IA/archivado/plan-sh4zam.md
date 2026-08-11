# Plan: SH4ZAM - Abstraer XMTRX y asegurar macros

## Alcance

SH4ZAM se usa en dos niveles: macros vectoriales (ya abstraídas via `shared.h`)
y llamadas XMTRX directas (con `#ifdef PLATFORM_DC` esparcidos).

Este plan **no toca** las macros (`DotProduct`, `VectorSubtract`, etc.) - ya
están correctamente abstraídas via `#ifndef` entre `shared.h` y `arch_sh4.h`.
Solo se aborda XMTRX y los `#ifndef` faltantes.

## Problemas

| Prioridad | Problema | Archivos |
|-----------|----------|----------|
| 🟢 **LOW** | `sqrtf`/`fabsf` sin guard `#ifndef` | `arch_sh4.h:29-30` |
| 🟢 **LOW** | XMTRX con `#ifdef PLATFORM_DC` en shared.c | `shared.c:28-45` |
| 🟢 **LOW** | XMTRX con `#ifdef PLATFORM_DC` en sw_alias.c | `sw_alias.c:433-471` |
| 🟢 **NOTE** | SH4ZAM linkea código no usado | `Makefile:99` (dejar igual) |

## Fase 1: `#ifndef` guards para `sqrtf`/`fabsf`

**Archivo:** `src/backends/cpu/arch_sh4.h:29-30`

```c
#ifndef sqrtf
#define sqrtf(x) shz_sqrtf(x)
#endif
#ifndef fabsf
#define fabsf(x) shz_fabsf(x)
#endif
```

Alinea con el patrón de `DotProduct`/`VectorSubtract` en `shared.h`.

## Fase 2: Bridge para XMTRX

### 2.1 `bridge_cpu.h` - Declarar funciones

```c
void Bridge_CPU_ConcatTransforms(const float in1[3][4],
                                  const float in2[3][4],
                                  float out[3][4]);

void Bridge_CPU_LoadAliasTransform(const float aliastransform[3][4]);
void Bridge_CPU_TransformAliasVertex(const float vert[3], float out[3]);
```

### 2.2 `cpu_main.c` - Implementación PC

```c
void Bridge_CPU_ConcatTransforms(const float in1[3][4],
                                  const float in2[3][4],
                                  float out[3][4]) {
#if defined(PLATFORM_DC)
    int r, c;
    shz_mat3x4_t m1, m2, m3;
    for (c = 0; c < 4; c++)
        for (r = 0; r < 3; r++) {
            m1.elem2D[c][r] = in1[r][c];
            m2.elem2D[c][r] = in2[r][c];
        }
    shz_xmtrx_load_apply_store_3x4(&m3, &m1, &m2);
    for (r = 0; r < 3; r++)
        for (c = 0; c < 4; c++)
            out[r][c] = m3.elem2D[c][r];
#else
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 4; j++) {
            out[i][j] = in1[i][0] * in2[0][j] +
                        in1[i][1] * in2[1][j] +
                        in1[i][2] * in2[2][j];
        }
#endif
}
```

### 2.3 `cpu_dc.c` - Dependencia SH4ZAM explícita

```c
void Bridge_CPU_ConcatTransforms(...) {
    // implementación SH4ZAM (igual que la de cpu_main.c bajo #ifdef)
}
void Bridge_CPU_LoadAliasTransform(...) {
    // DC: shz_xmtrx_load_rows_3x4
    // PC: guarda matriz internamente para TransformAliasVertex
}
void Bridge_CPU_TransformAliasVertex(...) {
    // DC: shz_xmtrx_transform_point3
    // PC: DotProduct + translate con matriz guardada por LoadAliasTransform
}
```

Nota: `cpu_dc.c` ya incluye `../bridge_cpu.h`. No necesita incluir sh4zam
directamente - `arch_sh4.h` (incluido vía `common.h`) ya provee los tipos
y funciones de SH4ZAM a toda la unidad de compilación.

### 2.4 `shared.c` - Simplificar

Reemplazar:

```c
#ifdef PLATFORM_DC
    shz_xmtrx_load_apply_store_3x4(&m3, &m1, &m2);
#else
    R_ConcatTransforms_Original(in1, in2, out);
#endif
```

Por:

```c
Bridge_CPU_ConcatTransforms(in1, in2, out);
```

Eliminar el Tier 3 override (`#define R_ConcatTransforms ...`). El archivo
vuelve a ser un include directo de yquake2 sin overrides.

### 2.5 `sw_alias.c` - Simplificar

Reemplazar:

```c
#ifdef PLATFORM_DC
    shz_xmtrx_load_rows_3x4(...);
    for (...) {
        shz_xmtrx_transform_point3(...);
    }
#else
    fv->xyz[0] = DotProduct(...) + ...;
    fv->xyz[1] = ...;
    fv->xyz[2] = ...;
#endif
```

Por:

```c
Bridge_CPU_LoadAliasTransform(aliastransform);
for (...) {
    Bridge_CPU_TransformAliasVertex(lerped_vert, fv->xyz);
}
```

## Resumen de cambios

| Archivo | Cambio |
|---------|--------|
| `src/backends/cpu/arch_sh4.h` | `#ifndef` guards para `sqrtf`/`fabsf` |
| `src/backends/bridge_cpu.h` | +3 funciones XMTRX |
| `src/backends/cpu/cpu_main.c` | Implementación PC de las 3 |
| `src/backends/cpu/cpu_dc.c` | Implementación DC de las 3 (usa SH4ZAM) |
| `src/common/shared/shared.c` | Eliminar `#ifdef`, eliminar override Tier 3 |
| `src/client/refresh/soft/sw_alias.c` | Eliminar `#ifdef`, usar bridge |

## Sobre las macros que no pasan por el bridge

`DotProduct`, `VectorSubtract`, etc. **ya están abstraídas** por `shared.h`:

```
Engine code → DotProduct(x,y)
                  │
      ┌───────────┴───────────┐
      ▼                       ▼
  PC (shared.h):          DC (arch_sh4.h):
  x[0]*y[0]+...           shz_vec3_dot(...)
```

No necesitan bridge porque el `#ifndef` en `shared.h` ya permite que cada
plataforma defina su versión. La única razón para bridgearlas sería si
quisieramos que PC también usara `shz_vec3_dot` (no queremos - el SW fallback
tiene edge cases problemáticos). Se mantienen como están.
