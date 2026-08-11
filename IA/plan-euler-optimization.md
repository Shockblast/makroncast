# Plan: Euler Angle Optimization via sh4zam XMTRX

## Contexto

Makroncast actualmente usa sh4zam para:
- **Macros de vector math** en `arch_sh4.h`: DotProduct, sqrtf, fabsf reemplazados por `shz_vec3_dot`, `shz_sqrtf`, `shz_fabsf`
- **XMTRX para alias models** en `cpu_dc.c`: concat de transforms 3×4 y transform de vértices vía `shz_xmtrx_transform_point3` (FTRV)
- **View-basis acceleration** (recién implementado): `Bridge_CPU_LoadViewBasis` + `Bridge_CPU_TransformVector`

Lo que **NO** está acelerado son las operaciones de **construcción de matrices de rotación desde ángulos Euler**, que Quake 2 hace manualmente en C con sin/cos separados, multiplicaciones matriciales, y sin usar el XMTRX hardware.

---

## Convención Euler de Quake 2

Quake 2 usa `ángles[PITCH|YAW|ROLL]` = `[0|1|2]`, todo en **grados**.

```c
#define PITCH 0   // up/down (Y)
#define YAW   1   // left/right (Z)
#define ROLL  2   // fall over (X)
```

La matriz de rotación compuesta es:
```
R = Rz(YAW) * Ry(PITCH) * Rx(ROLL)
```

Orden Tait-Bryan: **Z-Y-X (yaw-pitch-roll)**.

### Signos de Quake
- **YAW** (Z): positivo = giro a la izquierda (counter-clockwise desde arriba)
- **PITCH** (Y): positivo = mira hacia abajo
- **ROLL** (X): positivo = inclinación derecha

### `R_EntityRotate` (cómo se aplica la rotación en soft renderer)

En `sw_bsp.c`, la función `R_EntityRotate` aplica la matriz de rotación a un vector:

```c
void R_EntityRotate(vec3_t in) {
    vec3_t out;
    out[0] = in[0]*M[0][0] + in[1]*M[0][1] + in[2]*M[0][2];
    out[1] = in[0]*M[1][0] + in[1]*M[1][1] + in[2]*M[1][2];
    out[2] = in[0]*M[2][0] + in[1]*M[2][1] + in[2]*M[2][2];
    VectorCopy(out, in);
}
```

Row-major (estándar C). `out = M * in`.

### sh4zam matrix convention: column-major

sh4zam usa **column-major**: `col[0]=(c,s,0,0), col[1]=(-s,c,0,0)` para rotación Z.

En row-major: `M_shz = [[c, -s, 0], [s, c, 0], [0, 0, 1]]`.
Quake Z rotation row-major: `M_q = [[c, s, 0], [-s, c, 0], [0, 0, 1]]`.

`M_q = M_shz^T` (transpose). Para rotaciones, la transpuesta es la inversa (rotación por -angle).

---

## Lo que sh4zam YA tiene

### 3x4 XMTRX Functions (YA implementadas por Falco)

Falco implementó todo lo que prometió en la issue. Las funciones existen y tienen assembly SH4 optimizado:

| Función | Ubicación | Assembly SH4 |
|---|---|---|
| `shz_xmtrx_load_3x4(mat3x4*)` | `shz_xmtrx.inl.h:151` | `shz_xmtrx_sh4.inl.h:697` |
| `shz_xmtrx_store_3x4(mat3x4*)` | `shz_xmtrx.inl.h:241` | `shz_xmtrx_sh4.inl.h:964` |
| `shz_xmtrx_apply_3x4(mat3x4*)` | `shz_xmtrx.inl.h:528` | `shz_xmtrx_sh4.inl.h:1805` |
| `shz_xmtrx_load_apply_store_3x4(out, m1, m2)` | `shz_xmtrx.inl.h:863` | `shz_xmtrx_sh4.inl.h:22` |

`shz_xmtrx_load_apply_store_3x4` computa `out = m1 * m2` en una sola operación SH4:
1. `load(m1)` → XMTRX
2. `apply(m2)` → XMTRX = XMTRX * m2
3. `store(out)` → memoria

**Makroncast ya la usa** en `cpu_dc.c` para `Bridge_CPU_ConcatTransforms`.

### `shz_xmtrx_load_rows_3x4` - carga directa row-major

```c
shz_xmtrx_load_rows_3x4(row0_vec4, row1_vec4, row2_vec4);
```

Carga 3 `vec4` como filas, internamente los transpone a columnas en el XMTRX. Ya usada por:
- `Bridge_CPU_LoadAliasTransform` (row-major → column-major via cast a vec4*)
- `Bridge_CPU_LoadViewBasis` (recién implementado)

### Otras funciones relevantes ya existentes

| Categoría | Función | Firma |
|---|---|---|
| **Rotación ZYX única** | `shz_mat4x4_init_rotation_zyx` | `(mat4, zAngle, yAngle, xAngle)` |
| **Rotación ZYX en XMTRX** | `shz_xmtrx_init_rotation_zyx` | `(z, y, x)` |
| **Rotación eje único** | `_rotation_x/y/z` | `(mat, angle)` |
| **Transform vec3** | `shz_xmtrx_transform_point3` | `(vec3) → vec3` (FTRV) |
| **Transform vec4** | `shz_mat4x4_transform_vec4` | `(mat*, vec4) → vec4` (optimizado SH4) |
| **Sin/Cos batch** | `shz_sincosf_deg` | `(deg) → shz_sincos_t` (usa FSCA en SH4) |
| **LookAt** | `shz_mat4x4_init_lookat` | `(mat, eye, center, up)` |
| **Mat 3×4 type** | `shz_mat3x4_t` | `elem2D[4][3]` column-major |
| **Named fields 3×4** | `.left, .up, .forward, .pos` | Cada uno es `shz_vec3_t` |
| **Quat from Euler** | `shz_quat_from_angles_xyz` | Solo orden X-Y-Z |
| **Quat to Euler** | `shz_quat_to_angles_xyz` | Solo orden X-Y-Z |
| **Batch dot2** | `shz_vec3_dot2`, `shz_vec3_dot3` | Optimizado SH4 FIPR |
| **Quat transform** | `shz_quat_transform_vec3` | Optimizado SH4 |

### Mecánica de `shz_xmtrx_apply_3x4` (por qué funciona en pipeline)

El assembly SH4 intercala `fmov.s` (carga de memoria) con `ftrv` (multiplicación XMTRX):

```asm
fmov.s    @%[mat]+, fr4
fmov.s    @%[mat]+, fr5
ftrv      xmtrx, fv0       ; Mientras carga, ¡ya transforma!
fmov.s    @%[mat]+, fr6
```

Esto es intencional - aprovecha el pipeline del SH4 para solapar carga y cómputo.
`apply_3x4` computa: `XMTRX_new = XMTRX_old * mat` (post-multiply column-major).

### Row-major ↔ Column-major: el workaround necesario

Quake usa `float[3][4]` row-major. sh4zam usa `shz_mat3x4_t` = `float[4][3]` column-major.
La multiplicación `out = in1 * in2` (row-major) se implementa como:

```c
// Transpone entrada: row-major → column-major
for (c = 0; c < 4; c++)
    for (r = 0; r < 3; r++) {
        m1.elem2D[c][r] = in1[r][c];
        m2.elem2D[c][r] = in2[r][c];
    }

// Multiplica en column-major (via XMTRX)
shz_xmtrx_load_apply_store_3x4(&m3, &m1, &m2);

// Transpone salida: column-major → row-major
for (r = 0; r < 3; r++)
    for (c = 0; c < 4; c++)
        out[r][c] = m3.elem2D[c][r];
```

Esto produce `out = in1 * in2` correctamente. La demostración:
- `m1 = in1^T`, `m2 = in2^T` (transposiciones)
- `m3 = m1 * m2` (column-major) = `in1^T * in2^T`
- `m3[c][r] = sum_k in1[r][k] * in2[k][c]`
- `out[r][c] = m3[c][r] = sum_k in1[r][k] * in2[k][c]` ← definición de `in1 * in2` en row-major

### Tipo `shz_mat3x4_t`: layout y named fields

```c
typedef struct shz_mat3x4 {
    union {
        float      elem2D[4][3];  // [col][row]
        shz_vec3_t col[4];
        struct {
            shz_vec3_t left;      // columna 0
            shz_vec3_t up;        // columna 1
            shz_vec3_t forward;   // columna 2
            shz_vec3_t pos;       // columna 3 (translation)
        };
    };
} shz_mat3x4_t;
```

Notar: `.left/up/forward/pos` siguen la convención column-major de sh4zam,
NO la convención row-major de Quake. No hay mapeo 1:1 directo.

---

## Hot paths NO optimizados en Makroncast

### 1. `AngleVectors` - Euler angles → basis vectors

**Archivo**: `yquake2/src/common/shared/shared.c:99-135`
**Call sites**: ~10 por frame

| Archivo | Línea | Uso |
|---|---|---|
| `sw_main.c` | 1144 | `RotatedBBox` - AABB de bmodel rotado |
| `sw_misc.c` | 346 | Cámara soft renderer |
| `sw_alias.c` | 364 | Basis de entidad alias |
| `sw_alias.c` | 739 | Vertex lerping MD2 |
| `gl1_main.c` | 646 | Cámara GL |
| `gl1_mesh.c` | 129/425 | Vertex lerping + bbox culling GL |
| `gl1_surf.c` | 1022 | Brush model rendering GL |
| `collision.c` | 588/1156/1177 | Collision detection |

**Implementación actual**:
```c
void AngleVectors(const vec3_t angles, vec3_t forward, vec3_t right, vec3_t up) {
    float sr, sp, sy, cr, cp, cy;
    sy = sin(angles[YAW] * DEG2RAD);   cy = cos(angles[YAW] * DEG2RAD);
    sp = sin(angles[PITCH] * DEG2RAD); cp = cos(angles[PITCH] * DEG2RAD);
    sr = sin(angles[ROLL] * DEG2RAD);  cr = cos(angles[ROLL] * DEG2RAD);

    forward[0] = cp * cy;
    forward[1] = cp * sy;
    forward[2] = -sp;

    right[0] = (-1 * sr * sp * cy + -1 * cr * -sy);
    right[1] = (-1 * sr * sp * sy + -1 * cr * cy);
    right[2] = -1 * sr * cp;

    up[0] = (cr * sp * cy + -sr * -sy);
    up[1] = (cr * sp * sy + -sr * cy);
    up[2] = cr * cp;
}
```

**Costo**: 6 llamadas sin/cos + ~20 mul + ~6 add por llamado.

---

### 2. `R_RotateBmodel` - Rotación de brush models (soft renderer)

**Archivo**: `sw_bsp.c:75-147`

Construye 3 matrices 3×3 separadas (Yaw, Pitch, Roll), las concatena con `R_ConcatRotations` (2 concats), y transforma 4 vectores (modelorg, vpn, vright, vup) con `R_EntityRotate`.

```c
void R_RotateBmodel(const entity_t *currententity) {
    // 1. YAW (Z)
    angle = currententity->angles[YAW] * M_PI*2 / 360;
    s = sin(angle); c = cos(angle);
    temp1[0][0]=c; temp1[0][1]=s; temp1[0][2]=0;
    temp1[1][0]=-s; temp1[1][1]=c; temp1[1][2]=0;
    temp1[2][0]=0; temp1[2][1]=0; temp1[2][2]=1;

    // 2. PITCH (Y)
    angle = currententity->angles[PITCH] * M_PI*2 / 360;
    s = sin(angle); c = cos(angle);
    temp2[0][0]=c; temp2[0][1]=0; temp2[0][2]=-s;
    temp2[1][0]=0; temp2[1][1]=1; temp2[1][2]=0;
    temp2[2][0]=s; temp2[2][1]=0; temp2[2][2]=c;

    R_ConcatRotations(temp2, temp1, temp3);  // Pitch * Yaw

    // 3. ROLL (X)
    angle = currententity->angles[ROLL] * M_PI*2 / 360;
    s = sin(angle); c = cos(angle);
    temp1[0][0]=1; temp1[0][1]=0; temp1[0][2]=0;
    temp1[1][0]=0; temp1[1][1]=c; temp1[1][2]=s;
    temp1[2][0]=0; temp1[2][1]=-s; temp1[2][2]=c;

    R_ConcatRotations(temp1, temp3, entity_rotation);  // Roll * (Pitch * Yaw)

    // 4. Apply to 4 vectors
    R_EntityRotate(modelorg);
    R_EntityRotate(vpn);
    R_EntityRotate(vright);
    R_EntityRotate(vup);
}
```

**Costo**: 6 sin/cos + 18 mul + 6 add solo para matrices + 4 transformaciones de vector (12 mul + 8 add).

---

### 3. `R_AliasSetUpTransform` - Transform de alias models

**Archivo**: `sw_alias.c:353-420`

```c
static void R_AliasSetUpTransform(const entity_t *currententity) {
    AngleVectors(currententity->angles, s_alias_forward, s_alias_right, s_alias_up);

    memset(aliasworldtransform, 0, sizeof(aliasworldtransform));
    for (i = 0; i < 3; i++) {
        aliasworldtransform[i][0] = s_alias_forward[i];
        aliasworldtransform[i][1] = -s_alias_right[i];
        aliasworldtransform[i][2] = s_alias_up[i];
    }
    aliasworldtransform[0][3] = currententity->origin[0] - r_origin[0];
    aliasworldtransform[1][3] = currententity->origin[1] - r_origin[1];
    aliasworldtransform[2][3] = currententity->origin[2] - r_origin[2];

    // + view matrix build + concat transforms
}
```

**Costo**: `AngleVectors` (completo) + loop manual + setup view matrix + `R_ConcatTransforms`.

`R_ConcatTransforms` ya usa XMTRX via `Bridge_CPU_ConcatTransforms`. Pero la construcción de `aliasworldtransform` y `AngleVectors` siguen en C puro.

---

### 4. `R_TransformFrustum` - Transform de planos de clipping

**Archivo**: `sw_misc.c:146-169`

```c
void R_TransformFrustum(void) {
    for (i = 0; i < 4; i++) {
        v[0] = screenedge[i].normal[2];
        v[1] = -screenedge[i].normal[0];
        v[2] = screenedge[i].normal[1];

        view_clipplanes[i].normal[0] = v[1]*vright[0] + v[2]*vup[0] + v[0]*vpn[0];
        view_clipplanes[i].normal[1] = v[1]*vright[1] + v[2]*vup[1] + v[0]*vpn[1];
        view_clipplanes[i].normal[2] = v[1]*vright[2] + v[2]*vup[2] + v[0]*vpn[2];

        view_clipplanes[i].dist = DotProduct(modelorg, view_clipplanes[i].normal);
    }
}
```

Tiene un swizzle distinto (`v[1]*vright + v[2]*vup + v[0]*vpn`), no es un matrix*vec directo. Se llama pocas veces por frame, no vale la pena optimizar ahora.

---

### 5. GL renderer: `R_RotateForEntity`

**Archivo**: `gl1_main.c:77-85`

```c
void R_RotateForEntity(entity_t *e) {
    glTranslatef(e->origin[0], e->origin[1], e->origin[2]);
    glRotatef(e->angles[1], 0, 0, 1);    // YAW
    glRotatef(-e->angles[0], 0, 1, 0);    // PITCH (negated)
    glRotatef(-e->angles[2], 1, 0, 0);    // ROLL (negated)
}
```

Delegado a OpenGL fixed-function. No aplica optimización CPU.

---

## Lo que todavía falta en sh4zam (para Makroncast)

### Ya implementado por Falco ✅ - no pedir otra vez

- `shz_xmtrx_load_3x4` - carga shz_mat3x4_t a XMTRX
- `shz_xmtrx_apply_3x4` - post-multiply XMTRX por shz_mat3x4_t
- `shz_xmtrx_store_3x4` - store XMTRX a shz_mat3x4_t
- `shz_xmtrx_load_apply_store_3x4` - concat dos shz_mat3x4_t en XMTRX

### Todavía no implementado

| Función necesaria | Alternativa actual | Problema |
|---|---|---|
| `shz_euler_angles_to_basis(angles, &fwd, &right, &up)` | Llamar `AngleVectors` en C puro | No usa FSCA ni XMTRX |
| `shz_mat3x4_init_rotation_zyx(mat3x4, z, y, x)` | Usar `shz_mat4x4_init_rotation_zyx` + copiar | Trabajo desperdiciado en 4ª fila |
| `shz_quat_from_angles_zyx(z, y, x)` | Solo existe `_xyz` | Orden ZYX = yaw-pitch-roll |
| `shz_quat_to_angles_zyx(q)` | Solo existe `_xyz` | Orden ZYX = yaw-pitch-roll |
| `shz_xmtrx_transform_point3_batch(in[], out[], n)` | Llamar `_transform_point3` en loop | Overhead de llamada por vértice |

---

## Propuesta de funciones para Falco

### Prioridad Alta

#### 1. `shz_euler_angles_to_basis(angles, &forward, &right, &up)`

**Propósito**: Reemplazar `AngleVectors` completo con una sola llamada inline.

```c
void shz_euler_angles_to_basis(shz_vec3_t angles,
    shz_vec3_t* forward, shz_vec3_t* right, shz_vec3_t* up);
```

**Uso en Makroncast**: ~10 call sites de `AngleVectors` optimizados.

**Implementación SH4 sugerida**:
1. `shz_xmtrx_init_rotation_zyx(angles.z, angles.y, angles.x)`
2. `forward = shz_xmtrx_transform_point3(vec3(1,0,0))`
3. `right = shz_xmtrx_transform_point3(vec3(0,-1,0))` (negated per Quake convention)
4. `up = shz_xmtrx_transform_point3(vec3(0,0,1))`

Nota: Quake tiene una convención de signos particular. Los ángulos de entrada o los vectores de salida pueden necesitar negación.

#### 2. `shz_mat3x4_init_rotation_zyx(mat3x4, zAngle, yAngle, xAngle)`

**Propósito**: Construir matriz de rotación 3×4 directamente, sin desperdiciar la 4ª fila.

```c
void shz_mat3x4_init_rotation_zyx(shz_mat3x4_t* m, float z, float y, float x);
```

**Uso en Makroncast**: Reemplazar construcción manual de matrices 3×3/3×4 en `R_RotateBmodel`, `R_AliasSetUpTransform`, etc.

**Alternativa actual**: `shz_xmtrx_init_rotation_zyx` (carga 4×4 completa en XMTRX, más trabajo del necesario).

### Prioridad Media

#### 3. `shz_quat_from_angles_zyx(z, y, x)` / `shz_quat_to_angles_zyx(q)`

**Propósito**: Conversión Euler ↔ Quaternion en orden ZYX (yaw-pitch-roll).

```c
shz_quat_t shz_quat_from_angles_zyx(float z, float y, float x);
shz_vec3_t shz_quat_to_angles_zyx(shz_quat_t q);
```

**Uso en Makroncast**: Si en el futuro se migra a quaternions para entity interpolation.

#### 4. `shz_xmtrx_transform_point3_batch(vecs[], count, out[])`

**Propósito**: Transformar N vértices con la misma matriz cargada en XMTRX sin recargar por vértice.

```c
void shz_xmtrx_transform_point3_batch(const shz_vec3_t* in, shz_vec3_t* out, size_t count);
```

**Uso en Makroncast**: Para batch transforms de múltiples vértices (alias models, BSP polygons).

### Prioridad Baja

#### 5. Variante row-major 3×4 directa

Falco preguntó si necesitábamos load/apply/store para row-major. Hoy hacemos la transposición en C. Una función que acepte `float[3][4]` row-major directamente ahorraría el loop de transposición:

```c
void shz_xmtrx_load_rowmajor_3x4(const float mat[3][4]);
void shz_xmtrx_apply_rowmajor_3x4(const float mat[3][4]);
```

---

## Roadmap de implementación en Makroncast

### Fase 1: Bridge CPU - Aceleración de view basis (YA IMPLEMENTADO)

- `Bridge_CPU_LoadViewBasis(vright, vup, vpn)`
- `Bridge_CPU_TransformVector(in, out)`
- `TransformVector()` redirigido a usar la bridge
- `LoadViewBasis` llamado en cada restore de view basis

### Fase 2: Bridge CPU - Rotación desde Euler (depende de Falco)

- Si Falco agrega `shz_euler_angles_to_basis`:
  - Nueva bridge `Bridge_CPU_LoadEntityRotation(entity_t*)`
  - Reemplazar `AngleVectors` en Makroncast
  - Mantener fallback C en `cpu_pc.c`

### Fase 3: R_RotateBmodel vía XMTRX

- Usar `shz_xmtrx_init_rotation_zyx` + `shz_xmtrx_transform_point3` para reemplazar toda la lógica manual
- Reemplazar `R_EntityRotate` por llamadas XMTRX directas

### Fase 4: (Opcional) Quaternion entity rotation

- Migrar entidades de Euler a Quaternion para interpolación suave
- Usar `shz_quat_slerp` para frame interpolation
- Convertir a matriz 3×4 solo al final para rendering

---

## Resumen de ganancias potenciales

| Función | Estado actual (SH4) | Potencial con sh4zam | Ganancia |
|---|---|---|---|
| `AngleVectors` | 6× sin/cos + 26 mul | 1× `angles_to_basis` → FSCA + FTRV | ~10× |
| `R_RotateBmodel` | 6× sin/cos + 30 mul + 4 EntityRotate | 1× `init_rotation_zyx` + 4× FTRV | ~8× |
| `R_AliasSetUpTransform` | AngleVectors + loop + ConcatTransforms | angles_to_basis + XMTRX concat | ~5× |
| `TransformVector` (BSP) | 3× FIPR (ya bridge) | 1× FTRV (ya bridge) | ✅ Hecho |
| `R_ConcatTransforms` | XMTRX (ya bridge) | XMTRX via `load_apply_store_3x4` | ✅ Hecho |
| `Bridge_CPU_TransformAliasVertex` | XMTRX FTRV | XMTRX FTRV (sin cambios) | ✅ Hecho |

---

## Historial de contacto con Falco

- **Fecha**: Conversación previa a la release de las funciones 3x4
- **Pedido original**: `shz_xmtrx_load_3x4`, `shz_xmtrx_apply_3x4`, `shz_xmtrx_store_3x4`
- **Respuesta de Falco**: "Interesting... I'll open a ticket and see if I can find some time to hand-roll you these ASM routines"
- **Estado actual**: ✅ Implementado y disponible en sh4zam
- **Bug reportado**: Valores corruptos con matrices row-major - resuelto (era inherente a la diferencia row-major vs column-major, no un bug de sh4zam)

---

## Contacto

Propuestas para **Falco Girgis** (autor de sh4zam):
- GitHub: `gyrovorbis/sh4zam`
- Las propuestas 1 y 2 (`euler_angles_to_basis`, `mat3x4_init_rotation_zyx`) son las más valiosas para Makroncast
- Issue tracker: https://github.com/gyrovorbis/sh4zam/issues

---

*Documento generado el 2026-07-18*
*Última actualización: 2026-07-18 - Agregado estado real de implementación de funciones 3x4 en sh4zam*
*Investigación y análisis por el equipo de Makroncast*
