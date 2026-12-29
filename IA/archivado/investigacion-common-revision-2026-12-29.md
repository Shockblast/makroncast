# Revisión de `src/common` — bugs y optimizaciones (2026-12-29)

Área: `src/common/` (incluye `common/shared/` y cabeceras de `common/header/`).
Objetivo: auditoría de corrección, seguridad y rendimiento en SH-4/Dreamcast,
con foco en rutas calientes (`collision.c`, `pmove.c`, `shared.c`, `cmdparser.c`).

Estado: **cerrado en código — lotes 1–4 aplicados y compilados (PC/DC debug y release)**
(ver *Estado de cierre*).
Cada hallazgo tiene un ID (`B*` = bug/riesgo, `O*` = optimización) para ir
cerrándolos uno a uno.

---

## Hoja de ruta

| ID | Tipo | Archivo principal | Resumen | Prioridad | Estado |
|----|------|-------------------|---------|-----------|--------|
| B1 | Bug/perf DC | `collision.c`, `pmove.c`, `frame.c`, `shared.h` | Operaciones `double` en rutas calientes (FPSCR.PR / FTRV-FIPR + coste SH-4) | Alta | Hecho |
| B2 | Bug memoria | `collision.c` | Overflow de `dcname[MAX_QPATH]` en `CM_TryLoadMCBSP` | Alta | Hecho |
| B3 | Bug stack/perf | `collision.c` | `int leafs[1024]` (4 KB) en el stack de cada `CM_BoxTrace` | Alta | Hecho |
| B4 | Bug memoria | `shared.c` | `Q_strdel` lee `n-1` bytes fuera del buffer | Media (latente) | Hecho |
| B5 | Bug lógico | `cmdparser.c` | `Cmd_MacroExpandString` sobreestima `len` tras expandir | Media | Hecho |
| B6 | Bug crash | `memory.h`, `movemsg.c` | `SZ_GetSpace` devuelve NULL y `MSG_Write*` lo desreferencia | Alta | Hecho |
| B7 | Bug lógico | `cmdparser.c` | `Cmd_AddCommand` elimina comando en colisión con cvar en vez de fallar | Media | Hecho |
| B8 | Bug validación | `vmusave.c` | `mkvl_parse` no aplica topes de counts; `mkvl_payload_len` no comprueba punteros | Media/Alta | Hecho |
| B9 | Bug memoria | `collision.c` | OOB read en `CM_DecompressVis`; `CM_ClusterPVS/PHS` sin guardas de vis | Media | Hecho |
| B10 | Bug límites | `collision.c` | Off-by-one en áreas/portales (`CM_SetAreaPortalState`, `CM_AreasConnected`, `CM_WriteAreaBits`) | Media | Hecho |
| B11 | Verificado (intencional) | `collision.c` | Cache de `CM_LoadMap` solo retorna en `clientload`; server recarga mismo mapa | Media | Cerrado (intencional) |
| B12 | Hardening | `collision.c` | `headnode` negativo / children MCB sin validar rango | Media | Hecho |
| B13 | Menores | varios | `Q_log2` (-1), `assert("...")`, strings vacíos, aliasing, `usec` overflow, dedicado | Baja | Hecho |
| O1 | Optimización | `collision.c` | Fast-path axial en `CM_ClipBoxToBrush` / `CM_TestBoxInBrush` | Alta | Hecho |
| O2 | Optimización | `shared.h`, `shared.c` | `Little*`/`Big*` por puntero a función → inline/macro endian | Media | Hecho |
| O3 | Optimización | `cmdparser.c` | `Cmd_TokenizeString`: evitar malloc/free por token | Media | Hecho |
| O4 | Optimización | `cmdparser.c` | Fast-path de `Cmd_MacroExpandString` + ahorrar 2 KB stack | Media | Hecho |
| O5 | Optimización | `cmdparser.c` | `Cbuf_Execute` con buffers de stack (2 KB) y `strlen` doble | Media | Hecho |
| O6 | Optimización | `frame.c` | Evitar doble en escalado temporal y `round` por frame | Media | Hecho |
| O7 | Optimización | `memory.h`, `argproc.c` | `Z_AllocRaw` para `CopyString`/calloc innecesario | Baja/Media | Hecho |
| O8 | Robustez | `memory.c` | `Mem_GetMCBScratch` no recuerda capacidad | Baja | Hecho |

---

## Estado de cierre

### Lote 1 — alto impacto (2026-12-29)

- **B1 — Hecho.** `collision.c` ya venía corregido en el commit
  `5a2b9aa3` (`fabsf`, `1.0f`, `fraction != 1.0f`). En este lote se completó:
  - `pmove.c`: `sqrt` → `sqrtf` (`GetPlayerSpeed`), `fabs` → `fabsf`
    (`PM_AddCurrents`).
  - `frame.c`: `round(rfps/60)` → redondeo entero en float
    `(float)(int)(rfps / 60.0f + 0.5f)`.
  - `shared.h`: `SHORT2ANGLE` con constantes float
    `(360.0f / 65536.0f)`.
- **B2 — Hecho.** `CM_TryLoadMCBSP` valida `nl + 3 > MAX_QPATH`;
  evita el overflow de `dcname[MAX_QPATH]` al añadir `.mcbsp`.
- **B3 — Hecho.** `CM_BoxTrace` usa `static int trace_leafs[1024]` a nivel
  de fichero en vez de 4 KB en el stack de cada trace.
- **B6 — Hecho.** `SZ_GetSpace` vuelve al comportamiento original:
  `Com_Error(ERR_FATAL, ...)` si `!allowoverflow` o si
  `length > maxsize`; se añadió la declaración adelantada de `Com_Error`
  en `memory.h`.
- **O1 — Hecho.** Fast-path axial (`plane->type < 3`) en
  `CM_ClipBoxToBrush` y `CM_TestBoxInBrush` usando el eje y
  `plane->normal[ax]` directamente; el camino general para planos no
  axiales queda intacto.

Verificación del lote:
- `./mkdc lint` → OK.
- `./mkdc pc` → OK (debug + release).
- `./mkdc dc` → OK (`makroncast_dc_pvr_aica_debug.bin` / release).
- Pendiente validación HW/Flycast de movimiento/colisión (rampas,
  escaleras, agua, `base1`/`base2`) y métricas A/B.

### Lote 2 — arreglos pequeños (2026-12-29)

- **B4 — Hecho.** `Q_strdel` mueve `len - i - n + 1` bytes.
- **B5 — Hecho.** `Cmd_MacroExpandString` recalcula `len = i + j + strlen(start)`
  tras cada expansión; deja de escanear bytes rancios de `expanded`.
- **B7 — Hecho.** `Cmd_AddCommand` imprime error y retorna si el nombre ya es
  un cvar (en vez de eliminar el comando).
- **B8 — Hecho.** `vmusave.c`: topes `MKVL_MAX_K2/K5/K6/K7/K8/K9/K10` en
  `mkvl_parse` (se añadió `MKVL_MAX_K7=8` y se usó en `savegame_vmubuild.c`),
  validación de punteros de `mons/k2/k5/k6/k7/k8` y `spawnpoint` con `memchr`
  en `mkvl_payload_len`; `mkvl_build` calcula `mkvl_payload_len` una vez.
- **B9 — Hecho.** `CM_DecompressVis` comprueba `in + 1 >= end` antes de leer
  el par; `CM_ClusterPVS/PHS` hacen cero la fila si no hay vis o el cluster
  está fuera de rango.
- **B10 — Hecho.** Límites `>=`/`< 0` y comprobación de punteros en
  `CM_SetAreaPortalState`, `CM_AreasConnected` y `CM_WriteAreaBits`.
- **B12 — Hecho.** Validación de `headnode` negativo en `CM_PointLeafnum_r`/
  `CM_BoxLeafnums_headnode`; `CM_TransformedPointContents` guarda `!numnodes`;
  children de nodos validados en `CMod_LoadNodes` y `MCB_LoadNodes`;
  `MCB_FindSections` sin overflow de `ofs + len`; visibilidad con alloc mínimo
  de 4 bytes en ambos loaders.
- **B13 — Hecho.** `Q_log2` con `val <= 0`; `Swap_Init` usa `Sys_Error`;
  `COM_FileBase`/`COM_FilePath`/`COM_DefaultExtension` con entrada vacía;
  `IS_NAN` sin puntero, `Q_fabs` con unión; `MSG_ReadLong` sin shift con signo;
  `Com_EndRedirect` nulo-safe y `Com_Printf` redirect acota `msg` al buffer;
  `Qcommon_Mainloop` clampa `delta` a `[0, 100 s]` (protege el cast a `int`
  y mantiene alcanzable el guard de depurador `timedelta > 5000000` de
  `CL_Frame`); `Qcommon_Frame` dedicado
  informa `Metrics_EndFrame` y usa `pfps = 60` si `cl_maxfps <= 0`;
  `Metrics_EndFrame` también en las salidas por `setjmp`.
- **O8 — Hecho.** `Mem_GetMCBScratch` recuerda la capacidad y devuelve NULL si
  se pide un tamaño mayor (y rechaza `bytes <= 0`).
- **O5 (parcial) — Hecho.** `Cbuf_AddText` reutiliza el `strlen` ya calculado;
  el resto de O5 (buffers estáticos de `Cbuf_Execute`) queda pendiente.

Verificación del lote:
- `./mkdc lint` → OK.
- `./mkdc pc` → OK.
- `./mkdc dc` → OK.
- Pendiente prueba en juego/HW del lote 2 (mapas, guardado/carga VMU,
  consola/menú, y casos de error).

### Lote 3 — verificación de B11 (2026-12-29)

- **B11 — Verificado, no es un bug en Makroncast (intencional).**
  En Quake2 original (`q2_sourceports/quake2-og/qcommon/cmodel.c:558-567`)
  el cache de `CM_LoadMap` efectivamente retorna siempre; para
  `!clientload` además hace `memset(portalopen, 0)` y
  `FloodAreaConnections()`. Makroncast solo retorna en `clientload` porque
  el camino server debe pasar por el reload + `Hunk_ResetMap()` para
  reclamar los buffers map-scoped del hunk (`sv.baselines`,
  `svs.client_entities`, arenas de juego/mapa; ver comentarios en
  `src/server/sv_init.c:40-49` y `:319-324`). El reload limpia
  `portalopen` por el camino normal (`collision.c` líneas finales de
  `CM_LoadMap`), por lo que el resultado funcional de portales es
  equivalente al original. Se añadió un comentario en `collision.c`
  documentando la diferencia.

### Lote 4 — optimizaciones restantes (2026-12-29)

- **O2 — Hecho.** `shared.h` define `BigShort/ LittleShort/ BigLong/ LittleLong/
  BigFloat/ LittleFloat` como `static inline` con identidad/swap resueltos en
  compile-time según `__BYTE_ORDER__`; `shared.c` elimina los punteros a
  función y simplifica `Swap_Init`. `common.h` deja de duplicar los prototipos.
- **O3 — Hecho.** `Cmd_TokenizeString` usa un arena estática de
  `MAX_STRING_CHARS + MAX_STRING_TOKENS` bytes para los tokens; solo cae a
  `Z_AllocRaw`/`Z_Free` si una línea excepcional no entra en el arena.
- **O4 — Hecho.** `Cmd_MacroExpandString` es ahora un wrapper rápido que solo
  llama a `Cmd_MacroExpandStringSlow` (con `temporary[2048]` y `noinline`) si
  hay un `$` fuera de comillas; el caso común no reserva 2 KB de stack.
- **O5 — Hecho.** `Cbuf_Execute` usa `cbuf_line`/`cbuf_requeue` estáticos
  (ahorra ~2 KB de stack) y `Cbuf_AddText` ya reutiliza `strlen`.
  Además `Cbuf_InsertText` inserta in-place con `memmove`/`memcpy`, sin la
  asignación temporal de hasta 8 KB que hacía en cada `exec`/alias/`vstr`.
- **O6 — Hecho.** `Qcommon_Frame` (normal y dedicado) salta el escalado
  `double` cuando `timescale == 1.0f`, que es el caso normal; solo la ruta
  escalada conserva el acumulador fraccionario `double`.
- **O7 — Hecho.** `memory.h` añade `Z_AllocRaw`/`Z_TagAllocRaw`
  (`MEM_AllocTagged` sin zero-fill) y se usan en `CopyString`,
  `StringList_Add`, `Cbuf_InsertText`, `Cbuf_AddLateCommands` y el fallback
  de tokens de `Cmd_TokenizeString`.

Verificación del lote:
- `./mkdc lint` → OK.
- `./mkdc pc` / `./mkdc pc --release` → OK.
- `./mkdc dc` / `./mkdc dc --release` → OK.
- Pendiente prueba en juego/HW (comandos/alias/consola, menú, carga de mapas
  y tiempos de carga; el cambio O2 acelera especialmente loaders de modelos /
  BSP / texturas).

---

## Bugs y riesgos

### B1. Operaciones `double` en rutas calientes SH-4

**Regla del proyecto**: `AGENTS.md` → *SH-4 / Dreamcast Pitfalls*:
cualquier `double` (constantes, `fabs`, `sqrt`, `round`, etc.) en una función
que ejecute FTRV/FIPR/XMTRX permite al compilador programar operaciones en
modo doble dentro de la ventana `PR=1` de sh4zam (corrupción/hang en HW real),
además de ser más caro en SH-4.

Ubicaciones:

- `src/common/collision.c:1154-1156` — `fabs(...)` ×3 en
  `CM_RecursiveHullCheck`, por cada nodo no axial de cada trace:
  ```c
  offset = (float)fabs(trace_extents[0] * plane->normal[0]) +
           (float)fabs(trace_extents[1] * plane->normal[1]) +
           (float)fabs(trace_extents[2] * plane->normal[2]);
  ```
- `src/common/collision.c:1184` — `idist = 1.0 / (t1 - t2);`
  (doble división; en la rama anterior, línea 1176, sí se usa `1.0f`).
- `src/common/pmove.c:412` — `fabs(pml.velocity[2])` en `PM_AddCurrents`
  (cada frame de movimiento).
- `src/common/pmove.c:342` — `sqrt(...)` en `GetPlayerSpeed`
  (HUD, por frame si `cl_showspeed >= 1`).
- `src/common/frame.c:660` — `float div = round(rfps/60);`:
  `round()` es `double round(double)` de libm. Con defaults
  `cl_maxfps=-1`, `cl_async=1`, se ejecuta **todos los frames**.
- `src/common/header/shared.h:1197` —
  `#define SHORT2ANGLE(x) ((x) * (360.0 / 65536))` usa constante `double`.
  Se usa en `pmove.c`, `cl_input.c`, `cl_prediction.c` y
  `game/player/client.c`.

Propuesta:

```c
/* collision.c */
offset = fabsf(trace_extents[0] * plane->normal[0]) +
         fabsf(trace_extents[1] * plane->normal[1]) +
         fabsf(trace_extents[2] * plane->normal[2]);
...
idist = 1.0f / (t1 - t2);

/* pmove.c */
if (pml.ladder && (fabsf(pml.velocity[2]) <= 200.0f))
...
*speedxy = sqrtf(vx * vx + vy * vy);

/* frame.c: equivalente positivo, round away from zero */
float div = roundf(rfps / 60.0f);   /* o (int)(rfps/60.0f + 0.5f) */

/* shared.h: valor exactamente representable en float */
#define SHORT2ANGLE(x) ((x) * (360.0f / 65536.0f))
```

Verificar que `fabsf`/`sqrtf` en DC ya están mapeados a sh4zam en
`src/backends/cpu/arch_sh4.h:40-44`.

---

### B2. Overflow de `dcname[MAX_QPATH]` en `CM_TryLoadMCBSP`

`src/common/collision.c:2674-2691`:

```c
char dcname[MAX_QPATH];
size_t nl = strlen(name);

if ((nl < 5) || (nl >= MAX_QPATH) ||
    (strcmp(name + nl - 4, ".bsp") != 0))
{
    return false;
}

memcpy(dcname, name, nl - 4);
strcpy(dcname + nl - 4, ".mcbsp");
```

`MAX_QPATH` = 64. Para nombres de 62–63 caracteres que acaban en `.bsp`,
`nl - 4` = 58–59 y `strcpy` escribe `".mcbsp\0"` hasta el índice 64–65:
1–2 bytes fuera de `dcname`.

Propuesta: rechazar `nl + 2 >= MAX_QPATH` (o `nl - 4 + 6 >= MAX_QPATH`), o
construir con `Q_strlcpy`/`snprintf`:
```c
if (nl < 5 || nl + 2 >= MAX_QPATH || strcmp(name + nl - 4, ".bsp") != 0)
    return false;
Q_strlcpy(dcname, name, nl - 3);       /* copia base + NUL */
Q_strlcat(dcname, ".mcbsp", sizeof(dcname));
```
(Revisar que la copia deje espacio real: base = `nl - 4`, +6 +1 ≤ 64.)

---

### B3. `CM_BoxTrace`: `int leafs[1024]` (4 KB) en stack por trace

`src/common/collision.c:1263-1294`:

```c
if ((start[0] == end[0]) && (start[1] == end[1]) && (start[2] == end[2]))
{
    int leafs[1024];
    ...
    numleafs = CM_BoxLeafnums_headnode(c1, c2, leafs, 1024, headnode, &topnode);
```

`PM_GoodPosition()` llama a `pm->trace(origin, mins, maxs, origin)` en cada
`Pmove` (predicción cliente + server), por lo que el caso `start == end` es
frecuente y el frame de `CM_BoxTrace` reserva 4 KB de stack en el hilo de
juego DC (stack total 32 KB; pico medido ~21 KB).

Propuesta: mover `leafs` a buffer `static` (colisión es single-thread; el
`CM_BoxTrace` no es reentrante) o a un buffer reutilizable fuera del stack.
Si se quiere blindar reentrancia, usar un flag de reentrada con fallback a
lista más pequeña/heap, pero no parece necesario en el diseño actual.

---

### B4. `Q_strdel`: lectura OOB cuando `n > 1`

`src/common/shared/shared.c:1399-1417`:

```c
len = strlen(s);
if (i >= len || n > (len - i))
    return;

memmove(s + i, s + i + n, len - i);
s[len - n] = '\0';
```

El número correcto de bytes a mover (incluyendo NUL) es
`len - i - n + 1`, no `len - i`. Con `n > 1` se leen `n-1` bytes más allá del
NUL (OOB read) y se escriben bytes basura entre el nuevo NUL y el final;
luego `s[len - n] = '\0'` lo tapa. Hoy los únicos llamantes
(`cl_keyboard.c:595,606`) pasan `n=1`, así que no se manifiesta todavía.

Propuesta:

```c
memmove(s + i, s + i + n, len - i - n + 1);
s[len - n] = '\0';
```

---

### B5. `Cmd_MacroExpandString`: longitud sobreestimada (`len += j`)

`src/common/cmdparser.c:662-686`:

```c
j = strlen(token);
len += j;
...
memcpy(temporary, scan, i);
memcpy(temporary + i, token, j);
strcpy(temporary + i + j, start);

Q_strlcpy(expanded, temporary, sizeof(expanded));
scan = expanded;
i--;
```

No se resta el texto consumido (`$token` y whitespace previo). La longitud
real tras reemplazar es `old_len - (start - (scan + i)) + j`, o directamente
`strlen(expanded)`. Al quedar `len` sobreestimado, el bucle sigue leyendo
posiciones más allá del NUL actual de `expanded` (buffer estático que conserva
bytes de expansiones previas). Si el byte rancio es `"` o `$`, puede:
- provocar un falso `"Line has unmatched quote, discarded"` y perder un
  comando válido;
- expandir texto basura de una expansión anterior.

Propuesta: calcular la longitud real antes de copiar y fijar `len`:

```c
size_t tail = strlen(start);
size_t newlen = (size_t)i + j + tail;
if (newlen >= MAX_STRING_CHARS)
{
    Com_Printf("Expanded line exceeded %i chars, discarded.\n", MAX_STRING_CHARS);
    return NULL;
}
len = newlen;
```
(validando también que `temporary` quepa, que se cumple con `newlen < MAX_STRING_CHARS`).

---

### B6. `SZ_GetSpace` devuelve NULL y `MSG_Write*` lo desreferencia

`src/common/header/memory.h:321-335`:

```c
if (buf->cursize + length > buf->maxsize) {
    if (!buf->allowoverflow) {
        return NULL;
    }
    SZ_Clear(buf);
    buf->overflowed = true;
}
```

`src/common/movemsg.c:541-579`: `MSG_WriteChar/Byte/Short/Long` hacen
`buf = SZ_GetSpace(sb, N); buf[...] = ...` sin comprobar `NULL`.
En Yamagi/Q2 original, `SZ_GetSpace` hace `Com_Error(ERR_FATAL, ...)` si
`!allowoverflow` (y si `length > maxsize`). Aquí un overflow sin
`allowoverflow` se convierte en NULL deref/crash en vez de `ERR_DROP`.
Además, con `allowoverflow=true` y `length > buf->maxsize`, tras `SZ_Clear`
se escriben `length` bytes en un buffer de `maxsize`.

Propuesta: restaurar el comportamiento original en `SZ_GetSpace`:
- `!buf->allowoverflow` → `Com_Error(ERR_FATAL, "SZ_GetSpace: overflow ...")`
  (o `ERR_DROP` según el uso; el original usa ERR_FATAL/ERR_DROP en client/server).
- `length > buf->maxsize` → `Com_Error(...)`.
- Si se prefiere mantener retorno NULL, comprobar `NULL` en todos los
  `MSG_Write*` y en `SZ_Write` (hoy `SZ_Write` sí lo comprueba pero descarta
  silenciosamente).

---

### B7. `Cmd_AddCommand`: colisión con cvar elimina comando en vez de fallar

`src/common/cmdparser.c:788-807`:

```c
/* fail if the command is a variable name */
if (Cvar_VariableString(cmd_name)[0])
{
    Cmd_RemoveCommand(cmd_name);
}
```

El comentario dice "fail", pero el código llama a `Cmd_RemoveCommand(cmd_name)`
y continúa añadiendo el comando. En el árbol actual no hay nombres
compartidos cvar/comando (comprobado con los registros de `Cvar_Get` y
`Cmd_AddCommand`), pero es divergencia con el original y puede borrar un
comando existente si un mod/registro crea un cvar con el mismo nombre.

Propuesta (comportamiento Yamagi):
```c
if (Cvar_VariableString(cmd_name)[0])
{
    Com_Printf("Cmd_AddCommand: %s already defined as a var\n", cmd_name);
    return;
}
```

---

### B8. `vmusave.c`: validación incompleta de counts y punteros

`src/common/vmusave.c`:

1. `mkvl_parse` valida `k11count > MKVL_MAX_K11` (`:855`) pero **no** valida
   `k2count <= MKVL_MAX_K2`, `k5count <= MKVL_MAX_K5`,
   `k6count <= MKVL_MAX_K6`, `k8count <= MKVL_MAX_K8`,
   `k9count <= MKVL_MAX_K9`, `k10count <= MKVL_MAX_K10` en las secciones
   `:616-835`. `k7count` no tiene constante `MKVL_MAX_K7` definida.
   Un `MKVL`/`MKQ2U` corrupto o editado que pase CRC/versión puede hacer que
   `savegame_vmuapply.c` recorra miles de registros (`for i < s.k9count` /
   `s.k10count`, etc.) y en k9 llamar a `G_Spawn()` repetidamente.
2. `mkvl_payload_len` (`:245-317`) valida punteros de `k9`, `k10`, `k11` y
   `mask`, pero no de `mons`, `k2`, `k5`, `k6`, `k7`, `k8`: si el count > 0
   y el puntero es NULL, `mkvl_build` desreferencia NULL.
3. `strlen(s->spawnpoint)` (`:255`) sobre un array fijo de 64 bytes sin
   garantizar terminador: usar `memchr(s->spawnpoint, 0, MKVL_SPAWNPOINT_LEN)`.
4. `mkvl_build` llama dos veces a `mkvl_payload_len(s)` (`:327`) y de nuevo
   dentro de los `if`; se puede calcular una vez.

Propuesta: añadir topes en `mkvl_parse` idénticos a los del build
(`MKVL_MAX_K2/K5/K6/K8/K9/K10/K11`, y definir/decidir tope para k7) y
comprobar punteros no nulos antes de recorrer arrays en `mkvl_payload_len`/
`mkvl_build`.

---

### B9. `CM_DecompressVis` y `CM_ClusterPVS/PHS` sin guardas de rango

`src/common/collision.c`:

- `CM_DecompressVis` (`:3569-3604`): si `in == end - 1` y `*in == 0`, la
  primera condición `(in < end && *in)` falla y `in >= end` también (porque
  `in = end - 1`); entonces `c = in[1]` lee 1 byte más allá de
  `map_visibility + numvisibility`. El padding de 32 bytes del hunk suele
  ocultarlo, pero es OOB. Comprobar `if (in + 1 >= end)` antes de leer el par
  (rellenar 0xff el resto y avisar igual que el otro caso).
- `CM_ClusterPVS` / `CM_ClusterPHS` (`:3721-3750`): hacen
  `map_vis->bitofs[cluster][...]` sin comprobar `numvisibility > 0`, `map_vis`
  ni `cluster` contra `map_vis->numclusters`. En mapa vacío (`name == ""`),
  `map_vis` puede ser un puntero de un mapa anterior liberado/reciclado; si
  llega una llamada con `cluster != -1`, hay acceso a memoria reciclada.
  Guardar el caso sin vis / cluster inválido devolviendo la fila a cero (como
  ya se hace para `cluster == -1`) y validar `cluster < map_vis->numclusters`.

---

### B10. Off-by-one en áreas y portales

`src/common/collision.c`:

- `CM_SetAreaPortalState` (`:285`): `if (portalnum > numareaportals) return;`
  permite `portalnum == numareaportals` (y negativos → `portalopen[-1]`).
  Cambiar a `portalnum < 0 || portalnum >= numareaportals`.
- `CM_AreasConnected` (`:304`):
  `if ((area1 > numareas) || (area2 > numareas)) Com_Error(...)` permite
  `area == numareas` e indexa `map_areas[numareas]` fuera de la reserva
  (cuando `numareas == 0` se aloca 1, pero con `numareas == N` solo hay N
  entradas). Cambiar a `area < 0 || area >= numareas`.
- `CM_WriteAreaBits` (`:342`): `map_areas[area]` sin validar; añadir el mismo
  chequeo (o asumir área de leaf validada).

---

### B11. `CM_LoadMap`: cache de mapa solo retorna si `clientload`

`src/common/collision.c:3262-3270`:

```c
if (strcmp(map_name, name) == 0 && (clientload || !Cvar_VariableValue("flushmap")))
{
    *checksum = last_checksum;

    if (clientload)
    {
        return &map_cmodels[0]; /* still have the right version */
    }
}
```

El original de Quake2/Yamagi, en la misma condición, si `!clientload` hace:
```c
memset(portalopen, 0, sizeof(portalopen));
FloodAreaConnections();
return &map_cmodels[0];
```
Aquí el server (`clientload=false`) cae y recarga todo el mapa (incluido
`Hunk_ResetMap`). Puede ser intencional en Makroncast para forzar limpieza de
hunk en reinicios de mapa (`sv_init.c:405-413` invalida modelos del cliente
antes de `CM_LoadMap` asumiendo que se limpia el hunk), pero hay que confirmarlo
explícitamente y documentarlo; si no es intencional, restaurar el reset de
`portalopen` + retorno temprano. No cambiar a ciegas sin revisar
`SV_SpawnServer`/`CL_InvalidateClipModels`/`CL_InvalidateDrawModels`.

---

### B12. Validación de `headnode`/children en loaders

`src/common/collision.c`:

- `CM_PointLeafnum_r` (`:567`), `CM_PointContents`/`CM_TransformedPointContents`
  y `CM_BoxLeafnums_headnode` (`:692`) solo comprueban el límite superior
  (`num >= numnodes + 6`), no el negativo (`-1 - headnode >= numleafs`).
  `CM_BoxTrace:1242-1244` sí lo hace. Un `headnode` corrupto indexa
  `map_leafs` fuera de rango.
- `MCB_LoadNodes` (`:2491-2504`) no valida que un child positivo sea `< count`
  ni que un child negativo quede dentro de `numleafs`; `CMod_LoadNodes`
  (`:1535-1546`) tampoco. Un `.mcbsp`/BSP corrupto crea punteros fuera del hunk.
- `MCB_FindSections` (`:2061`):
  `if ((int)(ofs + len) > length)` puede desbordar en `uint32_t` antes del
  cast. Usar `if (ofs > length || len > length - ofs) return false;`.
- `MCB_LoadVisibility` (`:2642-2650`) con `len == 0`/`len < 4` escribe
  `map_vis->numclusters` sobre una asignación de `len ? len : 1` bytes;
  físicamente cae dentro del redondeo de 32 bytes del hunk, pero es frágil:
  alocar mínimo `sizeof(dvis_t)` o validar `len`.

Propuesta: validar rangos en los loaders y accesos de `headnode`; fallar con
`Com_Error(ERR_DROP)`/`return false` según corresponda.

---

### B13. Menores

- `src/common/shared/shared.c:677` `Q_log2(int val)`: con `val < 0`,
  `val >>= 1` aritmético en SH-4 se queda en `-1` → bucle infinito.
  Añadir `if (val <= 0) return 0;`.
- `src/common/shared/shared.c:952-953` `Swap_Init`:
  `assert("Error in the endian conversion!");` siempre verdadero (literal no
  NULL). Cambiar a `assert(0 && "...")` o `Com_Error`.
- `src/common/shared/shared.c:736,771,791` `COM_FileBase`, `COM_FilePath`,
  `COM_DefaultExtension`: con entrada vacía hacen `in + strlen(in) - 1`
  (`in - 1`) y desreferencian. Añadir guarda `if (!*in)` / `if (!*path)`.
- `src/common/shared/shared.c:198` `Q_fabs` y
  `src/common/header/shared.h:173` `IS_NAN`: type-punning por puntero
  (violación de strict aliasing). `IS_NAN(x)` puede ser `((x) != (x))`;
  `Q_fabs` con `fabsf`/union/`memcpy` (hoy `Q_fabs`/`IS_NAN` no tienen usos
  fuera de sus definiciones).
- `src/common/movemsg.c:1062` `MSG_ReadLong`: `byte << 24` sobre `int` con
  signo (UB); usar `(uint32_t)`/unsigned y devolver `int`.
- `src/common/clientserver.c:553-562` `Com_Printf` redirect: si
  `msgLen > rd_buffersize - 1`, `strcat(rd_buffer, msg)` desborda; hoy
  `SV_OUTPUTBUF_LENGTH > MAXPRINTMSG`, pero conviene truncar/comprobar.
  `Com_EndRedirect` (`:523`) asume `rd_flush != NULL`.
- `src/common/frame.c:227-230`: `newtime - oldtime` (`long long`) se pasa como
  `int usec` a `Qcommon_Frame`; un hitch > 2.147 s (I/O SD en DC) desborda a
  negativo y rompe deltas. Clamp a `[0, MAX]` en `Qcommon_Mainloop` o
  `Qcommon_Frame`.
- `src/common/frame.c:832-875` (`DEDICATED_ONLY`): no llama a
  `Metrics_EndFrame()`; además `pfps = (int)cl_maxfps->value` con default
  `-1` hace `1000000.0f / pfps` negativo y `packetframe` siempre true
  (server dedicado sin pacing). Si el build dedicado se soporta, fijar un
  `pfps` válido (p.ej. 10/20 o clamp).
- `src/common/clientserver.c`: `Com_Printf`/`Com_DPrintf`/`Com_MDPrintf`
  reservan `char msg[1024]` cada uno en stack (y DPrintf/MDPrintf llaman a
  Com_Printf → 2 KB). En DC (32 KB stack) considerar buffer estático
  (son main-thread) o reducir `MAXPRINTMSG`.

---

## Optimizaciones

### O1. Fast-path axial en `CM_ClipBoxToBrush` / `CM_TestBoxInBrush`

`src/common/collision.c:797-885` y `936-969`: por cada brushside y por cada
trace se ejecuta el bucle `for (j=0..2)` para elegir `mins/maxs`, un
`DotProduct(ofs, normal)` y otro `DotProduct(p1/p2, normal)`. En Quake2 una
fracción grande de planos de brush son axiales (`plane->type < 3`), y
`CM_RecursiveHullCheck` ya tiene ese fast-path (`:1135-1140`).

Propuesta: para `plane->type < 3`, usar el eje directamente:
```c
int ax = plane->type;             /* normal[ax] = ±1 */
float n = plane->normal[ax];
float ofs_ax = (n < 0) ? maxs[ax] : mins[ax];
float dist = plane->dist - n * ofs_ax;
d1 = p1[ax] * n - dist;
d2 = p2[ax] * n - dist;
```
y mantener el camino general para planos no axiales. Mismo patrón en
`CM_TestBoxInBrush`. Debe ser visual/físicamente idéntico (mismos valores
salvo redondeo float idéntico porque `normal[ax]` es ±1 exacto en BSP); validar
con `mapverify` y trazas de movimiento (rampas, escaleras, agua).

### O2. `LittleLong/Short/Float` → inline/macro endian

`src/common/shared/shared.c:818-859`: `LittleLong()` etc. son funciones que
llaman a un puntero a función (`_LittleLong` → `LongNoSwap`). En DC (SH-4
little-endian) y PC x86 es un call indirecto por campo; se usa en 130+ puntos,
muchos en bucles de carga de modelos/BSP/PAK/texturas.

Propuesta: definir wrappers inline/macro con
`#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__`
para que `Little*` sea identidad y `Big*` haga swap (y viceversa en big-endian),
manteniendo las funciones `*Swap`/`Swap_Init` para el caso runtime si se
quiere portabilidad total. No afecta al frame loop, sí a tiempos de carga.

### O3. `Cmd_TokenizeString`: evitar `Z_Malloc`/`Z_Free` por token

`src/common/cmdparser.c:708-711` y `780-782`: cada comando libera y aloca
cada token con `Z_Malloc` (ramcast managed heap, lock + zero-fill) y `Z_Free`.
En DC cada comando de consola/menú/script genera varios alloc/free.

Propuesta: usar un arena estática de tokens (p.ej.
`static char cmd_token_arena[MAX_STRING_CHARS + MAX_STRING_TOKENS];`) y
asignar offsets por token; `Cmd_Argv` sigue devolviendo punteros válidos hasta
el siguiente `Cmd_TokenizeString` (mismo contrato actual, ya que hoy se
liberan ahí). Cuidar `macroExpand=false` (entradas de red/scripts) con un
límite de longitud y fallback a `Z_Malloc` si excede. Alternativa: volver al
esquema original de apuntar dentro de `cmd_args`.

### O4. Fast-path de `Cmd_MacroExpandString` y stack

`src/common/cmdparser.c:608-695`: `char temporary[MAX_STRING_CHARS]` = 2 KB de
stack en cada `Cmd_TokenizeString` con `macroExpand=true`, aunque la mayoría
de comandos no contengan `$`. Además el bucle hace `strlen` + escaneo
carácter a carácter y hay que arreglar B5.

Propuesta:
- Un wrapper `noinline` que solo contenga la expansión real (con
  `temporary`) y se llame únicamente si hay `$` (o comillas desbalanceadas;
  recordar que el comportamiento actual descarta una línea con comillas sin
  cerrar aunque no haya `$`).
- En el wrapper, barrido rápido que detecte `"` y `$` en una pasada; si no hay
  ninguno, retornar `text` sin tocar nada (ahorra stack y trabajo).
- Aplicar B5 (`len` real) y quizá endurecer límites con `strnlen`.

### O5. `Cbuf_Execute`: stack de ~2 KB y `strlen` duplicado

`src/common/cmdparser.c`:
- `:245` `char line[1024]` y `:316` `char requeue[sizeof(line)+2]` (~2 KB) en
  el frame de `Cbuf_Execute`. Si se confirma que no es reentrante (el header
  dice "Do not call inside a command function"; los callers son
  `Qcommon_Frame`/`cl_parse`/`roq_dc`/`cl_main` y no anidan ejecución de
  comandos), pasarlos a `static` ahorra ~2 KB de stack.
- `:105` y `:113`: `strlen(text)` dos veces en `Cbuf_AddText`; guardar `l` y
  usar `l` en `SZ_Write`.
- `Cbuf_Execute` hace `memmove` del resto por cada línea (O(n²) en scripts
  largos, con buffer de 8 KB); aceptable en arranque, pero si duele en DC se
  puede compactar por bloques o mantener offset de lectura hasta necesitar
  insertar al frente (`Cbuf_InsertText`).

### O6. `frame.c`: evitar dobles en el escalado temporal

`src/common/frame.c:669-682` (y rama dedicada `:841-846`):

```c
static double client_fractional = 0.0;
static double server_fractional = 0.0;
double time_scale = ...;
double client_scaled = usec * time_scale + client_fractional;
int client_usec = (int)client_scaled;
```

Cada frame en DC hace varias operaciones `double`. Con `timescale == 1`
(caso normal) se puede saltar todo el cálculo:
```c
if (timescale->value == 1.0f)
{
    client_usec = server_usec = usec;
}
else
{
    /* ruta actual, o aritmética fixed-point Q16 */
}
```
Si se quiere eliminar el double también con tiempos escalados, usar
acumulador fixed-point (`uint32_t` en Q16 + `int64_t` intermedio) o float con
cuidado de la precisión. Combinar con B1 (`round` → `roundf`) y B13 (clamp de
`usec`).

### O7. `Z_AllocRaw` para `CopyString`/calloc innecesario

`src/common/argproc.c:139` `CopyString` usa `Z_Malloc` →
`MEM_CallocTagged` (zero-fill) seguido de `strcpy`; igual pasa en muchos
`Z_Malloc` para strings/estructuras que se llenan inmediatamente.
`Z_Malloc` está documentado como zeroed y conviene no cambiar su contrato.
Propuesta: añadir `Z_AllocRaw`/`Z_TagAllocRaw` en `memory.h` que llame a
`MEM_AllocTagged(size, tag)` (sin `Mem_Set`), y usarlo solo en sitios que
inicializan todos los bytes (p.ej. `CopyString`, parser de comandos, buffers
de carga temporales). Medir con `mem_stats`/`metrics`; cambio pequeño y
contenido.

### O8. `Mem_GetMCBScratch`: recordar capacidad

`src/common/memory.c:156-162`: cachea el primer `bytes` solicitado sin
guardar el tamaño. Hoy todos los callers piden 64 KB (`collision.c:2737`,
`r_mcbsp.c:1042`, `pvr_lightmap.c:222`), pero si en el futuro un loader pide
más devuelve silenciosamente un bloque demasiado pequeño.
Propuesta: `static int mcb_scratch_size;` y rechazar/ampliar si
`bytes > mcb_scratch_size`.

---

## Verificación propuesta

Para cada parche:
- `./mkdc lint` (regla obligatoria tras tocar rutas SH-4/física/mensajes).
- Compilar PC y DC: `./mkdc pc` y `./mkdc dc` (PVR + AICA; gldc/aldc no
  disponibles en el contenedor).
- Para B1/O1/O6: comparar métricas (`metrics_dump`/`MKMETR`) antes/después en
  `base1`, `base2`, `bench_items`, `bench_enemies`, y revisar ausencia de
  warnings de `PVR_BeginFrame` PR=1. Validar visualmente agua, escaleras,
  rampas, entidades y HUD de velocidad.
- Para B2/B4/B5/B6/B8/B9/B10/B12: tests/harness o al menos revisión de
  invariantes; B3 medir `mem_peaks`/stack high-water en DC.
- Para B11 (verificado en código original como intencional): opcionalmente
  probar `map base1` dos veces seguidas y cambio mapa↔cinemática para
  confirmar que el reload no deja punteros colgando en cliente/renderer.
- Para B13 (dedicado): si se compila `DEDICATED_ONLY`, verificar pacing y
  `metrics` end frame.

---

## Referencias rápidas

- Pitfall FPSCR.PR / dobles: `AGENTS.md` → *SH-4 / Dreamcast Pitfalls* y
  `src/backends/cpu/cpu_dc.c:11-16`.
- Mapas de `fabsf`/`sqrtf` a sh4zam: `src/backends/cpu/arch_sh4.h:40-44`.
- `CM_LoadMap` y expectativas de limpieza de hunk: `src/server/sv_init.c:405-435`,
  `src/client/cl_main.c:561-615`.
- Estrategia VMU / formato `MKVL`: `src/common/header/vmusave.h`,
  `stuff/experiments/vmulab/SPEC.md`, `src/game/savegame/savegame_vmuapply.c`.
