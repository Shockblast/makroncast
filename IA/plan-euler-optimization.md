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

Matrix-major row-major (estándar C). `out = M * in`.

### sh4zam matrix convention

sh4zam usa **column-major**: `col[0]=(c,s,0,0), col[1]=(-s,c,0,0)` para rotación Z.

En row-major: `M_shz = [[c, -s, 0], [s, c, 0], [0, 0, 1]]`.

Quake Z rotation row-major: `M_q = [[c, s, 0], [-s, c, 0], [0, 0, 1]]`.

La relación es `M_q = M_shz^T` (transpose). Para rotaciones, la transpuesta es la inversa (rotación por -angle). Esto es intencional — Quake aplica la rotación a los vectores de cámara (world-to-model inverse), no a los modelos directamente.

---

## Lo que sh4zam YA tiene

| Categoría | Función | Firma |
|---|---|---|
| **Rotación ZYX única** | `shz_mat4x4_init_rotation_zyx` | `(mat4, zAngle, yAngle, xAngle)` |
| **Rotación XYZ única** | `shz_mat4x4_init_rotation_xyz` | `(mat4, xAngle, yAngle, zAngle)` |
| **Rotación ZYX en XMTRX** | `shz_xmtrx_init_rotation_zyx` | `(z, y, x)` — en grados |
| **Rotación eje único** | `_rotation_x/y/z` | `(mat, angle)` |
| **Transform vec3** | `shz_xmtrx_transform_point3` | `(vec3) → vec3` (FTRV) |
| **Transform vec4** | `shz_mat4x4_transform_vec4` | `(mat*, vec4) → vec4` (optimizado SH4) |
| **Mat 3×4** | `shz_mat3x4_t` | Tipo existe, **sin init_rotation** |
| **Sin/Cos** | `shz_sincosf_deg` | `(deg) → shz_sincos_t` (usa FSCA en SH4) |
| **LookAt** | `shz_mat4x4_init_lookat` | `(mat, eye, center, up)` |
| **Quat from Euler** | `shz_quat_from_angles_xyz` | Solo XYZ, no ZYX |

---

## Hot paths NO optimizados en Makroncast

### 1. `AngleVectors` — Euler angles → basis vectors

**Archivo**: `yquake2/src/common/shared/shared.c:99-135`
**Call sites**: ~10 por frame

| Archivo | Línea | Uso |
|---|---|---|
| `sw_main.c` | 1144 | `RotatedBBox` — AABB de bmodel rotado |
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

### 2. `R_RotateBmodel` — Rotación de brush models (soft renderer)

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

### 3. `R_AliasSetUpTransform` — Transform de alias models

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

Esta función ya está parcialmente acelerada: `R_ConcatTransforms` usa XMTRX via `Bridge_CPU_ConcatTransforms`. Pero la construcción de `aliasworldtransform` y `AngleVectors` siguen en C puro.

---

### 4. `R_TransformFrustum` — Transform de planos de clipping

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

## Lo que falta en sh4zam

### Tipo `shz_mat3x4_t` existe pero incompleto

El tipo existe en sh4zam pero solo tiene:
- `shz_mat3x4_transpose`
- `shz_mat3x4_inverse`
- `shz_mat3x4_inverse_unscaled`
- `shz_mat3x4_scale`
- `shz_mat3x4_transform_vec3`

**No tiene**:
- `shz_mat3x4_init_rotation_*`
- `shz_mat3x4_apply_rotation_*`

### Funciones Euler faltantes

| Función necesaria | Alternativa actual | Problema |
|---|---|---|
| `shz_mat3x4_init_rotation_zyx` | Usar `shz_mat4x4_init_rotation_zyx` + ignorar 4ª fila | Trabajo desperdiciado en 4ª fila |
| `shz_angles_to_basis(angles, &fwd, &right, &up)` | Llamar `AngleVectors` manual | No usa XMTRX, sin/cos separados |
| `shz_xmtrx_init_rotation_zyx_3x4` | Usar `shz_xmtrx_init_rotation_zyx` | Carga 4 filas cuando solo necesita 3 |
| `shz_xmtrx_transform_point3_batch(vecs[], n)` | Llamar `shz_xmtrx_transform_point3` en loop | Overhead de llamada por vértice |

### Quaternion: `shz_quat_from_angles_zyx` no existe

sh4zam tiene:
- `shz_quat_from_angles_xyz` — solo orden X-Y-Z
- `shz_quat_to_angles_xyz` — solo orden X-Y-Z

No tiene `_zyx` (yaw-pitch-roll) que es lo que Quake necesita.

---

## Propuesta de funciones para Falco

### Prioridad Alta

#### 1. `shz_mat3x4_init_rotation_zyx(mat3x4, zAngle, yAngle, xAngle)`

**Propósito**: Construir matriz de rotación 3×4 directamente, sin desperdiciar la 4ª fila.

```c
void shz_mat3x4_init_rotation_zyx(shz_mat3x4_t* m, float z, float y, float x);
```

**Uso en Makroncast**: Reemplazar todo el bloque de construcción manual de matrices 3×3/3×4 en `R_RotateBmodel`, `R_AliasSetUpTransform`, etc.

**Implementación SH4 sugerida**:
1. Cargar los 3 ángulos en registros FP
2. Usar `FSCA` para sin/cos de cada ángulo (3 pares FSCA)
3. Cargar la matriz 3×4 resultante en XMTRX (3 rows de 4 floats)
4. Storear a memoria con `shz_xmtrx_store_3x4`

#### 2. `shz_euler_angles_to_basis(angles, &forward, &right, &up)`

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

Nota: Esto asume que sh4zam usa la misma convención de signos que Quake. Si no, se puede aplicar negación a los ángulos de entrada o a los vectores de salida.

### Prioridad Media

#### 3. `shz_quat_from_angles_zyx(z, y, x)` / `shz_quat_to_angles_zyx(q)`

**Propósito**: Conversión Euler ↔ Quaternion en orden ZYX (yaw-pitch-roll).

```c
shz_quat_t shz_quat_from_angles_zyx(float z, float y, float x);
shz_vec3_t shz_quat_to_angles_zyx(shz_quat_t q);
```

**Uso en Makroncast**: Si en el futuro se migra a quaternions para entity interpolation. También útil para `shz_mat4x4_to_quat` (que ya existe pero no tiene conversión a Euler ZYX).

#### 4. `shz_xmtrx_transform_point3_batch(vecs[], count, out[])`

**Propósito**: Transformar N vértices con la misma matriz cargada en XMTRX sin recargar por vértice.

```c
void shz_xmtrx_transform_point3_batch(const shz_vec3_t* in, shz_vec3_t* out, size_t count);
```

**Uso en Makroncast**: Para batch transforms de múltiples vértices (alias models, BSP polygons).

### Prioridad Baja

#### 5. `shz_xmtrx_init_rotation_zyx_3x4(z, y, x)`

Similar a la 1 pero opera directamente en XMTRX. Ya se puede hacer con `shz_xmtrx_init_rotation_zyx` cargando solo 3 rows, pero una variante explícita 3×4 evitaría trabajo con la 4ª fila.

---

## Roadmap de implementación en Makroncast

### Fase 1: Bridge CPU — Aceleración de view basis (YA IMPLEMENTADO)

- `Bridge_CPU_LoadViewBasis(vright, vup, vpn)`
- `Bridge_CPU_TransformVector(in, out)`
- `TransformVector()` redirigido a usar la bridge
- `LoadViewBasis` llamado en cada restore de view basis

### Fase 2: Bridge CPU — Rotación desde Euler (depende de sh4zam)

- Nueva bridge function o modificaciones a las existentes
- `Bridge_CPU_LoadEntityRotation(entity_t*)` → carga rotación Euler en XMTRX
- `Bridge_CPU_RotateVector(in, out)` → transforma un vector por la rotación cargada
- Reemplazar `R_RotateBmodel` para usar XMTRX

### Fase 3: AngleVectors acceleration (depende de sh4zam propuesta #2)

- Si Falco agrega `shz_euler_angles_to_basis`:
  - Reemplazar `AngleVectors` en Makroncast por la versión sh4zam
  - Mantener fallback C en `cpu_pc.c`

### Fase 4: (Opcional) Quaternion entity rotation

- Migrar entidades de Euler a Quaternion para interpolación suave
- Usar `shz_quat_slerp` para frame interpolation
- Convertir a matriz 3×4 solo al final para rendering

---

## Resumen de ganancias potenciales

| Función | Estado actual (SH4) | Con sh4zam | Ganancia |
|---|---|---|---|
| `AngleVectors` | 6× sin/cos + 26 mul | 1× `_angles_to_basis` → FSCA + FTRV | ~10× |
| `R_RotateBmodel` | 6× sin/cos + 30 mul + 4 EntityRotate | 1× `_init_rotation_zyx` + 4× FTRV | ~8× |
| `R_AliasSetUpTransform` | AngleVectors + loop + ConcatTransforms | angles_to_basis + XMTRX concat | ~5× |
| `TransformVector` (BSP) | 3× FIPR (ya bridge) | 1× FTRV (ya bridge) | ✅ Hecho |
| `R_ConcatTransforms` | XMTRX (ya bridge) | XMTRX (sin cambios) | ✅ Hecho |
| `Bridge_CPU_TransformAliasVertex` | XMTRX FTRV | XMTRX FTRV (sin cambios) | ✅ Hecho |

---

## Contacto

Propuestas para **Falco Girgis** (autor de sh4zam):
- GitHub: `gyrovorbis/sh4zam`
- Las propuestas 1 y 2 son las más valiosas para Makroncast
- La propuesta 4 (batch transform) es nice-to-have pero no crítica
- Se puede coordinar vía issues en el repo de sh4zam o directo

---

*Documento generado el 2026-07-18*
*Investigación y análisis por el equipo de Makroncast*
