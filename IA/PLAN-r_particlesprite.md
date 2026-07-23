# Plan: `r_particlesprite` cvar

## Goal

Permitir reemplazar la textura procedural de partículas (16×16 soft dot) por
sprites PCX cargados desde `pics/`, controlado por cvar.

```
r_particlesprite 0  →  dot procedural (default, idéntico a hoy)
r_particlesprite 1  →  pics/particle8.pcx  (8×8)
r_particlesprite 2  →  pics/particle16.pcx (16×16)
```

---

## Problemas detectados durante la investigación

### 1. UV coordinates en `R_DrawParticles2`

El path de triángulos texturados usa UV con **inset de 1 pixel**:

```c
// gl1_main.c:425-426
tex[index_tex++] = 0.0625f;   // = 1/16
tex[index_tex++] = 0.0625f;
// ...
tex[index_tex++] = 1.0625f;   // = 1 + 1/16
```

Esto asume textura **16×16** con borde transparente de 1px, para que el
bilinear filter no se coma el borde. Con un sprite PCX cargado de tamaño
arbitrario (8×8, 16×16, etc.) estos UVs están **equivocados**.

**Solución**: cambiar UVs a `0.0f`/`1.0f` cuando se usa sprite cargado
(`r_particlesprite != 0`). Se puede hacer con un flag simple en
`R_DrawParticles2` o calculando según el ancho de `r_particletexture`.

### 2. Software renderer no usa texturas para partículas

`sw_part.c` dibuja partículas como cuadrados de color indexado directamente
en el framebuffer — no usa `r_particletexture`. El cvar sería **no-op** en
modo software. No hay crash, simplemente se ignora.

### 3. PCX alpha es 1-bit

Índice de paleta 255 → alpha=0 (transparente), todo lo demás → alpha=255
(opaco). Esto da bordes **duros**, no hay fade suave como el procedural.
Es aceptable si el sprite se diseña con eso en mente (dithering manual, o
forma recortada).

### 4. `r_particletexture` solo existe en GL

Definido en `gl1_main.c:42`. No existe en el software renderer. El cvar
se registra como `r_` (compartido) pero el SW lo ignora silenciosamente.

---

## Archivos a modificar

### 1. `src/client/refresh/r_shared.h`

Agregar declaración del cvar entre los otros `r_` cvars:

```c
extern cvar_t *r_particlesprite;   // 0=procedural, 1=particle8.pcx, 2=particle16.pcx
```

### 2. `src/client/refresh/r_cvar.c`

Agregar definición y registro:

```c
cvar_t *r_particlesprite;
// ...
r_particlesprite = ri.Cvar_Get("r_particlesprite", "0", CVAR_ARCHIVE);
```

### 3. `src/client/refresh/gl1/gl1_misc.c` — `R_InitParticleTexture()`

Modificar la función para que según el cvar cargue un PCX o genere el
procedural:

```
r_particlesprite == 0:
    → generar procedural 16×16 como hoy (100% compat, mismo código)

r_particlesprite == 1:
    → image = R_FindImage("pics/particle8.pcx", it_sprite)
    → si image != NULL: r_particletexture = image
    → si image == NULL: fallback a procedural (log warning)

r_particlesprite == 2:
    → image = R_FindImage("pics/particle16.pcx", it_sprite)
    → si image != NULL: r_particletexture = image
    → si image == NULL: fallback a procedural (log warning)
```

`R_FindImage` ya hace caching — si el archivo ya fue cargado antes
devuelve la misma textura. Si no existe, devuelve NULL.

### 4. `src/client/refresh/gl1/gl1_main.c` — `R_DrawParticles2()`

Cambiar los UV de `0.0625f`/`1.0625f` a `0.0f`/`1.0f` cuando se usa
sprite cargado.

Opción A: un flag global `qboolean r_particlesprite_loaded`
Opción B: directamente comparar `r_particlesprite->value != 0`
Opción C: calcular según `r_particletexture->width` (si != 16, usar 0.0/1.0)

**Recomendación**: Opción A o B. La C es frágil si alguien crea un PCX
16×16 sin borde.

### 5. `src/client/refresh/gl1/gl1_main.c` — `RI_BeginFrame()`

Agregar `r_particlesprite->modified` al bloque existente:

```c
if (gl1_particle_square->modified || r_particlesprite->modified)
{
    if (gl_config.pointparameters)
    {
        // GL_POINTS path (no texture used)
        if (gl1_particle_square->value)
            glDisable(GL_POINT_SMOOTH);
        else
            glEnable(GL_POINT_SMOOTH);
    }
    else
    {
        R_InitParticleTexture();
    }
    gl1_particle_square->modified = false;
    r_particlesprite->modified = false;
}
```

---

## Archivos a crear

```
pics/particle8.pcx   — 8×8, 8-bit paletizado, fondo index 255 (transparente)
pics/particle16.pcx  — 16×16, idem
```

Van dentro del `.pak` o como archivos sueltos en `baseq2/pics/`.

---

## Orden de implementación

1. Registrar cvar en `r_shared.h` + `r_cvar.c`
2. Modificar `R_InitParticleTexture()` en `gl1_misc.c`
3. Agregar `r_particlesprite->modified` en `RI_BeginFrame()` en `gl1_main.c`
4. Ajustar UVs en `R_DrawParticles2()` en `gl1_main.c`
5. Crear PCX de prueba
6. Compilar y testear

---

## Preguntas abiertas

- ¿El software renderer debería también soportar sprites de partículas?
  Requeriría modificar `sw_part.c` para leer `r_particletexture->pixels[0]`
  y usarlo como máscara de forma (en lugar del cuadrado actual).
  Implica acceso a `image_t` desde un módulo que hoy no lo usa.

- ¿Hace falta un modo 3+ para path custom vía string?
  Por ahora integer con 3 modos alcanza.
